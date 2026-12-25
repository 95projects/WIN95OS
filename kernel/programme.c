/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "uvc.h"
#include "richtlinien.h"
#include "programme.h"
#include "telefon_einbau.h"
#include "uhr_einbau.h"
#include "zusatzgeraete.h"
#include "schutz.h"
#include "sprache.h"
#include "virenscan.h"
#include "reparatur.h"
#include "sicherung_erw.h"
#include "fat32.h"
#include "vfs.h"
#include "wm.h"
#include "framebuffer.h"
#include "font.h"
#include "font_gross.h"
#include "pmm.h"
#include "heap.h"
#include "timer.h"
#include "task.h"
#include "smp_lock.h"
#include "schnellstart.h"
#include "paket.h"
#include "string.h"
#include "../include/boot_info.h"
#include "konten.h"
#include "serial.h"
#include "profil.h"
#include "dialog.h"
#include "widgets.h"
#include "cursor.h"
#include "desktop.h"
#include "paint.h"
#include "clipboard.h"
#include "keyboard.h"
#include "version.h"
#include "setup.h"
#include "config.h"
#include "netdev.h"
#include "textedit.h"
#include "mouse.h"
#include "e1000.h"
#include "igc.h"
#include "rtl8125.h"
#include "drucker_ipp.h"
#include "druckauftrag.h"
#include "drucker_ui.h"
#include "drucker_usb.h"

/* ═══════════════════════════════════════════
 * NOTEPAD
 * ═══════════════════════════════════════════ */

#define NOTEPAD_START (64 * 1024)          /* Puffer je Fenster, waechst mit dem Text */
#define NOTEPAD_MAX   (8 * 1024 * 1024)    /* groessere Dateien werden nicht (auch nicht teilweise) geoeffnet */

/* Bis zu NP_FENSTER_MAX Fenster: der Zustand eines Fensters liegt in struct np_z; "np" zeigt auf das Fenster, das gerade
 * bearbeitet wird (np_waehle(id) am Eingang jeder Rueckruffunktion). Die alten Namen sind Makros auf np->... */
#define NP_FENSTER_MAX 4
enum np_pend { NP_PENDING_NONE, NP_PENDING_NEU, NP_PENDING_OEFFNEN,
               NP_PENDING_OEFFNEN_PFAD, NP_PENDING_SCHLIESSEN };
struct np_z {
    char* buffer;
    int  cap;
    int  len;
    int  win_id;
    char pfad[260];            /* leer = noch nie gespeichert/geladen */
    char pending_pfad[260];    /* siehe NP_PENDING_OEFFNEN_PFAD */
    int  geaendert;
    enum np_pend pending;
    int  cur, anker, wunschspalte;      /* Schreibmarke, Markierungsanker, gemerkte Spalte fuer Auf/Ab */
    int32_t ax, ay; int cols, rows;     /* Textbereich beim letzten Zeichnen (fuer die Maus) */
    int oben, gesamt, sb_zieh;          /* erste sichtbare Bildschirmzeile, Zeilen insgesamt, Schieber gegriffen (Versatz+1, 0 = nein) */
};
static struct np_z np_slots[NP_FENSTER_MAX] = {
    { .win_id = -1 }, { .win_id = -1 }, { .win_id = -1 }, { .win_id = -1 } };
static struct np_z* np = &np_slots[0];
static struct np_z* np_frage_z = 0;     /* fuer wen die Ungespeichert-Abfrage offen ist */
static struct np_z* np_dialog_z = 0;    /* fuer wen der Oeffnen-/Speichern-Dialog offen ist */
#define notepad_buffer      (np->buffer)
/* Puffer des Fensters auf mindestens "noetig" Bytes bringen (Inhalt bleibt). 0 = kein Speicher. */
static int np_platz(struct np_z* z, int noetig) {
    if (z->buffer && z->cap >= noetig) return 1;
    int neu_cap = noetig + NOTEPAD_START;
    char* neu = (char*)kmalloc((size_t)neu_cap);
    if (!neu) return 0;
    memset(neu, 0, (size_t)neu_cap);
    if (z->buffer) { memcpy(neu, z->buffer, (size_t)z->len); kfree(z->buffer); }
    z->buffer = neu; z->cap = neu_cap;
    return 1;
}
#define notepad_len         (np->len)
#define notepad_win_id      (np->win_id)
#define notepad_pfad        (np->pfad)
#define notepad_pending_pfad (np->pending_pfad)
#define notepad_geaendert   (np->geaendert)
#define notepad_pending     (np->pending)
static void np_waehle(int id) {
    for (int i = 0; i < NP_FENSTER_MAX; i++) if (np_slots[i].win_id == id) { np = &np_slots[i]; return; }
}

/* Vorwaertsdeklaration — Definition weiter unten, aber notepad_event
 * (die es frueher braucht) reagiert schon hier auf WM_EVENT_CLOSE. */
static void notepad_schliessen_pruefen(void);
static void notepad_oeffnen(void);

/* Ebenfalls vorwaerts deklariert — Definition im Drucker-Abschnitt
 * ganz unten, aber Notepads (und spaeter WordPads) Menue braucht
 * schon hier einen "Drucken"-Eintrag. */
static void drucker_dokument_drucken(const char* text, int text_len);

/* text_an() ist ein allgemeiner Hilfsbaustein (Text an einen Puffer
 * anhaengen, mit Grenzpruefung), definiert weiter unten in dieser
 * Datei — mein neuer Code hier oben (Notepad-Dateifunktionen,
 * Ungespeichert-Abfrage) braucht sie aber schon frueher. */
static int text_an(char* buf, int pos, const char* t, int max);

static void draw_text_at(uint32_t x, uint32_t y, const char* text,
                         uint32_t fg, uint32_t bg) {
    text = tr(text);
    (void)bg;
    font_text_fb((int)x, (int)y, text, fg, -1, 0, -1);
}

static void notepad_maus(int ctx, int art, int32_t mx, int32_t my) {
    np_waehle(ctx);
    if (np->cols < 1) return;
    int spalte = (mx - np->ax + FONT_WIDTH / 2) / FONT_WIDTH, zeile = (my - np->ay) / FONT_HEIGHT;
    if (my < np->ay) zeile = 0;
    zeile += np->oben;
    if (spalte < 0) spalte = 0;
    struct te_zustand t = { notepad_buffer, &notepad_len, np->cap, &np->cur, &np->anker, np->cols, &np->wunschspalte };
    if (art == 0) te_maus(&t, zeile, spalte, keyboard_shift_gehalten());
    else if (art == 1) te_maus(&t, zeile, spalte, 1);
    wm_mark_dirty();
}

static void notepad_paint(int id, uint32_t x, uint32_t y,
                          uint32_t w, uint32_t h) {
    np_waehle(id);
    if (!notepad_buffer) return;
    wg_zeiger_bereich((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, CURSOR_TEXT);
    uint32_t tw = w > WG_ROLLBALKEN_B + FONT_WIDTH ? w - WG_ROLLBALKEN_B : w;   /* rechts die Bildlaufleiste */
    wg_maus_flaeche((int32_t)x, (int32_t)y, (int32_t)tw, (int32_t)h, notepad_maus, id);
    /* Text aus dem Buffer zeichnen */
    uint32_t cx = x;
    uint32_t cy = y;
    uint32_t max_cols = tw / FONT_WIDTH;
    uint32_t max_rows = h / FONT_HEIGHT;
    uint32_t col = 0;
    uint32_t row = 0;
    np->ax = (int32_t)x; np->ay = (int32_t)y; np->cols = (int)max_cols; np->rows = (int)max_rows;
    if (np->cur > notepad_len) np->cur = notepad_len;
    if (np->anker > notepad_len) np->anker = notepad_len;
    int sa = 0, se = 0;
    { struct te_zustand t = { notepad_buffer, &notepad_len, np->cap, &np->cur, &np->anker, (int)max_cols, &np->wunschspalte };
      if (!te_markiert(&t, &sa, &se)) sa = se = 0; }

    /* Bildlauf: Zeilen insgesamt, erste sichtbare Zeile in den gueltigen Bereich bringen */
    { int zr0, sp0; te_position(notepad_buffer, notepad_len, (int)max_cols, notepad_len, &zr0, &sp0); np->gesamt = zr0 + 1; }
    { int grenze = np->gesamt - (int)max_rows; if (grenze < 0) grenze = 0; if (np->oben > grenze) np->oben = grenze; if (np->oben < 0) np->oben = 0; }
    const uint32_t oben = (uint32_t)np->oben;
    wg_rollbalken_zeichnen((int32_t)(x + tw), (int32_t)y, h, np->gesamt, (int)max_rows, np->oben);

    for (int i = 0; i < notepad_len && row < oben + max_rows; i++) {
        char c = notepad_buffer[i];
        int markiert = (i >= sa && i < se);

        if (c == '\n') {
            if (markiert && col < max_cols && row >= oben) fb_fill_rect(cx + col * FONT_WIDTH, cy + (row - oben) * FONT_HEIGHT, FONT_WIDTH, FONT_HEIGHT, COLOR_NAVY);
            col = 0;
            row++;
            continue;
        }

        if (col < max_cols) {
            const uint8_t* glyph = font_get_glyph(c);
            uint32_t px = cx + col * FONT_WIDTH;
            uint32_t py = cy + (row - oben) * FONT_HEIGHT;
            if (row >= oben && markiert) fb_fill_rect(px, py, FONT_WIDTH, FONT_HEIGHT, COLOR_NAVY);

            for (int gy = 0; row >= oben && gy < FONT_HEIGHT; gy++) {
                uint8_t line = glyph[gy];
                for (int gx = 0; gx < FONT_WIDTH; gx++) {
                    if (line & (0x80 >> gx)) {
                        fb_put_pixel(px + gx, py + gy, markiert ? 0x00FFFFFF : 0x00000000);
                    }
                }
            }
            col++;
        }

        if (col >= max_cols) {
            col = 0;
            row++;
        }
    }

    /* Blinkende Schreibmarke an der Stelle np->cur (nicht bei Markierung) */
    if (sa == se && (timer_get_ticks() / 50) % 2 == 0) {
        int zr, sp; te_position(notepad_buffer, notepad_len, (int)max_cols, np->cur, &zr, &sp);
        if ((uint32_t)zr >= oben && (uint32_t)zr < oben + max_rows) fb_fill_rect(cx + (uint32_t)sp * FONT_WIDTH, cy + ((uint32_t)zr - oben) * FONT_HEIGHT, 2, FONT_HEIGHT, 0x00000000);
    }
}

static void notepad_event(int id, int type, int p1, int p2) {
    np_waehle(id);
    switch (type) {
        case WM_EVENT_KEY: {
            /* Schreibmarke, Markierung, Pfeile, Entf, Strg+A/C/X/V: textedit.c (systemweite Zwischenablage) */
            struct te_zustand t = { notepad_buffer, &notepad_len, np->cap, &np->cur, &np->anker, np->cols > 0 ? np->cols : 80, &np->wunschspalte };
            int r = te_taste(&t, p1, keyboard_ctrl_gehalten(), keyboard_shift_gehalten());
            if (r == 1) notepad_geaendert = 1;
            /* fuer die naechste Eingabe (auch eine grosse Zwischenablage) rechtzeitig wachsen */
            if (notepad_len + NOTEPAD_START / 2 > np->cap && np->cap < NOTEPAD_MAX) np_platz(np, notepad_len + NOTEPAD_START);
            if (r && np->cols > 0 && np->rows > 0) {   /* Schreibmarke im sichtbaren Bereich halten */
                int zr, sp; te_position(notepad_buffer, notepad_len, np->cols, np->cur, &zr, &sp);
                if (zr < np->oben) np->oben = zr;
                else if (zr >= np->oben + np->rows) np->oben = zr - np->rows + 1;
            }
            if (r) wm_mark_dirty();
            break;
        }

        case WM_EVENT_SCROLL:   /* Mausrad: 3 Zeilen je Raste (positiv = nach unten) */
            np->oben += p1 * 3;
            if (np->oben < 0) np->oben = 0;
            wm_mark_dirty();
            break;

        case WM_EVENT_CLICK: {   /* Bildlaufleiste: Pfeile = 1 Zeile, Spur = 1 Seite, Schieber = ziehen */
            int32_t ox, oy, cx0, cy0; uint32_t cw, ch;
            wm_client_offset(id, &ox, &oy); wm_get_client_rect(id, &cx0, &cy0, &cw, &ch);
            int pos = np->oben, zv;
            if (wg_rollbalken_klick((int32_t)cw - WG_ROLLBALKEN_B, 0, ch, np->gesamt, np->rows, 1, &pos, &zv, p1 - ox, p2 - oy)) {
                np->oben = pos; np->sb_zieh = zv >= 0 ? zv + 1 : 0; wm_mark_dirty();
            }
            break;
        }

        case WM_EVENT_MOVE:
            if (np->sb_zieh) {
                if (mouse_button_held(MOUSE_LEFT)) {
                    int32_t ox, oy, cx0, cy0; uint32_t cw, ch;
                    wm_client_offset(id, &ox, &oy); wm_get_client_rect(id, &cx0, &cy0, &cw, &ch);
                    np->oben = wg_rollbalken_ziehen(0, ch, np->gesamt, np->rows, np->sb_zieh - 1, p2 - oy);
                    wm_mark_dirty();
                } else np->sb_zieh = 0;
            }
            break;

        case WM_EVENT_CLOSE:
            notepad_schliessen_pruefen();
            break;
    }
}

/* ═══════════════════════════════════════════
 * Notepad — Datei-Ein-/Ausgabe (Phase 7, Schritt 2)
 * ═══════════════════════════════════════════ */

/* Nur den Dateinamen aus notepad_pfad herausschneiden, fuer den
 * Fenstertitel und den "Speichern unter"-Vorschlag. */
static const char* notepad_dateiname_only(void) {
    int letzter_bs = -1;
    for (int i = 0; notepad_pfad[i]; i++) {
        if (notepad_pfad[i] == '\\') letzter_bs = i;
    }
    return &notepad_pfad[letzter_bs + 1];
}

static void notepad_titel_aktualisieren(void) {
    if (notepad_win_id < 0) return;

    char titel[80];
    int pos = 0;
    pos = text_an(titel, pos, "Notepad - ", sizeof(titel));
    pos = text_an(titel, pos, notepad_pfad[0] ? notepad_dateiname_only() : "Unbenannt",
                  sizeof(titel));
    wm_set_title(notepad_win_id, titel);
}

/* Ersetzt eine bestehende Datei komplett (loeschen+neu anlegen,
 * gleiche Vorsicht wie config_speichern — ein einfaches
 * Ueberschreiben wuerde bei kuerzerem neuen Inhalt Reste der alten
 * Datei stehen lassen). */
static int notepad_datei_schreiben(const char* pfad) {
    if (vfs_exists(pfad)) vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return -1;

    int fd = vfs_open(pfad);
    if (fd < 0) return -1;

    int geschrieben = vfs_write(fd, notepad_buffer, notepad_len);
    vfs_close(fd);
    return (geschrieben == notepad_len) ? 0 : -1;
}

/* 0 = geladen, -1 = nicht lesbar, -2 = zu gross, -3 = kein Speicher. Nie nur ein Teil der Datei: sonst wuerde
 * "Speichern" den Rest loeschen. */
static int notepad_datei_laden(const char* pfad) {
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int64_t g64 = vfs_groesse(fd);
    if (g64 < 0 || g64 > NOTEPAD_MAX - 1) { vfs_close(fd); return g64 < 0 ? -1 : -2; }
    int groesse = (int)g64;
    if (!np_platz(np, groesse + 1)) { vfs_close(fd); return -3; }
    int gelesen = 0;
    while (gelesen < groesse) {
        int r = vfs_read(fd, notepad_buffer + gelesen, (size_t)(groesse - gelesen));
        if (r <= 0) break;
        gelesen += r;
    }
    vfs_close(fd);
    if (gelesen != groesse) { notepad_len = 0; notepad_buffer[0] = 0; return -1; }

    notepad_len = gelesen; np->cur = np->anker = 0; np->oben = 0; np->sb_zieh = 0;
    notepad_buffer[notepad_len] = 0;
    return 0;
}

/* Gemeinsamer Kern von "Öffnen..."-Dialog UND direktem Öffnen (vom
 * Explorer per Doppelklick, siehe programm_notepad_open_pfad weiter
 * unten) — einmal bauen, zweimal nutzen. */
static void notepad_datei_oeffnen_direkt(const char* pfad) {
    int lr = notepad_datei_laden(pfad);
    if (lr == 0) {
        int i = 0;
        while (pfad[i] && i < (int)sizeof(notepad_pfad) - 1) { notepad_pfad[i] = pfad[i]; i++; }
        notepad_pfad[i] = 0;
        notepad_geaendert = 0;
        notepad_titel_aktualisieren();
        wm_redraw_all();
    } else {
        if (lr == -2) programm_hinweis_open("Editor", "Die Datei ist groesser als 8 MB.", "Sie wurde nicht geoeffnet.", 0);
        else programm_hinweis_open("Editor", "Datei konnte nicht",
                                   "geladen werden.", 0);
    }
}

/* Nach der Ungespeichert-Abfrage (oder direkt, wenn keine Aenderungen
 * vorlagen) hier die eigentliche, urspruenglich gewuenschte Aktion
 * nachholen. No-Op, wenn gerade nichts ansteht. */
static void notepad_pending_ausfuehren(void) {
    enum np_pend aktion = notepad_pending;
    notepad_pending = NP_PENDING_NONE;

    switch (aktion) {
        case NP_PENDING_NEU:
            notepad_len = 0; np->cur = np->anker = 0; np->oben = 0; np->sb_zieh = 0;
            memset(notepad_buffer, 0, (size_t)np->cap);
            notepad_pfad[0] = 0;
            notepad_geaendert = 0;
            notepad_titel_aktualisieren();
            wm_redraw_all();
            break;

        case NP_PENDING_OEFFNEN:
            notepad_oeffnen();
            break;

        case NP_PENDING_OEFFNEN_PFAD:
            notepad_datei_oeffnen_direkt(notepad_pending_pfad);
            break;

        case NP_PENDING_SCHLIESSEN:
            { int zid_ = notepad_win_id; notepad_win_id = -1; wm_destroy_window(zid_); }
            break;

        default:
            break;
    }
}

static void notepad_speichern_callback(int bestaetigt, const char* pfad) {
    if (np_dialog_z) np = np_dialog_z;
    if (!bestaetigt) return;   /* Abgebrochen — Pending-Aktion bleibt haengen, absichtlich:
                                 * der Nutzer hat "Speichern" abgebrochen, nicht die
                                 * urspruengliche Aktion (Neu/Oeffnen/Schliessen) bestaetigt. */

    if (notepad_datei_schreiben(pfad) == 0) {
        notepad_geaendert = 0;
        int i = 0;
        while (pfad[i] && i < (int)sizeof(notepad_pfad) - 1) { notepad_pfad[i] = pfad[i]; i++; }
        notepad_pfad[i] = 0;
        notepad_titel_aktualisieren();
        notepad_pending_ausfuehren();
    } else {
        programm_hinweis_open("Editor", "Datei konnte nicht",
                              "gespeichert werden.", 0);
        notepad_pending = NP_PENDING_NONE;   /* nicht automatisch weitermachen bei Fehler */
    }
}

static void notepad_speichern_unter(void) {
    np_dialog_z = np;
    dialog_datei_speichern("*.TXT",
        notepad_pfad[0] ? notepad_dateiname_only() : "UNBENANNT.TXT",
        notepad_speichern_callback);
}

/* "Speichern" — schreibt direkt in notepad_pfad, falls schon einmal
 * gespeichert/geladen wurde; sonst wie "Speichern unter" (fragt
 * nach einem Namen). Ruft am Ende notepad_pending_ausfuehren() auf
 * — no-op, falls nicht Teil einer Ungespeichert-Kette. */
static void notepad_speichern(void) {
    if (notepad_pfad[0] == 0) {
        notepad_speichern_unter();   /* asynchron — Pending bleibt bis zum Dialog-Callback bestehen */
        return;
    }

    if (notepad_datei_schreiben(notepad_pfad) == 0) {
        notepad_geaendert = 0;
    } else {
        programm_hinweis_open("Editor", "Datei konnte nicht",
                              "gespeichert werden.", 0);
    }
    notepad_pending_ausfuehren();
}

static void notepad_oeffnen_callback(int bestaetigt, const char* pfad) {
    if (np_dialog_z) np = np_dialog_z;
    if (!bestaetigt) return;
    notepad_datei_oeffnen_direkt(pfad);
}

static void notepad_oeffnen(void) {
    np_dialog_z = np;
    dialog_datei_oeffnen("*.TXT", notepad_oeffnen_callback);
}

/* ─── Ungespeichert-Abfrage (Ja/Nein/Abbrechen) ───
 *
 * Erstes Drei-Wege-Fenster in diesem Projekt — alle bisherigen
 * Bestaetigungsdialoge (Sicherheit, Warnstufen, Rechteanfrage) waren
 * zweiwertig. Bewusst NICHT als generischer Baustein gebaut: dieses
 * Muster (Ja=speichern-und-weiter, Nein=verwerfen-und-weiter,
 * Abbrechen=urspruengliche Aktion fallenlassen) ist bisher nur fuer
 * Notepad konkret gebraucht. Falls Paint spaeter dasselbe braucht,
 * lohnt sich dann eine Verallgemeinerung — jetzt waere sie
 * spekulativ. */

#define FRAGE_W 300
#define FRAGE_H 170

static int frage_win_id = -1;
WM_ID_REG(frage_win_id)

static void frage_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    if (np_frage_z) np = np_frage_z;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    char z1[64];
    int pos = text_an(z1, 0, "Die Aenderungen an ", sizeof(z1));
    pos = text_an(z1, pos, notepad_pfad[0] ? notepad_dateiname_only() : "Unbenannt",
                  sizeof(z1));
    text_an(z1, pos, " wurden", sizeof(z1));

    wg_text(x + 8, y + 8, z1, 0);
    wg_text(x + 8, y + 24, "noch nicht gespeichert.", 0);
    wg_text(x + 8, y + 48, "Moechten Sie sie speichern?", 0);

    wg_knopf(x + 16,  y + h - 12 - WG_KNOPF_H, 70, WG_KNOPF_H, "Ja", 0, 1);
    wg_knopf(x + 96,  y + h - 12 - WG_KNOPF_H, 70, WG_KNOPF_H, "Nein", 0, 1);
    wg_knopf(x + 176, y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void frage_event(int id, int type, int p1, int p2) {
    if (np_frage_z) np = np_frage_z;
    if (type == WM_EVENT_CLOSE) {
        /* Wie Abbrechen — die urspruengliche Aktion (Neu/Oeffnen/
         * Schliessen) faellt weg, nichts geht verloren. */
        wm_destroy_window(id);
        frage_win_id = -1;
        notepad_pending = NP_PENDING_NONE;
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

    if (wg_knopf_getroffen(16, (int32_t)ch - 12 - WG_KNOPF_H, 70, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        frage_win_id = -1;
        /* Speichern anstossen — bei bereits bekanntem Pfad synchron
         * (notepad_speichern() ruft notepad_pending_ausfuehren()
         * selbst am Ende auf), sonst fragt "Speichern unter" erst
         * nach einem Namen und die Pending-Aktion wartet auf DEREN
         * Callback (notepad_speichern_callback). */
        notepad_speichern();
        return;
    }

    if (wg_knopf_getroffen(96, (int32_t)ch - 12 - WG_KNOPF_H, 70, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        frage_win_id = -1;
        notepad_pending_ausfuehren();   /* verwerfen, trotzdem weitermachen */
        return;
    }

    if (wg_knopf_getroffen(176, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        frage_win_id = -1;
        notepad_pending = NP_PENDING_NONE;   /* urspruengliche Aktion faellt weg */
        return;
    }
}

static void notepad_ungespeichert_fragen(enum np_pend aktion) {
    if (!notepad_geaendert) {
        /* Nichts zu verlieren — direkt weiter, keine Nachfrage. */
        notepad_pending = aktion;
        notepad_pending_ausfuehren();
        return;
    }

    notepad_pending = aktion;

    if (frage_win_id >= 0) {      /* es gibt nur eine Abfrage gleichzeitig: die offene hat Vorrang */
        if (np != np_frage_z) notepad_pending = NP_PENDING_NONE;
        wm_focus_window(frage_win_id);
        return;
    }
    np_frage_z = np;

    frage_win_id = wm_create_window("Editor", 180, 100, FRAGE_W, FRAGE_H, 0);
    if (frage_win_id >= 0) {
        wm_set_paint_callback(frage_win_id, frage_paint);
        wm_set_event_callback(frage_win_id, frage_event);
    } else {
        /* Fenster liess sich nicht erstellen — nicht haengen lassen,
         * lieber direkt (ohne Rueckfrage) weitermachen. */
        notepad_pending_ausfuehren();
    }
}

static void notepad_schliessen_pruefen(void) {
    notepad_ungespeichert_fragen(NP_PENDING_SCHLIESSEN);
}

/* ── Menüleiste für den Editor ──
 * Die Struktur muss statisch sein: Der Window Manager merkt sich
 * nur den Zeiger, die Daten gehören dem Programm. */

#define NP_NEU              1
#define NP_OEFFNEN           2
#define NP_SPEICHERN         3
#define NP_SPEICHERN_UNTER   5
#define NP_DRUCKEN           6
#define NP_BEENDEN           4
#define NP_UEBER            10

static struct wm_menubar notepad_menu = {
    .menu_count = 2,
    .menus = {
        {
            .title = "Datei",
            .item_count = 8,
            .items = {
                { "Neu",              NP_NEU,             1, 0 },
                { "Oeffnen...",       NP_OEFFNEN,         1, 0 },
                { "Speichern",        NP_SPEICHERN,       1, 0 },
                { "Speichern unter...", NP_SPEICHERN_UNTER, 1, 0 },
                { "-",                0,                  0, 0 },
                { "Drucken",          NP_DRUCKEN,         1, 0 },
                { "-",                0,                  0, 0 },
                { "Beenden",          NP_BEENDEN,         1, 0 },
            }
        },
        {
            .title = "?",
            .item_count = 1,
            .items = {
                { "Ueber Editor",     NP_UEBER,     1, 0 },
            }
        }
    }
};

static void notepad_menu_click(int win_id, int item_id) {
    np_waehle(win_id);
    switch (item_id) {
        case NP_NEU:
            notepad_ungespeichert_fragen(NP_PENDING_NEU);
            break;

        case NP_OEFFNEN:
            notepad_ungespeichert_fragen(NP_PENDING_OEFFNEN);
            break;

        case NP_SPEICHERN:
            notepad_speichern();
            break;

        case NP_SPEICHERN_UNTER:
            notepad_speichern_unter();
            break;

        case NP_DRUCKEN:
            notepad_buffer[notepad_len] = 0;
            drucker_dokument_drucken(notepad_buffer, notepad_len);
            break;

        case NP_BEENDEN:
            notepad_schliessen_pruefen();
            break;

        case NP_UEBER:
            programm_about_open();
            break;

        default:
            break;
    }
}

static struct np_z* np_freier_slot(void) {
    for (int i = 0; i < NP_FENSTER_MAX; i++) if (np_slots[i].win_id < 0) return &np_slots[i];
    return 0;
}

void programm_notepad_open(void) {
    struct np_z* z = np_freier_slot();
    if (!z) {
        programm_hinweis_open("Editor", "Es sind schon 4 Fenster offen",
                              "(mehr gibt es nicht).", 0);
        return;
    }
    np = z;
    notepad_len = 0; np->cur = np->anker = 0; np->oben = 0; np->sb_zieh = 0;
    if (z->buffer && z->cap > 2 * NOTEPAD_START) { kfree(z->buffer); z->buffer = 0; z->cap = 0; }
    if (!np_platz(z, NOTEPAD_START)) { programm_hinweis_open("Editor", "Zu wenig Arbeitsspeicher.", "", 0); return; }
    memset(notepad_buffer, 0, (size_t)np->cap);
    notepad_pfad[0] = 0;
    notepad_geaendert = 0;
    notepad_pending = NP_PENDING_NONE;

    int versatz = (int)(z - np_slots) * 28;
    /* wm_create_window kann Rueckrufe anderer Fenster ausloesen (np wechselt):
     * deshalb mit z/neu_id arbeiten, nie mit dem Makro. */
    int neu_id = wm_create_window("Notepad - Unbenannt", 80 + versatz, 40 + versatz, 450, 320, 0);
    z->win_id = neu_id;
    np = z;
    if (neu_id >= 0) {
        wm_set_menubar(neu_id, &notepad_menu, notepad_menu_click);
        wm_set_paint_callback(neu_id, notepad_paint);
        wm_set_event_callback(neu_id, notepad_event);
        wm_redraw_all();
    }
}

/* Vom Explorer per Doppelklick auf eine .TXT-Datei aufgerufen (siehe
 * explorer.c). Eine Datei, die schon in einem Fenster steht, wird nur
 * nach vorn geholt; sonst bekommt sie ein neues Fenster. Sind alle vier
 * belegt, ersetzt sie den Inhalt des zuletzt benutzten Fensters - mit
 * der Ungespeichert-Abfrage wie beim eigenen Oeffnen-Menue. */
void programm_notepad_open_pfad(const char* pfad) {
    for (int i = 0; i < NP_FENSTER_MAX; i++) {
        if (np_slots[i].win_id >= 0 && strcmp(np_slots[i].pfad, pfad) == 0) {
            wm_focus_window(np_slots[i].win_id);
            return;
        }
    }
    if (np_freier_slot()) {
        programm_notepad_open();
        if (notepad_win_id >= 0) notepad_datei_oeffnen_direkt(pfad);
        return;
    }
    if (np->win_id < 0) np = &np_slots[0];
    wm_focus_window(notepad_win_id);
    int i = 0;
    while (pfad[i] && i < (int)sizeof(notepad_pending_pfad) - 1) {
        notepad_pending_pfad[i] = pfad[i];
        i++;
    }
    notepad_pending_pfad[i] = 0;
    notepad_ungespeichert_fragen(NP_PENDING_OEFFNEN_PFAD);
}

/* ═══════════════════════════════════════════
 * ABOUT DIALOG
 * ═══════════════════════════════════════════ */

static int about_win_id = -1;
WM_ID_REG(about_win_id)
static int hilfe_win_id = -1;
WM_ID_REG(hilfe_win_id)

/* Extern: BootInfo-Pointer (wird in kernel.c gesetzt) */
extern struct boot_info* global_boot_info;

/* Zahl in einen Puffer schreiben. Rueckgabe: neue Position. */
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

/* Text anhaengen. Rueckgabe: neue Position. */
static int text_an(char* buf, int pos, const char* t, int max) {
    t = tr(t);
    while (*t && pos < max - 1) buf[pos++] = *t++;
    buf[pos] = 0;
    return pos;
}

static void about_paint(int id, uint32_t x, uint32_t y,
                        uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;

    uint32_t fg     = 0x00000000;
    uint32_t grau   = 0x00808080;
    uint32_t line_h = 15;
    uint32_t ty     = y;
    char buf[80];
    int pos;

    /* ─── Kopf ─── */
    draw_text_at(x, ty, "Win95OS", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "Ein Betriebssystem von Grund auf", grau, 0);
    ty += line_h;
    pos = text_an(buf, 0, "Version ", sizeof(buf));
    pos = text_an(buf, pos, WIN95OS_VERSION, sizeof(buf));
    draw_text_at(x, ty, buf, grau, 0);
    ty += line_h;
    draw_text_at(x, ty, WIN95OS_PHASE, grau, 0);
    ty += line_h + 10;

    /* ─── System ─── */
    draw_text_at(x, ty, "System", fg, 0);
    ty += line_h;

    draw_text_at(x, ty, "  x86-64 Long Mode, 4-Level Paging", fg, 0);
    ty += line_h;

    /* Speicher */
    uint64_t frei_mb  = pmm_free_pages()  * 4 / 1024;
    uint64_t gesamt_mb = pmm_ram_pages() * 4 / 1024;

    pos = text_an(buf, 0, "  Speicher: ", sizeof(buf));
    pos = zahl_an(buf, pos, frei_mb, sizeof(buf));
    pos = text_an(buf, pos, " von ", sizeof(buf));
    pos = zahl_an(buf, pos, gesamt_mb, sizeof(buf));
    pos = text_an(buf, pos, " MB frei", sizeof(buf));
    draw_text_at(x, ty, buf, fg, 0);
    ty += line_h;

    /* Anzeige */
    pos = text_an(buf, 0, "  Anzeige: ", sizeof(buf));
    pos = zahl_an(buf, pos, fb_get_width(), sizeof(buf));
    pos = text_an(buf, pos, "x", sizeof(buf));
    pos = zahl_an(buf, pos, fb_get_height(), sizeof(buf));
    pos = text_an(buf, pos, " in Echtfarben", sizeof(buf));
    draw_text_at(x, ty, buf, fg, 0);
    ty += line_h;

    /* Dateisystem */
    {   /* Nov 2026: das tatsaechliche Dateisystem von C: (FAT32 oder exFAT) */
        const char* fs = vfs_laufwerk_dateisystem('C');
        int ex = fs && fs[0] == 'e';
        if (ex) draw_text_at(x, ty, vfs_laufwerk_beschreibbar('C') ? "  Dateisystem: exFAT, les- und schreibbar" : "  Dateisystem: exFAT, nur lesbar", fg, 0);
        else draw_text_at(x, ty, vfs_laufwerk_beschreibbar('C') ? "  Dateisystem: FAT32, les- und schreibbar" : "  Dateisystem: FAT32, nur lesbar", fg, 0);
    }
    ty += line_h + 10;

    /* ─── Was drin ist ─── */
    draw_text_at(x, ty, "Enthalten", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  UEFI-Bootloader, Bootmanager, eigener Kernel", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Fenster, Menues, preemptives Multitasking, SMP", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  PS/2, seriell, USB (Maus/Tastatur/Hub), Touchpad", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  AHCI, NVMe, USB-Massenspeicher, FAT32, exFAT", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Explorer, Papierkorb, Zwischenablage, diskpart, Batch", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Netzwerk: Ethernet, WLAN (WPA2), TCP/IP, TLS", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Bluetooth (Maus, Tastatur, Audio), HDMI-Audio", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Browser: HTML, CSS, JavaScript, Bilder, Video", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  PDF-Betrachter, WordPad, Notepad, Paint, Rechner", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  E-Mail, Kalender, Adressbuch, MiniC, Tabellen", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Spiele, Bildschirmfoto, Virenscanner", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Update, Sicherung, ScanDisk, Defrag, Installer", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Installierte Programme (.PKG), Schnellstartleiste", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Eigene Treiber (Eingabe-/Blockgeraete)", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Kamera, Konferenz, Videoplayer (auch AVI), Drucken", fg, 0);
    ty += line_h;
    ty += 10;

    /* ─── Fuss ─── */
    draw_text_at(x, ty, "Der Nutzer hat das letzte Wort - immer.", grau, 0);
    ty += line_h;
    draw_text_at(x, ty, "Entwickelt von Quadrat", grau, 0);
    ty += line_h;
    draw_text_at(x, ty, "Lizenz: Mozilla Public License 2.0 (C:\\WIN95OS\\Lizenzen)", grau, 0);
}

static void about_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        about_win_id = -1;
    }
}

void programm_about_open(void) {
    if (about_win_id >= 0) {
        wm_focus_window(about_win_id);
        return;
    }

    /* Hoehe 350 statt vorher 320 — die "Enthalten"-Liste ist mit den
     * neuen Zeilen (USB, Explorer/Papierkorb, Zwischenablage) laenger
     * geworden, sonst waere der Fuss ("Der Nutzer hat das letzte
     * Wort...") am unteren Rand abgeschnitten worden. */
    /* Hoehe 425 statt vorher 350 — fuenf weitere Zeilen fuer die
     * seither dazugekommenen Faehigkeiten (AHCI/NVMe/USB-Massen-
     * speicher, eigene Treiber, Update & Integritaetspruefung,
     * Systemwerkzeuge). */
    /* Hoehe 470 statt vorher 425 — zwei weitere Zeilen fuer Netzwerk
     * (Ethernet/WLAN/TCP-IP/HTTP) und Minimal-SMP. */
    about_win_id = wm_create_window("About Win95OS", 100, 8, 440, 537, 0);
    if (about_win_id >= 0) {
        wm_set_paint_callback(about_win_id, about_paint);
        wm_set_event_callback(about_win_id, about_event);
    }
}

/* ═══════════════════════════════════════════
 * HILFE
 *
 * Vorher zeigte das Startmenue-"Hilfe" schlicht den About-Dialog —
 * ein Platzhalter, kein echter Hilfetext. Diese Liste haelt sich
 * bewusst kurz und dupliziert NICHT die volle Befehlsuebersicht der
 * Eingabeaufforderung (shell.c:cmd_help) — zwei unabhaengige Listen
 * liefen schon einmal auseinander (siehe version.h-Kommentar), das
 * soll hier nicht nochmal passieren. Stattdessen: die Dinge, die
 * sich nicht von selbst erschliessen (Tastenkuerzel, Rechtsklick),
 * plus ein Verweis auf 'help' fuer den Rest.
 * ═══════════════════════════════════════════ */

/* ─── Hilfe als Buch: links Kapitel, rechts der Text des Kapitels ─── */
struct hilfe_kapitel { const char* titel; const char* text; };
static const struct hilfe_kapitel hilfe_kap[] = {
    { "Erste Schritte",
      "Willkommen bei Win95OS.\nDer Desktop zeigt Programme und Verknuepfungen als Symbole. Die Schaltflaeche Start unten links oeffnet das Startmenue mit Programmen, Systemsteuerung und Herunterfahren.\nNeue Verknuepfungen legt man per Rechtsklick auf den Desktop an (Neue Verknuepfung).\nJedes Fenster hat oben rechts Knoepfe zum Verkleinern, Vergroessern und Schliessen. Die Fenstergroesse laesst sich am Rand ziehen.\nDer Nutzer hat das letzte Wort - immer." },
    { "Maus und Tastatur",
      "Maus\nDoppelklick oeffnet Dateien und Ordner.\nRechtsklick zeigt das Kontextmenue.\nStrg-Klick und Shift-Klick waehlen mehrere Eintraege aus.\nDas Mausrad scrollt Listen und Dokumente.\nSeitentasten der Maus (falls vorhanden): Taste 4 geht im Browser zurueck und im Explorer einen Ordner nach oben, Taste 5 geht im Browser vor.\n\nTastenkuerzel\nStrg+C Kopieren\nStrg+X Ausschneiden\nStrg+V Einfuegen\nWindows-Taste Startmenue\nWindows-Taste+R Ausfuehren (Programm, Ordner, Dokument oder Adresse; sucht auf allen Laufwerken)\nWindows-Taste+S Bildschirmfoto\nWindows-Taste+E Explorer\nWindows-Taste+F Dateien suchen\nWindows-Taste+C Eingabeaufforderung\nWindows-Taste+D Desktop anzeigen (nochmal: Fenster zurueck)\nWindows-Taste+M alle Fenster minimieren, mit Umschalt zurueckholen\nWindows-Taste+Tab naechstes Fenster der Taskleiste\nWindows-Taste+Pause System\nWindows-Taste+F1 Hilfe\nWindows-Taste+L Abmelden (wie Start > Beenden > Abmelden)\nStrg+Alt+Entf Task-Manager\nZu jedem Kuerzel gibt es in den Programmen auch einen Knopf oder Menueeintrag." },
    { "Dateien und Explorer",
      "Der Explorer zeigt Laufwerke, Ordner und Dateien. Es koennen mehrere Explorer-Fenster gleichzeitig offen sein.\nDateisysteme: FAT32 mit langen Dateinamen und exFAT (Dateien auch ueber 4 GB). Ein Doppelklick oeffnet eine Datei mit dem passenden Programm, zum Beispiel Textdateien im Notepad, Bilder in Bild, PDF-Dateien im PDF-Betrachter, Webseiten im Browser.\nKopieren, Ausschneiden und Einfuegen funktionieren zwischen Fenstern. Die Zwischenablage nimmt Text, Bilder und Dateien auf.\nNetzwerkordner erscheinen ebenfalls im Explorer." },
    { "Papierkorb",
      "Loeschen verschiebt Dateien in den Papierkorb, statt sie sofort zu vernichten.\nWiederherstellen: im Papierkorb ausschneiden und im gewuenschten Ordner einfuegen.\nDen Papierkorb leeren entfernt die Dateien endgueltig." },
    { "Programme",
      "Startmenue > Programme\nZubehoer: Editor, Rechner, Paint, Adressbuch, Kalender, WordPad, Medienwiedergabe (mit Wiedergabeliste), Videoplayer, Zeichentabelle, Telefon (Anrufe, SMS und Anrufliste ueber ein Mobilfunkmodul; SMS stehen im Klartext in der Datei NACHRICHTEN.SMS im Benutzerordner), Uhr (Retro Watch ueber Bluetooth LE: Uhrzeit, Meldungen, Wecker, Stoppuhr-Stand; gekoppelt wird in Systemsteuerung > Bluetooth)\nSystemprogramme: Geraete-Manager, Systempruefung, Update, Sicherung, Ressourcenmonitor, ScanDisk, Defragmentierung\nAusserdem: Eingabeaufforderung, Terminal (serielle Schnittstellen COM1-4 und USB-Seriell-Adapter wie Arduino, FTDI, CP210x, CH340), Explorer, Task-Manager, Browser\n\nWeitere Programme liegen als Dateien (.ELF) auf dem Laufwerk, zum Beispiel PDF-Betrachter, E-Mail, Tabelle, MiniC, Bild, Archive (ZIP oeffnen und packen) und die Spiele (Snake, Tetris, Schach, Solitaire, FreeCell, Herz, Minesweeper, Sudoku, Fahrzeug und weitere). Ein Doppelklick im Explorer startet sie; Neue Verknuepfung legt sie auf den Desktop.\n\nVirtuelle Maschine: ein installierbares Programm (Paket VM.PKG in C:\\Pakete) mit einem Software-PC fuer DOS, Linux und UEFI-Programme; Einzelheiten im Kapitel Virtuelle Maschine.\n\nStartmenue > Programme hat ausserdem die Untermenues Installierte Programme und Portable Programme (alle .ELF aus \\Programme; darunter in der Gruppe Nur aktueller Benutzer die .ELF aus C:\\BENUTZER\\<Name>\\Programme(Be)). Die Taskleiste hat eine Schnellstartleiste (siehe Kapitel Schnellstartleiste)." },
    { "Installierte Programme",
      "Neben den portablen Programmen (.ELF in \\Programme, kopieren und starten) gibt es installierte Programme: Pakete mit der Endung .PKG.\nEin Doppelklick auf eine .PKG im Explorer oeffnet den Installer. Er zeigt Name, Version, Hersteller, Dateien und die im Paket genannten Rechte und installiert nach C:\\PROGRAMME(Ix64). Installierte Programme tragen in Listen den Zusatz (Ix64). Details >> zeigt die SHA-256 des Pakets.\nProgramme, die es im Paket vorsehen, bekommen einen eigenen Datenordner: C:\\DATEN\\Programmname.\nRechte: Ein Paket nennt, was es braucht (Dateien, Netzwerk, Mikrofon, Kamera). Das System erzwingt das fuer installierte Programme: ohne das Recht Dateien kann ein Programm nur seinen eigenen Programmordner, seinen eigenen Datenordner und die beim Start uebergebene Datei oeffnen; ohne Netzwerk, Mikrofon oder Kamera werden diese Funktionen verweigert. Portable .ELF-Programme sind nicht eingeschraenkt.\nIst ein Paket schon installiert, zeigt der Installer beide Versionen und ersetzt die Programmdateien; die Daten bleiben. Auf Wunsch legt er eine Verknuepfung auf dem Desktop an.\nFuer wen: Der Installer fragt, ob das Programm fuer alle Benutzer (C:\\PROGRAMME(Ix64), Daten in C:\\DATEN) oder nur fuer den aktuellen Benutzer installiert wird (C:\\BENUTZER\\<Name>\\Programme(I_Bx64), Daten in C:\\BENUTZER\\<Name>\\Daten(Be)). Programme nur fuer den Benutzer tragen den Zusatz (I_Bx64); im Startmenue stehen sie unter Programme > Installierte Programme > Nur fuer den aktuellen Benutzer (Programme fuer alle unter ... > Fuer alle Benutzer). Ein anderer Benutzer sieht sie nicht.\nEntfernen: Systemsteuerung > Software, Programm waehlen, Entfernen. Dort wird gefragt, ob auch die Daten geloescht werden. Desktop-Verknuepfungen des Programms verschwinden mit.\nFahrzeug 3D: eigene Fahrzeuge als Textdatei NAME.FZG in den Ordner MOD (C:\\DATEN\\Fahrzeug 3D\\MOD bleibt beim Aktualisieren erhalten). Vorlage und Anleitung liegen im Programmordner unter MOD.\nSymbol: eine Zeile Symbol=DATEI.PNG im Paket (PNG, BMP, JPEG oder GIF) legt das Symbol der Programme fest, das Schnellstart und Desktop zeigen; ohne diese Zeile zeigen Windows-Programme das Symbol aus der .EXE.\n95get (Eingabeaufforderung): holt Programme aus der Update-Quelle. 95get suche zeigt, was es gibt; 95get install NAME laedt ein Paket nach C:\\Pakete und oeffnet den Installer, ein portables Programm (.ELF) kommt nach C:\\Programme; 95get entfernen NAME, 95get liste, 95get aktualisieren. Geladen wird nur, was die Quelle signiert hat (sonst mit dem Zusatz unsigniert); 95get hilfe zeigt alle Befehle. Dasselbe mit Fenster: Systemsteuerung > Software > Paketquelle... (Quelle einstellen, installieren, entfernen, aktualisieren).\nEigene Programme bauen: der Ordner programm-sdk im Quelltext (Anleitung README.md, Vorlage, Paket per make paket). Eine eigene Paketquelle baut tools/erstelle_paketquelle.py (Anleitung PAKETQUELLE.md).\nPakete bauen: das Werkzeug pkgbau (Quelltext im Ordner tools) erzeugt eine .PKG aus einer .INF-Beschreibung; ein Paket kann mehrere Programme und eigene Dateiendungen enthalten. Dateien werden gepackt (LZSS), wenn das Platz spart.\nGrenzen: CRC32 und SHA-256 stehen im Paket selbst. Sie erkennen Uebertragungsfehler, keine Faelschung; es gibt keine Signatur. Zur Echtheit: die unter Details gezeigte SHA-256 mit einem Wert vergleichen, den der Hersteller ausserhalb des Pakets nennt. Die Rechte begrenzen Dateien, Netzwerk, Mikrofon und Kamera - sie sind keine vollstaendige Sandbox." },
    { "Schnellstartleiste",
      "Die Schnellstartleiste sitzt in der Taskleiste rechts neben dem Start-Knopf, wie bei Windows 98. Ein einfacher Klick auf ein Symbol startet das Programm.\nHinzufuegen: Rechtsklick auf die Taskleiste, Schnellstartprogramm hinzufuegen, dann ein Programm waehlen (eingebaut, .ELF/.EXE, installiert oder Desktop anzeigen). Oder im Explorer mit Rechtsklick auf eine .ELF- oder .EXE-Datei (Linux-, Windows- und Win95OS-Programme, auch ausserhalb von \\Programme): Zum Schnellstart hinzufuegen oder Verknuepfung auf dem Desktop.\nRechtsklick auf ein Symbol: Oeffnen oder Entfernen. Beim Entfernen bleibt die Programmdatei erhalten.\nRechtsklick auf die Taskleiste: Schnellstart ausblenden oder einblenden.\nDesktop anzeigen minimiert alle Fenster; ein zweiter Klick stellt sie wieder her.\nDie Leiste gehoert zum Benutzerprofil und fasst hoechstens 12 Symbole." },
    { "Browser",
      "Der Browser versteht HTML, CSS, Formulare, Bilder (auch SVG) und JavaScript (QuickJS). Im Menue Ansicht laesst sich JavaScript ein- und ausschalten.\nAdressen: http://, https://, file:// und Pfade des Dateisystems. Verlauf und Favoriten sind vorhanden.\nWebseiten mit sehr viel JavaScript, zum Beispiel grosse Videoportale, werden Schritt fuer Schritt unterstuetzt und laufen noch nicht vollstaendig." },
    { "Netzwerk und WLAN",
      "Kabelgebundenes Netzwerk (Ethernet) wird beim Start automatisch per DHCP eingerichtet, solange keine feste Adresse gespeichert ist. Feste Adressen stellt die Systemsteuerung unter Netzwerk ein; \"ipconfig dhcp\" in der Eingabeaufforderung verwirft sie wieder.\nWLAN: Systemsteuerung > WLAN. Netze suchen, eines waehlen und bei WPA2 das Kennwort eingeben.\nDie Eingabeaufforderung hat dafuer ping, nslookup, wget, dhcp, ipconfig und wlan." },
    { "Remote Desktop",
      "Remote Desktop zeigt den Bildschirm eines anderen Rechners in einem Fenster und gibt Maus und Tastatur dorthin weiter. Es ist ein installierbares Programm: Paket REMOTE.PKG im Ordner C:\\Pakete, Doppelklick startet den Installer (Rechte: Netzwerk und Dateien). Danach: Start > Programme > Installierte Programme > Remote Desktop.\nVerbinden: Adresse des anderen Rechners eingeben (z. B. 192.168.1.20 oder 192.168.1.20:5901; ohne Port gilt 5900), Kennwort eintragen, Eingabetaste oder Knopf Verbinden. Die zuletzt benutzte Adresse merkt sich das Programm, das Kennwort nie. Strg+S speichert die Verbindung als .VNC-Datei (eine Zeile mit der Adresse), Strg+O oeffnet eine; ein Doppelklick auf eine .VNC-Datei im Explorer startet Remote Desktop damit.\nGegenstelle: ein VNC-Server. Win95OS selbst bietet einen an (Kapitel Bildschirmfreigabe). Auf Windows braucht man dazu ein Programm wie TightVNC, UltraVNC oder RealVNC, auf Linux x11vnc oder TigerVNC, auf macOS die Bildschirmfreigabe (VNC-Zugriff einschalten). QEMU hat mit der Option -vnc einen eingebauten Server.\nBedienung: waehrend der Verbindung gehen alle Tasten an den fernen Rechner; die Knoepfe oben sind nur mit der Maus bedienbar: Trennen, Strg+Alt+Entf, Win, Alt+Tab, Anpassen (verkleinert das Bild auf das Fenster) oder 1:1 mit Verschieben. Linke und rechte Maustaste und das Mausrad werden weitergegeben.\nGrenzen: Die Verbindung ist nicht verschluesselt (VNC im Klartext, das Kennwort wird nur mit DES beantwortet und nur die ersten 8 Zeichen zaehlen). Nur im eigenen Netz oder durch einen SSH- oder VPN-Tunnel benutzen. Kein RDP (Windows-Fernwartung), keine Zwischenablage, kein Ton, keine Dateiuebertragung, keine mittlere Maustaste. Die Kodierungen ZRLE und Tight fehlen; der Server schickt dann Hextile, bei grossen Bildschirmen mehr Daten." },
    { "Bildschirmfreigabe",
      "Die Bildschirmfreigabe macht den Bildschirm dieses Computers fuer ein VNC-Programm im Netzwerk sichtbar, zum Beispiel fuer Remote Desktop auf einem anderen Win95OS, TigerVNC, RealVNC oder die Bildschirmfreigabe von macOS. Der Betrachter sieht dasselbe wie man selbst am Bildschirm und kann Maus und Tastatur bedienen.\nEinschalten: Systemsteuerung > Bildschirmfreigabe. Port waehlen (Vorgabe 5900), Kennwort eingeben (bis 8 Zeichen; leer = jeder im Netz darf zusehen und mitbedienen) und Einschalten druecken. Das Fenster zeigt die Adresse, die der Betrachter eingeben muss, den Zustand und die gesendeten Daten. Die Einstellungen stehen in C:\\WIN95OS\\SYSTEM\\FREIGABE.CFG; das Kennwort liegt dort im Klartext.\nOptionen: Betrachter darf nur zusehen - Maus und Tastatur des Betrachters werden dann ignoriert. Beim Start von Win95OS automatisch einschalten - die Freigabe startet etwa acht Sekunden nach dem Hochfahren von selbst.\nSolange ein Betrachter verbunden ist, zeigt die Taskleiste rechts ein gruenes Bildschirm-Symbol; ein Klick darauf oeffnet das Freigabe-Fenster. Betrachter trennen wirft ihn hinaus, Ausschalten beendet die Freigabe. Es kann immer nur ein Betrachter verbunden sein; ein zweiter bekommt keine Antwort. Strg+Alt+Entf des Betrachters oeffnet den Task-Manager.\nGrenzen: Die Verbindung ist nicht verschluesselt, und das VNC-Kennwort schuetzt nur schwach (nur 8 Zeichen, DES). Deshalb nur im vertrauten Netz einschalten und nie ohne Kennwort ins Internet freigeben. Der Netzwerkordner-Server und der Server fuer die eigene TLS-Seite teilen sich mit der Freigabe den einen Lauscher des Systems: wer zuletzt gestartet wird, bekommt die Verbindungen. Es gibt nur die Kodierungen Raw und Hextile; das Bild baut sich im Netzwerk eher ruhig auf, schnelle Bewegungen (Video) ruckeln. Keine Zwischenablage, kein Ton. Ein Wechsel der Bildschirmgroesse trennt Betrachter, die das nicht verstehen." },
    { "Virtuelle Maschine",
      "Die Virtuelle Maschine ist ein Software-PC: Sie fuehrt x86-Programme (80386/486/Pentium mit FPU; Real Mode, geschuetzter Modus, Paging, V86) selbst aus und zeigt deren Bildschirm im Fenster. Damit laufen DOS (MS-DOS, FreeDOS), Boot-Disketten und DOS-Programme. Es ist ein installierbares Programm: Paket VM.PKG im Ordner C:\\Pakete, Doppelklick startet den Installer (Recht: Dateien). Danach: Start > Programme > Installierte Programme > Virtuelle Maschine; ein Doppelklick auf eine .IMA-, .IMG-, .FLP- oder .VFD-Datei legt sie als Diskette A: ein und startet.\nEinrichten: A: einlegen waehlt ein Diskettenabbild (360 KB bis 2,88 MB), C: einlegen ein rohes Festplattenabbild (.HDD). Neue Platte 16/64/128 MB legt eine leere Abbild-Datei an; mit einer Start-Diskette (FDISK, FORMAT) wird sie eingerichtet. Start von C: stellt die Reihenfolge um. RAM schaltet 1 bis 64 MB durch (gilt ab dem naechsten Start). Start, Pause, Aus und Strg+Alt+Entf sind Knoepfe.\nBedienung: Waehrend die Maschine laeuft, gehen alle Tasten an den Gast (US-Belegung; Umlaute gehen als DOS-Zeichen an das BIOS). Strg, Alt und Umsch gibt es als Knoepfe, die fuer die naechste Taste gelten. Die Maus wird an den Gast uebergeben; DOS-Programme mit Mausunterstuetzung bekommen einen eingebauten Mausdienst (INT 33h), der Zeiger wird vom Programm gezeichnet. Anpassen skaliert das Bild auf das Fenster, sonst 1:1.\nLinux (64 Bit): Der Prozessor beherrscht jetzt auch den 64-Bit-Modus (Long Mode) mit SSE und SSE2. Dazu gibt es PCI, eine AHCI-Festplatte (C: erscheint im Gast als SATA-Platte), APIC, IO-APIC, ACPI-Tabellen und eine serielle Schnittstelle. Linux-Kern... waehlt einen Linux-Kern im bzImage-Format (z. B. vmlinuz), Initrd... ein Start-Dateisystem (cpio, gepackt oder nicht), Gast-RAM (64 Bit) schaltet 128/256/512 MB um, Linux starten laedt den Kern direkt, ohne BIOS und Bootloader. CD einlegen legt ein ISO-Abbild als SATA-CD-Laufwerk ein. UEFI starten startet die eingebaute UEFI-Firmware (Grafikausgabe ab 1024x768, FAT-Partitionen, ISO 9660, El Torito): sie bootet von der CD, sonst von C: (\\EFI\\BOOT\\BOOTX64.EFI, Windows-Bootmanager, Ubuntu) und startet EFI-Programme wie GRUB, einen Linux-Kern mit EFI-Stub oder ein Windows-Setup (Windows noch nicht erprobt). IDE statt AHCI bietet stattdessen einen klassischen IDE-Controller (Platte und CD, auch mit DMA); 2 Kerne bietet dem Gast zwei Prozessoren (ab dem naechsten Start). Der Gast sieht ausserdem einen Diskettencontroller mit DMA, Debug-Register und CPUID bis SSE4.2. Die Kernel-Kommandozeile steht in der Einstellungsdatei VM.TXT (Zeile CMD=). Der Start bis zur Konsole dauert mehrere Minuten, danach laeuft der Gast mit der Geschwindigkeit des Interpreters.\nSecure Boot und TPM: Die UEFI-Firmware kennt Secure Boot (PK, KEK, db, dbx, SetupMode/SecureBoot, beglaubigte Schreibzugriffe, Pruefung beim Laden von Programmen). Ohne Schluessel startet sie im Setup-Modus: Secure Boot ist aus, ein Betriebssystem kann eigene Schluessel eintragen. Secure-Boot-Schluessel... waehlt eine Schluesseldatei (Format W95SBK01, erzeugt mit tools/sbkeys.py aus Zertifikaten oder Signaturlisten); sie wird beim naechsten UEFI-Start eingetragen, solange noch kein Plattformschluessel vorhanden ist. Microsoft-Zertifikate sind nicht eingebaut und muessen in die Schluesseldatei aufgenommen werden. Secure Boot zuruecksetzen loescht Schluessel und Firmware-Variablen. Die Firmware-Variablen bleiben ueber Neustarts erhalten (Datei NVRAM.BIN im Datenordner). TPM 2.0 schaltet ein virtuelles TPM (Speicherfenster bei 0xFED40000, ACPI-Eintrag MSFT0101) ein oder aus: Der Gast sieht ein TPM 2.0 mit SHA-1/SHA-256-PCRs, Zufallszahlen und den Abfragebefehlen. Schluesselerzeugung, Signieren, NV-Speicher und ein Messprotokoll fehlen, die Werte bleiben nicht ueber das Programmende erhalten.\nHardware-Virtualisierung pruefen (bei ausgeschalteter Maschine) zeigt, ob der Prozessor Intel VT-x bzw. AMD-V mit verschachtelten Seitentabellen kann und ob das BIOS es freigibt. Es ist nur eine Abfrage: die VM nutzt die Hardware-Virtualisierung noch nicht.\nGrenzen: Windows 3.1/95/98, Windows 2000 und neuer laufen noch NICHT: es fehlen unter anderem Netzwerk, Ton, USB, HPET, Bochs-/VESA-Grafik fuer BIOS-Gaeste und mehr als zwei Prozessoren. Auf einem exFAT-Laufwerk darf eine Abbild-Datei beliebig gross sein; FAT32 erlaubt hoechstens 4 GB je Datei. Dafuer lassen sich groessere ISO-Abbilder (z. B. Windows) in Stuecke von je unter 4 GB teilen (z. B. unter Linux: split -b 4000M -d -a 3 --numeric-suffixes=1 win.iso win.iso.), die Stuecke heissen win.iso.001, win.iso.002 ... und liegen im selben Ordner; CD einlegen waehlt dann die Datei .001 (bis 16 Stuecke, nur lesend). SSE3 bis SSE4.2 sind eingebaut, AVX nicht. Windows 10/11 sind mit einem reinen Interpreter nicht brauchbar; das braucht Hardware-Virtualisierung. Die DOS-Geschwindigkeit entspricht etwa einem 386 mit 6 MHz-Takt; im Linux-Modus laeuft die Gastuhr mit 100 MHz.\nDie Abbilder bleiben Dateien; Aenderungen im Gast stehen sofort in der Abbild-Datei." },
    { "Bluetooth",
      "Systemsteuerung > Bluetooth. Dort Geraete suchen, koppeln und verbinden.\nUnterstuetzt werden Tastaturen und Mausen (HID) und Audiogeraete (A2DP).\nEin gekoppeltes Geraet wird gespeichert und kann spaeter erneut verbunden werden." },
    { "Audio und Video",
      "Ton laeuft ueber HD-Audio, AC97, USB-Audio und HDMI-Audio. Die Lautstaerke stellt die Systemsteuerung ein.\nDer Videoplayer spielt gaengige Formate (H.264, VP9, AV1 mit AAC oder Opus, MP4 und WebM) und AVI mit MJPEG-Bild und PCM-Ton, so wie das Programm Kamera es schreibt. Eine abgebrochene AVI-Datei wird soweit gespielt, wie sie vorhanden ist.\nKamera: bis zu zwei USB-Kameras (hinten und vorne). Es laeuft immer nur eine. Knopf Umschalten (u) wechselt, Vertauschen (t) tauscht die Zuordnung, Spiegeln (v) wird je Kamera gemerkt. Unterschieden wird nach dem USB-Anschluss: an einem anderen Anschluss gilt eine Kamera als neu. Tonquelle (q): Mikrofon der gezeigten Kamera, der anderen Kamera oder der Audio-Eingang; ohne Quelle wird ohne Ton aufgenommen. Umschalten waehrend einer Aufnahme beendet sie, die Datei bleibt gueltig. Die Standardkamera fuer andere Programme steht in Systemsteuerung > Kamera.\nSystemklaenge lassen sich in der Systemsteuerung aendern." },
    { "Drucken",
      "Drucken geht ueber das Netzwerk (IPP/IPPS/AirPrint, Port 9100) und ueber USB-Drucker (PCL).\nDrucker werden in der Systemsteuerung unter Drucker gesucht und verwaltet: mehrere Drucker, Standarddrucker, Status mit Tintenstand und Warteschlange.\nDer Druckdialog bietet Seitenbereich, Kopien, Farbe/Grau, Papierformat, Hoch-/Querformat, Duplex und eine Vorschau.\nDrucken steht in Editor, WordPad, Paint, Browser, Bildbetrachter und PDF-Betrachter (Strg+P) sowie im Explorer (Rechtsklick auf Text-, Bild- oder PDF-Datei)." },
    { "Datentraeger",
      "ScanDisk prueft die Struktur von C: (FAT32 oder exFAT) auf verlorene Cluster, Querverweise und beschaedigte Ketten; bei exFAT zusaetzlich Belegungstabelle, Pruefsummen der Verzeichniseintraege und den Bootbereich.\nTEMP-Ordner: Programme fuer alle legen Zwischendateien in C:\\TEMP ab, Programme eines Benutzers (aus C:\\BENUTZER\\<Name>) in C:\\BENUTZER\\<Name>\\TEMP(B). Windows-Programme sehen das als %TEMP% (Laufwerk Z:), Batch-Dateien als %TEMP%, eigene Programme (.ELF) ueber temp_ordner() und temp_datei() aus w95lib.h. Geleert wird nur auf Wunsch: ScanDisk zeigt, wie viel darin liegt, und leert beide Ordner mit TEMP leeren... (nach Rueckfrage). Linux-Programme benutzen weiter /tmp im Linux-Dateisystem.\nDefrag ordnet die Dateien auf C: zusammenhaengend neu an (FAT32 und exFAT; bei exFAT bleiben Ordner und geoeffnete Dateien liegen).\nSicherung legt datierte Sicherungen an und stellt einzelne Dateien oder alles wieder her.\ndiskpart (Eingabeaufforderung und Bootmanager) zeigt Platten und Partitionen und legt sie an, formatiert (FAT32 oder exFAT) oder loescht sie.\nGeraeteverschluesselung (Systemsteuerung > Festplatten > Verschluesselung...): verschluesselt Datenpartitionen und USB-Sticks (FAT32 oder exFAT) mit AES-256-XTS an Ort und Stelle. Entsperrt wird mit Kennwort, Schluesseldatei oder Wiederherstellungsschluessel; die Verschluesselung ist freiwillig und laesst sich jederzeit wieder entfernen. Waehrend der Umwandlung ist das Laufwerk nicht benutzbar. Die Systempartition C: bleibt unverschluesselt (die Firmware muss von dort starten). Stattdessen gibt es optional einen Tresor (Festplatten > Tresor...): eine verschluesselte Container-Datei C:\\TRESOR.W95, die nach Kennwort als eigenes Laufwerk erscheint." },
    { "Sicherheit und Update",
      "Benutzerkonten (Systemsteuerung > Benutzer): Anlegen, Umbenennen, Kennwort setzen, optionaler Kennworthinweis (erscheint nach einem falschen Kennwort), Loeschen mit der Frage, ob der Profilordner unter C:\\BENUTZER bleibt. Kontoarten: Administrator darf alles. Benutzer braucht fuer Systemdateien, Kernel und Startprogramme zuerst ein Administrator-Kennwort. Gast schreibt ausserhalb des eigenen Profilordners nur mit Administrator-Kennwort.\nDie Systempruefung vergleicht Dateien mit dem Manifest und bietet Reparaturen zeilenweise zum Ankreuzen an.\nWarnstufen (Systemsteuerung > Win95OS Sicherheit) fragen vor heiklen Aktionen nach: Stufe 1 eigene Dateien ueberschreiben/loeschen, 2 Systemdateien, 3 Kernel, 4 Startprogramme, 5 und 6 gelten fuer diskpart (Tabellenbefehle bzw. format); Festplatten, Installer und Bootmanager fragen immer. Jede Stufe laesst sich einzeln abschalten.\nDer Virenscanner durchsucht Dateien.\nUpdate holt neue Dateien aus einem Ordner oder aus dem Netzwerk. Vor jeder Aktion steht die Liste der Aenderungen." },
    { "Eingabeaufforderung",
      "Start > Programme > Eingabeaufforderung.\nhelp zeigt alle Befehle, ver die Version.\nDie Menueleiste des Fensters hat Datei (neues Fenster, schliessen), Bearbeiten (kopieren, einfuegen, Bildschirm loeschen), Befehle und ?.\ndir, cd, tree, type, find, copy, del, ren, mkdir, rmdir arbeiten mit Dateien. run (oder start) startet Programme.\nshutdown /s faehrt herunter, shutdown /r startet neu, mit /t 60 erst nach 60 Sekunden, shutdown /a bricht das ab.\ntasklist zeigt laufende Tasks, taskkill beendet eine. systeminfo, mem, uptime, whoami, date und time zeigen Systemangaben; time /sync stellt die Uhr ueber das Internet.\nMit Bild hoch und Bild runter blaettert man durch die letzten 500 Zeilen." },
    { "Batchdateien",
      "Textdateien mit der Endung .BAT oder .CMD enthalten Befehle der Eingabeaufforderung, die der Reihe nach ablaufen. Ein Doppelklick im Explorer oeffnet die Eingabeaufforderung im Ordner der Datei und startet sie; in der Eingabeaufforderung genuegt der Name (mit oder ohne Endung).\nEsc bricht eine laufende Batchdatei ab.\n\nBefehle in Batchdateien\n@echo off, echo Text, echo. (leere Zeile), rem und :: (Kommentar), :marke und goto marke (goto :eof beendet), set NAME=Wert, set /a Rechnung, if [not] exist Datei, if errorlevel N, if a==b (auch equ neq lss leq gtr geq, /i ignoriert Gross-/Kleinschreibung), if defined NAME, for %%x in (Liste) do Befehl (Platzhalter * und ?), for /l %%i in (Start,Schritt,Ende) do Befehl, call datei oder call :marke, shift, pause, title, start Datei, exit /b N.\nAlle anderen Befehle gehen unveraendert an die Eingabeaufforderung - Warnstufen und Kontenrechte gelten dort wie bei Handeingabe.\n\nPlatzhalter: %1 bis %9 (Argumente), %* (alle), %NAME%, %ERRORLEVEL%, %CD%, %RANDOM%, %~dp0 (Ordner der Datei), %~n0, %~x0, %~nx0, %~f0, %%.\n\nGrenzen\nKeine Klammerbloecke ( ) und kein else, kein for /f, set /p und setlocal wirken nicht. Variablen gelten fuer alle Batchdateien gemeinsam. %ERRORLEVEL% ist eine Naeherung: er wird 1, wenn ein Befehl eine Fehlermeldung ausgibt. Dateien bis 16 KB." },
    { "Start und Bootmanager",
      "Der eigene Bootmanager startet Win95OS im Normalmodus, abgesichert oder offline. Er kann auch Windows und GRUB starten, ohne sie zu veraendern.\nStandardeintrag und Wartezeit werden dauerhaft gespeichert.\nDer Installer richtet Win95OS auf einer Zielplatte ein, inklusive Bootmanager.\nDie Rettungs-Shell im Bootmanager kennt copy, del, ren, edit, hexdump und diskpart." },
};
/* Englische Fassung der Kapiteltexte (gleiche Reihenfolge wie hilfe_kap) */
static const char* const hilfe_text_en[] = {
    "Welcome to Win95OS.\nThe desktop shows programs and shortcuts as icons. The Start button at the bottom left opens the Start menu with Programs, Control Panel and Shut down.\nNew shortcuts are created by right-clicking the desktop (New shortcut).\nEvery window has buttons at the top right to minimize, maximize and close it. Drag a window's edge to resize it.\nThe user has the last word - always.",
    "Mouse\nDouble-click opens files and folders.\nRight-click shows the context menu.\nCtrl-click and Shift-click select several entries.\nThe mouse wheel scrolls lists and documents.\nSide buttons (if present): button 4 goes back in the browser and up one folder in Explorer, button 5 goes forward in the browser.\n\nKeyboard shortcuts\nCtrl+C Copy\nCtrl+X Cut\nCtrl+V Paste\nWindows key Start menu\nWindows key+R Run (program, folder, document or address; searches all drives)\nWindows key+S Screenshot\nWindows key+E Explorer\nWindows key+F Find files\nWindows key+C Command Prompt\nWindows key+D Show desktop (again: windows back)\nWindows key+M Minimize all windows, with Shift bring them back\nWindows key+Tab Next window on the taskbar\nWindows key+Pause System\nWindows key+F1 Help\nWindows key+L Log off (like Start > Shut Down > Log off)\nCtrl+Alt+Del Task Manager\nEvery shortcut also has a button or menu entry in the programs.",
    "Explorer shows drives, folders and files. Several Explorer windows can be open at once.\nFile systems: FAT32 with long file names and exFAT (files larger than 4 GB too). A double-click opens a file with the matching program, for example text files in Notepad, pictures in Image, PDF files in the PDF viewer, web pages in the browser.\nCopy, cut and paste work between windows. The clipboard holds text, pictures and files.\nNetwork folders also appear in Explorer.",
    "Deleting moves files to the Recycle Bin instead of destroying them at once.\nRestore: cut in the Recycle Bin and paste into the folder you want.\nEmptying the Recycle Bin removes the files for good.",
    "Start menu > Programs\nAccessories: Editor, Calculator, Paint, Address Book, Calendar, WordPad, Media Player (with playlist), Videoplayer, Character Map\nSystem Programs: Device Manager, System Check, Update, Backup, Resource Monitor, ScanDisk, Defragmentation\nAlso: Command Prompt, Terminal (serial ports COM1-4 and USB serial adapters such as Arduino, FTDI, CP210x, CH340), Explorer, Task Manager, Browser\n\nMore programs are files (.ELF) on the drive, for example the PDF viewer, e-mail, spreadsheet, MiniC, Image, Archive (open and create ZIP) and the games (Snake, Tetris, Chess, Solitaire, FreeCell, Hearts, Minesweeper, Sudoku, Fahrzeug and more). A double-click in Explorer starts them; New shortcut puts them on the desktop.\n\nVirtual Machine: an installable program (package VM.PKG in C:\\Pakete) with a software PC for DOS, Linux and UEFI programs; details in the chapter Virtual Machine.\n\nStart menu > Programs also has the submenus Installed Programs and Portable Programs (all .ELF from \\Programme). The taskbar has a Quick Launch bar (see chapter Quick Launch Bar).",
    "Besides portable programs (.ELF in \\Programme, copy and start) there are installed programs: packages with the extension .PKG.\nA double-click on a .PKG in Explorer opens the installer. It shows name, version, maker, files and the rights named in the package, and installs to C:\\PROGRAMME(Ix64). Installed programs carry the suffix (Ix64) in lists. Details >> shows the SHA-256 of the package.\nPrograms that the package provides for get their own data folder: C:\\DATEN\\ProgramName.\nRights: a package names what it needs (Files, Network, Microphone, Camera - written in the package as Dateien, Netzwerk, Mikrofon, Kamera). The system enforces these for installed programs: without the right Files a program can only open its own program folder, its own data folder and the file it was started with; without Network, Microphone or Camera those functions are refused. Portable .ELF programs are not restricted.\nIf a package is already installed, the installer shows both versions and replaces the program files; the data stays. On request it creates a shortcut on the desktop.\nRemove: Control Panel > Software, choose the program, Remove. You are asked whether the data should be deleted as well. Desktop shortcuts of the program disappear with it.\nVehicle 3D: your own vehicles as a text file NAME.FZG in the MOD folder (C:\\DATEN\\Fahrzeug 3D\\MOD survives updates). Template and instructions are in the program folder under MOD.\n95get (command prompt): gets programs from the update source. 95get suche lists what is there; 95get install NAME downloads a package to C:\\Pakete and opens the installer, a portable program (.ELF) goes to C:\\Programme; 95get entfernen NAME, 95get liste, 95get aktualisieren (English words search/install/uninstall/list/upgrade work too). Only what the source has signed is downloaded (otherwise add the word unsigniert); 95get hilfe shows all commands. The same with a window: Control Panel > Software > Package source... (set the source, install, remove, update).\nBuilding your own programs: the folder programm-sdk in the source code (instructions README.md, template, package via make paket). tools/erstelle_paketquelle.py builds your own package source (instructions PAKETQUELLE.md).\nBuilding packages: the tool pkgbau (source in the tools folder) creates a .PKG from an .INF description; a package can contain several programs and its own file extensions. Files are packed (LZSS) when that saves space.\nLimits: CRC32 and SHA-256 are stored inside the package. They detect transmission errors, not tampering; there is no signature. To check authenticity, compare the SHA-256 shown under Details with a value the maker gives outside the package. Rights limit files, network, microphone and camera - they are not a complete sandbox.",
    "The Quick Launch bar sits in the taskbar to the right of the Start button, as in Windows 98. A single click on an icon starts the program.\nAdd: right-click the taskbar, Add quick launch program, then choose a program (built-in, .ELF, installed or Show Desktop).\nRight-click an icon: Open or Remove. Removing keeps the program file.\nRight-click the taskbar: Hide or Show Quick Launch.\nShow Desktop minimizes all windows; a second click restores them.\nThe bar belongs to the user profile and holds at most 12 icons.",
    "The browser understands HTML, CSS, forms, pictures (also SVG) and JavaScript (QuickJS). The View menu turns JavaScript on and off.\nAddresses: http://, https://, file:// and file system paths. History and favorites are available.\nWeb pages with a lot of JavaScript, for example large video portals, are supported step by step and do not run completely yet.",
    "Wired networking (Ethernet) is set up automatically through DHCP at startup, as long as no fixed address is saved. Fixed addresses are set in Control Panel under Network; \"ipconfig dhcp\" in the Command Prompt discards them.\nWLAN: Control Panel > WLAN. Search for networks, choose one and enter the password for WPA2.\nThe Command Prompt has ping, nslookup, wget, dhcp, ipconfig and wlan for this.",
    "Remote Desktop shows another computer's screen in a window and passes your mouse and keyboard on to it. It is an installable program: the package REMOTE.PKG in the folder C:\\Pakete, a double-click starts the installer (rights: Network and Files). Afterwards: Start > Programs > Installed Programs > Remote Desktop.\nConnect: enter the other computer's address (e.g. 192.168.1.20 or 192.168.1.20:5901; without a port 5900 is used), enter the password, press Enter or the Connect button. The program remembers the last address, never the password. Ctrl+S saves the connection as a .VNC file (one line with the address), Ctrl+O opens one; a double-click on a .VNC file in Explorer starts Remote Desktop with it.\nThe other side: a VNC server. Win95OS offers one itself (chapter Screen Sharing). On Windows you need a program such as TightVNC, UltraVNC or RealVNC, on Linux x11vnc or TigerVNC, on macOS Screen Sharing (turn on VNC access). QEMU has a built-in server with the option -vnc.\nUse: while connected, all keys go to the remote computer; the buttons at the top can only be used with the mouse: Disconnect, Ctrl+Alt+Del, Win, Alt+Tab, Fit (shrinks the picture to the window) or 1:1 with scrolling. Left and right mouse buttons and the mouse wheel are passed on.\nLimits: The connection is not encrypted (plain VNC; the password is answered with DES only and just the first 8 characters count). Use it only on your own network or through an SSH or VPN tunnel. No RDP (Windows remote desktop), no clipboard, no sound, no file transfer, no middle mouse button. The encodings ZRLE and Tight are missing; the server then sends Hextile, which is more data on big screens.",
    "Screen Sharing makes this computer's screen visible to a VNC program on the network, for example Remote Desktop on another Win95OS, TigerVNC, RealVNC or macOS Screen Sharing. The viewer sees the same as you do on your screen and can use the mouse and keyboard.\nTurn on: Control Panel > Screen Sharing. Choose a port (default 5900), enter a password (up to 8 characters; empty = anyone on the network may watch and control) and press Turn on. The window shows the address the viewer has to enter, the state and the amount of data sent. The settings are stored in C:\\WIN95OS\\SYSTEM\\FREIGABE.CFG; the password is kept there in plain text.\nOptions: Viewer may only watch - the viewer's mouse and keyboard are then ignored. Turn on automatically when Win95OS starts - sharing starts by itself about eight seconds after boot.\nWhile a viewer is connected the taskbar shows a green screen symbol on the right; a click on it opens the sharing window. Disconnect viewer throws the viewer out, Turn off ends sharing. Only one viewer can be connected at a time; a second one gets no answer. Ctrl+Alt+Del from the viewer opens the Task Manager.\nLimits: The connection is not encrypted and the VNC password protects only weakly (8 characters, DES). So turn it on only on a trusted network and never share to the internet without a password. The network folder server and the server for the own TLS page share the system's single listener with screen sharing: whichever is started last gets the connections. Only the encodings Raw and Hextile exist; the picture builds up rather calmly over the network and fast motion (video) stutters. No clipboard, no sound. A change of screen size disconnects viewers that cannot follow it.",
    "The Virtual Machine is a software PC: it runs x86 programs (80386/486/Pentium with FPU; real mode, protected mode, paging, V86) itself and shows their screen in a window. DOS (MS-DOS, FreeDOS), boot floppies and DOS programs run on it. It is an installable program: the package VM.PKG in the folder C:\\Pakete, a double-click starts the installer (right: Files). Afterwards: Start > Programs > Installed Programs > Virtual Machine; a double-click on an .IMA, .IMG, .FLP or .VFD file inserts it as floppy A: and starts.\nSetup: Insert A: chooses a floppy image (360 KB to 2.88 MB), Insert C: a raw hard disk image (.HDD). New disk 16/64/128 MB creates an empty image file; set it up with a boot floppy (FDISK, FORMAT). Boot from C: changes the boot order. RAM cycles through 1 to 64 MB (applies from the next start). Start, Pause, Off and Ctrl+Alt+Del are buttons.\nUse: while the machine runs, all keys go to the guest (US layout; umlauts reach the BIOS as DOS characters). Ctrl, Alt and Shift exist as buttons that apply to the next key. The mouse is passed to the guest; DOS programs with mouse support get a built-in mouse service (INT 33h) and the pointer is drawn by the program. Fit scales the picture to the window, otherwise 1:1.\n64-bit guests: the processor also handles 64-bit mode with SSE/SSE2; there is PCI, a SATA hard disk and CD drive (Insert CD takes an ISO image), APIC and ACPI. Linux kernel... / Initrd... / Start Linux boots a Linux kernel directly; Start UEFI starts the built-in UEFI firmware (graphics from 1024x768, FAT, ISO 9660, El Torito) and boots from the CD or from C: (GRUB, a Linux EFI stub, Windows boot manager - Windows not tested yet).\nIDE instead of AHCI offers a classic IDE controller (disk and CD, with DMA); 2 cores offers the guest two processors (from the next start); the guest also sees a floppy controller with DMA, debug registers and CPUID up to SSE4.2.\nSecure Boot and TPM: the UEFI firmware implements Secure Boot (PK, KEK, db, dbx, SetupMode/SecureBoot, authenticated writes, checks when programs are loaded). Without keys it starts in setup mode: Secure Boot is off and an operating system can enrol its own keys. Secure Boot keys... selects a key file (format W95SBK01, made with tools/sbkeys.py from certificates or signature lists); it is enrolled at the next UEFI start as long as no platform key exists. Microsoft certificates are not built in and must be put into the key file. Reset Secure Boot deletes the keys and firmware variables. Firmware variables survive restarts (file NVRAM.BIN in the data folder). TPM 2.0 turns a virtual TPM on or off (memory window at 0xFED40000, ACPI entry MSFT0101): the guest sees a TPM 2.0 with SHA-1/SHA-256 PCRs, random numbers and the query commands. Key creation, signing, NV storage and an event log are missing, and values are not kept after the program ends.\nCheck hardware virtualization (with the machine off) shows whether the processor offers Intel VT-x or AMD-V with nested page tables and whether the BIOS allows it. It is only a query: the VM does not use hardware virtualization yet.\nLimits: no network, sound, USB or HPET, no more than two processors, no AVX; SSE3 to SSE4.2 are built in. \"IDE instead of AHCI\" offers a classic IDE controller (disk and CD, also DMA), \"2 cores\" gives the guest two processors (next start), and the guest also sees a floppy controller with DMA and debug registers. On an exFAT drive an image file may be of any size; FAT32 allows at most 4 GB per file. For that, larger ISO images (e.g. Windows) can be split into pieces of under 4 GB each (e.g. on Linux: split -b 4000M -d -a 3 --numeric-suffixes=1 win.iso win.iso.), named win.iso.001, win.iso.002 ... in the same folder; Insert CD then takes the .001 file (up to 16 pieces, read-only). Windows 10/11 are not usable with a plain interpreter; that needs hardware virtualization. Speed is roughly a 386 at 6 MHz for DOS; 100 MHz guest clock for Linux/UEFI.\nThe images stay files; the machine writes into them directly. Make a backup copy first.",
    "Control Panel > Bluetooth. Search for devices there, pair and connect them.\nKeyboards and mice (HID) and audio devices (A2DP) are supported.\nA paired device is saved and can be connected again later.",
    "Sound runs through HD Audio, AC97, USB audio and HDMI audio. Volume is set in Control Panel.\nThe Videoplayer plays common formats (H.264, VP9, AV1 with AAC or Opus, MP4 and WebM) and AVI with MJPEG picture and PCM sound, as the Camera program writes it. An aborted AVI file is played as far as it exists.\nCamera: up to two USB cameras (back and front). Only one runs at a time. The button Toggle (u) switches, Swap (t) exchanges the assignment, Mirror (v) is remembered per camera. They are told apart by USB port: on another port a camera counts as new. Sound (q): microphone of the shown camera, of the other camera, or the audio input; without a source the recording has no sound. Switching during a recording ends it, the file stays valid. The default camera for other programs is set in Control Panel > Camera.\nSystem sounds can be changed in Control Panel.",
    "Printing works over the network (IPP/IPPS/AirPrint, port 9100) and with USB printers (PCL).\nPrinters are searched for and managed in Control Panel under Printers: several printers, default printer, status with ink levels, and the queue.\nThe print dialog offers page range, copies, colour/grey, paper size, portrait/landscape, duplex and a preview.\nPrinting is available in Editor, WordPad, Paint, Browser, Image Viewer and PDF Viewer (Ctrl+P) and in Explorer (right-click a text, image or PDF file).",
    "ScanDisk checks the structure of C: (FAT32 or exFAT) for lost clusters, cross-links and damaged chains; on exFAT also the allocation bitmap, directory entry checksums and the boot region.\nTEMP folders: programs for everyone put temporary files in C:\\TEMP, programs of one user (from C:\\BENUTZER\\<Name>) in C:\\BENUTZER\\<Name>\\TEMP(B). Windows programs see this as %TEMP% (drive Z:), batch files as %TEMP%, own programs (.ELF) via temp_ordner() and temp_datei() from w95lib.h. They are only emptied on request: ScanDisk shows how much is in them and empties both folders with Empty TEMP... (after a confirmation). Linux programs keep using /tmp in the Linux file system.\nDefrag rearranges the files on C: contiguously (FAT32 and exFAT; on exFAT folders and open files stay where they are).\nBackup creates dated backups and restores single files or everything.\ndiskpart (Command Prompt and boot manager) shows disks and partitions and creates, formats (FAT32 or exFAT) or deletes them.\nDevice encryption (Control Panel > Hard disks > Encryption...): encrypts data partitions and USB sticks (FAT32 or exFAT) in place with AES-256-XTS. Unlock with a password, key file or recovery key; encryption is optional and can be removed at any time. The drive cannot be used during conversion. The system partition C: stays unencrypted (the firmware must boot from it). Instead there is an optional vault (Hard disks > Vault...): an encrypted container file C:\\TRESOR.W95 that appears as its own drive after the password.",
    "User accounts (Control Panel > Users): create, rename, set a password, optional password hint (shown after a wrong password), delete with the question whether the profile folder under C:\\BENUTZER stays. Account types: Administrator may do everything. User needs an administrator password first for system files, kernel and startup programs. Guest writes outside its own profile folder only with an administrator password.\nSystem Check compares files with the manifest and offers repairs line by line with check boxes.\nWarning levels (Control Panel > Win95OS Security) ask before delicate actions: level 1 overwriting/deleting own files, 2 system files, 3 kernel, 4 startup programs, 5 and 6 apply to diskpart (table commands and format); hard disks, installer and boot manager always ask. Each level can be switched off separately.\nThe virus scanner searches files.\nUpdate fetches new files from a folder or from the network. Before every action the list of changes is shown.",
    "Start > Programs > Command Prompt.\nhelp shows all commands, ver the version.\nThe window menu bar has File (new window, close), Edit (copy, paste, clear screen), Commands and ?.\ndir, cd, type, copy, del, ren, mkdir, rmdir work with files. run starts programs.\nPage up and Page down scroll through the last 500 lines.",
    "Text files with the extension .BAT or .CMD contain Command Prompt commands that run one after the other. A double-click in Explorer opens the Command Prompt in the file's folder and starts it; in the Command Prompt the name is enough (with or without extension).\nEsc cancels a running batch file.\n\nCommands in batch files\n@echo off, echo text, echo. (empty line), rem and :: (comment), :label and goto label (goto :eof ends), set NAME=value, set /a calculation, if [not] exist file, if errorlevel N, if a==b (also equ neq lss leq gtr geq, /i ignores case), if defined NAME, for %%x in (list) do command (wildcards * and ?), for /l %%i in (start,step,end) do command, call file or call :label, shift, pause, title, start file, exit /b N.\nAll other commands go unchanged to the Command Prompt - warning levels and account rights apply there as with typed input.\n\nPlaceholders: %1 to %9 (arguments), %* (all), %NAME%, %ERRORLEVEL%, %CD%, %RANDOM%, %~dp0 (folder of the file), %~n0, %~x0, %~nx0, %~f0, %%.\n\nLimits\nNo parenthesized blocks ( ) and no else, no for /f, set /p and setlocal have no effect. Variables are shared by all batch files. %ERRORLEVEL% is an approximation: it becomes 1 when a command prints an error message. Files up to 16 KB.",
    "The own boot manager starts Win95OS in normal, safe or offline mode. It can also start Windows and GRUB without changing them.\nThe default entry and the wait time are saved permanently.\nThe installer sets up Win95OS on a target disk, including the boot manager.\nThe rescue shell in the boot manager knows copy, del, ren, edit, hexdump and diskpart.",
};
_Static_assert(sizeof(hilfe_text_en) / sizeof(hilfe_text_en[0]) == sizeof(hilfe_kap) / sizeof(hilfe_kap[0]), "Hilfe: englische Texte fehlen oder sind zu viel");
#define HILFE_KAP_N ((int)(sizeof(hilfe_kap) / sizeof(hilfe_kap[0])))
#define HILFE_LISTE_B 150
#define HILFE_ZEILEN_MAX 160
#define HILFE_SPALTEN 64

static const char* hilfe_titel[HILFE_KAP_N];
static struct wg_liste hilfe_liste;
static int hilfe_pos = 0;                 /* erste sichtbare Textzeile */
static int hilfe_zeilen_n = 0;
static char hilfe_zeilen[HILFE_ZEILEN_MAX][HILFE_SPALTEN + 1];
static int hilfe_sichtbar = 1;

/* Kapiteltext in Zeilen umbrechen (Wortumbruch bei 'spalten' Zeichen). */
static void hilfe_umbrechen(const char* t, int spalten) {
    hilfe_zeilen_n = 0;
    if (spalten > HILFE_SPALTEN) spalten = HILFE_SPALTEN;
    while (*t && hilfe_zeilen_n < HILFE_ZEILEN_MAX) {
        const char* e = t;
        while (*e && *e != '\n') e++;
        int len = (int)(e - t);
        if (len == 0) {
            hilfe_zeilen[hilfe_zeilen_n++][0] = 0;
        }
        while (len > 0 && hilfe_zeilen_n < HILFE_ZEILEN_MAX) {
            int n = len;
            if (n > spalten) {
                n = spalten;
                int k = n;
                while (k > 0 && t[k] != ' ') k--;
                if (k > 0) n = k;
            }
            memcpy(hilfe_zeilen[hilfe_zeilen_n], t, (size_t)n);
            hilfe_zeilen[hilfe_zeilen_n][n] = 0;
            hilfe_zeilen_n++;
            t += n; len -= n;
            while (len > 0 && *t == ' ') { t++; len--; }
        }
        t = e;
        if (*t == '\n') t++;
    }
}

static void hilfe_paint(int id, uint32_t x, uint32_t y,
                        uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    if (hilfe_liste.anzahl == 0) {
        for (int i = 0; i < HILFE_KAP_N; i++) hilfe_titel[i] = hilfe_kap[i].titel;
        wg_liste_init(&hilfe_liste, hilfe_titel, HILFE_KAP_N);
        hilfe_liste.ausgewaehlt = 0;
    }
    int sel = hilfe_liste.ausgewaehlt < 0 ? 0 : hilfe_liste.ausgewaehlt;

    wg_liste_zeichnen(&hilfe_liste, x + 4, y + 4, HILFE_LISTE_B, h - 8);

    uint32_t tx = x + 4 + HILFE_LISTE_B + 6;
    uint32_t tw = w - (tx - x) - 4;
    uint32_t th = h - 8;
    fb_fill_rect(tx, y + 4, tw, th, 0x00FFFFFF);
    fb_draw_hline(tx, y + 4, tw, 0x00808080);
    fb_draw_vline(tx, y + 4, th, 0x00808080);
    fb_draw_hline(tx, y + 4 + th - 1, tw, 0x00FFFFFF);

    int spalten = (int)(tw - WG_ROLLBALKEN_B - 16) / FONT_WIDTH;
    hilfe_umbrechen(sprache_englisch() ? hilfe_text_en[sel] : hilfe_kap[sel].text, spalten);
    int zeile_h = 15;
    int kopf = 30;
    hilfe_sichtbar = ((int)th - kopf - 8) / zeile_h;
    if (hilfe_sichtbar < 1) hilfe_sichtbar = 1;
    int max_pos = hilfe_zeilen_n - hilfe_sichtbar;
    if (max_pos < 0) max_pos = 0;
    if (hilfe_pos > max_pos) hilfe_pos = max_pos;
    if (hilfe_pos < 0) hilfe_pos = 0;

    draw_text_at(tx + 8, y + 12, hilfe_kap[sel].titel, 0x00000080, 0xFFFFFFFF);
    fb_draw_hline(tx + 8, y + 12 + 16, tw - 16 - WG_ROLLBALKEN_B, 0x00808080);
    for (int i = 0; i < hilfe_sichtbar && hilfe_pos + i < hilfe_zeilen_n; i++)
        draw_text_at(tx + 8, y + 4 + kopf + (uint32_t)(i * zeile_h),
                     hilfe_zeilen[hilfe_pos + i], 0x00000000, 0xFFFFFFFF);
    wg_rollbalken_zeichnen((int32_t)(tx + tw - WG_ROLLBALKEN_B - 1), (int32_t)y + 5,
                           th - 2, hilfe_zeilen_n, hilfe_sichtbar, hilfe_pos);
}

static void hilfe_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        hilfe_win_id = -1;
        return;
    }
    if (type == WM_EVENT_SCROLL) {
        hilfe_pos += p1 * 3;
        if (hilfe_pos < 0) hilfe_pos = 0;
        wm_mark_dirty();
        return;
    }
    if (type != WM_EVENT_CLICK) return;

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    int alt = hilfe_liste.ausgewaehlt;
    if (wg_liste_klick(&hilfe_liste, 4, 4, HILFE_LISTE_B, ch - 8, rx, ry) >= 0) {
        if (hilfe_liste.ausgewaehlt != alt) hilfe_pos = 0;
        wm_mark_dirty();
        return;
    }
    int32_t sx = 4 + HILFE_LISTE_B + 6 + (int32_t)(cw - (4 + HILFE_LISTE_B + 6) - 4) - WG_ROLLBALKEN_B - 1;
    int zv = -1;
    if (wg_rollbalken_klick(sx, 5, ch - 10, hilfe_zeilen_n, hilfe_sichtbar, 1,
                            &hilfe_pos, &zv, rx, ry)) {
        wm_mark_dirty();
    }
}

void programm_hilfe_open(void) {
    if (hilfe_win_id >= 0) {
        wm_focus_window(hilfe_win_id);
        return;
    }
    hilfe_pos = 0;
    hilfe_liste.anzahl = 0;
    hilfe_win_id = wm_create_window("Hilfe", 100, 40, 600, 440, 0);
    if (hilfe_win_id >= 0) {
        wm_set_paint_callback(hilfe_win_id, hilfe_paint);
        wm_set_event_callback(hilfe_win_id, hilfe_event);
    }
}

/* ═══════════════════════════════════════════
 * TASCHENRECHNER
 * ═══════════════════════════════════════════ */

#define CALC_FENSTER_MAX 4
struct calc_z {
    int     win_id;
    char    display[32];
    int64_t value, operand;
    char    operator_;
    int     new_input;
};
static struct calc_z calc_slots[CALC_FENSTER_MAX] = {
    { .win_id = -1 }, { .win_id = -1 }, { .win_id = -1 }, { .win_id = -1 } };
static struct calc_z* cz = &calc_slots[0];
#define calc_win_id    (cz->win_id)
#define calc_display   (cz->display)
#define calc_value     (cz->value)
#define calc_operand   (cz->operand)
#define calc_operator  (cz->operator_)
#define calc_new_input (cz->new_input)
static void calc_waehle(int id) {
    for (int i = 0; i < CALC_FENSTER_MAX; i++) if (calc_slots[i].win_id == id) { cz = &calc_slots[i]; return; }
}

/* Dez 2026: Tastenfeld fuellt das Fenster in Breite UND Hoehe (Maximieren); Zeichnen und Klick benutzen dieselbe Rechnung. */
static void calc_raster(uint32_t w, uint32_t h, uint32_t* bw, uint32_t* bh) {
    *bw = w > 18 ? (w - 10) / 4 : 2;
    uint32_t frei = h > 32 + 4 ? h - 32 - 4 : 0;
    *bh = frei / 4 > 2 ? frei / 4 - 2 : 20;
    if (*bh < 20) *bh = 20;
}

static void calc_paint(int id, uint32_t x, uint32_t y,
                       uint32_t w, uint32_t h) {
    calc_waehle(id);
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    /* Display (Sunken) */
    fb_fill_rect(x, y, w, 24, 0x00FFFFFF);
    fb_draw_hline(x, y, w, 0x00808080);
    fb_draw_vline(x, y, 24, 0x00808080);
    fb_draw_hline(x, y + 23, w, 0x00FFFFFF);
    fb_draw_vline(x + w - 1, y, 24, 0x00FFFFFF);

    /* Zahl rechtsbündig anzeigen */
    int len = strlen(calc_display);
    int text_x = x + w - len * FONT_WIDTH - 4;
    draw_text_at(text_x, y + 4, calc_display, 0x00000000, 0);

    /* Buttons (4x4 Grid) */
    const char* labels[] = {
        "7", "8", "9", "/",
        "4", "5", "6", "*",
        "1", "2", "3", "-",
        "C", "0", "=", "+",
    };

    uint32_t btn_w, btn_h;
    calc_raster(w, h, &btn_w, &btn_h);
    uint32_t grid_y = y + 32;

    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 4; col++) {
            uint32_t bx = x + 2 + col * (btn_w + 2);
            uint32_t by = grid_y + row * (btn_h + 2);

            int idx = row * 4 + col;
            wg_knopf((int32_t)bx, (int32_t)by, btn_w, btn_h, labels[idx], 0, 1);   /* dreistufig, Klick beim Loslassen */
        }
    }
}

static void calc_process(char c) {
    if (c >= '0' && c <= '9') {
        if (calc_new_input) {
            calc_display[0] = c;
            calc_display[1] = 0;
            calc_new_input = 0;
        } else {
            int len = strlen(calc_display);
            if (len < 15) {
                calc_display[len] = c;
                calc_display[len + 1] = 0;
            }
        }
        /* String zu Zahl */
        calc_value = 0;
        for (int i = 0; calc_display[i]; i++) {
            calc_value = calc_value * 10 + (calc_display[i] - '0');
        }
    } else if (c == '+' || c == '-' || c == '*' || c == '/') {
        calc_operand = calc_value;
        calc_operator = c;
        calc_new_input = 1;
    } else if (c == '=' || c == '\n') {
        if (calc_operator) {
            switch (calc_operator) {
                case '+': calc_value = calc_operand + calc_value; break;
                case '-': calc_value = calc_operand - calc_value; break;
                case '*': calc_value = calc_operand * calc_value; break;
                case '/': if (calc_value != 0) calc_value = calc_operand / calc_value; break;
            }
            calc_operator = 0;

            /* Zahl zu String */
            int64_t v = calc_value;
            int neg = 0;
            if (v < 0) { neg = 1; v = -v; }
            int pos = 0;
            char tmp[20];
            if (v == 0) { tmp[pos++] = '0'; }
            while (v > 0) { tmp[pos++] = '0' + (v % 10); v /= 10; }
            if (neg) tmp[pos++] = '-';

            for (int i = 0; i < pos; i++) {
                calc_display[i] = tmp[pos - 1 - i];
            }
            calc_display[pos] = 0;

            calc_new_input = 1;
        }
    } else if (c == 'C' || c == 'c') {
        calc_value = 0;
        calc_operand = 0;
        calc_operator = 0;
        calc_display[0] = '0';
        calc_display[1] = 0;
        calc_new_input = 1;
    }
}

static void calc_event(int id, int type, int p1, int p2) {
    calc_waehle(id);
    switch (type) {
        case WM_EVENT_KEY:
            calc_process((char)p1);
            break;

        case WM_EVENT_CLICK: {
            /* Hit-Test auf die Buttons */
            int32_t cx, cy, ox, oy;
            uint32_t cw, ch;
            wm_get_client_rect(id, &cx, &cy, &cw, &ch);
            wm_client_offset(id, &ox, &oy);

            int local_x = p1 - ox - 2;   /* gleiche Rechnung wie calc_paint() */
            int local_y = p2 - oy - 32;

            uint32_t btn_w, btn_h;
            calc_raster(cw, ch, &btn_w, &btn_h);

            if (local_x >= 0 && local_y >= 0 &&
                local_x % (int)(btn_w + 2) < (int)btn_w && local_y % (int)(btn_h + 2) < (int)btn_h) {
                int col = local_x / (btn_w + 2);
                int row = local_y / (btn_h + 2);

                if (col >= 0 && col < 4 && row >= 0 && row < 4) {
                    const char keys[] = "789/456*123-C0=+";
                    calc_process(keys[row * 4 + col]);
                }
            }
            break;
        }

        case WM_EVENT_CLOSE:
            { int zid_ = id; calc_win_id = -1; wm_destroy_window(zid_); }
            break;
    }
}

/* ── Menueleiste fuer den Rechner ── */
#define CA_LOESCHEN 1
#define CA_BEENDEN  2
#define CA_UEBER    3

static struct wm_menubar calc_menu = {
    .menu_count = 2,
    .menus = {
        { .title = "Bearbeiten", .item_count = 3, .items = {
            { "Loeschen (C)", CA_LOESCHEN, 1, 0 },
            { "-",            0,           0, 0 },
            { "Beenden",      CA_BEENDEN,  1, 0 },
        }},
        { .title = "?", .item_count = 1, .items = {
            { "Ueber Rechner", CA_UEBER, 1, 0 },
        }}
    }
};

static void calc_menu_click(int win_id, int item_id) {
    calc_waehle(win_id);
    switch (item_id) {
        case CA_BEENDEN:
            { int zid_ = win_id; calc_win_id = -1; wm_destroy_window(zid_); }
            break;
        case CA_UEBER:
            programm_about_open();
            break;
        default:
            /* Loeschen wird vom Rechner selbst behandelt */
            break;
    }
}

void programm_calc_open(void) {
    struct calc_z* z = 0;
    for (int i = 0; i < CALC_FENSTER_MAX; i++) if (calc_slots[i].win_id < 0) { z = &calc_slots[i]; break; }
    if (!z) {
        programm_hinweis_open("Rechner", "Es sind schon 4 Fenster offen",
                              "(mehr gibt es nicht).", 0);
        return;
    }
    cz = z;
    calc_value = 0;
    calc_operand = 0;
    calc_operator = 0;
    calc_display[0] = '0';
    calc_display[1] = 0;
    calc_new_input = 1;

    int versatz = (int)(z - calc_slots) * 28;
    /* 18 Pixel hoeher wegen der Menueleiste */
    int neu_id = wm_create_window("Rechner", 200 + versatz, 100 + versatz, 200, 228, 0);
    z->win_id = neu_id;   /* nicht ueber das Makro: wm_create_window kann cz wechseln */
    cz = z;
    if (neu_id >= 0) {
        wm_set_menubar(neu_id, &calc_menu, calc_menu_click);
        wm_set_paint_callback(neu_id, calc_paint);
        wm_set_event_callback(neu_id, calc_event);
        wm_redraw_all();
    }
}

/* ═══════════════════════════════════════════
 * Shell und Explorer
 * ═══════════════════════════════════════════ */

#include "shell.h"
#include "explorer.h"
#include "dateisuche.h"

void programm_shell_open(void) {
    shell_open_neu();
}

void programm_explorer_open(void) {
    explorer_open();
}

void programm_dateisuche_open(void) {
    dateisuche_open();
}

/* "Dokumente" (Phase 6 Nachtrag) — oeffnet den EIGENE-Unterordner
 * des aktuell angemeldeten Benutzers (C:\BENUTZER\<Name>\EIGENE\),
 * den profil.c seit Schritt 9 sowieso schon anlegt, bisher aber
 * nirgends benutzt wurde. Vorher zeigten Desktop-Icon und Startmenue
 * unterschiedliche Dinge — das Icon oeffnete C:\ (wie "Arbeitsplatz"),
 * das Startmenue nur eine veraltete Hinweismeldung ("gibt es ab
 * Phase 6" — Phase 6 war zu dem Zeitpunkt schon fertig). Jetzt tun
 * beide dasselbe Richtige. */
void programm_dokumente_open(void) {
    const char* wer = konten_aktueller_benutzer();
    if (!wer[0]) {
        /* Niemand angemeldet (z.B. FAT32-Schreiben deaktiviert) —
         * kein Benutzerordner moeglich. Ehrliche Meldung statt
         * einfach C:\ zu oeffnen, was verwirrend waere. */
        programm_hinweis_open("Dokumente",
            "Es ist niemand angemeldet.",
            "Eigene Dateien sind erst mit einem",
            "Benutzerkonto verfuegbar.");
        return;
    }

    profil_ordner_sicherstellen(wer);   /* legt EIGENE an, falls noch nicht da */

    char ordner[260];
    profil_ordner_pfad(wer, ordner, sizeof(ordner));   /* "C:\BENUTZER\<wer>\" */

    char pfad[280];
    int pos = 0;
    int i = 0;
    while (ordner[i] && pos < (int)sizeof(pfad) - 1) pfad[pos++] = ordner[i++];
    const char* eigene = "EIGENE";
    i = 0;
    while (eigene[i] && pos < (int)sizeof(pfad) - 1) pfad[pos++] = eigene[i++];
    pfad[pos] = 0;

    explorer_open_bei(pfad);
}

#include "taskmgr.h"
#include "elf.h"

void programm_taskmgr_open(void) {
    if (!richtlinie_erlaubt(RL_KEIN_TASKMANAGER)) return;
    taskmgr_open();
}

int squirrel_setup_erkennen(const char* pfad);
int programm_run_elf(const char* path) {
    /* Der eigentliche Abgesicherter/Offline-Modus-Check (Bootmanager-
     * Schritt 5) sitzt in elf_load_and_run() selbst (kernel/elf.c) —
     * das ist der tatsaechlich einzige gemeinsame Pruefpunkt, da
     * desktop.c bei ELF-Verknuepfungen elf_load_and_run() direkt
     * aufruft, ohne ueber diese Funktion zu gehen. */
    /* Squirrel.Windows-Setup (braucht .NET, Win95OS hat keins): eigener Setup-Assistent statt der .EXE */
    if (squirrel_setup_erkennen(path)) return elf_load_and_run_arg("\\Programme\\SQUIRREL.ELF", "\\Programme\\SQUIRREL.ELF", path);
    return elf_load_and_run(path, path);
}

/* ═══════════════════════════════════════════
 * BEENDEN-DIALOG (Herunterfahren / Neustart)
 * ═══════════════════════════════════════════ */

#include "power.h"
#include "s3.h"
#include "systemklaenge.h"
#include "bildschirmschoner.h"

static int shutdown_win_id = -1;
WM_ID_REG(shutdown_win_id)
static int shutdown_choice = 0;   /* Index in sd_code[] */

/* Aktionscodes: 0 = Ausschalten, 1 = Neustart, 2 = Abmelden, 3 = Standby.
 * Standby steht nur in der Liste, wenn die Plattform den Ruhezustand (S3) anbietet. */
#define SD_OPTION_MAX 4
static int sd_anz = 3;
static int sd_code[SD_OPTION_MAX] = { 0, 1, 2, 0 };
#define SD_OPTION_COUNT sd_anz

static const char* sd_text(int code) {
    switch (code) {
        case 0: return "Den Computer ausschalten";
        case 1: return "Den Computer neu starten";
        case 2: return "Abmelden";
        default: return "Standby (Ruhezustand)";
    }
}

static void shutdown_paint(int id, uint32_t x, uint32_t y,
                           uint32_t w, uint32_t h) {
    (void)id; (void)h;

    /* Hintergrund */
    fb_fill_rect(x, y, w, h, 0x00C0C0C0);

    draw_text_at(x + 12, y + 10, "Was moechten Sie tun?", 0x00000000, 0);

    /* Optionen mit Radio-Markierung */
    for (int i = 0; i < SD_OPTION_COUNT; i++) {
        uint32_t oy = y + 36 + i * 24;

        /* Radio-Kaestchen (versenkt) */
        fb_fill_rect(x + 16, oy, 12, 12, 0x00FFFFFF);
        fb_draw_hline(x + 16, oy, 12, 0x00808080);
        fb_draw_vline(x + 16, oy, 12, 0x00808080);
        fb_draw_hline(x + 16, oy + 11, 12, 0x00FFFFFF);
        fb_draw_vline(x + 27, oy, 12, 0x00FFFFFF);

        /* Punkt bei Auswahl */
        if (shutdown_choice == i) {
            fb_fill_rect(x + 20, oy + 4, 4, 4, 0x00000000);
        }

        draw_text_at(x + 36, oy + 2, sd_text(sd_code[i]), 0x00000000, 0);
    }

    /* Buttons unten */
    uint32_t by = y + 36 + SD_OPTION_COUNT * 24 + 12;

    wg_knopf((int32_t)(x + 30), (int32_t)by, 80, 26, "OK", 0, 1);
    wg_knopf((int32_t)(x + 130), (int32_t)by, 80, 26, "Abbrechen", 0, 1);
}

/* Fuer Energieoptionen (Leerlauf, kritischer Akku, Netzschalter): wie "Herunterfahren" im
 * Beenden-Fenster, aber ohne Rueckfrage -- die Rueckfrage/der Countdown liegt beim Aufrufer. */
void programm_standby_jetzt(void) {
    const char* wer = konten_aktueller_benutzer();
    if (wer[0]) profil_speichern(wer);
    serial_debug_print("[standby] gehe in den Ruhezustand\n");
    int r = s3_ruhezustand();          /* kehrt erst nach dem Aufwachen (oder bei Fehlschlag) zurueck */
    bildschirmschoner_aktivitaet_melden();
    wm_mark_dirty();
    if (r == S3_OK) { serial_debug_print("[standby] wieder da\n"); return; }
    const char* z2 = "";
    switch (r) {
        case S3_NICHT_UNTERSTUETZT: z2 = s3_status_text(); break;
        case S3_ZUSATZKERNE:        z2 = "Ein Zusatzprozessor liess sich nicht anhalten."; break;
        case S3_KEIN_SCHLAF:        z2 = "Die Hardware ist nicht eingeschlafen."; break;
        default:                    z2 = "Interner Fehler (falscher Prozessor/Sperre)."; break;
    }
    programm_hinweis_open("Standby nicht moeglich", "Der Rechner konnte nicht in den Ruhezustand.", z2, "Der Rechner laeuft normal weiter.");
}

void programm_herunterfahren_jetzt(void) {
    const char* wer = konten_aktueller_benutzer();
    if (wer[0]) profil_speichern(wer);
    systemklang_abspielen_und_warten(SYSTEMKLANG_HERUNTERFAHREN);
    power_off();
}

/* Neustart ohne Rueckfrage (Eingabeaufforderung "shutdown /r"): dieselben Schritte wie im Beenden-Fenster. */
void programm_neustart_jetzt(void) {
    const char* wer = konten_aktueller_benutzer();
    if (wer[0]) profil_speichern(wer);
    systemklang_abspielen_und_warten(SYSTEMKLANG_HERUNTERFAHREN);
    power_reboot();
}

static void shutdown_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        shutdown_win_id = -1;
        return;
    }

    if (type == WM_EVENT_CLICK) {
        /* p1/p2 kommen relativ zur FENSTERECKE an, die Zeichnung
         * beginnt aber erst hinter Rahmen und Titelleiste.
         * wm_client_offset() liefert genau diesen Versatz. */
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);

        int32_t rx = p1 - ox;
        int32_t ry = p2 - oy;

        int32_t cx, cy;
        uint32_t cw, ch;
        wm_get_client_rect(id, &cx, &cy, &cw, &ch);

        /* Option gewaehlt? */
        for (int i = 0; i < SD_OPTION_COUNT; i++) {
            int32_t oy = 36 + i * 24;
            if (ry >= oy - 4 && ry <= oy + 16 && rx >= 16 && rx < (int32_t)cw - 8) {
                shutdown_choice = i;
                wm_redraw_all();
                return;
            }
        }

        /* Buttons */
        int32_t by = 36 + SD_OPTION_COUNT * 24 + 12;
        if (ry >= by && ry <= by + 26) {
            if (rx >= 30 && rx <= 110) {
                /* OK — Nutzer hat entschieden, jetzt ausfuehren.
                 *
                 * Profil in JEDEM Fall sichern, nicht nur beim
                 * Herunterfahren — ein Neustart beendet die Sitzung
                 * genauso (Speicher wird geleert, alles
                 * Ungespeicherte ist weg). Genau das war der Bug:
                 * Icon-Positionen blieben nach einem Neustart
                 * verloren, weil das Speichern nur im
                 * "shutdown_choice == 0"-Zweig (Herunterfahren) hing.
                 *
                 * "Abmelden" gibt es als eigene Aktion noch nicht
                 * (Runde 3) — Herunterfahren/Neustart sind bis
                 * dahin die einzigen Punkte, an denen eine Sitzung
                 * wirklich endet. Leerer Benutzername heisst
                 * "niemand angemeldet" (z.B. FAT32-Schreiben
                 * deaktiviert, Login uebersprungen) — dann gibt es
                 * nichts zu speichern. */
                const char* wer = konten_aktueller_benutzer();
                if (wer[0]) profil_speichern(wer);

                int aktion = sd_code[shutdown_choice];
                if (aktion == 3) {
                    wm_destroy_window(id);
                    shutdown_win_id = -1;
                    programm_standby_jetzt();
                } else if (aktion == 0) {
                    /* Vor power_off() abspielen, nicht danach — die
                     * Funktion schaltet Interrupts ab und kehrt bei
                     * Erfolg nie zurueck (siehe power.c), danach waere
                     * also kein Klang mehr moeglich. */
                    systemklang_abspielen_und_warten(SYSTEMKLANG_HERUNTERFAHREN);
                    power_off();
                } else if (aktion == 1) {
                    /* Auch beim Neustart verabschieden (dieselbe begrenzte Hintergrund-
                     * Wiedergabe wie beim Herunterfahren, siehe oben). */
                    systemklang_abspielen_und_warten(SYSTEMKLANG_HERUNTERFAHREN);
                    power_reboot();
                } else {
                    /* Abmelden — Sitzung beenden, ohne den Rechner
                     * herunterzufahren. Alle offenen Fenster
                     * schliessen (sonst saehe die naechste Person
                     * noch die Fenster der vorherigen Sitzung),
                     * dann zurueck zum Login bzw. zur
                     * Ersteinrichtung, je nachdem was ansteht. */
                    wm_destroy_window(id);
                    shutdown_win_id = -1;
                    wm_close_all_windows();
                    konten_anmelden("");
                    desktop_init();   /* am Anmeldefenster nicht die Symbole der vorigen Person zeigen */

                    struct systemdaten sys;
                    if (konten_laden(SYSTEM_DAT_PFAD, &sys) != 0) {
                        programm_ersteinrichtung_open();
                    } else if (sys.anmeldung_erforderlich) {
                        programm_login_open();
                    } else {
                        /* "Ohne Anmeldung"-Modus: Abmelden fuehrt
                         * sofort wieder zum selben Konto zurueck —
                         * ohne sichtbaren Unterschied. Trotzdem
                         * ehrlich das tun, was der Menuepunkt sagt,
                         * statt ihn stillschweigend zu verstecken. */
                        programm_ohne_anmeldung(sys.konten_anzahl > 0 ? sys.konten[0].name : "Standard");
                    }
                }
                return;
            }
            if (rx >= 130 && rx <= 210) {
                /* Abbrechen */
                wm_destroy_window(id);
                shutdown_win_id = -1;
                return;
            }
        }
    }
}

/* Sitzung beenden (Bildschirmzeit): Profil sichern, alle Fenster schliessen, zurueck zum Login. Gleiche Schritte wie "Abmelden" im Herunterfahren-Dialog. */
void programm_abmelden_jetzt(void) {
    const char* wer = konten_aktueller_benutzer();
    if (wer[0]) profil_speichern(wer);
    wm_close_all_windows();
    konten_anmelden("");
    desktop_init();
    struct systemdaten sys;
    if (konten_laden(SYSTEM_DAT_PFAD, &sys) != 0) programm_ersteinrichtung_open();
    else if (sys.anmeldung_erforderlich) programm_login_open();
    else programm_ohne_anmeldung(sys.konten_anzahl > 0 ? sys.konten[0].name : "Standard");
}

void programm_shutdown_open(void) {
    if (shutdown_win_id >= 0) {
        wm_focus_window(shutdown_win_id);
        return;
    }

    shutdown_choice = 0;
    sd_anz = 0;
    if (s3_verfuegbar()) sd_code[sd_anz++] = 3;
    sd_code[sd_anz++] = 0; sd_code[sd_anz++] = 1; sd_code[sd_anz++] = 2;
    /* Hoehe 200: mit drei Optionen (statt zwei) verschieben sich
     * die Buttons weiter nach unten (siehe SD_OPTION_COUNT-basierte
     * Berechnung oben) — 175 reichte fuer zwei Optionen, mit der
     * dritten ("Abmelden") braucht es etwas mehr Platz. */
    shutdown_win_id = wm_create_window("Beenden", 300, 220, 250, (uint32_t)(200 + (sd_anz - 3) * 24), 0);
    if (shutdown_win_id >= 0) {
        wm_set_paint_callback(shutdown_win_id, shutdown_paint);
        wm_set_event_callback(shutdown_win_id, shutdown_event);
    }
}

/* ═══════════════════════════════════════════
 * HINWEIS-FENSTER
 *
 * Fuer Funktionen, die es noch nicht gibt. Nach der Leitregel
 * soll nie stillschweigend nichts passieren — der Nutzer soll
 * erfahren, woran er ist.
 * ═══════════════════════════════════════════ */

static int hinweis_win_id = -1;
WM_ID_REG(hinweis_win_id)
static const char* hinweis_z1 = "";
static const char* hinweis_z2 = "";
static const char* hinweis_z3 = "";

#define HINWEIS_ZEICHEN 52   /* Zeichen je Zeile im 460 px breiten Fenster */

/* Laenge des naechsten Teilstuecks ab s: hoechstens max Zeichen, wenn moeglich an einem Leerzeichen. */
static int hinweis_stueck(const char* s, int max) {
    int n = (int)strlen(s);
    if (n <= max) return n;
    int k = max;
    while (k > 0 && s[k] != ' ') k--;
    return k > 0 ? k : max;
}

static int hinweis_zeilen_zaehlen(void) {
    const char* z[3] = { hinweis_z1, hinweis_z2, hinweis_z3 };
    int rows = 0;
    for (int i = 0; i < 3; i++) {
        const char* p = z[i];
        if (!p[0]) continue;
        while (*p) {
            int l = hinweis_stueck(p, HINWEIS_ZEICHEN);
            rows++;
            p += l;
            while (*p == ' ') p++;
        }
    }
    return rows;
}

static int hinweis_knopf_y(void) {
    int by = 12 + hinweis_zeilen_zaehlen() * 18 + 14;
    return by < 92 ? 92 : by;
}

static void hinweis_paint(int id, uint32_t x, uint32_t y,
                          uint32_t w, uint32_t h) {
    (void)id; (void)h;

    fb_fill_rect(x, y, w, h, 0x00C0C0C0);

    uint32_t ty = y + 12;
    const char* z[3] = { hinweis_z1, hinweis_z2, hinweis_z3 };
    for (int i = 0; i < 3; i++) {
        const char* p = z[i];
        while (*p) {
            char zeile[HINWEIS_ZEICHEN + 2];
            int l = hinweis_stueck(p, HINWEIS_ZEICHEN);
            for (int k = 0; k < l; k++) zeile[k] = p[k];
            zeile[l] = 0;
            draw_text_at(x + 12, ty, zeile, i == 2 ? 0x00808080 : 0x00000000, 0);
            ty += 18;
            p += l;
            while (*p == ' ') p++;
        }
    }

    /* OK-Button mittig; rutscht bei umgebrochenem Text nach unten. */
    uint32_t by = y + (uint32_t)hinweis_knopf_y();
    wg_knopf((int32_t)(x + 190), (int32_t)by, 80, 26, "OK", 0, 1);
}

static void hinweis_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        hinweis_win_id = -1;
        return;
    }

    if (type == WM_EVENT_CLICK) {
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);
        int32_t rx = p1 - ox;
        int32_t ry = p2 - oy;

        if (ry >= hinweis_knopf_y() && ry <= hinweis_knopf_y() + 26 && rx >= 190 && rx <= 270) {
            wm_destroy_window(id);
            hinweis_win_id = -1;
        }
    }
}

void programm_hinweis_open(const char* titel, const char* z1,
                           const char* z2, const char* z3) {
    if (hinweis_win_id >= 0) {
        wm_destroy_window(hinweis_win_id);
        hinweis_win_id = -1;
    }

    /* Texte KOPIEREN: mehrere Aufrufer (z.B. Update "N von M Updates eingespielt") uebergeben Puffer auf
     * dem Stack, der beim Zeichnen schon ungueltig ist - das Fenster blieb dann leer. */
    static char hinweis_p1[200], hinweis_p2[200], hinweis_p3[200];
    text_an(hinweis_p1, 0, z1 ? z1 : "", sizeof(hinweis_p1));
    text_an(hinweis_p2, 0, z2 ? z2 : "", sizeof(hinweis_p2));
    text_an(hinweis_p3, 0, z3 ? z3 : "", sizeof(hinweis_p3));
    hinweis_z1 = hinweis_p1;
    hinweis_z2 = hinweis_p2;
    hinweis_z3 = hinweis_p3;

    hinweis_win_id = wm_create_window(titel ? titel : "Hinweis",
                                      260, 220, 460, (uint32_t)(175 + hinweis_knopf_y() - 92), 0);
    if (hinweis_win_id >= 0) {
        wm_set_paint_callback(hinweis_win_id, hinweis_paint);
        wm_set_event_callback(hinweis_win_id, hinweis_event);
        /* Die Hinweisbox ist de facto die zentrale Fehlermeldung (fast alle
         * Aufrufer melden "konnte nicht ..."): hier haengt SYSTEMKLANG_FEHLER. */
        systemklang_abspielen_async(SYSTEMKLANG_FEHLER);
    }
}

/* ═══════════════════════════════════════════
 * PROGRAMME — Auswahlfenster
 *
 * Im Startmenue oeffnete "Programme" bisher nur den Explorer.
 * Der Task-Manager war von dort gar nicht erreichbar.
 * ═══════════════════════════════════════════ */

static int programme_win_id = -1;
WM_ID_REG(programme_win_id)

#define PROG_ANZAHL 15

static const char* prog_namen[PROG_ANZAHL] = {
    "Eingabeaufforderung",
    "Editor",
    "Rechner",
    "Explorer",
    "Task-Manager",
    "Systempruefung",
    "Update",
    "Sicherung",
    "Ressourcenmonitor",
    "ScanDisk",
    "Defragmentierung",
    "Browser",
    "Mobilfunk",
    "Telefon",
    "Uhr",
};

/* Startet Programm i aus obiger Liste — herausgezogen aus
 * programme_event() (Klick auf einen Eintrag im "Programme"-Fenster),
 * damit dieselbe Zuordnung auch fuer Desktop-Verknuepfungen
 * (desktop.c) benutzt werden kann, ohne die Liste doppelt zu
 * pflegen. */
static void programme_starten_index(int i) {
    switch (i) {
        case 0: programm_shell_open();    break;
        case 1: programm_notepad_open();  break;
        case 2: programm_calc_open();  break;
        case 3: programm_explorer_open(); break;
        case 4: programm_taskmgr_open();  break;
        case 5: programm_systempruefung_open(); break;
        case 6: programm_update_open();         break;
        case 7: programm_sicherung_open();      break;
        case 8: programm_ressourcenmonitor_open(); break;
        case 9: programm_scandisk_open();       break;
        case 10: programm_defrag_open();        break;
        case 11: programm_browser_open();       break;
        case 12: programm_mobilfunk_open();     break;
        case 13: {   /* Telefon: fest in KERNEL.BIN einkompiliert */
            int r = telefon_starten();
            if (r < 0) programm_hinweis_open("Telefon", "Das Programm liess sich nicht starten.", elf_fehlertext(r), "");
            break;
        }
        case 14: programm_uhr_open();           break;   /* Retro Watch */
    }
}

/* Oeffentliche Fassung derselben Liste — fuer Desktop-Verknuepfungen
 * (desktop.c): welche Programme gibt es ueberhaupt, und wie startet
 * man eins per Namen (nicht per Index, siehe desktop.h — Index
 * wuerde bei einer kuenftig geaenderten Reihenfolge auf das falsche
 * Programm zeigen, ein Name bleibt stabil). */
int programme_anzahl(void) {
    return PROG_ANZAHL;
}

const char* programme_name(int index) {
    if (index < 0 || index >= PROG_ANZAHL) return 0;
    return prog_namen[index];
}

void programme_starten_nach_name(const char* name) {
    if (!name) return;
    if (!richtlinie_programm_erlaubt(name)) return;
    for (int i = 0; i < PROG_ANZAHL; i++) {
        if (strcmp(prog_namen[i], name) == 0) {
            programme_starten_index(i);
            return;
        }
    }
    /* Name nicht (mehr) gefunden — z.B. eine sehr alte Verknuepfung
     * auf ein inzwischen umbenanntes Programm. Kein Fehlerdialog,
     * die Verknuepfung tut dann einfach nichts, statt abzustuerzen. */
}

/* ═══════════════════════════════════════════
 * "Neue Verknuepfung..." — Dialog zum Anlegen eines Desktop-Icons
 * fuer ein beliebiges Programm aus der Liste oben. Aufgerufen aus
 * dem Desktop-Kontextmenue (wm.c, KTX_NEUE_VERKNUEPFUNG).
 * ═══════════════════════════════════════════ */

#define VERKNUEPFUNG_DIALOG_BREITE 260
#define VERKNUEPFUNG_DIALOG_HOEHE  320

static int verknuepfung_dialog_win_id = -1;
WM_ID_REG(verknuepfung_dialog_win_id)
static struct wg_liste verknuepfung_liste;
int programm_portable_benutzerordner(char* out, int max) {
    const char* wer = konten_aktueller_benutzer();
    out[0] = 0;
    if (!wer || !wer[0]) return 0;
    profil_ordner_pfad(wer, out, max);
    int l = (int)strlen(out); const char* t = "Programme(Be)";
    for (int k = 0; t[k] && l < max - 1; k++) out[l++] = t[k];
    out[l] = 0;
    return 1;
}

#define VERKNUEPFUNG_MAX_ELF (16 + 16 + PAKET_MAX)
static const char* verknuepfung_eintraege[PROG_ANZAHL + VERKNUEPFUNG_MAX_ELF];
static char verknuepfung_zeilen_text[PROG_ANZAHL + VERKNUEPFUNG_MAX_ELF][48];
static int verknuepfung_ist_elf[PROG_ANZAHL + VERKNUEPFUNG_MAX_ELF];
static char verknuepfung_elf_pfad[VERKNUEPFUNG_MAX_ELF][260];
static int verknuepfung_anzahl = 0;
static int verknuepfung_schnellstart = 0;          /* 1 = Dialog fuer die Schnellstartleiste statt fuer den Desktop */
static int verknuepfung_schnell_anfrage = 0;

/* Kleiner, lokaler Vergleich ohne Gross-/Kleinschreibung — nur fuer
 * die ".ELF"-Endungserkennung unten gebraucht. */
static int cmp_ohne_gross_lokal(const char* a, const char* b) {
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a - 'A' + 'a') : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b - 'A' + 'a') : *b;
        if (ca != cb) return (int)ca - (int)cb;
        a++; b++;
    }
    return (int)*a - (int)*b;
}

static void verknuepfung_dialog_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text(x + 8, y + 8, verknuepfung_schnellstart ? "Schnellstartprogramm waehlen:" : "Verknuepfung fuer welches Programm?", 0);
    wg_liste_zeichnen(&verknuepfung_liste, x + 8, y + 26, w - 16, h - 26 - 40);
    wg_knopf(x + 8, y + (int32_t)h - 32, 100, WG_KNOPF_H, verknuepfung_schnellstart ? "Hinzufuegen" : "Erstellen", 0,
             verknuepfung_liste.ausgewaehlt >= 0);
    wg_knopf(x + (int32_t)w - 108, y + (int32_t)h - 32, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void verknuepfung_dialog_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        verknuepfung_dialog_win_id = -1;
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

    if (wg_liste_klick(&verknuepfung_liste, 8, 26, cw - 16, ch - 26 - 40, rx, ry) >= 0) {
        wm_mark_dirty();
        return;
    }
    if (verknuepfung_liste.ausgewaehlt >= 0 &&
        wg_knopf_getroffen(8, (int32_t)ch - 32, 100, WG_KNOPF_H, rx, ry)) {
        int gewaehlt = verknuepfung_liste.ausgewaehlt;
        if (verknuepfung_schnellstart) {
            int r;
            if (verknuepfung_ist_elf[gewaehlt] == 2) r = schnellstart_hinzufuegen(SQ_DESKTOP, "Desktop anzeigen", "");
            else if (verknuepfung_ist_elf[gewaehlt]) r = schnellstart_hinzufuegen(SQ_ELF, verknuepfung_eintraege[gewaehlt], verknuepfung_elf_pfad[gewaehlt - PROG_ANZAHL]);
            else r = schnellstart_hinzufuegen(SQ_PROGRAMM, verknuepfung_eintraege[gewaehlt], verknuepfung_eintraege[gewaehlt]);
            wm_destroy_window(id);
            verknuepfung_dialog_win_id = -1;
            if (r == 0) programm_hinweis_open("Schnellstart", "Die Schnellstartleiste ist voll.", "Mit Rechtsklick auf ein Symbol laesst sich", "eines entfernen.");
            else if (r > 0) schnellstart_speichern();
            wm_mark_dirty();
            return;
        }
        if (verknuepfung_ist_elf[gewaehlt]) {
            int elf_index = gewaehlt - PROG_ANZAHL;
            desktop_verknuepfung_hinzufuegen_elf(verknuepfung_elf_pfad[elf_index],
                                                 verknuepfung_eintraege[gewaehlt]);
        } else {
            desktop_verknuepfung_hinzufuegen(verknuepfung_eintraege[gewaehlt]);
        }
        wm_destroy_window(id);
        verknuepfung_dialog_win_id = -1;
        wm_mark_dirty();
        return;
    }
    if (wg_knopf_getroffen((int32_t)cw - 108, (int32_t)ch - 32, 100, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        verknuepfung_dialog_win_id = -1;
    }
}

void programm_schnellstart_dialog_open(void) {
    verknuepfung_schnell_anfrage = 1;
    programm_verknuepfung_dialog_open();
    verknuepfung_schnell_anfrage = 0;
}

void programm_verknuepfung_dialog_open(void) {
    if (verknuepfung_dialog_win_id >= 0) {
        wm_focus_window(verknuepfung_dialog_win_id);
        return;
    }
    verknuepfung_schnellstart = verknuepfung_schnell_anfrage;

    verknuepfung_anzahl = 0;
    for (int i = 0; i < PROG_ANZAHL; i++) {
        verknuepfung_eintraege[verknuepfung_anzahl] = prog_namen[i];
        verknuepfung_ist_elf[verknuepfung_anzahl] = 0;
        verknuepfung_anzahl++;
    }

    /* .ELF-Programme aus \Programme dazunehmen — dieselbe Verzeichnis-
     * Abfrage wie in der Software-Verwaltung (soft_liste_aufbauen()
     * weiter unten), hier eigenstaendig statt jene private Liste
     * wiederzuverwenden. */
    int dh = vfs_opendir("\\Programme");
    if (dh >= 0) {
        struct vfs_dirent eintrag;
        while (verknuepfung_anzahl < PROG_ANZAHL + VERKNUEPFUNG_MAX_ELF &&
               vfs_readdir(dh, &eintrag) == 0) {
            if (eintrag.attributes & 0x10) continue;   /* Unterordner ueberspringen */

            int elf_index = verknuepfung_anzahl - PROG_ANZAHL;
            int j = 0;
            while (eintrag.name[j] && j < (int)sizeof(verknuepfung_zeilen_text[0]) - 1) {
                verknuepfung_zeilen_text[verknuepfung_anzahl][j] = eintrag.name[j];
                j++;
            }
            verknuepfung_zeilen_text[verknuepfung_anzahl][j] = 0;
            /* ".ELF"-Endung fuer die Anzeige abschneiden — Windows
             * 95 zeigt bekannte Dateiendungen bei Verknuepfungen
             * ueblicherweise auch nicht. */
            if (j > 4) {
                char* endung = &verknuepfung_zeilen_text[verknuepfung_anzahl][j - 4];
                if (cmp_ohne_gross_lokal(endung, ".ELF") == 0 || cmp_ohne_gross_lokal(endung, ".EXE") == 0) endung[0] = 0;
            }
            verknuepfung_eintraege[verknuepfung_anzahl] = verknuepfung_zeilen_text[verknuepfung_anzahl];

            int p = 0;
            const char* praefix = "\\Programme\\";
            int k = 0; while (praefix[k]) verknuepfung_elf_pfad[elf_index][p++] = praefix[k++];
            k = 0; while (eintrag.name[k] && p < (int)sizeof(verknuepfung_elf_pfad[0]) - 1) {
                verknuepfung_elf_pfad[elf_index][p++] = eintrag.name[k++];
            }
            verknuepfung_elf_pfad[elf_index][p] = 0;

            verknuepfung_ist_elf[verknuepfung_anzahl] = 1;
            verknuepfung_anzahl++;
        }
        vfs_closedir(dh);
    }

    /* portable Programme nur fuer den aktuellen Benutzer (mit Marke) */
    {
        char ben[VFS_MAX_PATH];
        int dh2 = programm_portable_benutzerordner(ben, sizeof ben) ? vfs_opendir(ben) : -1;
        if (dh2 >= 0) {
            struct vfs_dirent e2; int n2 = 0;
            while (n2 < 16 && verknuepfung_anzahl < PROG_ANZAHL + VERKNUEPFUNG_MAX_ELF && vfs_readdir(dh2, &e2) == 0) {
                if (e2.attributes & 0x10) continue;
                int nl = (int)strlen(e2.name);
                if (nl < 5 || (cmp_ohne_gross_lokal(e2.name + nl - 4, ".ELF") != 0 && cmp_ohne_gross_lokal(e2.name + nl - 4, ".EXE") != 0)) continue;
                int elf_index = verknuepfung_anzahl - PROG_ANZAHL;
                char* z = verknuepfung_zeilen_text[verknuepfung_anzahl];
                int j = 0; const char* marke = " (Be)";
                while (j < nl - 4 && j < 30 - 5) { z[j] = e2.name[j]; j++; }
                for (int q = 0; marke[q]; q++) z[j++] = marke[q];
                z[j] = 0;
                verknuepfung_eintraege[verknuepfung_anzahl] = z;
                int p = 0;
                for (int k = 0; ben[k] && p < 250; k++) verknuepfung_elf_pfad[elf_index][p++] = ben[k];
                verknuepfung_elf_pfad[elf_index][p++] = '\\';
                for (int k = 0; e2.name[k] && p < (int)sizeof(verknuepfung_elf_pfad[0]) - 1; k++) verknuepfung_elf_pfad[elf_index][p++] = e2.name[k];
                verknuepfung_elf_pfad[elf_index][p] = 0;
                verknuepfung_ist_elf[verknuepfung_anzahl] = 1;
                verknuepfung_anzahl++; n2++;
            }
            vfs_closedir(dh2);
        }
    }

    /* installierte Programme (mit Marke) */
    {
        static paket_prog pp[PAKET_MAX];
        int np = paket_programme(pp, PAKET_MAX);
        for (int i = 0; i < np && verknuepfung_anzahl < PROG_ANZAHL + VERKNUEPFUNG_MAX_ELF; i++) {
            int elf_index = verknuepfung_anzahl - PROG_ANZAHL;
            char* z = verknuepfung_zeilen_text[verknuepfung_anzahl];
            int j = 0;
            const char* marke = pp[i].bereich ? PAKET_MARKE_B : PAKET_MARKE;
            int maxn = 30 - (int)strlen(marke);
            while (pp[i].titel[j] && j < maxn) { z[j] = pp[i].titel[j]; j++; }
            for (int q = 0; marke[q]; q++) z[j++] = marke[q];
            z[j] = 0;
            verknuepfung_eintraege[verknuepfung_anzahl] = z;
            int p = 0; while (pp[i].pfad[p] && p < (int)sizeof(verknuepfung_elf_pfad[0]) - 1) { verknuepfung_elf_pfad[elf_index][p] = pp[i].pfad[p]; p++; }
            verknuepfung_elf_pfad[elf_index][p] = 0;
            verknuepfung_ist_elf[verknuepfung_anzahl] = 1;
            verknuepfung_anzahl++;
        }
    }

    if (verknuepfung_schnellstart && verknuepfung_anzahl < PROG_ANZAHL + VERKNUEPFUNG_MAX_ELF) {
        verknuepfung_eintraege[verknuepfung_anzahl] = "Desktop anzeigen";
        verknuepfung_ist_elf[verknuepfung_anzahl] = 2;
        verknuepfung_anzahl++;
    }

    wg_liste_init(&verknuepfung_liste, verknuepfung_eintraege, verknuepfung_anzahl);

    verknuepfung_dialog_win_id = wm_create_window(verknuepfung_schnellstart ? "Schnellstartprogramm hinzufuegen" : "Neue Verknuepfung", 250, 100,
                                                  VERKNUEPFUNG_DIALOG_BREITE, VERKNUEPFUNG_DIALOG_HOEHE, 0);
    if (verknuepfung_dialog_win_id >= 0) {
        wm_set_paint_callback(verknuepfung_dialog_win_id, verknuepfung_dialog_paint);
        wm_set_event_callback(verknuepfung_dialog_win_id, verknuepfung_dialog_event);
    }
}

static void programme_paint(int id, uint32_t x, uint32_t y,
                            uint32_t w, uint32_t h) {
    (void)id;

    fb_fill_rect(x, y, w, h, 0x00C0C0C0);
    draw_text_at(x + 10, y + 8, "Programm waehlen:", 0x00000000, 0);

    for (int i = 0; i < PROG_ANZAHL; i++) {
        uint32_t iy = y + 30 + i * 26;

        wg_knopf((int32_t)(x + 10), (int32_t)iy, w - 20, 22, prog_namen[i], 0, 1);
    }
}

static void programme_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        programme_win_id = -1;
        return;
    }

    if (type != WM_EVENT_CLICK) return;

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox;
    int32_t ry = p2 - oy;

    for (int i = 0; i < PROG_ANZAHL; i++) {
        int32_t iy = 30 + i * 26;
        if (ry < iy || ry >= iy + 22) continue;
        if (rx < 10) continue;

        /* Fenster schliessen, dann das Programm starten */
        wm_destroy_window(id);
        programme_win_id = -1;
        programme_starten_index(i);
        return;
    }
}

/* ── Menueleiste fuer das Programme-Fenster ── */
#define PR_SCHLIESSEN 1
#define PR_UEBER      2

static struct wm_menubar programme_menu = {
    .menu_count = 2,
    .menus = {
        { .title = "Datei", .item_count = 1, .items = {
            { "Schliessen", PR_SCHLIESSEN, 1, 0 },
        }},
        { .title = "?", .item_count = 1, .items = {
            { "Ueber Win95OS", PR_UEBER, 1, 0 },
        }}
    }
};

static void programme_menu_click(int win_id, int item_id) {
    if (item_id == PR_SCHLIESSEN) {
        wm_destroy_window(win_id);
        programme_win_id = -1;
    } else if (item_id == PR_UEBER) {
        programm_about_open();
    }
}

void programm_programme_open(void) {
    if (programme_win_id >= 0) {
        wm_focus_window(programme_win_id);
        return;
    }

    /* Hoehe fuer 11 Eintraege (war urspruenglich fuer 5 kalkuliert:
     * 30 + 5*26=160 Inhalt, 228 Fenster, also 68px Rahmen/Menue-
     * Zuschlag) — mit den neuen Systemwerkzeugen dazugekommen jetzt
     * 30 + 11*26=316 Inhalt, entsprechend 316+68=384 Fenster. */
    programme_win_id = wm_create_window("Programme", 200, 100, 260, 384, 0);
    if (programme_win_id >= 0) {
        wm_set_menubar(programme_win_id, &programme_menu,
                       programme_menu_click);
        wm_set_paint_callback(programme_win_id, programme_paint);
        wm_set_event_callback(programme_win_id, programme_event);
    }
}

/* ═══════════════════════════════════════════
 * AUSFUEHREN — Dialog mit Eingabefeld
 *
 * Bisher rief "Ausfuehren..." nur die Eingabeaufforderung auf.
 * Jetzt gibt es das, was der Name verspricht: ein Feld, in das
 * man einen Programmnamen tippt.
 *
 * Nutzt zugleich das Textfeld aus widgets.c — damit ist es das
 * erste Programm, das die neuen Bausteine einsetzt.
 * ═══════════════════════════════════════════ */

static int ausfuehren_win_id = -1;
WM_ID_REG(ausfuehren_win_id)
static struct wg_textfeld ausfuehren_feld;
static char ausfuehren_meldung[200];
/* Verlauf: die letzten Eingaben (neueste zuerst); Pfeil hoch/runter blaettert, die letzte steht beim Oeffnen markiert im Feld */
#define AUSF_VERLAUF 10
static char ausf_verlauf[AUSF_VERLAUF][128];
static int ausf_verlauf_n, ausf_verlauf_pos = -1;

#include "ausfuehren.h"
#include "dialog.h"

static void ausf_verlauf_merken(const char* t) {
    int dup = -1;
    for (int i = 0; i < ausf_verlauf_n; i++) if (strcmp(ausf_verlauf[i], t) == 0) { dup = i; break; }
    int bis = dup >= 0 ? dup : (ausf_verlauf_n < AUSF_VERLAUF ? ausf_verlauf_n++ : AUSF_VERLAUF - 1);
    for (int i = bis; i > 0; i--) memcpy(ausf_verlauf[i], ausf_verlauf[i - 1], 128);
    int k = 0; for (; t[k] && k < 127; k++) ausf_verlauf[0][k] = t[k]; ausf_verlauf[0][k] = 0;
}
static void ausf_meldung(const char* a, const char* b) {
    int p = 0;
    for (const char* q = tr(a); *q && p < 198; q++) ausfuehren_meldung[p++] = *q;
    if (b) for (const char* q = b; *q && p < 198; q++) ausfuehren_meldung[p++] = *q;
    ausfuehren_meldung[p] = 0;
}
static void ausf_schliessen(int id) { wm_destroy_window(id); ausfuehren_win_id = -1; }

static void ausfuehren_starten(int win_id) {
    if (ausfuehren_feld.laenge == 0) return;
    char gef[260]; int art = 0;
    int r = ausfuehren_befehl(ausfuehren_feld.text, 0, &art, gef, sizeof gef);
    if (r >= 0) { ausf_verlauf_merken(ausfuehren_feld.text); ausf_schliessen(win_id); return; }
    switch (r) {
        case AUSF_NICHT_GEFUNDEN: ausf_meldung("Nicht gefunden (gesucht auf allen Laufwerken).", 0); break;
        case ELF_ERR_ABGESICHERT: ausf_meldung("Nicht verfuegbar: Abgesicherter/Offline-Modus.", 0); break;
        case ELF_ERR_RICHTLINIE:  ausf_meldung("Durch eine Richtlinie gesperrt.", 0); break;
        default:                  ausf_meldung(elf_fehlertext(r), 0); break;
    }
    wm_mark_dirty();
}

/* Geometrie (Client-Koordinaten), fuer Zeichnen und Klicks gleich */
#define AUSF_FELD_X 80
#define AUSF_FELD_Y 52
#define AUSF_KNOPF_Y 100
#define AUSF_KNOPF_W 96
static int32_t ausf_knopf_x(uint32_t cw, int i) { return (int32_t)cw - 12 - (3 - i) * (AUSF_KNOPF_W + 6) + 6; }

static void ausf_durchsuchen_fertig(int ok, const char* pfad) {
    if (!ok || !pfad || !pfad[0] || ausfuehren_win_id < 0) return;
    char t[128]; int p = 0, leer = 0;
    for (const char* q = pfad; *q; q++) if (*q == ' ') leer = 1;
    if (leer) t[p++] = '"';
    for (const char* q = pfad; *q && p < 125; q++) t[p++] = *q;
    if (leer) t[p++] = '"';
    t[p] = 0;
    wg_textfeld_init(&ausfuehren_feld, t);
    ausfuehren_feld.aktiv = 1;
    ausfuehren_meldung[0] = 0;
    wm_focus_window(ausfuehren_win_id);
    wm_mark_dirty();
}

static void ausfuehren_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text(x + 12, y + 10, "Geben Sie den Namen eines Programms, Ordners,", 0);
    wg_text(x + 12, y + 24, "Dokuments oder einer Internetadresse ein.", 0);
    wg_text(x + 12, y + AUSF_FELD_Y + 4, "Oeffnen:", 0);
    wg_textfeld_zeichnen(&ausfuehren_feld, x + AUSF_FELD_X, y + AUSF_FELD_Y, w - AUSF_FELD_X - 12);
    if (ausfuehren_meldung[0]) wg_text(x + 12, y + 78, ausfuehren_meldung, 0);
    wg_knopf(x + ausf_knopf_x(w, 0), y + AUSF_KNOPF_Y, AUSF_KNOPF_W, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + ausf_knopf_x(w, 1), y + AUSF_KNOPF_Y, AUSF_KNOPF_W, WG_KNOPF_H, "Abbrechen", 0, 1);
    wg_knopf(x + ausf_knopf_x(w, 2), y + AUSF_KNOPF_Y, AUSF_KNOPF_W, WG_KNOPF_H, "Durchsuchen...", 0, 1);
}

static void ausfuehren_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { ausf_schliessen(id); return; }

    if (type == WM_EVENT_KEY) {
        char c = (char)p1;
        if (c == 27) { ausf_schliessen(id); return; }   /* Esc */
        if ((c == (char)KEY_CODE_HOCH || c == (char)KEY_CODE_RUNTER) && ausf_verlauf_n > 0) {
            if (c == (char)KEY_CODE_HOCH) { if (ausf_verlauf_pos < ausf_verlauf_n - 1) ausf_verlauf_pos++; }
            else if (ausf_verlauf_pos > 0) ausf_verlauf_pos--;
            if (ausf_verlauf_pos < 0) ausf_verlauf_pos = 0;
            wg_textfeld_init(&ausfuehren_feld, ausf_verlauf[ausf_verlauf_pos]);
            ausfuehren_feld.aktiv = 1;
            wm_mark_dirty();
            return;
        }
        int r = wg_textfeld_taste(&ausfuehren_feld, c);
        if (r == 2) ausfuehren_starten(id);
        else if (r == 1) { ausfuehren_meldung[0] = 0; wm_mark_dirty(); }
        return;
    }

    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);

    if (wg_textfeld_getroffen(AUSF_FELD_X, AUSF_FELD_Y, cw - AUSF_FELD_X - 12, rx, ry)) { ausfuehren_feld.aktiv = 1; wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(ausf_knopf_x(cw, 0), AUSF_KNOPF_Y, AUSF_KNOPF_W, WG_KNOPF_H, rx, ry)) { ausfuehren_starten(id); return; }
    if (wg_knopf_getroffen(ausf_knopf_x(cw, 1), AUSF_KNOPF_Y, AUSF_KNOPF_W, WG_KNOPF_H, rx, ry)) { ausf_schliessen(id); return; }
    if (wg_knopf_getroffen(ausf_knopf_x(cw, 2), AUSF_KNOPF_Y, AUSF_KNOPF_W, WG_KNOPF_H, rx, ry)) { dialog_datei_oeffnen("", ausf_durchsuchen_fertig); return; }
}

void programm_ausfuehren_open(void) {
    if (!richtlinie_erlaubt(RL_KEIN_AUSFUEHREN)) return;
    if (ausfuehren_win_id >= 0) { wm_focus_window(ausfuehren_win_id); return; }

    wg_textfeld_init(&ausfuehren_feld, ausf_verlauf_n ? ausf_verlauf[0] : "");
    ausfuehren_feld.aktiv = 1;      /* gleich tippbereit */
    if (ausfuehren_feld.laenge) wg_textfeld_markieren(&ausfuehren_feld, 0, ausfuehren_feld.laenge);   /* Tippen ersetzt den alten Text */
    ausfuehren_meldung[0] = 0;
    ausf_verlauf_pos = 0;

    /* unten links ueber der Taskleiste, wie unter Windows */
    uint32_t ww = 420, wh = 168;
    int32_t wy = (int32_t)fb_get_height() - 28 - (int32_t)wh - 8;
    ausfuehren_win_id = wm_create_window("Ausfuehren", 8, wy > 0 ? wy : 0, ww, wh, 0);
    if (ausfuehren_win_id >= 0) {
        wm_set_paint_callback(ausfuehren_win_id, ausfuehren_paint);
        wm_set_event_callback(ausfuehren_win_id, ausfuehren_event);
    }
}

/*
 * Programm suchen und starten.
 *
 * Sucht erst im Wurzelverzeichnis, dann in \Programme — dieselbe
 * Reihenfolge wie der Befehl "run" in der Eingabeaufforderung.
 */
int programm_run_elf_suchen(const char* name) {
    if (!name || !name[0]) return -1;

    char pfad[260];
    int p = 0;

    /* 1. Versuch: Wurzelverzeichnis */
    pfad[p++] = '\\';
    for (int i = 0; name[i] && p < 258; i++) pfad[p++] = name[i];
    pfad[p] = 0;

    if (vfs_exists(pfad)) {
        return programm_run_elf(pfad);
    }

    /* 1b. Versuch: installiertes Programm (Anzeigename, mit/ohne Marke, oder Dateiname) */
    if (paket_name_start(name, pfad, sizeof pfad)) {
        return programm_run_elf(pfad);
    }

    /* 2. Versuch: \Programme */
    const char* ordner = "\\Programme\\";
    p = 0;
    while (ordner[p]) { pfad[p] = ordner[p]; p++; }
    for (int i = 0; name[i] && p < 258; i++) pfad[p++] = name[i];
    pfad[p] = 0;

    if (!vfs_exists(pfad)) {
        /* 3. Versuch: portable Programme des aktuellen Benutzers */
        const char* wer = konten_aktueller_benutzer();
        if (!wer || !wer[0]) return -1;
        char pf2[300]; profil_ordner_pfad(wer, pf2, sizeof pf2);
        int l = (int)strlen(pf2); const char* t = "Programme(Be)\\";
        for (int k = 0; t[k] && l < 270; k++) pf2[l++] = t[k];
        for (int i = 0; name[i] && l < 298; i++) pf2[l++] = name[i];
        pf2[l] = 0;
        if (!vfs_exists(pf2)) return -1;
        return programm_run_elf(pf2);
    }

    return programm_run_elf(pfad);
}

/* ═══════════════════════════════════════════
 * GERAETE-MANAGER
 *
 * Zeigt, worauf das System gerade laeuft — echte Hardware oder
 * welche Virtualisierung. Der Grossteil der Angaben lag schon
 * vor, nur der Prozessor kam ueber CPUID dazu.
 * ═══════════════════════════════════════════ */

#include "cpuid.h"
#include "display.h"
#include "rtc.h"
#include "mouse.h"
#include "cursor.h"
#include "keyboard.h"
#include "treiber.h"
#include "haenger.h"
#include "treiber_laden.h"
#include "manifest.h"
#include "update.h"
#include "update_signatur.h"
#include "usbcfg.h"
#include "tastcfg.h"
#include "osk.h"
#include "skalierung.h"
#include "symbole.h"
#include "wiederherstellung.h"
#include "update_quelle.h"
#include "scandisk.h"
#include "defrag.h"
#include "display.h"
#include "ata.h"
#include "blockdev.h"
#include "sermouse.h"
#include "acpi.h"
#include "pmm.h"
#include "netdev.h"
#include "ip.h"
#include "dhcp.h"
#include "eth.h"
#include "http.h"
#include "netzwerkordner.h"
#include "netzlw.h"
#include "akku.h"
#include "deckel.h"
#include "smp.h"
#include "audio.h"
#include "hda.h"
#include "wav.h"

static int geraete_win_id = -1;
WM_ID_REG(geraete_win_id)
static int32_t geraete_schalter_y = -1;   /* Y-Position der "Eigene
    * Treiber beim naechsten Start laden"-Zeile, von geraete_paint()
    * gemerkt — geraete_event() braucht sie fuer die Klick-Erkennung. */

static int geraete_scroll = 0;       /* Pixel */
static int geraete_details = 0;      /* Ansicht > Details: Haenger-Diagnose (technisch, standardmaessig verborgen) */
static int geraete_gesamt = 0;       /* Gesamthoehe des Inhalts in Pixeln */
static int32_t geraete_client_h = 0, geraete_client_w = 0;
static int32_t gm_top = 0, gm_bot = 0;

/* Wie wg_text, aber nur wenn die Zeile ganz im sichtbaren Bereich liegt. */
static void gm_text(int32_t x, int32_t ty, const char* t, int grau) {
    if (ty < gm_top || ty + 14 > gm_bot) return;
    wg_text(x, ty, t, grau);
}

static void geraete_paint(int id, uint32_t x, uint32_t y,
                          uint32_t w, uint32_t h) {
    (void)id;

    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    /* Scrollbar: die ganze Seite ist eine lange Spalte; sichtbar ist nur das Fenster h hoch.
     * gm_text() zeichnet nur Zeilen, die ganz im sichtbaren Bereich liegen. */
    gm_top = (int32_t)y; gm_bot = (int32_t)(y + h);
    geraete_client_h = (int32_t)h; geraete_client_w = (int32_t)w;
    if (geraete_scroll < 0) geraete_scroll = 0;
    w -= WG_ROLLBALKEN_B;   /* rechts Platz fuer die Leiste */

    uint32_t zeile = 14;
    uint32_t ty = (uint32_t)((int32_t)y - geraete_scroll);
    char buf[80];
    int pos;

    /* ─── Prozessor ─── */
    gm_text(x, ty, "Prozessor", 0);
    ty += zeile;

    const char* modell = cpuid_modell();
    if (modell[0]) {
        pos = text_an(buf, 0, "  ", sizeof(buf));
        text_an(buf, pos, modell, sizeof(buf));
        gm_text(x, ty, buf, 0);
    } else {
        pos = text_an(buf, 0, "  ", sizeof(buf));
        text_an(buf, pos, cpuid_hersteller(), sizeof(buf));
        gm_text(x, ty, buf, 0);
    }
    ty += zeile;

    pos = text_an(buf, 0, "  x86-64 Long Mode, ", sizeof(buf));
    pos = zahl_an(buf, pos, cpuid_kerne(), sizeof(buf));
    text_an(buf, pos, " logische Prozessoren", sizeof(buf));
    gm_text(x, ty, buf, 1);
    ty += zeile;

    if (cpuid_features()[0]) {
        pos = text_an(buf, 0, "  ", sizeof(buf));
        text_an(buf, pos, cpuid_features(), sizeof(buf));
        gm_text(x, ty, buf, 1);
        ty += zeile;
    }
    ty += 8;

    /* ─── Umgebung ─── */
    gm_text(x, ty, "Umgebung", 0);
    ty += zeile;

    pos = text_an(buf, 0, "  ", sizeof(buf));
    text_an(buf, pos, cpuid_umgebung_text(), sizeof(buf));
    gm_text(x, ty, buf, 0);
    ty += zeile;

    if (cpuid_hypervisor_kennung()[0]) {
        pos = text_an(buf, 0, "  Kennung: ", sizeof(buf));
        text_an(buf, pos, cpuid_hypervisor_kennung(), sizeof(buf));
        gm_text(x, ty, buf, 1);
        ty += zeile;
    }

    /* ACPI-Herstellerkennung — auf echter Hardware steht hier
     * der Board-Hersteller, in einer VM deren Name. */
    if (acpi_oem_id()[0]) {
        pos = text_an(buf, 0, "  ACPI-Hersteller: ", sizeof(buf));
        text_an(buf, pos, acpi_oem_id(), sizeof(buf));
        gm_text(x, ty, buf, 1);
        ty += zeile;
    }
    ty += 8;

    /* ─── Laufwerke (Kapazitaet/Speicherplatz — steht nicht im
     * Treiberverzeichnis, deshalb weiterhin ein eigener Block statt
     * Teil der Kategorie-Liste unten) ─── */
    gm_text(x, ty, "Laufwerke (Kapazitaet)", 0);
    ty += zeile;

    int laufwerke_anzahl = blockdev_anzahl();
    if (laufwerke_anzahl == 0) {
        gm_text(x, ty, "  Kein Laufwerk erkannt", 1);
        ty += zeile;
    } else {
        for (int i = 0; i < laufwerke_anzahl; i++) {
            const struct blockdev* b = blockdev_get(i);
            if (!b) continue;

            /* Name links, auf feste Breite aufgefuellt — dieselbe
             * Spaltenoptik wie bei der Geraeteliste weiter unten. */
            pos = text_an(buf, 0, "  ", sizeof(buf));
            pos = text_an(buf, pos, b->name, sizeof(buf));
            while (pos < 12 && pos < (int)sizeof(buf) - 1) buf[pos++] = ' ';
            buf[pos] = 0;

            /* Groesse in MB oder GB, je nachdem was passender ist —
             * (Sektoren * Sektorgroesse) / 1024 / 1024. */
            uint64_t bytes_gesamt = b->sectors * (uint64_t)b->sector_size;
            uint64_t mb = bytes_gesamt / (1024 * 1024);
            if (mb >= 10240) {
                pos = zahl_an(buf, pos, (uint32_t)(mb / 1024), sizeof(buf));
                pos = text_an(buf, pos, " GB", sizeof(buf));
            } else {
                pos = zahl_an(buf, pos, (uint32_t)mb, sizeof(buf));
                pos = text_an(buf, pos, " MB", sizeof(buf));
            }
            {   /* C: kann FAT32 oder exFAT sein */
                const char* cfs = vfs_laufwerk_dateisystem('C');
                text_an(buf, pos, !(vfs_laufwerk_beschreibbar('C') && i == 0) ? ""
                                  : (cfs && cfs[0] == 'e') ? ", exFAT schreibbar" : ", FAT32 schreibbar", sizeof(buf));
            }
            gm_text(x, ty, buf, 0);
            ty += zeile;
        }
    }

    pos = text_an(buf, 0, "  Arbeitsspeicher: ", sizeof(buf));
    pos = zahl_an(buf, pos, pmm_free_pages() * 4 / 1024, sizeof(buf));
    pos = text_an(buf, pos, " von ", sizeof(buf));
    pos = zahl_an(buf, pos, pmm_ram_pages() * 4 / 1024, sizeof(buf));
    text_an(buf, pos, " MB frei", sizeof(buf));
    gm_text(x, ty, buf, 1);
    ty += zeile + 8;

    /* ─── Geraete, nach Kategorie gruppiert (Windows-95-Stil) ───
     *
     * Vorher: eine flache Liste von TREIBERN ("rtl8139 v1.0 ...").
     * Jetzt: eine Liste von GERAETEN, nach Kategorie gruppiert, mit
     * Erkennungsstatus UND welcher Treiber sie bedient — genau das
     * Prinzip des echten Windows-95-Geraete-Managers (Kategorie ->
     * einzelne Geraete darunter), nur ohne aufklappbare Baumsymbole
     * (passt zum Rest dieses einfachen, direkt gezeichneten Fensters).
     *
     * Kategorien mit null Eintraegen werden uebersprungen — keine
     * leere Ueberschrift ohne Inhalt darunter. */
    pos = text_an(buf, 0, "Geraete (", sizeof(buf));
    pos = zahl_an(buf, pos, treiber_anzahl_laufend(), sizeof(buf));
    pos = text_an(buf, pos, " von ", sizeof(buf));
    pos = zahl_an(buf, pos, treiber_anzahl(), sizeof(buf));
    text_an(buf, pos, " erkannt/aktiv)", sizeof(buf));
    gm_text(x, ty, buf, 0);
    ty += zeile + 4;

    for (int cat = 0; cat < TK_ANZAHL; cat++) {
        int hat_eintrag = 0;
        for (int i = 0; i < treiber_anzahl(); i++) {
            if (treiber_kategorie_von(i) == (enum treiber_kategorie)cat) { hat_eintrag = 1; break; }
        }
        if (!hat_eintrag) continue;

        gm_text(x, ty, treiber_kategorie_text((enum treiber_kategorie)cat), 0);
        ty += zeile;

        for (int i = 0; i < treiber_anzahl(); i++) {
            if (treiber_kategorie_von(i) != (enum treiber_kategorie)cat) continue;
            enum treiber_status st = treiber_status_von(i);

            /* Rechts: Status + welcher Treiber das Geraet bedient. */
            char rechts[40];
            int rp = text_an(rechts, 0, treiber_status_text(st), sizeof(rechts));
            if (st != TR_KEIN_TREIBER) {
                rp = text_an(rechts, rp, " (", sizeof(rechts));
                rp = text_an(rechts, rp, treiber_name(i), sizeof(rechts));
                rp = text_an(rechts, rp, " v", sizeof(rechts));
                rp = text_an(rechts, rp, treiber_version(i), sizeof(rechts));
                text_an(rechts, rp, ")", sizeof(rechts));
            }
            int rechts_len = 0;
            while (rechts[rechts_len]) rechts_len++;

            /* Geraetebeschreibung links (info-Feld), auf feste Breite aufgefuellt,
             * aber nie breiter, als neben dem rechten Text Platz ist (sonst ueberlagern
             * sich beide Texte). */
            int max_spalten = ((int)w - 8 - rechts_len * FONT_WIDTH) / FONT_WIDTH - 3;
            if (max_spalten > (int)sizeof(buf) - 1) max_spalten = (int)sizeof(buf) - 1;
            pos = text_an(buf, 0, "  ", sizeof(buf));
            pos = text_an(buf, pos, treiber_info(i), sizeof(buf));
            if (pos > max_spalten) pos = max_spalten;
            while (pos < 42 && pos < max_spalten) buf[pos++] = ' ';
            buf[pos] = 0;

            /* Nicht aktive/nicht gefundene Geraete grau — kein
             * Fehler, nur eine Feststellung (siehe treiber.h). */
            gm_text(x, ty, buf, (st != TR_LAEUFT));
            gm_text(x + (int32_t)w - 8 - rechts_len * FONT_WIDTH, ty,
                    rechts, (st != TR_LAEUFT));

            ty += zeile;
        }
        ty += 2;   /* etwas Luft zwischen Kategorien, aber knapp — siehe
                    * Hoehen-Kommentar bei wm_create_window() unten:
                    * kein Scrolling in diesem Fenstertyp, die Liste
                    * muss so kompakt wie moeglich bleiben. */
    }

    /* ─── Eigene Treiber (Phase 8.6, C:\TREIBER) ───
     * Bewusst als Klick-Zeile statt eines eigenen Widget-Typs — passt
     * zum Rest dieses einfachen, direkt gezeichneten Fensters. Siehe
     * PHASE8_6_PLAN.md Abschnitt 7: der Schalter gilt NUR fuer den
     * naechsten einzelnen Boot-Vorgang, deshalb die deutliche
     * Formulierung statt eines schlichten "An/Aus". */
    ty += zeile + 8;
    gm_text(x, ty, "Eigene Treiber (C:\\TREIBER)", 0);
    ty += zeile;

    int eigene_treiber_geplant = treiber_eigene_fuer_naechsten_start_aktiv();
    geraete_schalter_y = (int32_t)(ty - y);   /* client-relativ, siehe
        * geraete_event() — dieselbe Umrechnung wie bei systst_event() */
    if ((int32_t)ty >= gm_top && (int32_t)ty + 14 <= gm_bot)
        wg_haekchen((int32_t)x + 16, (int32_t)ty, eigene_treiber_geplant
                    ? "Beim naechsten Start laden (nur dieser eine Start!)"
                    : "Beim naechsten Start laden", eigene_treiber_geplant, 1);
    ty += zeile;
    if (eigene_treiber_geplant) {
        gm_text(x, ty, "  Achtung: kein Speicherschutz - ein fehlerhafter",
                1);
        ty += zeile;
        gm_text(x, ty, "  eigener Treiber kann den Kernel zum Absturz bringen.",
                1);
        ty += zeile;
    }

    /* ─── Details >> (technisch, nur auf Wunsch) ─── */
    ty += 6;
    gm_text(x, ty, geraete_details ? "Details (Ansicht > Details ein/aus):" : "Details >>  (Ansicht > Details ein/aus)", 0);
    ty += zeile;
    if (geraete_details) {
        pos = text_an(buf, 0, "  Hauptschleife: ", sizeof(buf));
        pos = zahl_an(buf, pos, (uint32_t)haenger_anzahl(), sizeof(buf));
        text_an(buf, pos, " Stockung(en) ab 200 ms", sizeof(buf));
        gm_text(x, ty, buf, 1);
        ty += zeile;
        pos = text_an(buf, 0, "  Laengste: ", sizeof(buf));
        pos = zahl_an(buf, pos, haenger_max_ms(), sizeof(buf));
        pos = text_an(buf, pos, " ms  ", sizeof(buf));
        text_an(buf, pos, haenger_max_name(), sizeof(buf));
        gm_text(x, ty, buf, 1);
        ty += zeile;
        {
            unsigned dl = 0, ak = 0;
            if (haenger_profil(&dl, &ak)) {
                pos = text_an(buf, 0, "  Schleife: ", sizeof(buf));
                pos = zahl_an(buf, pos, dl, sizeof(buf));
                pos = text_an(buf, pos, " Durchlaeufe/s, ", sizeof(buf));
                pos = zahl_an(buf, pos, ak, sizeof(buf));
                text_an(buf, pos, " % davon in Arbeit (groesste Posten, us je s):", sizeof(buf));
                gm_text(x, ty, buf, 1);
                ty += zeile;
                const char* pn; unsigned pu;
                for (int k = 0; haenger_profil_top(k, &pn, &pu); k++) {
                    pos = text_an(buf, 0, "    ", sizeof(buf));
                    pos = zahl_an(buf, pos, pu, sizeof(buf));
                    pos = text_an(buf, pos, " us  ", sizeof(buf));
                    text_an(buf, pos, pn, sizeof(buf));
                    gm_text(x, ty, buf, 1);
                    ty += zeile;
                }
            }
        }
        for (int k = 0; k < haenger_ring_anzahl(); k++) {
            pos = text_an(buf, 0, "    ", sizeof(buf));
            pos = zahl_an(buf, pos, haenger_ring_ms(k), sizeof(buf));
            pos = text_an(buf, pos, " ms  ", sizeof(buf));
            text_an(buf, pos, haenger_ring_name(k), sizeof(buf));
            gm_text(x, ty, buf, 1);
            ty += zeile;
        }
    }

    /* Gesamthoehe merken, Leiste zeichnen. */
    geraete_gesamt = (int)((int32_t)ty - ((int32_t)y - geraete_scroll)) + 8;
    {
        int max = geraete_gesamt - (int)h;
        if (max < 0) max = 0;
        if (geraete_scroll > max) { geraete_scroll = max; wm_mark_dirty(); }
        wg_rollbalken_zeichnen((int32_t)(x + w), (int32_t)y, h, geraete_gesamt, (int)h, geraete_scroll);
    }
}

static void geraete_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        geraete_win_id = -1;
        return;
    }

    if (type == WM_EVENT_SCROLL) {
        geraete_scroll += p1 * 28;
        if (geraete_scroll < 0) geraete_scroll = 0;
        wm_mark_dirty();
        return;
    }
    if (type == WM_EVENT_CLICK) {
        int32_t sox, soy; wm_client_offset(id, &sox, &soy);
        int pos = geraete_scroll, versatz;
        if (wg_rollbalken_klick(geraete_client_w - WG_ROLLBALKEN_B, 0, (uint32_t)geraete_client_h,
                                geraete_gesamt, (int)geraete_client_h, 28, &pos, &versatz,
                                p1 - sox, p2 - soy)) {
            geraete_scroll = pos < 0 ? 0 : pos;
            wm_mark_dirty();
            return;
        }
    }

    if (type == WM_EVENT_CLICK && geraete_schalter_y >= 0) {
        /* Dieselbe Umrechnung wie in systst_event() — p1/p2 sind
         * fenster-relativ, wm_client_offset() liefert den Versatz
         * zum Client-Bereich, die Differenz ist client-relativ und
         * damit direkt vergleichbar mit dem in geraete_paint()
         * gemerkten geraete_schalter_y. */
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);
        int32_t local_y = p2 - oy;

        if (wg_haekchen_getroffen(16, geraete_schalter_y, treiber_eigene_fuer_naechsten_start_aktiv()
                ? "Beim naechsten Start laden (nur dieser eine Start!)" : "Beim naechsten Start laden", p1 - ox, local_y)) {
            if (treiber_eigene_fuer_naechsten_start_aktiv()) {
                treiber_eigene_fuer_naechsten_start_deaktivieren();
            } else {
                treiber_eigene_fuer_naechsten_start_aktivieren();
            }
            wm_mark_dirty();
        }
    }
}

/* ── Menueleiste ── */
#define GM_AKTUALISIEREN 1
#define GM_SCHLIESSEN    2
#define GM_DETAILS       3

static struct wm_menubar geraete_menu = {
    .menu_count = 2,
    .menus = {
        { .title = "Datei", .item_count = 1, .items = {
            { "Schliessen", GM_SCHLIESSEN, 1, 0 },
        }},
        { .title = "Ansicht", .item_count = 2, .items = {
            { "Aktualisieren", GM_AKTUALISIEREN, 1, 0 },
            { "Details ein/aus", GM_DETAILS, 1, 0 },
        }}
    }
};

static void geraete_menu_click(int win_id, int item_id) {
    if (item_id == GM_SCHLIESSEN) {
        wm_destroy_window(win_id);
        geraete_win_id = -1;
    } else if (item_id == GM_AKTUALISIEREN) {
        wm_mark_dirty();
    } else if (item_id == GM_DETAILS) {
        geraete_details = !geraete_details;
        wm_mark_dirty();
    }
}

void programm_geraete_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SYSTEMWERKZEUGE)) return;
    if (geraete_win_id >= 0) {
        wm_focus_window(geraete_win_id);
        return;
    }

    /* Hoehe an die gewachsene Treiberliste angepasst: Ursprünglich
     * fuer ~12 Treiber auf 560px kalkuliert (Inhalt ~474px) — mit
     * inzwischen 22 registrierten Treibern (xHCI, USB-HID, DMA, ACPI
     * usw. seit Phase 8a dazugekommen) braucht der Inhalt eher ~610px.
     * Auf 720px erhoeht, Y-Position leicht nach oben verschoben, damit
     * es bei 1024x768 weiterhin komplett auf den Bildschirm passt.
     * Nochmal auf 760px erhoeht fuer den neuen "Eigene Treiber"-
     * Bereich (Phase 8.6, bis zu 4 zusaetzliche Zeilen bei
     * eingeschaltetem Schalter).
     *
     * Hoehe grosszuegig erhoeht (760 -> 920): die neue, nach Kategorie
     * gruppierte Geraeteliste (siehe geraete_paint()) zeigt jetzt
     * ALLE ~28 registrierten Geraete statt nur der ersten 24 (siehe
     * TREIBER_MAX-Fix in treiber.h) UND mit Kategorie-Ueberschriften
     * dazwischen — entsprechend mehr Zeilen als vorher. Dieses
     * Fenster unterstuetzt KEIN Scrollen (wm.c bietet das fuer
     * direkt gezeichnete Fenster bisher nicht an) — bei sehr kleinen
     * Bildschirmaufloesungen oder vielen zusaetzlichen eigenen
     * Treibern (C:\TREIBER) kann der untere Rand daher abgeschnitten
     * wirken. War schon beim alten Wert (760 auf einem 768px hohen
     * 1024x768-Standardbildschirm) hauchduenn der Fall — kein neues
     * Problem, nur ein bestehendes, jetzt etwas deutlicheres. */
    geraete_win_id = wm_create_window("Geraete-Manager", 140, 10, 560, 700, 0);
    if (geraete_win_id >= 0) {
        wm_set_menubar(geraete_win_id, &geraete_menu, geraete_menu_click);
        wm_menubar_knoepfe(geraete_win_id, 1);
        wm_set_paint_callback(geraete_win_id, geraete_paint);
        wm_set_event_callback(geraete_win_id, geraete_event);
    }
}

/* ═══════════════════════════════════════════
 * SYSTEMPRUEFUNG (Phase 8.5)
 *
 * Vergleicht das Manifest (siehe manifest.h) gegen den tatsaechlichen
 * Zustand auf der Platte — reine Anzeige, KEINE Reparatur (siehe
 * PHASE8_5_PLAN.md Abschnitt 2/5: Reparatur kommt als eigener,
 * spaeterer Schritt mit expliziter Bestaetigung pro Datei).
 *
 * "Manifest neu erstellen" gibt es hier schon VOR dem eigentlichen
 * Installer (Phase 9, noch nicht gebaut) — der wuerde das normalerweise
 * einmalig beim ersten Setup tun (Plan Abschnitt 9, Schritt 7). Bis
 * dahin ist das hier der einzige Weg, ueberhaupt ein Manifest zu
 * bekommen, mit dem sich etwas pruefen liesse.
 * ═══════════════════════════════════════════ */

static int systpruef_win_id = -1;
WM_ID_REG(systpruef_win_id)
static struct manifest_pruefergebnis systpruef_ergebnisse[MANIFEST_MAX_EINTRAEGE];
static int systpruef_ergebnis_anzahl = 0;
/* "Zusaetzlich"-Dateien (Plan Abschnitt 5, Punkt 3) — informativ, kein
 * Fehler, deshalb bewusst eine getrennte Liste ohne Ankreuzkaestchen
 * statt in systpruef_ergebnisse/systpruef_angehakt mit eingemischt:
 * es gibt fuer diese Zeilen nichts zu "reparieren". */
static struct manifest_pruefergebnis systpruef_zusaetzlich[MANIFEST_MAX_EINTRAEGE];
static int systpruef_zusaetzlich_anzahl = 0;
static int systpruef_angehakt[MANIFEST_MAX_EINTRAEGE];   /* pro Ergebnis-Index,
    * NICHT pro angezeigter Zeile — siehe systpruef_paint() fuer die
    * Unterscheidung, wenn nicht alles auf den Bildschirm passt */
/* Fuer jede TATSAECHLICH angezeigte Zeile: welcher Ergebnis-Index und
 * bei welcher Y-Position (client-relativ, siehe geraete_schalter_y
 * fuer dasselbe Muster) — damit systpruef_event() Klicks der
 * richtigen Kontrollkaestchen-Zeile zuordnen kann. */
static struct wg_hakliste systpruef_liste;
/* -3 = noch nie geprueft, -2 = Manifest beschaedigt/manipuliert,
 * -1 = kein Manifest vorhanden, 0 = geprueft (siehe
 * systpruef_ergebnis_anzahl fuer das eigentliche Ergebnis) */
static int systpruef_status = -3;

/* Groesse eines struct manifest (siehe manifest.h — mehrere hundert
 * moegliche Eintraege) ist zu gross fuer den Stack, deshalb static
 * statt einer lokalen Variablen in den Funktionen unten. */
static struct manifest systpruef_puffer;

static void systpruef_jetzt_pruefen(void) {
    int r = manifest_laden(&systpruef_puffer);
    if (r == -1) { systpruef_status = -1; systpruef_ergebnis_anzahl = 0; return; }
    if (r == -2) { systpruef_status = -2; systpruef_ergebnis_anzahl = 0; return; }

    systpruef_ergebnis_anzahl = manifest_pruefen(&systpruef_puffer, systpruef_ergebnisse,
                                                 MANIFEST_MAX_EINTRAEGE);
    memset(systpruef_angehakt, 0, sizeof(systpruef_angehakt));

    /* Zusaetzliche (nicht im Manifest gelistete) Dateien — rein
     * informativ, siehe Plan Abschnitt 5, Punkt 3. Ein Fehlschlag hier
     * (z.B. ein zu tiefer Baum) ist kein Grund, die eigentliche
     * Pruefung oben als fehlgeschlagen zu behandeln — einfach nichts
     * anzeigen. */
    int z = manifest_zusaetzliche_suchen(&systpruef_puffer, "C:\\",
                                         systpruef_zusaetzlich, MANIFEST_MAX_EINTRAEGE);
    systpruef_zusaetzlich_anzahl = (z > 0) ? z : 0;

    systpruef_status = 0;
}

static void systpruef_manifest_neu_erstellen(void) {
    int n = manifest_erzeugen_aus_ordner(&systpruef_puffer, "C:\\");
    if (n < 0) {
        programm_hinweis_open("Systempruefung",
            "Fehler beim Erstellen des Manifests -", "vermutlich zu viele Dateien",
            "(mehr als 512) oder ein zu langer Pfad.");
        return;
    }
    if (manifest_speichern(&systpruef_puffer) != 0) {
        programm_hinweis_open("Systempruefung",
            "Manifest konnte nicht gespeichert", "werden.", "");
        return;
    }

    /* Gleich eine erste Sicherung anlegen — ohne die haette
     * "Reparieren" spaeter, im Ernstfall, buchstaeblich nichts zum
     * Wiederherstellen (siehe Plan Abschnitt 7 + Ruecksprache: jede
     * Sicherung ist die Reparaturquelle fuer kuenftige Ausfaelle). */
    manifest_sicherung_erstellen(&systpruef_puffer);

    systpruef_jetzt_pruefen();   /* sollte direkt danach 0 Abweichungen zeigen */
    wm_mark_dirty();
}

static void systpruef_sicherung_jetzt(void) {
    /* Sichert den AKTUELL GELADENEN Manifest-Stand — falls noch nie
     * geprueft wurde, erst laden. */
    if (systpruef_status == -3) {
        int r = manifest_laden(&systpruef_puffer);
        if (r != 0) {
            programm_hinweis_open("Systempruefung",
                "Kein gueltiges Manifest vorhanden -", "erst \"Manifest neu erstellen\"",
                "verwenden.");
            return;
        }
    }
    if (manifest_sicherung_erstellen(&systpruef_puffer) == 0) {
        programm_hinweis_open("Systempruefung",
            "Sicherung erfolgreich angelegt.", "", "");
    } else {
        programm_hinweis_open("Systempruefung",
            "Sicherung fehlgeschlagen (Schreibfehler", "oder Speicherplatz?).", "");
    }
}

static void systpruef_reparieren(void) {
    if (systpruef_status != 0 || systpruef_ergebnis_anzahl == 0) return;

    int versucht = 0, erfolgreich = 0;
    for (int i = 0; i < systpruef_ergebnis_anzahl; i++) {
        if (!systpruef_angehakt[i]) continue;
        versucht++;
        if (manifest_datei_wiederherstellen(systpruef_ergebnisse[i].pfad) == 0) {
            erfolgreich++;
        }
    }

    if (versucht == 0) {
        programm_hinweis_open("Systempruefung",
            "Keine Zeile angehakt - bitte erst", "die zu reparierenden Dateien",
            "ankreuzen.");
        return;
    }

    char z1[64];
    char zahl_e[8]; int zi = 0;
    {
        int w = erfolgreich; char rev[8]; int ri = 0;
        if (w == 0) rev[ri++] = '0';
        while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
        while (ri > 0) zahl_e[zi++] = rev[--ri];
        zahl_e[zi] = 0;
    }
    char zahl_v[8]; zi = 0;
    {
        int w = versucht; char rev[8]; int ri = 0;
        if (w == 0) rev[ri++] = '0';
        while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
        while (ri > 0) zahl_v[zi++] = rev[--ri];
        zahl_v[zi] = 0;
    }

    int p1 = text_an(z1, 0, zahl_e, sizeof(z1));
    p1 = text_an(z1, p1, " von ", sizeof(z1));
    p1 = text_an(z1, p1, zahl_v, sizeof(z1));
    p1 = text_an(z1, p1, " wiederhergestellt.", sizeof(z1));

    const char* zweite_zeile = (erfolgreich < versucht)
        ? "Fuer die restlichen war keine Sicherung vorhanden."
        : "";
    programm_hinweis_open("Systempruefung", z1, zweite_zeile, "");

    systpruef_jetzt_pruefen();
    wm_mark_dirty();
}

/* Rad, Klick und Ziehen fuer eine Haekchenliste. 1 = Ereignis gehoerte der Liste (neu zeichnen ist angestossen) */
static int hakliste_ereignis(struct wg_hakliste* l, int* gesetzt, int id, int type, int p1, int p2) {
    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    if (type == WM_EVENT_SCROLL) { wg_hakliste_rad(l, p1); wm_mark_dirty(); return 1; }
    if (type == WM_EVENT_CLICK) {
        if (wg_hakliste_klick(l, gesetzt, p1 - ox, p2 - oy) == -1) return 0;
        wm_mark_dirty();
        return 1;
    }
    if (type == WM_EVENT_MOVE && l->zieh) {
        if (!mouse_button_held(MOUSE_LEFT)) l->zieh = 0;
        else if (wg_hakliste_ziehen(l, p2 - oy)) wm_mark_dirty();
        return 1;
    }
    return 0;
}

static void alle_setzen(int* gesetzt, int n, int wert) {
    for (int i = 0; i < n; i++) gesetzt[i] = wert;
    wm_mark_dirty();
}

static const char* systpruef_zustand_text(enum manifest_zustand z) {
    switch (z) {
        case MANIFEST_FEHLT: return "FEHLT";
        case MANIFEST_VERAENDERT: return "VERAENDERT";
        case MANIFEST_ZUSAETZLICH: return "ZUSAETZLICH";
        default: return "?";
    }
}

static const char* systpruef_zustand_text(enum manifest_zustand z);
static void systpruef_zeilentext(int i, char* z, int max) {
    int p = text_an(z, 0, systpruef_zustand_text(systpruef_ergebnisse[i].zustand), (uint32_t)max);
    p = text_an(z, p, ": ", (uint32_t)max);
    text_an(z, p, systpruef_ergebnisse[i].pfad, (uint32_t)max);
}

static void systpruef_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    uint32_t zeile = 14;
    uint32_t ty = y;
    char buf[96];

    systpruef_liste.zeilen = 0;   /* Voreinstellung — nur der Abweichungs-Zweig
                                    * unten setzt es tatsaechlich auf > 0 */

    if (systpruef_status == -3) {
        wg_text(x, ty, "Noch nicht geprueft.", 0);
        ty += zeile * 2;
        wg_text(x, ty, "Ansicht > Jetzt pruefen, um zu beginnen.", 1);
        return;
    }
    if (systpruef_status == -1) {
        wg_text(x, ty, "Kein Manifest gefunden.", 1);
        ty += zeile * 2;
        wg_text(x, ty, "Ansicht > Manifest neu erstellen, um einen", 0);
        ty += zeile;
        wg_text(x, ty, "Soll-Zustand fuer kuenftige Pruefungen anzulegen.", 0);
        return;
    }
    if (systpruef_status == -2) {
        wg_text(x, ty, "Das Manifest selbst ist beschaedigt oder", 1);
        ty += zeile;
        wg_text(x, ty, "wurde veraendert (eigene Pruefsumme stimmt", 1);
        ty += zeile;
        wg_text(x, ty, "nicht) - eine Pruefung dagegen waere nicht", 1);
        ty += zeile;
        wg_text(x, ty, "verlaesslich. Das Manifest laesst sich", 1);
        ty += zeile;
        wg_text(x, ty, "neu erstellen.", 1);
        return;
    }

    if (systpruef_ergebnis_anzahl == 0) {
        wg_text(x, ty, "Alles in Ordnung - keine Abweichungen.", 0);
        ty += zeile;
        int pos = text_an(buf, 0, "Geprueft: ", sizeof(buf));
        text_an(buf, pos, "0 Abweichungen.", sizeof(buf));
        wg_text(x, ty, buf, 0);
        ty += zeile + 12;
        goto zusaetzlich_abschnitt;
    }

    /* Kopfzeile: Anzahl Abweichungen */
    {
        char zahl[16];
        int zi = 0;
        int wert = systpruef_ergebnis_anzahl;
        char rev[16]; int ri = 0;
        if (wert == 0) rev[ri++] = '0';
        while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
        while (ri > 0) zahl[zi++] = rev[--ri];
        zahl[zi] = 0;
        char zeile0[64];
        int p0 = text_an(zeile0, 0, zahl, sizeof(zeile0));
        p0 = text_an(zeile0, p0, " Abweichung(en) gefunden:", sizeof(zeile0));
        wg_text(x, ty, zeile0, 1);
    }
    ty += zeile + 4;

    /* Alle Abweichungen ankreuzbar; die Liste rollt */
    {
        int zeilen = systpruef_ergebnis_anzahl < 14 ? systpruef_ergebnis_anzahl : 14;
        wg_hakliste_zeichnen(&systpruef_liste, (int32_t)x, (int32_t)y, 0, (int)(ty - y), (int)w - 4, zeilen,
                             systpruef_ergebnis_anzahl, systpruef_angehakt, systpruef_zeilentext);
        ty += WG_HAKLISTE_H(zeilen);
    }
    ty += 8;

zusaetzlich_abschnitt:
    /* "Zusaetzlich"-Abschnitt (Plan Abschnitt 5, Punkt 3) — rein
     * informativ, deshalb ohne Kontrollkaestchen und getrennt von der
     * ankreuzbaren Abweichungsliste oben. */
    {
        char kopf[64];
        char zahl[16]; int zi = 0;
        int wert = systpruef_zusaetzlich_anzahl;
        char rev[16]; int ri = 0;
        if (wert == 0) rev[ri++] = '0';
        while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
        while (ri > 0) zahl[zi++] = rev[--ri];
        zahl[zi] = 0;
        int p = text_an(kopf, 0, zahl, sizeof(kopf));
        p = text_an(kopf, p, " zusaetzliche Datei(en) (nicht im", sizeof(kopf));
        wg_text(x, ty, kopf, 1);
        ty += zeile;
        wg_text(x, ty, "Manifest - informativ, kein Fehler):", 1);
        ty += zeile + 4;
    }

    if (systpruef_zusaetzlich_anzahl == 0) return;

    int max_zusatz_zeilen = (int)((590u - (ty - y)) / zeile);
    int zusatz_gezeigt = systpruef_zusaetzlich_anzahl;
    if (zusatz_gezeigt > max_zusatz_zeilen - 1) zusatz_gezeigt = max_zusatz_zeilen - 1;
    if (zusatz_gezeigt < 0) zusatz_gezeigt = 0;

    for (int i = 0; i < zusatz_gezeigt; i++) {
        wg_text(x, ty, systpruef_zusaetzlich[i].pfad, 1);
        ty += zeile;
    }
    if (zusatz_gezeigt < systpruef_zusaetzlich_anzahl) {
        char z[64];
        char zahl[16]; int zi = 0;
        int wert = systpruef_zusaetzlich_anzahl - zusatz_gezeigt;
        char rev[16]; int ri = 0;
        while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
        while (ri > 0) zahl[zi++] = rev[--ri];
        zahl[zi] = 0;
        int p = text_an(z, 0, "... und ", sizeof(z));
        p = text_an(z, p, zahl, sizeof(z));
        p = text_an(z, p, " weitere (Fenster zu klein)", sizeof(z));
        wg_text(x, ty, z, 1);
    }
}

#define SYSTPRUEF_SCHLIESSEN     1
#define SYSTPRUEF_JETZT_PRUEFEN  2
#define SYSTPRUEF_NEU_ERSTELLEN  3
#define SYSTPRUEF_SICHERN_JETZT  4
#define SYSTPRUEF_REPARIEREN     5
#define SYSTPRUEF_ALLE           6
#define SYSTPRUEF_KEINE          7

static struct wm_menubar systpruef_menu = {
    .menu_count = 2,
    .menus = {
        { .title = "Datei", .item_count = 1, .items = {
            { "Schliessen", SYSTPRUEF_SCHLIESSEN, 1, 0 },
        }},
        { .title = "Ansicht", .item_count = 6, .items = {
            { "Jetzt pruefen", SYSTPRUEF_JETZT_PRUEFEN, 1, 0 },
            { "Manifest neu erstellen", SYSTPRUEF_NEU_ERSTELLEN, 1, 0 },
            { "Sicherung jetzt erstellen", SYSTPRUEF_SICHERN_JETZT, 1, 0 },
            { "Angehakte reparieren", SYSTPRUEF_REPARIEREN, 1, 0 },
            { "Alle anhaken", SYSTPRUEF_ALLE, 1, 0 },
            { "Alle abhaken", SYSTPRUEF_KEINE, 1, 0 },
        }}
    }
};

static void systpruef_menu_click(int win_id, int item_id) {
    if (item_id == SYSTPRUEF_SCHLIESSEN) {
        wm_destroy_window(win_id);
        systpruef_win_id = -1;
    } else if (item_id == SYSTPRUEF_JETZT_PRUEFEN) {
        systpruef_jetzt_pruefen();
        wm_mark_dirty();
    } else if (item_id == SYSTPRUEF_NEU_ERSTELLEN) {
        systpruef_manifest_neu_erstellen();
    } else if (item_id == SYSTPRUEF_SICHERN_JETZT) {
        systpruef_sicherung_jetzt();
    } else if (item_id == SYSTPRUEF_REPARIEREN) {
        systpruef_reparieren();
    } else if (item_id == SYSTPRUEF_ALLE || item_id == SYSTPRUEF_KEINE) {
        if (systpruef_status == 0) alle_setzen(systpruef_angehakt, systpruef_ergebnis_anzahl, item_id == SYSTPRUEF_ALLE);
    }
}

static void systpruef_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        systpruef_win_id = -1;
        return;
    }

    if (systpruef_status == 0) hakliste_ereignis(&systpruef_liste, systpruef_angehakt, id, type, p1, p2);
}

void programm_systempruefung_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SYSTEMWERKZEUGE)) return;
    if (systpruef_win_id >= 0) {
        wm_focus_window(systpruef_win_id);
        return;
    }

    /* Hoehe von 500 auf 620 erhoeht fuer den neuen "Zusaetzlich"-
     * Abschnitt (Plan Abschnitt 5, Punkt 3) unterhalb der
     * Abweichungsliste. */
    systpruef_win_id = wm_create_window("Systempruefung", 160, 30, 480, 620, 0);
    if (systpruef_win_id >= 0) {
        wm_set_menubar(systpruef_win_id, &systpruef_menu, systpruef_menu_click);
        wm_menubar_knoepfe(systpruef_win_id, 1);
        wm_set_paint_callback(systpruef_win_id, systpruef_paint);
        wm_set_event_callback(systpruef_win_id, systpruef_event);
    }
}

/* ═══════════════════════════════════════════
 * UPDATE (Phase 8.5, Abschnitt 6+8)
 *
 * Sucht bei der konfigurierten Quelle (aktuell nur "lokaler Ordner",
 * siehe update_quelle.h — Netzwerk folgt erst nach Phase 8b) nach
 * neueren Komponenten, zeigt sie ANKREUZBAR an (genau wie die
 * Reparatur bei der Systempruefung — kein einzelner "Alles
 * aktualisieren"-Knopf) und wendet nur die ausgewaehlten an.
 *
 * "Update einspielen" macht NIE etwas automatisch — siehe Plan
 * Abschnitt 2: erst die Aenderungsliste zeigen, dann explizit
 * bestaetigen (hier: ankreuzen + Menuepunkt waehlen).
 * ═══════════════════════════════════════════ */

static int update_win_id = -1;
WM_ID_REG(update_win_id)
static struct manifest update_system_manifest;   /* static: zu gross fuer den Stack */
static struct manifest update_quellen_manifest;
static struct update_quelle update_aktive_quelle;
static struct update_eintrag update_ergebnisse[MANIFEST_MAX_EINTRAEGE];
static int update_ergebnis_anzahl = 0;
static int update_angehakt[MANIFEST_MAX_EINTRAEGE];
static struct wg_hakliste update_liste;
/* -4 = Updates deaktiviert (siehe updates_deaktiviert, update.h),
 * -3 = noch nicht gesucht, -1 = keine Quelle eingerichtet,
 * -2 = Quelle eingerichtet, aber kein gueltiges Update-Manifest dort
 * gefunden, 0 = gesucht (siehe update_ergebnis_anzahl) */
static int update_status = -3;
static struct update_signatur update_sig;   /* Ergebnis der Signaturpruefung (update_signatur.h) */
static int update_details_offen = 0;
static int32_t update_details_y = -1;

static void update_jetzt_suchen_innen(void);
static void update_jetzt_suchen(void) { wm_warten_beginn(); update_jetzt_suchen_innen(); wm_warten_ende(); }
static void update_jetzt_suchen_innen(void) {
    update_sig.zustand = USIG_FEHLT; update_sig.anzahl = 0; update_details_y = -1;
    struct update_einstellungen e;
    update_einstellungen_laden(&e);

    /* "Der Nutzer hat das letzte Wort, immer" — dieser Schalter
     * blockiert JEDE Suche, nicht nur die automatische (siehe
     * update.h). Zuerst geprueft, noch vor der Quelle-Pruefung
     * darunter — deaktiviert heisst deaktiviert, unabhaengig davon,
     * ob ueberhaupt eine Quelle eingerichtet waere. */
    if (e.updates_deaktiviert) {
        update_status = -4;
        return;
    }

    /* Je nach eingerichteter Quelle-Art — siehe update.h. Beide
     * liefern dasselbe struct update_quelle, der Rest dieser
     * Funktion (Manifest laden, vergleichen) bleibt fuer beide
     * unveraendert, genau wie in update_quelle.h beschrieben. */
    const char* adresse;
    int quelle_ok = update_quelle_wirksam(&e, &adresse)
        ? (update_quelle_netzwerk_einrichten(&update_aktive_quelle, adresse) == 0)
        : (update_quelle_lokal_einrichten(&update_aktive_quelle, adresse) == 0);

    if (!quelle_ok) {
        update_status = -1;   /* Ordner existiert nicht (mehr) / URL ungueltig — genauso
                               * behandeln wie "nicht eingerichtet",
                               * die Meldung unten deckt beides ab */
        return;
    }

    if (update_aktive_quelle.manifest_laden(update_aktive_quelle.kontext, &update_quellen_manifest) != 0) {
        update_status = -2;
        return;
    }

    int r = manifest_laden(&update_system_manifest);
    if (r == -1) memset(&update_system_manifest, 0, sizeof update_system_manifest);   /* noch keines: verglichen wird mit den Dateien */
    else if (r != 0) {
        /* Beschaedigtes System-Manifest: nicht ueberschreiben, ehrlich abbrechen. */
        update_status = -2;
        return;
    }

    /* Signatur (UPDATE.SIG) laden und pruefen - siehe update_signatur.h */
    {
        char* sigtext = (char*)kmalloc(UPDATE_SIG_MAX_GROESSE);
        int n = -1;
        if (sigtext && update_aktive_quelle.signatur_laden)
            n = update_aktive_quelle.signatur_laden(update_aktive_quelle.kontext, sigtext, UPDATE_SIG_MAX_GROESSE);
        update_signatur_pruefen(n > 0 ? sigtext : 0, n > 0 ? (uint32_t)n : 0, &update_quellen_manifest, &update_sig);
        if (sigtext) kfree(sigtext);
    }

    update_ergebnis_anzahl = update_vergleichen(&update_system_manifest, &update_quellen_manifest,
                                                update_ergebnisse, MANIFEST_MAX_EINTRAEGE);
    memset(update_angehakt, 0, sizeof(update_angehakt));
    update_status = 0;
}

/* Auswahl, die nach der Warnung (Startdateien/Kernel) eingespielt wird — static, weil die
 * Warnung ein eigenes Fenster ist und der Aufruf erst nach dem Klick weiterlaeuft. */
static const char* update_auswahl[MANIFEST_MAX_EINTRAEGE];
static int update_auswahl_anzahl = 0;

static void update_einspielen_ausfuehren(int bestaetigt);
static void update_einspielen_signatur_weiter(int bestaetigt);

/* Pfad (relativ zu C:\) endet auf den Dateinamen name? (ohne Gross-/Kleinschreibung) */
static int update_pfad_ist(const char* pfad, const char* name) {
    int pl = (int)strlen(pfad), nl = (int)strlen(name);
    if (pl < nl) return 0;
    if (pl > nl && pfad[pl - nl - 1] != '\\' && pfad[pl - nl - 1] != '/') return 0;
    for (int i = 0; i < nl; i++) {
        char a = pfad[pl - nl + i], b = name[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (b >= 'a' && b <= 'z') b = (char)(b - 32);
        if (a != b) return 0;
    }
    return 1;
}

static void update_einspielen_innen(void);
static void update_einspielen(void) { wm_warten_beginn(); update_einspielen_innen(); wm_warten_ende(); }
static void update_einspielen_innen(void) {
    if (update_status != 0 || update_ergebnis_anzahl == 0) return;

    int anzahl = 0;
    for (int i = 0; i < update_ergebnis_anzahl && anzahl < MANIFEST_MAX_EINTRAEGE; i++) {
        if (update_angehakt[i]) update_auswahl[anzahl++] = update_ergebnisse[i].pfad;
    }
    update_auswahl_anzahl = anzahl;

    if (anzahl == 0) {
        programm_hinweis_open("Update",
            "Keine Zeile angehakt - bitte erst", "die einzuspielenden Updates",
            "ankreuzen.");
        return;
    }

    /* Ohne gueltige Signatur: vorher benennen, was das heisst (nicht sperren - der Nutzer
     * entscheidet). Danach geht es mit der Kernel-/Startdatei-Warnung weiter. */
    if (update_sig.zustand != USIG_OK) {
        const char* z1 = update_sig.zustand == USIG_FALSCH ? "Signatur dieses Updates stimmt nicht."
                       : update_sig.zustand == USIG_MANIFEST_ANDERS ? "Update-Liste nach Signieren veraendert."
                       : update_sig.zustand == USIG_KEIN_SCHLUESSEL ? "System hat keinen Pruefschluessel."
                       : "Dieses Update ist nicht signiert.";
        schutz_stufe_pruefen(2, "Herkunft nicht bestaetigt", z1,
                             "Wer die Quelle aendern kann, kann so",
                             "beliebige Dateien einspielen.", update_einspielen_signatur_weiter);
        return;
    }
    update_einspielen_signatur_weiter(1);
}

static void update_einspielen_signatur_weiter(int bestaetigt) {
    if (!bestaetigt) return;
    int anzahl = update_auswahl_anzahl;
    /* Betrifft die Auswahl den Systemkern oder die Startdateien? Dann vorher die Warnung
     * (Warnstufe 3 Kernel / 4 Startprogramm, in der Systemsteuerung abschaltbar). Der Text
     * sagt nur, was passieren kann - er empfiehlt nichts. */
    int hat_kernel = 0, hat_start = 0;
    for (int i = 0; i < anzahl; i++) {
        if (update_pfad_ist(update_auswahl[i], "KERNEL.BIN")) hat_kernel = 1;
        if (update_pfad_ist(update_auswahl[i], "BOOTX64.EFI") || update_pfad_ist(update_auswahl[i], "BOOTMGR.EFI")) hat_start = 1;
    }
    if (hat_kernel || hat_start) {
        const char* z1 = hat_kernel && hat_start ? "Kernel und Startdatei werden ersetzt."
                       : hat_kernel ? "Systemkern (KERNEL.BIN) wird ersetzt."
                                    : "Ein Startprogramm wird ersetzt.";
        const char* z2 = "Misslingt oder bricht das Schreiben ab,";
        const char* z3 = "kann das System nicht mehr starten.";
        schutz_stufe_pruefen(hat_kernel ? 2 : 3, hat_kernel ? "Kernelbereich aendern" : "Startprogramm aendern",
                             z1, z2, z3, update_einspielen_ausfuehren);
        return;
    }
    update_einspielen_ausfuehren(1);
}

static void update_einspielen_ausfuehren(int bestaetigt) {
    if (!bestaetigt) return;   /* Nutzer hat in der Warnung abgebrochen: nichts wird veraendert */
    const char* const* ausgewaehlt = update_auswahl;
    int anzahl = update_auswahl_anzahl;
    if (anzahl == 0 || update_status != 0) return;

    int erfolgreich = update_anwenden(&update_aktive_quelle, &update_quellen_manifest,
                                      ausgewaehlt, anzahl, &update_system_manifest, &update_sig);
    manifest_speichern(&update_system_manifest);

    char z1[64];
    char zahl_e[8]; int zi = 0;
    {
        int w = erfolgreich; char rev[8]; int ri = 0;
        if (w == 0) rev[ri++] = '0';
        while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
        while (ri > 0) zahl_e[zi++] = rev[--ri];
        zahl_e[zi] = 0;
    }
    char zahl_v[8]; zi = 0;
    {
        int w = anzahl; char rev[8]; int ri = 0;
        if (w == 0) rev[ri++] = '0';
        while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
        while (ri > 0) zahl_v[zi++] = rev[--ri];
        zahl_v[zi] = 0;
    }
    int p1 = text_an(z1, 0, zahl_e, sizeof(z1));
    p1 = text_an(z1, p1, " von ", sizeof(z1));
    p1 = text_an(z1, p1, zahl_v, sizeof(z1));
    p1 = text_an(z1, p1, " Updates eingespielt.", sizeof(z1));

    const char* zweite_zeile = (erfolgreich < anzahl)
        ? "Fuer die restlichen ist die Verifizierung fehlgeschlagen."
        : "";
    programm_hinweis_open("Update", z1, zweite_zeile, "");

    update_jetzt_suchen();   /* Liste neu aufbauen — eingespielte
                             * Eintraege verschwinden jetzt daraus */
    wm_mark_dirty();
}

static void update_zeilentext(int i, char* z, int max) {
    struct update_eintrag* e = &update_ergebnisse[i];
    char zv[16], zn[16];
    update_version_text(e->installierte_version, zv);
    update_version_text(e->update_version, zn);
    if (e->installierte_version == 0) { zv[0] = '-'; zv[1] = 0; }
    int p = text_an(z, 0, e->pfad, (uint32_t)max);
    p = text_an(z, p, " (", (uint32_t)max);
    p = text_an(z, p, zv, (uint32_t)max);
    p = text_an(z, p, " -> ", (uint32_t)max);
    p = text_an(z, p, zn, (uint32_t)max);
    text_an(z, p, ")", (uint32_t)max);
}

static void update_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    uint32_t zeile = 14;
    uint32_t ty = y;
    update_liste.zeilen = 0;

    if (update_status == -4) {
        wg_text(x, ty, "Updates sind deaktiviert.", 0);
        ty += zeile * 2;
        wg_text(x, ty, "Systemsteuerung > Updates, um sie wieder", 1);
        ty += zeile;
        wg_text(x, ty, "zu aktivieren.", 1);
        return;
    }
    if (update_status == -3) {
        wg_text(x, ty, "Noch nicht nach Updates gesucht.", 0);
        ty += zeile * 2;
        wg_text(x, ty, "Ansicht > Nach Updates suchen, um zu beginnen.", 1);
        return;
    }
    if (update_status == -1) {
        wg_text(x, ty, "Update-Quelle nicht gefunden.", 1);
        ty += zeile * 2;
        wg_text(x, ty, "Systemsteuerung > Updates, um einen Ordner", 0);
        ty += zeile;
        wg_text(x, ty, "(Festplatte oder USB-Stick) auszuwaehlen.", 0);
        return;
    }
    if (update_status == -2) {
        wg_text(x, ty, "Kein gueltiges Update-Verzeichnis: keine", 1);
        ty += zeile;
        wg_text(x, ty, "Verbindung zur Quelle, UPDATE.DAT fehlt dort,", 1);
        ty += zeile;
        wg_text(x, ty, "oder sie bzw. das eigene System-Manifest", 1);
        ty += zeile;
        wg_text(x, ty, "ist beschaedigt.", 1);
        return;
    }

    /* Neuere Dateien, die nur im Release liegen: ehrlich nennen, nichts anzukreuzen */
    if (update_nur_im_release()) {
        wg_text(x, ty, "Neueres Linux-Abbild: nur im Release,", 1); ty += zeile;
        wg_text(x, ty, "nicht ueber das Update:", 1); ty += zeile;
        wg_text(x, ty, UPDATE_RELEASE_URL, 0); ty += zeile + 8;
        if (update_ergebnis_anzahl == 0) {
            wg_text(x, ty, "Sonst nichts Neueres in der Update-Quelle.", 0);
            return;
        }
    }

    if (update_ergebnis_anzahl == 0) {
        wg_text(x, ty, "System ist aktuell - keine neueren", 0);
        ty += zeile;
        wg_text(x, ty, "Komponenten in der Update-Quelle gefunden.", 0);
        return;
    }

    {
        char zahl[16]; int zi = 0;
        int wert = update_ergebnis_anzahl;
        char rev[16]; int ri = 0;
        if (wert == 0) rev[ri++] = '0';
        while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
        while (ri > 0) zahl[zi++] = rev[--ri];
        zahl[zi] = 0;
        char kopfzeile[64];
        int kp = text_an(kopfzeile, 0, zahl, sizeof(kopfzeile));
        kp = text_an(kopfzeile, kp, " neuere Komponente(n) verfuegbar:", sizeof(kopfzeile));
        wg_text(x, ty, kopfzeile, 1);
    }
    ty += zeile + 4;

    /* Herkunft (Signatur) - immer sichtbar, Schluesseldaten hinter "Details >>" */
    wg_text(x, ty, update_signatur_text(update_sig.zustand), 0);
    ty += zeile;
    update_details_y = (int32_t)(ty - y);
    wg_knopf((int32_t)x, (int32_t)ty, 96, WG_KNOPF_H, update_details_offen ? "Details <<" : "Details >>", 0, 1);
    ty += WG_KNOPF_H + 4;
    if (update_details_offen) {
        char fp[32], zd[110];
        if (update_schluessel_fingerabdruck(fp, sizeof(fp))) {
            int q = text_an(zd, 0, "Pruefschluessel: ", sizeof(zd));
            q = text_an(zd, q, update_schluessel_name(), sizeof(zd));
            wg_text(x, ty, zd, 1); ty += zeile;
            q = text_an(zd, 0, "Fingerabdruck: ", sizeof(zd));
            q = text_an(zd, q, fp, sizeof(zd));
            wg_text(x, ty, zd, 1); ty += zeile;
        } else {
            wg_text(x, ty, "Kein Pruefschluessel eingebaut (beim Bauen fehlte", 1); ty += zeile;
            wg_text(x, ty, "das Signierzertifikat in ~/.win95os-signatur).", 1); ty += zeile;
        }
    }
    ty += 4;

    {
        int zeilen = (int)(h - (ty - y) - 8) / WG_ZEILE_H;
        wg_hakliste_zeichnen(&update_liste, (int32_t)x, (int32_t)y, 0, (int)(ty - y), (int)w - 4, zeilen,
                             update_ergebnis_anzahl, update_angehakt, update_zeilentext);
    }
}

#define UPDATE_SCHLIESSEN 1
#define UPDATE_SUCHEN     2
#define UPDATE_EINSPIELEN 3
#define UPDATE_ALLE       4
#define UPDATE_KEINE      5

static struct wm_menubar update_menu = {
    .menu_count = 2,
    .menus = {
        { .title = "Datei", .item_count = 1, .items = {
            { "Schliessen", UPDATE_SCHLIESSEN, 1, 0 },
        }},
        { .title = "Ansicht", .item_count = 4, .items = {
            { "Nach Updates suchen", UPDATE_SUCHEN, 1, 0 },
            { "Alle anhaken", UPDATE_ALLE, 1, 0 },
            { "Alle abhaken", UPDATE_KEINE, 1, 0 },
            { "Angehakte einspielen", UPDATE_EINSPIELEN, 1, 0 },
        }}
    }
};

static void update_menu_click(int win_id, int item_id) {
    if (item_id == UPDATE_SCHLIESSEN) {
        wm_destroy_window(win_id);
        update_win_id = -1;
    } else if (item_id == UPDATE_SUCHEN) {
        update_jetzt_suchen();
        wm_mark_dirty();
    } else if (item_id == UPDATE_EINSPIELEN) {
        update_einspielen();
    } else if (item_id == UPDATE_ALLE || item_id == UPDATE_KEINE) {
        if (update_status == 0) alle_setzen(update_angehakt, update_ergebnis_anzahl, item_id == UPDATE_ALLE);
    }
}

static void update_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        update_win_id = -1;
        return;
    }

    if (update_status != 0) return;
    if (type == WM_EVENT_CLICK && update_details_y >= 0) {
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);
        if (wg_knopf_getroffen(0, update_details_y, 96, WG_KNOPF_H, p1 - ox, p2 - oy)) {
            update_details_offen = !update_details_offen;
            wm_mark_dirty();
            return;
        }
    }
    if (update_ergebnis_anzahl > 0) hakliste_ereignis(&update_liste, update_angehakt, id, type, p1, p2);
}

void programm_update_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SOFTWARE)) return;
    if (update_win_id >= 0) {
        wm_focus_window(update_win_id);
        return;
    }

    /* Deaktiviert-Status sofort beim Oeffnen zeigen, nicht erst nach
     * einem Suchversuch — sonst saehe man kurz die alte "Noch nicht
     * gesucht"-Meldung, obwohl eine Suche ohnehin abgelehnt wuerde.
     * update_status bleibt sonst unveraendert (z.B. Ergebnis einer
     * frueheren Suche, falls das Fenster vorher schon offen war). */
    struct update_einstellungen e;
    update_einstellungen_laden(&e);
    if (e.updates_deaktiviert) update_status = -4;

    update_win_id = wm_create_window("Update", 160, 40, 560, 480, 0);
    if (update_win_id >= 0) {
        wm_set_menubar(update_win_id, &update_menu, update_menu_click);
        wm_menubar_knoepfe(update_win_id, 1);
        wm_set_paint_callback(update_win_id, update_paint);
        wm_set_event_callback(update_win_id, update_event);
    }
}

/* ═══════════════════════════════════════════
 * SICHERUNG (Systemwerkzeuge — baut direkt auf der Sicherungs-/
 * Wiederherstellungslogik aus Phase 8.5 auf, siehe manifest.h)
 *
 * Zwei Ansichten in einem Fenster:
 *   SICHERUNG_ANSICHT_LISTE — alle vorhandenen Sicherungen, neueste
 *     zuerst, anklickbar
 *   SICHERUNG_ANSICHT_DATEIEN — Dateien INNERHALB der ausgewaehlten
 *     Sicherung, ankreuzbar (dasselbe Muster wie bei Systempruefung/
 *     Update: kein einzelner "Alles wiederherstellen"-Knopf)
 * ═══════════════════════════════════════════ */

#define SICHERUNG_ANSICHT_LISTE   0
#define SICHERUNG_ANSICHT_DATEIEN 1

static int sicherung_win_id = -1;
WM_ID_REG(sicherung_win_id)
static int sicherung_ansicht = SICHERUNG_ANSICHT_LISTE;

static char sicherung_namen[MANIFEST_SICHERUNGEN_MAX][MANIFEST_SICHERUNG_NAME_LAENGE];
static const char* sicherung_namen_ptrs[MANIFEST_SICHERUNGEN_MAX];
static int sicherung_namen_anzahl = 0;
static struct wg_liste sicherung_liste_widget;

static char sicherung_ausgewaehlt[MANIFEST_SICHERUNG_NAME_LAENGE];
static char sicherung_dateien[MANIFEST_MAX_EINTRAEGE][MANIFEST_PFAD_LAENGE];
static int sicherung_dateien_anzahl = 0;
static int sicherung_datei_angehakt[MANIFEST_MAX_EINTRAEGE];
static struct wg_hakliste sicherung_datei_liste;
static void sicherung_zeilentext(int i, char* z, int max) { text_an(z, 0, sicherung_dateien[i], max); }

static struct manifest sicherung_puffer;   /* static: zu gross fuer den Stack */

static void sicherung_liste_aktualisieren(void) {
    sicherung_namen_anzahl = manifest_sicherungen_auflisten(sicherung_namen, MANIFEST_SICHERUNGEN_MAX);
    if (sicherung_namen_anzahl < 0) sicherung_namen_anzahl = 0;
    for (int i = 0; i < sicherung_namen_anzahl; i++) sicherung_namen_ptrs[i] = sicherung_namen[i];
    wg_liste_init(&sicherung_liste_widget, sicherung_namen_ptrs, sicherung_namen_anzahl);
}

static void sicherung_jetzt_erstellen_innen(void);
static void sicherung_jetzt_erstellen(void) { wm_warten_beginn(); sicherung_jetzt_erstellen_innen(); wm_warten_ende(); }
static void sicherung_jetzt_erstellen_innen(void) {
    int r = manifest_laden(&sicherung_puffer);
    if (r != 0) {
        programm_hinweis_open("Sicherung",
            "Kein gueltiges System-Manifest vorhanden -", "erst in der Systempruefung",
            "\"Manifest neu erstellen\" verwenden.");
        return;
    }
    if (manifest_sicherung_erstellen(&sicherung_puffer) == 0) {
        programm_hinweis_open("Sicherung", "Sicherung erfolgreich angelegt.", "", "");
        sicherung_liste_aktualisieren();
        wm_mark_dirty();
    } else {
        programm_hinweis_open("Sicherung",
            "Sicherung fehlgeschlagen (Schreibfehler", "oder Speicherplatz?).", "");
    }
}

static void sicherung_oeffnen(const char* name) {
    int nlen = strlen(name);
    if (nlen >= MANIFEST_SICHERUNG_NAME_LAENGE) return;
    memcpy(sicherung_ausgewaehlt, name, (uint32_t)(nlen + 1));

    sicherung_dateien_anzahl = manifest_sicherung_dateien_auflisten(
        sicherung_ausgewaehlt, sicherung_dateien, MANIFEST_MAX_EINTRAEGE);
    if (sicherung_dateien_anzahl < 0) sicherung_dateien_anzahl = 0;
    memset(sicherung_datei_angehakt, 0, sizeof(sicherung_datei_angehakt));
    sicherung_datei_liste.erster = 0; sicherung_datei_liste.zieh = 0;
    sicherung_ansicht = SICHERUNG_ANSICHT_DATEIEN;
    wm_mark_dirty();
}

static void sicherung_wiederherstellen_innen(void);
static void sicherung_wiederherstellen(void) { wm_warten_beginn(); sicherung_wiederherstellen_innen(); wm_warten_ende(); }
static void sicherung_wiederherstellen_innen(void) {
    int versucht = 0, erfolgreich = 0;
    for (int i = 0; i < sicherung_dateien_anzahl; i++) {
        if (!sicherung_datei_angehakt[i]) continue;
        versucht++;
        if (manifest_datei_wiederherstellen_aus(sicherung_ausgewaehlt, sicherung_dateien[i]) == 0) {
            erfolgreich++;
        }
    }

    if (versucht == 0) {
        programm_hinweis_open("Sicherung",
            "Keine Zeile angehakt - bitte erst", "die wiederherzustellenden Dateien",
            "ankreuzen.");
        return;
    }

    char z1[64];
    char zahl_e[8]; int zi = 0;
    {
        int w = erfolgreich; char rev[8]; int ri = 0;
        if (w == 0) rev[ri++] = '0';
        while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
        while (ri > 0) zahl_e[zi++] = rev[--ri];
        zahl_e[zi] = 0;
    }
    char zahl_v[8]; zi = 0;
    {
        int w = versucht; char rev[8]; int ri = 0;
        if (w == 0) rev[ri++] = '0';
        while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
        while (ri > 0) zahl_v[zi++] = rev[--ri];
        zahl_v[zi] = 0;
    }
    int p1 = text_an(z1, 0, zahl_e, sizeof(z1));
    p1 = text_an(z1, p1, " von ", sizeof(z1));
    p1 = text_an(z1, p1, zahl_v, sizeof(z1));
    p1 = text_an(z1, p1, " wiederhergestellt.", sizeof(z1));
    programm_hinweis_open("Sicherung", z1, "", "");
}

static int sicherung_alle_gesetzt(void) {
    for (int i = 0; i < sicherung_dateien_anzahl; i++) if (!sicherung_datei_angehakt[i]) return 0;
    return sicherung_dateien_anzahl > 0;
}

static void sicherung_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    uint32_t zeile = 14;
    uint32_t ty = y;

    if (sicherung_ansicht == SICHERUNG_ANSICHT_LISTE) {
        wg_text(x, ty, "Vorhandene Sicherungen (neueste zuerst):", 0);
        ty += zeile + 4;

        if (sicherung_namen_anzahl == 0) {
            wg_text(x, ty, "  Noch keine Sicherung vorhanden.", 1);
        } else {
            wg_liste_zeichnen(&sicherung_liste_widget, x, ty, w, 300);
        }

        wg_knopf(x, y + (int32_t)h - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, "Jetzt sichern", 0, 1);
        wg_knopf(x + 120, y + (int32_t)h - 12 - WG_KNOPF_H, 140, WG_KNOPF_H, "Oeffnen",
                 0, sicherung_liste_widget.ausgewaehlt >= 0);
        return;
    }

    /* SICHERUNG_ANSICHT_DATEIEN */
    sicherung_datei_liste.zeilen = 0;

    char kopf[64];
    int kp = text_an(kopf, 0, "Sicherung ", sizeof(kopf));
    kp = text_an(kopf, kp, sicherung_ausgewaehlt, sizeof(kopf));
    text_an(kopf, kp, ":", sizeof(kopf));
    wg_text(x, ty, kopf, 0);
    ty += zeile + 4;

    if (sicherung_dateien_anzahl == 0) {
        wg_text(x, ty, "  Diese Sicherung enthaelt keine Dateien.", 1);
    } else {
        int zeilen = (int)(h - (ty - y) - 12 - WG_KNOPF_H - 8 - 4) / WG_ZEILE_H;
        wg_hakliste_zeichnen(&sicherung_datei_liste, (int32_t)x, (int32_t)y, 0, (int)(ty - y), (int)w - 4, zeilen,
                             sicherung_dateien_anzahl, sicherung_datei_angehakt, sicherung_zeilentext);
    }

    wg_knopf(x, y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Zurueck", 0, 1);
    wg_knopf(x + 100, y + (int32_t)h - 12 - WG_KNOPF_H, 160, WG_KNOPF_H,
             "Wiederherstellen", 0, sicherung_dateien_anzahl > 0);
    wg_knopf(x + 270, y + (int32_t)h - 12 - WG_KNOPF_H, 130, WG_KNOPF_H,
             sicherung_alle_gesetzt() ? "Alle abhaken" : "Alle anhaken", 0, sicherung_dateien_anzahl > 0);
}

#define SICHERUNG_SCHLIESSEN     1
#define SICHERUNG_JETZT          2
#define SICHERUNG_ZURUECK        3
#define SICHERUNG_WIEDERHERSTEL  4

static struct wm_menubar sicherung_menu = {
    .menu_count = 2,
    .menus = {
        { .title = "Datei", .item_count = 3, .items = {
            { "Jetzt sichern", SICHERUNG_JETZT, 1, 0 },
            { "Zurueck zur Liste", SICHERUNG_ZURUECK, 1, 0 },
            { "Schliessen", SICHERUNG_SCHLIESSEN, 1, 0 },
        }},
        { .title = "Ansicht", .item_count = 1, .items = {
            { "Angehakte wiederherstellen", SICHERUNG_WIEDERHERSTEL, 1, 0 },
        }}
    }
};

static void sicherung_menu_click(int win_id, int item_id) {
    if (item_id == SICHERUNG_SCHLIESSEN) {
        wm_destroy_window(win_id);
        sicherung_win_id = -1;
    } else if (item_id == SICHERUNG_JETZT) {
        sicherung_jetzt_erstellen();
    } else if (item_id == SICHERUNG_ZURUECK) {
        sicherung_ansicht = SICHERUNG_ANSICHT_LISTE;
        sicherung_liste_aktualisieren();
        wm_mark_dirty();
    } else if (item_id == SICHERUNG_WIEDERHERSTEL) {
        if (sicherung_ansicht == SICHERUNG_ANSICHT_DATEIEN) sicherung_wiederherstellen();
    }
}

static void sicherung_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        sicherung_win_id = -1;
        return;
    }

    if (sicherung_ansicht == SICHERUNG_ANSICHT_DATEIEN &&
        hakliste_ereignis(&sicherung_datei_liste, sicherung_datei_angehakt, id, type, p1, p2)) return;
    if (type != WM_EVENT_CLICK) return;

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox;
    int32_t ry = p2 - oy;

    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    if (sicherung_ansicht == SICHERUNG_ANSICHT_LISTE) {
        if (wg_knopf_getroffen(0, (int32_t)ch - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, rx, ry)) {
            sicherung_jetzt_erstellen();
            return;
        }
        if (sicherung_liste_widget.ausgewaehlt >= 0 &&
            wg_knopf_getroffen(120, (int32_t)ch - 12 - WG_KNOPF_H, 140, WG_KNOPF_H, rx, ry)) {
            sicherung_oeffnen(sicherung_namen[sicherung_liste_widget.ausgewaehlt]);
            return;
        }
        if (wg_liste_klick(&sicherung_liste_widget, 0, 18, cw, 300, rx, ry) >= 0) {
            wm_mark_dirty();
        }
    } else {
        if (wg_knopf_getroffen(0, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
            sicherung_ansicht = SICHERUNG_ANSICHT_LISTE;
            sicherung_liste_aktualisieren();
            wm_mark_dirty();
            return;
        }
        if (sicherung_dateien_anzahl > 0 &&
            wg_knopf_getroffen(100, (int32_t)ch - 12 - WG_KNOPF_H, 160, WG_KNOPF_H, rx, ry)) {
            sicherung_wiederherstellen();
            return;
        }
        if (sicherung_dateien_anzahl > 0 &&
            wg_knopf_getroffen(270, (int32_t)ch - 12 - WG_KNOPF_H, 130, WG_KNOPF_H, rx, ry)) {
            alle_setzen(sicherung_datei_angehakt, sicherung_dateien_anzahl, !sicherung_alle_gesetzt());
        }
    }
}

void programm_sicherung_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SYSTEMWERKZEUGE)) return;
    if (sicherung_win_id >= 0) {
        wm_focus_window(sicherung_win_id);
        return;
    }

    sicherung_ansicht = SICHERUNG_ANSICHT_LISTE;
    sicherung_liste_aktualisieren();

    sicherung_win_id = wm_create_window("Sicherung", 190, 50, 460, 460, 0);
    if (sicherung_win_id >= 0) {
        wm_set_menubar(sicherung_win_id, &sicherung_menu, sicherung_menu_click);
        wm_menubar_knoepfe(sicherung_win_id, 1);
        wm_set_paint_callback(sicherung_win_id, sicherung_paint);
        wm_set_event_callback(sicherung_win_id, sicherung_event);
    }
}

/* ═══════════════════════════════════════════
 * RESSOURCENMONITOR (Systemwerkzeuge)
 *
 * Ergaenzt den bestehenden Task-Manager (taskmgr.c — statische
 * Prozessliste + RAM-Summe), statt ihn zu duplizieren: hier gibt es
 * LEBENDE VERLAUFSGRAPHEN (Speicher/Heap/CPU ueber die letzte Minute)
 * plus eine Laufwerksuebersicht — beides zeigt der Task-Manager
 * bisher nicht. Am ehesten vergleichbar mit dem echten Windows-95-
 * "Systemmonitor" (sysmon.exe), nicht mit dem Task-Manager selbst.
 * ═══════════════════════════════════════════ */

#define RESMON_VERLAUF_LAENGE 60   /* ~60 Sekunden bei 1 Abtastung/Sekunde */

static int resmon_win_id = -1;
WM_ID_REG(resmon_win_id)

/* Laufwerke und Netzwerk: pro Sekunde aus den Zaehlern (blockdev.h, netdev.h) gebildet. */
static uint8_t  resmon_disk_verlauf[RESMON_VERLAUF_LAENGE];   /* aktive Zeit des meistgenutzten Laufwerks, 0-100 */
static uint32_t resmon_netz_rx_verlauf[RESMON_VERLAUF_LAENGE]; /* Bytes/s */
static uint32_t resmon_netz_tx_verlauf[RESMON_VERLAUF_LAENGE];
static uint32_t resmon_netz_rx_aktuell, resmon_netz_tx_aktuell;
static uint64_t resmon_netz_rx_letzt, resmon_netz_tx_letzt;
static uint64_t resmon_netz_rx_summe, resmon_netz_tx_summe;   /* seit Start, alle Karten */
static int      resmon_bd_id[BLOCKDEV_MAX];                   /* ata_drive; -1 = noch kein Wert */
static uint64_t resmon_bd_lese_letzt[BLOCKDEV_MAX], resmon_bd_schreib_letzt[BLOCKDEV_MAX], resmon_bd_tsc_letzt[BLOCKDEV_MAX];
static uint32_t resmon_bd_pct[BLOCKDEV_MAX], resmon_bd_lese_rate[BLOCKDEV_MAX], resmon_bd_schreib_rate[BLOCKDEV_MAX];

/* Bildlauf (Muster wie der Geraete-Manager): Pixel, Gesamthoehe des Inhalts, Client-Groesse */
static int resmon_scroll = 0;
static int resmon_gesamt = 0;
static int32_t resmon_client_h = 0, resmon_client_w = 0;
static int32_t resmon_knopf_y = -1;   /* Knopf "Messwerte zuruecksetzen", relativ zum Client-Ursprung; -1 = nicht gezeichnet */
static int32_t resmon_clip_oben = 0, resmon_clip_unten = 0;
#define RESMON_ZEILE 14
#define RESMON_SCHRITT 28
static uint8_t resmon_speicher_verlauf[RESMON_VERLAUF_LAENGE];
static uint8_t resmon_heap_verlauf[RESMON_VERLAUF_LAENGE];
/* Pro Kern ein eigener Verlauf — vorher gab es nur EINEN CPU-Verlauf,
 * der ausschliesslich die BSP-Idle-Task ("idle") auswertete und
 * zusaetzliche Kerne (deren Idle-Task "ap_idle" heisst) komplett
 * ignorierte. Siehe task_idle_id_von_kern() (task.c) fuer die
 * Pro-Kern-Zuordnung. SMP_MAX_KERNE statt der tatsaechlichen
 * Kernanzahl, damit die Arraygroesse zur Kompilierzeit feststeht —
 * ungenutzte Kerne bleiben einfach leer (0). */
static uint8_t resmon_cpu_verlauf[SMP_MAX_KERNE][RESMON_VERLAUF_LAENGE];
static uint8_t resmon_cpu_pct_aktuell[SMP_MAX_KERNE];   /* fuer die Prozessorkerne-Liste, letzter bekannter Wert */
static int resmon_verlauf_index = 0;      /* naechster Schreib-Index (Ringpuffer) */
static int resmon_verlauf_gefuellt = 0;   /* wie viele echte Samples schon drin (bis LAENGE) */

static uint64_t resmon_letzte_sample_ticks = 0;
static uint64_t resmon_letzte_idle_ticks_kern[SMP_MAX_KERNE];
static uint64_t resmon_letzte_idle_us_kern[SMP_MAX_KERNE];

/* Feste Farben pro Kern-Linie im CPU-Graphen — genug fuer bis zu 8
 * Kerne unterscheidbar, danach wiederholen sie sich (siehe
 * resmon_paint(): bei mehr als 8 Kernen ohnehin kaum noch auf einen
 * Blick auseinanderzuhalten, das waere ein eigenes Problem). */
static const uint32_t resmon_kern_farben[8] = {
    0x0000C000, 0x000060FF, 0x00FFA000, 0x00FF0040,
    0x00FF00FF, 0x0000FFFF, 0x00FFFF00, 0x00A0A0A0
};

/* Von der Hauptschleife aufgerufen (siehe kernel.c, analog zu
 * usb_hid_poll()/treiber_eigene_poll()) — tastet ungefaehr einmal
 * pro Sekunde ab (PIT laeuft mit 100 Hz, siehe timer.h), nicht bei
 * jedem Hauptschleifen-Durchlauf, sonst waere "eine Minute Verlauf"
 * viel zu schnell durch. */
void programm_ressourcenmonitor_tick(void) {
    uint64_t jetzt = timer_get_ticks();
    if (resmon_letzte_sample_ticks != 0 && jetzt - resmon_letzte_sample_ticks < 100) return;

    uint64_t total_seiten = pmm_ram_pages();
    uint64_t belegt_seiten = pmm_used_pages();
    uint8_t speicher_pct = (total_seiten > 0) ? (uint8_t)((belegt_seiten * 100) / total_seiten) : 0;

    uint64_t heap_belegt = heap_used_bytes();
    uint64_t heap_frei = heap_free_bytes();
    uint64_t heap_gesamt = heap_belegt + heap_frei;
    uint8_t heap_pct = (heap_gesamt > 0) ? (uint8_t)((heap_belegt * 100) / heap_gesamt) : 0;

    /* CPU-Auslastung ueber die Idle-Task JEDES Kerns: wie viel Zeit
     * seit der letzten Abtastung ging dort an "idle" statt an echte
     * Arbeit? Nutzt dieselbe ticks_total-Buchhaltung wie vorher,
     * jetzt aber pro Kern statt nur fuer den BSP (siehe
     * task_idle_id_von_kern(), task.c). */
    int resmon_kerne = smp_kern_anzahl();
    if (resmon_kerne < 1) resmon_kerne = 1;
    if (resmon_kerne > SMP_MAX_KERNE) resmon_kerne = SMP_MAX_KERNE;

    for (int k = 0; k < resmon_kerne; k++) {
        int idle_id = task_idle_id_von_kern(k);
        uint8_t k_pct = 0;

        if (idle_id >= 0) {
            struct task* t = task_get_by_index(idle_id);
            if (t) {
                /* Bugfix: ticks_total wird in task_schedule() NUR bei
                 * einem TATSAECHLICHEN Wechsel hochgezaehlt (siehe
                 * dort) — ein Kern, der die ganze Zeit nichts zu tun
                 * hat, wechselt aber NIE von seiner eigenen Idle-
                 * Task weg, weil nichts anderes je bereit wird.
                 * ticks_total blieb dadurch fuer immer bei 0, "0
                 * Idle-Zeit" wurde als "100% ausgelastet"
                 * fehlgedeutet — genau umgekehrt vom echten Zustand.
                 * Fix: laeuft die Idle-Task GERADE JETZT (Normalfall
                 * bei einem untätigen Kern), die seit ihrem letzten
                 * Start vergangene, noch nicht "abgerechnete" Zeit
                 * hier mit dazuzaehlen — nicht erst beim naechsten
                 * (nie kommenden) Wechsel. */
                uint64_t wirksame_ticks = t->ticks_total;
                if (t->state == TASK_STATE_RUNNING) {
                    wirksame_ticks += jetzt - t->ticks_start;
                }

                /* In Mikrosekunden rechnen (1 Tick = 10 ms) und den Schlaf der Hauptschleife (smp_hlt_als_leerlauf) zum Leerlauf zaehlen:
                 * ohne ihn zeigte der BSP im Leerlauf dauerhaft ca. 50 %. */
                uint64_t wirksam_us = wirksame_ticks * 10000ULL + smp_hlt_leerlauf_us(k);
                if (resmon_letzte_sample_ticks != 0) {
                    uint64_t delta_gesamt = (jetzt - resmon_letzte_sample_ticks) * 10000ULL;
                    uint64_t delta_idle = wirksam_us - resmon_letzte_idle_us_kern[k];
                    if (delta_gesamt > 0) {
                        uint64_t idle_pct = (delta_idle > delta_gesamt) ? 100 : (delta_idle * 100) / delta_gesamt;
                        k_pct = (uint8_t)(100 - idle_pct);
                    }
                }
                resmon_letzte_idle_us_kern[k] = wirksam_us;
            }
        }
        /* Kern (noch) ohne aktivierte SMP-Verdraengung (idle_id<0,
         * siehe task_init()): bleibt bei 0 statt einen falschen Wert
         * zu erfinden — ehrlicher als zu raten. */

        resmon_cpu_pct_aktuell[k] = k_pct;
        resmon_cpu_verlauf[k][resmon_verlauf_index] = k_pct;
    }

    /* Laufwerke: Differenz der Zaehler seit der letzten Abtastung. "Aktiv" = Zeit, die ata_read/write_sectors()
     * zusammen gedauert haben, im Verhaeltnis zur vergangenen Zeit (ohne TSC-Kalibrierung: nicht angegeben, 0). */
    {
        uint64_t dt_us = (resmon_letzte_sample_ticks != 0) ? (jetzt - resmon_letzte_sample_ticks) * 10000ULL : 0;
        uint32_t hoechste = 0;
        int n = blockdev_anzahl();
        for (int i = 0; i < n && i < BLOCKDEV_MAX; i++) {
            const struct blockdev* bd = blockdev_get(i);
            if (!bd) continue;
            if (resmon_bd_id[i] == bd->ata_drive && dt_us != 0 &&
                bd->gelesen_bytes >= resmon_bd_lese_letzt[i] && bd->geschrieben_bytes >= resmon_bd_schreib_letzt[i] &&
                bd->aktiv_tsc >= resmon_bd_tsc_letzt[i]) {
                resmon_bd_lese_rate[i]   = (uint32_t)((bd->gelesen_bytes - resmon_bd_lese_letzt[i]) * 1000000ULL / dt_us);
                resmon_bd_schreib_rate[i] = (uint32_t)((bd->geschrieben_bytes - resmon_bd_schreib_letzt[i]) * 1000000ULL / dt_us);
                uint32_t pct = 0;
                if (g_lock_stat.tsc_pro_us) {
                    uint64_t aktiv_us = (bd->aktiv_tsc - resmon_bd_tsc_letzt[i]) / g_lock_stat.tsc_pro_us;
                    pct = (uint32_t)(aktiv_us * 100ULL / dt_us);
                    if (pct > 100) pct = 100;
                }
                resmon_bd_pct[i] = pct;
            } else {
                resmon_bd_lese_rate[i] = resmon_bd_schreib_rate[i] = resmon_bd_pct[i] = 0;
            }
            resmon_bd_id[i] = bd->ata_drive;
            resmon_bd_lese_letzt[i] = bd->gelesen_bytes;
            resmon_bd_schreib_letzt[i] = bd->geschrieben_bytes;
            resmon_bd_tsc_letzt[i] = bd->aktiv_tsc;
            if (resmon_bd_pct[i] > hoechste) hoechste = resmon_bd_pct[i];
        }
        resmon_disk_verlauf[resmon_verlauf_index] = (uint8_t)hoechste;

        uint64_t rx = 0, tx = 0;
        int karten = netdev_anzahl();
        for (int i = 0; i < karten; i++) {
            struct netdev* dev = netdev_get(i);
            if (!dev || dev->entfernt) continue;
            rx += dev->rx_bytes; tx += dev->tx_bytes;
        }
        resmon_netz_rx_aktuell = resmon_netz_tx_aktuell = 0;
        if (dt_us != 0 && rx >= resmon_netz_rx_letzt && tx >= resmon_netz_tx_letzt) {
            resmon_netz_rx_aktuell = (uint32_t)((rx - resmon_netz_rx_letzt) * 1000000ULL / dt_us);
            resmon_netz_tx_aktuell = (uint32_t)((tx - resmon_netz_tx_letzt) * 1000000ULL / dt_us);
        }
        resmon_netz_rx_letzt = rx; resmon_netz_tx_letzt = tx;
        resmon_netz_rx_summe = rx; resmon_netz_tx_summe = tx;
        resmon_netz_rx_verlauf[resmon_verlauf_index] = resmon_netz_rx_aktuell;
        resmon_netz_tx_verlauf[resmon_verlauf_index] = resmon_netz_tx_aktuell;
    }

    resmon_speicher_verlauf[resmon_verlauf_index] = speicher_pct;
    resmon_heap_verlauf[resmon_verlauf_index] = heap_pct;
    resmon_verlauf_index = (resmon_verlauf_index + 1) % RESMON_VERLAUF_LAENGE;
    if (resmon_verlauf_gefuellt < RESMON_VERLAUF_LAENGE) resmon_verlauf_gefuellt++;

    resmon_letzte_sample_ticks = jetzt;
    smp_lock_stat_fenster_rollen();   /* Phase 0: Ein-Sekunden-Fenster der Sperren-Messung */

    if (resmon_win_id >= 0) wm_mark_dirty_fenster(resmon_win_id);   /* nur das Fenster, nicht den ganzen (4K-)Bildschirm */
}

/* Nur Hintergrund/Rahmen eines Verlaufsgraphen — getrennt von der
 * Linie selbst, damit beim CPU-Graphen mehrere Linien (eine pro
 * Kern) UEBEREINANDER gezeichnet werden koennen, ohne dass jede
 * neue Linie die vorherigen wieder loescht. */
static void resmon_graph_hintergrund_zeichnen(uint32_t x, uint32_t y, uint32_t w, uint32_t hoehe) {
    fb_fill_rect(x, y, w, hoehe, 0x00000000);
    fb_draw_rect(x, y, w, hoehe, 0x00808080);
}

/* Eine einzelne Linie auf einen BEREITS gezeichneten Graphen legen —
 * siehe resmon_graph_hintergrund_zeichnen(). Werte 0-100, neuester
 * Wert rechts (wie ein von rechts nach links durchlaufendes Band). */
static void resmon_graph_linie_zeichnen(uint32_t x, uint32_t y, uint32_t w, uint32_t hoehe,
                                        const uint8_t* verlauf, uint32_t farbe) {
    if (resmon_verlauf_gefuellt < 2) return;

    int anzahl = resmon_verlauf_gefuellt;
    uint32_t schritt = (w > (uint32_t)anzahl) ? (w / (uint32_t)anzahl) : 1;

    for (int i = 1; i < anzahl; i++) {
        /* Chronologische Reihenfolge aus dem Ringpuffer herausrechnen:
         * der aelteste sichtbare Wert liegt genau resmon_verlauf_gefuellt
         * Schritte hinter dem naechsten Schreib-Index. */
        int idx_vorher = (resmon_verlauf_index - anzahl + i - 1 + 2 * RESMON_VERLAUF_LAENGE) % RESMON_VERLAUF_LAENGE;
        int idx_jetzt  = (resmon_verlauf_index - anzahl + i + 2 * RESMON_VERLAUF_LAENGE) % RESMON_VERLAUF_LAENGE;

        uint32_t x1 = x + (uint32_t)(i - 1) * schritt;
        uint32_t x2 = x + (uint32_t)i * schritt;
        uint32_t y1 = y + hoehe - 1 - (verlauf[idx_vorher] * (hoehe - 2)) / 100;
        uint32_t y2 = y + hoehe - 1 - (verlauf[idx_jetzt] * (hoehe - 2)) / 100;

        /* Einfache Linie zwischen zwei Punkten — bei den kleinen
         * Hoehenunterschieden hier (max. ein paar Pixel pro Schritt)
         * reicht eine grobe Bresenham-Variante locker. */
        int dx = (int)x2 - (int)x1;
        int dy = (int)y2 - (int)y1;
        int schritte = (dx > 0 ? dx : -dx);
        if (schritte == 0) schritte = 1;
        for (int s = 0; s <= schritte; s++) {
            uint32_t px = x1 + (uint32_t)(dx * s / schritte);
            uint32_t py = (uint32_t)((int)y1 + dy * s / schritte);
            fb_put_pixel(px, py, farbe);
        }
    }
}

/* Verlauf mit genau EINER Linie (Speicher/Heap) — duenner Wrapper um
 * die beiden Funktionen oben, fuer die unveraenderten Ein-Kern-Graphen. */
static void resmon_graph_zeichnen(uint32_t x, uint32_t y, uint32_t w, uint32_t hoehe,
                                  const uint8_t* verlauf, uint32_t farbe) {
    resmon_graph_hintergrund_zeichnen(x, y, w, hoehe);
    resmon_graph_linie_zeichnen(x, y, w, hoehe, verlauf, farbe);
}

/* ── Hilfen fuer den gescrollten Inhalt: ty ist die virtuelle Zeilen-Oberkante (kann ueber dem Client liegen). ── */
static int rm_sichtbar(int32_t ty, int32_t hoehe) {
    return ty >= 0 && ty + hoehe > resmon_clip_oben && ty < resmon_clip_unten;
}
static void rm_text(int32_t x, int32_t ty, const char* t, int grau) {
    if (!rm_sichtbar(ty, RESMON_ZEILE)) return;
    wg_text(x, ty, t, grau);
}
static void rm_graph(uint32_t x, int32_t ty, uint32_t w, uint32_t hoehe, const uint8_t* verlauf, uint32_t farbe) {
    if (!rm_sichtbar(ty, (int32_t)hoehe)) return;
    resmon_graph_zeichnen(x, (uint32_t)ty, w, hoehe, verlauf, farbe);
}
/* Wie wg_gruppe; liegt die Oberkante ueber dem sichtbaren Bereich, entfallen Titel und Oberlinie (negative
 * Koordinaten vertragen die fb_*-Funktionen nicht), Seiten und Unterkante bleiben. */
static void rm_gruppe(int32_t x, int32_t ty, uint32_t w, uint32_t h, const char* titel) {
    int32_t unten = ty + (int32_t)h;
    if (unten <= resmon_clip_oben || ty >= resmon_clip_unten) return;
    if (ty >= resmon_clip_oben) { wg_gruppe(x, ty, w, h, titel); return; }
    int32_t von = resmon_clip_oben;
    uint32_t len = (uint32_t)(unten - von);
    fb_draw_vline((uint32_t)x, (uint32_t)von, len, 0x00808080);
    fb_draw_vline((uint32_t)x + 1, (uint32_t)von, len, 0x00FFFFFF);
    fb_draw_vline((uint32_t)x + w - 2, (uint32_t)von, len, 0x00808080);
    fb_draw_vline((uint32_t)x + w - 1, (uint32_t)von, len, 0x00FFFFFF);
    if (unten - 2 >= von) {
        fb_draw_hline((uint32_t)x, (uint32_t)(unten - 2), w, 0x00808080);
        fb_draw_hline((uint32_t)x, (uint32_t)(unten - 1), w, 0x00FFFFFF);
    }
}
/* "1234 B/s", "12.3 KB/s", "4.5 MB/s" */
static int rate_an(char* buf, int pos, uint32_t bps, int max) {
    if (bps < 1024) { pos = zahl_an(buf, pos, bps, max); return text_an(buf, pos, " B/s", max); }
    if (bps < 1024 * 1024) {
        uint32_t zehntel = (uint32_t)(((uint64_t)bps * 10) / 1024);
        pos = zahl_an(buf, pos, zehntel / 10, max); pos = text_an(buf, pos, ".", max);
        pos = zahl_an(buf, pos, zehntel % 10, max); return text_an(buf, pos, " KB/s", max);
    }
    uint32_t zehntel = (uint32_t)(((uint64_t)bps * 10) / (1024 * 1024));
    pos = zahl_an(buf, pos, zehntel / 10, max); pos = text_an(buf, pos, ".", max);
    pos = zahl_an(buf, pos, zehntel % 10, max); return text_an(buf, pos, " MB/s", max);
}
/* "812 B", "12.3 KB", "4.5 MB", "1.2 GB" */
static int menge_an(char* buf, int pos, uint64_t b, int max) {
    const char* einheit = " B"; uint64_t teiler = 1;
    if (b >= (1ULL << 30)) { einheit = " GB"; teiler = 1ULL << 30; }
    else if (b >= (1ULL << 20)) { einheit = " MB"; teiler = 1ULL << 20; }
    else if (b >= 1024) { einheit = " KB"; teiler = 1024; }
    if (teiler == 1) { pos = zahl_an(buf, pos, b, max); return text_an(buf, pos, einheit, max); }
    uint64_t zehntel = b * 10 / teiler;
    pos = zahl_an(buf, pos, zehntel / 10, max); pos = text_an(buf, pos, ".", max);
    pos = zahl_an(buf, pos, zehntel % 10, max); return text_an(buf, pos, einheit, max);
}

static void resmon_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    /* Bildlauf wie im Geraete-Manager: eine lange Spalte, sichtbar ist nur der Client-Bereich. */
    resmon_client_h = (int32_t)h; resmon_client_w = (int32_t)w;
    resmon_clip_oben = (int32_t)y; resmon_clip_unten = (int32_t)(y + h);
    int max_scroll = resmon_gesamt - (int)h;
    if (max_scroll < 0) max_scroll = 0;
    if (resmon_scroll > max_scroll) resmon_scroll = max_scroll;
    if (resmon_scroll < 0) resmon_scroll = 0;
    w -= WG_ROLLBALKEN_B;   /* rechts Platz fuer die Leiste */
    fb_clip_schnitt(x, y, w, h);
    resmon_knopf_y = -1;

    uint32_t zeile = 14;
    int32_t ty = (int32_t)y - resmon_scroll;
    char buf[80];

    int letzter = (resmon_verlauf_index - 1 + RESMON_VERLAUF_LAENGE) % RESMON_VERLAUF_LAENGE;
    int hat_daten = resmon_verlauf_gefuellt > 0;

    rm_text(x, ty, "Speicher", 0);
    if (hat_daten) {
        int p = text_an(buf, 0, "  ", sizeof(buf));
        char zahl[8]; int zi = 0;
        {
            int w2 = resmon_speicher_verlauf[letzter]; char rev[8]; int ri = 0;
            if (w2 == 0) rev[ri++] = '0';
            while (w2 > 0) { rev[ri++] = (char)('0' + w2 % 10); w2 /= 10; }
            while (ri > 0) zahl[zi++] = rev[--ri];
            zahl[zi] = 0;
        }
        p = text_an(buf, p, zahl, sizeof(buf));
        text_an(buf, p, " %", sizeof(buf));
        rm_text(x + 300, ty, buf, 1);
    }
    ty += zeile;
    rm_graph(x, ty, 400, 40, resmon_speicher_verlauf, 0x0000C000);
    ty += 40 + 10;

    rm_text(x, ty, "Kernel-Heap", 0);
    if (hat_daten) {
        int p = text_an(buf, 0, "  ", sizeof(buf));
        char zahl[8]; int zi = 0;
        {
            int w2 = resmon_heap_verlauf[letzter]; char rev[8]; int ri = 0;
            if (w2 == 0) rev[ri++] = '0';
            while (w2 > 0) { rev[ri++] = (char)('0' + w2 % 10); w2 /= 10; }
            while (ri > 0) zahl[zi++] = rev[--ri];
            zahl[zi] = 0;
        }
        p = text_an(buf, p, zahl, sizeof(buf));
        text_an(buf, p, " %", sizeof(buf));
        rm_text(x + 300, ty, buf, 1);
    }
    ty += zeile;
    rm_graph(x, ty, 400, 40, resmon_heap_verlauf, 0x000060FF);
    ty += 40 + 10;

    rm_text(x, ty, "CPU-Auslastung", 0);
    ty += zeile;

    /* Vorher: eine einzelne "CPU XX%"-Zahl, ausschliesslich aus der
     * BSP-Idle-Task berechnet — zusaetzliche Kerne (Minimal-SMP)
     * flossen gar nicht ein. Jetzt: eine Zahl PRO Kern, mit
     * Farbfeld, dieselbe Farbe wie die zugehoerige Linie im Graphen
     * darunter — siehe resmon_kern_farben() oben und
     * task_idle_id_von_kern() (task.c) fuer die Pro-Kern-Messung. */
    int resmon_kerne_anzeige = smp_kern_anzahl();
    if (resmon_kerne_anzeige < 1) resmon_kerne_anzeige = 1;
    if (resmon_kerne_anzeige > SMP_MAX_KERNE) resmon_kerne_anzeige = SMP_MAX_KERNE;

    if (hat_daten) {
        uint32_t spalte_x = x;
        for (int k = 0; k < resmon_kerne_anzeige; k++) {
            uint32_t farbe = resmon_kern_farben[k % 8];
            if (rm_sichtbar(ty, 14)) fb_fill_rect(spalte_x, (uint32_t)ty + 3, 8, 8, farbe);

            char z[16];
            int p = zahl_an(z, 0, (uint32_t)k, sizeof(z));
            p = text_an(z, p, ": ", sizeof(z));
            p = zahl_an(z, p, resmon_cpu_pct_aktuell[k], sizeof(z));
            text_an(z, p, "%", sizeof(z));
            rm_text(spalte_x + 12, ty, z, 1);

            spalte_x += 68;
            if (k < resmon_kerne_anzeige - 1 && spalte_x + 60 > x + 400) {
                spalte_x = x;
                ty += zeile;
            }
        }
    }
    ty += zeile;

    if (rm_sichtbar(ty, 40)) {
        resmon_graph_hintergrund_zeichnen(x, (uint32_t)ty, 400, 40);
        for (int k = 0; k < resmon_kerne_anzeige; k++) {
            resmon_graph_linie_zeichnen(x, (uint32_t)ty, 400, 40, resmon_cpu_verlauf[k], resmon_kern_farben[k % 8]);
        }
    }
    ty += 40 + 14;

    rm_text(x, ty, "Laufwerke", 0);
    ty += zeile;
    int laufwerke = blockdev_anzahl();
    if (laufwerke == 0) {
        rm_text(x, ty, "  Keine registriert.", 1);
        ty += zeile;
    } else {
        for (int i = 0; i < laufwerke; i++) {
            const struct blockdev* bd = blockdev_get(i);
            if (!bd) continue;
            uint64_t groesse_mb = (bd->sectors * bd->sector_size) / (1024 * 1024);

            char zeile_txt[96];
            int p = text_an(zeile_txt, 0, "  ", sizeof(zeile_txt));
            p = text_an(zeile_txt, p, bd->name, sizeof(zeile_txt));
            p = text_an(zeile_txt, p, ": ", sizeof(zeile_txt));
            p = zahl_an(zeile_txt, p, groesse_mb, sizeof(zeile_txt));
            text_an(zeile_txt, p, " MB", sizeof(zeile_txt));
            rm_text(x, ty, zeile_txt, 1);
            ty += zeile;

            /* Zugriffe seit der letzten Abtastung: aktive Zeit, Lesen, Schreiben (nur ueber ata_*_sectors gezaehlt). */
            p = text_an(zeile_txt, 0, "    ", sizeof(zeile_txt));
            p = zahl_an(zeile_txt, p, (i < BLOCKDEV_MAX) ? resmon_bd_pct[i] : 0, sizeof(zeile_txt));
            p = text_an(zeile_txt, p, "% aktiv  L ", sizeof(zeile_txt));
            p = rate_an(zeile_txt, p, (i < BLOCKDEV_MAX) ? resmon_bd_lese_rate[i] : 0, sizeof(zeile_txt));
            p = text_an(zeile_txt, p, "  S ", sizeof(zeile_txt));
            rate_an(zeile_txt, p, (i < BLOCKDEV_MAX) ? resmon_bd_schreib_rate[i] : 0, sizeof(zeile_txt));
            rm_text(x, ty, zeile_txt, 1);
            ty += zeile;
        }
        {
            char zt[64];
            int p = text_an(zt, 0, "Aktive Zeit, meistgenutztes Laufwerk", sizeof(zt));
            rm_text(x, ty, zt, 0);
            if (hat_daten) {
                p = zahl_an(zt, 0, resmon_disk_verlauf[letzter], sizeof(zt));
                text_an(zt, p, " %", sizeof(zt));
                rm_text(x + 330, ty, zt, 1);
            }
            ty += zeile;
            rm_graph(x, ty, 400, 40, resmon_disk_verlauf, 0x00C000C0);
            ty += 40;
        }
    }
    ty += 10;

    /* Netzwerk (Phase 8b) — dieselbe Ehrlichkeit wie bei den
     * Laufwerken oben: kein Beschoenigen, wenn nichts da ist. Zeigt
     * jede registrierte Karte mit MAC-Adresse und, falls vorhanden,
     * die aktuelle IP-Konfiguration (siehe ip.c/ipconfig-Kommando —
     * Konfiguration ist aktuell global, nicht pro Karte, da bisher
     * hoechstens eine Karte in der Praxis vorkommt).
     *
     * Echter Gruppenrahmen (wg_gruppe) statt nur einer fetten
     * Ueberschrift — Zeilenzahl ist vorher bekannt (karten-Anzahl),
     * deshalb passt der Rahmen exakt statt raten zu muessen. */
    int karten = netdev_anzahl();
    int netz_aktiv = 0;   /* Karten, die nicht abgezogen sind: nur dann gibt es etwas zu messen */
    for (int i = 0; i < karten; i++) { struct netdev* dv = netdev_get(i); if (dv && !dv->entfernt) netz_aktiv++; }
    uint32_t netz_zeilen = (karten == 0) ? 1u : (uint32_t)karten + 1u;
    if (netz_aktiv) netz_zeilen += 3u;   /* Empfangen, Gesendet, Skala */
    uint32_t netz_box_h = netz_zeilen * zeile + 14 + (netz_aktiv ? 62u : 0u);
    rm_gruppe((int32_t)x, ty, w, netz_box_h, "Netzwerk");
    uint32_t inner_x = x + 10;
    int32_t inner_ty = ty + FONT_HEIGHT / 2 + 8;

    if (karten == 0) {
        rm_text(inner_x, inner_ty, "Kein Netzwerk vorhanden.", 1);
        inner_ty += zeile;
    } else {
        for (int i = 0; i < karten; i++) {
            struct netdev* dev = netdev_get(i);
            if (!dev) continue;

            char zeile_txt[64];
            int p = text_an(zeile_txt, 0, dev->name, sizeof(zeile_txt));
            p = text_an(zeile_txt, p, ": ", sizeof(zeile_txt));

            /* MAC-Adresse als hh:hh:hh:hh:hh:hh — kein bestehender
             * Hex-Helfer in dieser Datei, deshalb hier lokal. */
            static const char hex_ziffern[] = "0123456789ABCDEF";
            for (int b = 0; b < 6; b++) {
                if (p >= (int)sizeof(zeile_txt) - 3) break;
                zeile_txt[p++] = hex_ziffern[(dev->mac[b] >> 4) & 0x0F];
                zeile_txt[p++] = hex_ziffern[dev->mac[b] & 0x0F];
                if (b < 5) zeile_txt[p++] = ':';
            }
            zeile_txt[p] = 0;
            rm_text(inner_x, inner_ty, zeile_txt, 1);
            inner_ty += zeile;
        }

        const struct ip_konfig* konfig = ip_konfig_get();
        char zeile_txt[64];
        if (konfig->konfiguriert) {
            char ip_text[16];
            ip_zu_string(konfig->ip, ip_text);
            int p = text_an(zeile_txt, 0, "IP: ", sizeof(zeile_txt));
            text_an(zeile_txt, p, ip_text, sizeof(zeile_txt));
        } else {
            text_an(zeile_txt, 0, "Keine IP-Konfiguration (siehe 'ipconfig').", sizeof(zeile_txt));
        }
        rm_text(inner_x, inner_ty, zeile_txt, 1);
        inner_ty += zeile;

        if (netz_aktiv) {
            char nz[64];
            int q = text_an(nz, 0, "Empfangen: ", sizeof(nz));
            q = rate_an(nz, q, resmon_netz_rx_aktuell, sizeof(nz));
            q = text_an(nz, q, "  (gesamt ", sizeof(nz));
            q = menge_an(nz, q, resmon_netz_rx_summe, sizeof(nz));
            text_an(nz, q, ")", sizeof(nz));
            rm_text(inner_x, inner_ty, nz, 1);
            inner_ty += zeile;
            q = text_an(nz, 0, "Gesendet:  ", sizeof(nz));
            q = rate_an(nz, q, resmon_netz_tx_aktuell, sizeof(nz));
            q = text_an(nz, q, "  (gesamt ", sizeof(nz));
            q = menge_an(nz, q, resmon_netz_tx_summe, sizeof(nz));
            text_an(nz, q, ")", sizeof(nz));
            rm_text(inner_x, inner_ty, nz, 1);
            inner_ty += zeile;

            /* Graph: gleiche Skala fuer beide Linien, bis zum hoechsten Wert im Verlauf (mindestens 1 KB/s). */
            uint32_t skala = 1024;
            for (int j = 0; j < RESMON_VERLAUF_LAENGE; j++) {
                if (resmon_netz_rx_verlauf[j] > skala) skala = resmon_netz_rx_verlauf[j];
                if (resmon_netz_tx_verlauf[j] > skala) skala = resmon_netz_tx_verlauf[j];
            }
            q = text_an(nz, 0, "Skala ", sizeof(nz));
            q = rate_an(nz, q, skala, sizeof(nz));
            text_an(nz, q, "  gruen=Empfang orange=Senden", sizeof(nz));
            rm_text(inner_x, inner_ty, nz, 1);
            inner_ty += zeile + 4;
            static uint8_t rx_pct[RESMON_VERLAUF_LAENGE], tx_pct[RESMON_VERLAUF_LAENGE];
            for (int j = 0; j < RESMON_VERLAUF_LAENGE; j++) {
                rx_pct[j] = (uint8_t)((uint64_t)resmon_netz_rx_verlauf[j] * 100ULL / skala);
                tx_pct[j] = (uint8_t)((uint64_t)resmon_netz_tx_verlauf[j] * 100ULL / skala);
            }
            if (rm_sichtbar(inner_ty, 40)) {
                resmon_graph_hintergrund_zeichnen(inner_x, (uint32_t)inner_ty, 380, 40);
                resmon_graph_linie_zeichnen(inner_x, (uint32_t)inner_ty, 380, 40, rx_pct, 0x0000C000);
                resmon_graph_linie_zeichnen(inner_x, (uint32_t)inner_ty, 380, 40, tx_pct, 0x00FF8000);
            }
            inner_ty += 40;
        }
    }
    ty += netz_box_h + 10;

    /* SMP (Minimal-SMP, siehe smp.h) — zeigt die Kernanzahl und pro
     * Kern einen unabhaengig wachsenden Heartbeat-Zaehler. Steigende
     * Werte auf mehreren Kernen sind der eigentliche Nachweis, dass
     * hier wirklich mehrere Kerne parallel rechnen, nicht nur einer,
     * der sich meldet. Ebenfalls ein echter Gruppenrahmen. */
    {   /* Anzeige (Nov 2026): Speichertyp des Bildspeichers, Schreibtempo, Dauer eines vollen Bildes, beteiligte Kerne (fb_wc.c) */
        extern const char* fb_wc_text(void);
        const char* t = fb_wc_text();
        char zl[4][72]; int nz = 0, zp = 0; zl[0][0] = 0;
        const char* p = t;
        while (*p && nz < 4) {                         /* an ", " umbrechen, hoechstens 60 Zeichen je Zeile */
            const char* e = p; while (*e && !(e[0] == ',' && e[1] == ' ')) e++;
            int l = (int)(e - p);
            if (zp > 0 && zp + 2 + l > 60) { nz++; zp = 0; if (nz >= 4) break; zl[nz][0] = 0; }
            if (zp > 0) { zl[nz][zp++] = ','; zl[nz][zp++] = ' '; }
            for (int i = 0; i < l && zp < 70; i++) zl[nz][zp++] = p[i];
            zl[nz][zp] = 0;
            p = *e ? e + 2 : e;
        }
        if (zp > 0 && nz < 4) nz++;
        uint32_t box_h = ((uint32_t)nz + 2u) * zeile + 14;
        rm_gruppe((int32_t)x, ty, w, box_h, "Anzeige");
        int32_t ity = ty + FONT_HEIGHT / 2 + 8;
        for (int i = 0; i < nz; i++) { rm_text(inner_x, ity, zl[i], 1); ity += zeile; }
        {   /* Fenster-Zwischenpuffer (wm.c) */
            uint64_t tr, ne, te, by;
            wm_fensterpuffer_werte(&tr, &ne, &te, &by);
            char fz[96];
            int q = text_an(fz, 0, wm_fensterpuffer_lesen() ? "Fensterinhalte merken: an, " : "Fensterinhalte merken: aus, ", sizeof(fz));
            q = zahl_an(fz, q, by / (1024 * 1024), sizeof(fz)); q = text_an(fz, q, " MB; kopiert ", sizeof(fz));
            q = zahl_an(fz, q, tr, sizeof(fz)); q = text_an(fz, q, ", neu ", sizeof(fz));
            q = zahl_an(fz, q, ne, sizeof(fz)); q = text_an(fz, q, ", Teil ", sizeof(fz));
            q = zahl_an(fz, q, te, sizeof(fz));
            rm_text(inner_x, ity, fz, 1); ity += zeile;
        }
        ty += box_h + 10;
    }

    int kerne = smp_kern_anzahl();
    uint32_t kerne_zeilen = (kerne <= 1) ? 1u : (uint32_t)kerne;
    uint32_t kerne_box_h = (kerne_zeilen + 16u) * zeile + 14;   /* + Messzeilen (smp_diag_zeile) */
    rm_gruppe((int32_t)x, ty, w, kerne_box_h, "Prozessorkerne");
    inner_ty = ty + FONT_HEIGHT / 2 + 8;

    if (kerne <= 1) {
        rm_text(inner_x, inner_ty, "Nur ein Kern aktiv (kein SMP, siehe SMP_STATUS.md).", 1);
        inner_ty += zeile;
    } else {
        for (int i = 0; i < kerne; i++) {
            char zeile_txt[64];
            int p = text_an(zeile_txt, 0, "Kern ", sizeof(zeile_txt));
            char ziffer[4]; int zi = 0; int w2 = i;
            if (w2 == 0) ziffer[zi++] = '0';
            while (w2 > 0) { ziffer[zi++] = (char)('0' + w2 % 10); w2 /= 10; }
            while (zi > 0) zeile_txt[p++] = ziffer[--zi];
            p = text_an(zeile_txt, p, i == 0 ? " (BSP): " : ": ", sizeof(zeile_txt));

            uint64_t hb = smp_kern_heartbeat(i);
            char hbtxt[24]; int hi = 0;
            if (hb == 0) hbtxt[hi++] = '0';
            uint64_t hw = hb;
            char rev[24]; int ri = 0;
            while (hw > 0) { rev[ri++] = (char)('0' + hw % 10); hw /= 10; }
            while (ri > 0) hbtxt[hi++] = rev[--ri];
            hbtxt[hi] = 0;
            p = text_an(zeile_txt, p, hbtxt, sizeof(zeile_txt));
            p = text_an(zeile_txt, p, ", ", sizeof(zeile_txt));
            /* Auslastung dazu — vorher stand hier nur der Heartbeat-
             * Zaehler (Beweis, dass der Kern ueberhaupt laeuft), aber
             * keine Aussage darueber, WIE AUSGELASTET er gerade ist.
             * Gleicher Wert wie im CPU-Graphen oben, siehe
             * resmon_cpu_pct_aktuell[]. */
            p = zahl_an(zeile_txt, p, (i < SMP_MAX_KERNE) ? resmon_cpu_pct_aktuell[i] : 0, sizeof(zeile_txt));
            text_an(zeile_txt, p, "% ausgelastet", sizeof(zeile_txt));

            rm_text(inner_x, inner_ty, zeile_txt, 1);
            inner_ty += zeile;
        }
    }
    for (int n = 0; n < 16; n++) {   /* Phase 0 (SMP_PLAN.md): Sperren-/IRQ-/Kernmessung, auch bei nur einem Kern */
        char dz[160];
        if (!smp_diag_zeile(n, dz, sizeof(dz))) continue;   /* Zeile n fehlt (z.B. weniger als 5 Kerne): naechste */
        rm_text(inner_x, inner_ty, dz, 1);
        inner_ty += zeile;
    }

    /* Knopf (Widget wg_knopf): setzt die Sperren-/IRQ-Maxima zurueck, dasselbe wie Datei > Messwerte zuruecksetzen. */
    ty = inner_ty + 14;
    resmon_knopf_y = ty - (int32_t)y;
    if (rm_sichtbar(ty, WG_KNOPF_H)) wg_knopf((int32_t)x, ty, 190, WG_KNOPF_H, "Messwerte zuruecksetzen", 0, 1);
    ty += WG_KNOPF_H;

    fb_clip_zurueck();

    int gesamt = (int)(ty - ((int32_t)y - resmon_scroll)) + 8;
    resmon_gesamt = gesamt;
    int max2 = gesamt - (int)h;
    if (max2 < 0) max2 = 0;
    if (resmon_scroll > max2) { resmon_scroll = max2; wm_mark_dirty(); }
    wg_rollbalken_zeichnen(x + w, y, h, gesamt, (int)h, resmon_scroll);
}

#define RESMON_SCHLIESSEN 1
#define RESMON_MESSUNG_ZURUECK 2

static struct wm_menubar resmon_menu = {
    .menu_count = 1,
    .menus = {
        { .title = "Datei", .item_count = 2, .items = {
            { "Messwerte zuruecksetzen", RESMON_MESSUNG_ZURUECK, 1, 0 },
            { "Schliessen", RESMON_SCHLIESSEN, 1, 0 },
        }}
    }
};

static void resmon_menu_click(int win_id, int item_id) {
    if (item_id == RESMON_MESSUNG_ZURUECK) {   /* Maxima der Sperren-/IRQ-/Lock-Messung auf 0 (Zaehler und Einheit bleiben) */
        smp_lock_stat_zuruecksetzen();
        wm_mark_dirty();
        return;
    }
    if (item_id == RESMON_SCHLIESSEN) {
        wm_destroy_window(win_id);
        resmon_win_id = -1;
    }
}

static void resmon_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        resmon_win_id = -1;
        return;
    }
    if (type == WM_EVENT_SCROLL) {
        resmon_scroll += p1 * RESMON_SCHRITT;
        if (resmon_scroll < 0) resmon_scroll = 0;
        wm_mark_dirty();
        return;
    }
    if (type == WM_EVENT_CLICK) {
        int32_t sox, soy; wm_client_offset(id, &sox, &soy);
        int pos = resmon_scroll, versatz;
        if (wg_rollbalken_klick(resmon_client_w - WG_ROLLBALKEN_B, 0, (uint32_t)resmon_client_h,
                                resmon_gesamt, (int)resmon_client_h, RESMON_SCHRITT, &pos, &versatz,
                                p1 - sox, p2 - soy)) {
            resmon_scroll = pos < 0 ? 0 : pos;
            wm_mark_dirty();
            return;
        }
        if (resmon_knopf_y >= 0 &&
            wg_knopf_getroffen(0, resmon_knopf_y, 190, WG_KNOPF_H, p1 - sox, p2 - soy)) {
            smp_lock_stat_zuruecksetzen();
            wm_mark_dirty();
        }
    }
}

void programm_ressourcenmonitor_open(void) {
    if (resmon_win_id >= 0) {
        wm_focus_window(resmon_win_id);
        return;
    }

    resmon_win_id = wm_create_window("Ressourcenmonitor", 170, 30, 440, 600, 0);
    if (resmon_win_id >= 0) {
        wm_set_menubar(resmon_win_id, &resmon_menu, resmon_menu_click);
        wm_menubar_knoepfe(resmon_win_id, 1);
        wm_set_paint_callback(resmon_win_id, resmon_paint);
        wm_set_event_callback(resmon_win_id, resmon_event);
    }
}

/* ═══════════════════════════════════════════
 * SCANDISK (Systemwerkzeuge)
 *
 * Prueft die FAT32-STRUKTUR (siehe scandisk.h) — anders als die
 * Systempruefung aus Phase 8.5, die DATEIINHALTE prueft. Dasselbe
 * Muster wie ueberall in dieser Reihe: ankreuzbar, nie automatisch,
 * nie ein pauschaler "Alles reparieren"-Knopf.
 *
 * EXTRA Ruecksprache-Punkt umgesetzt: bei SCANDISK_QUERVERWEIS (siehe
 * scandisk.h — nicht verlustfrei reparierbar) erscheint vor der
 * eigentlichen Reparatur eine ZUSAETZLICHE Ja/Nein-Rueckfrage mit
 * offener Warnung, bevor irgendetwas passiert.
 * ═══════════════════════════════════════════ */

static int scandisk_win_id = -1;
WM_ID_REG(scandisk_win_id)
static struct scandisk_problem scandisk_probleme[SCANDISK_MAX_PROBLEME];
static int scandisk_problem_anzahl = 0;
static int scandisk_angehakt[SCANDISK_MAX_PROBLEME];
static struct wg_hakliste scandisk_liste;
/* -3 = noch nicht geprueft, 0 = geprueft (siehe scandisk_problem_anzahl) */
static int scandisk_status = -3;   /* -4 = Pruefung gescheitert (scandisk_fehltext) */
static char scandisk_fehltext[80] = "";

/* "Mittleres SMP": laeuft die Pruefung gerade im Hintergrund (siehe
 * scandisk_jetzt_pruefen())? Getrennt von scandisk_status, weil der
 * Wert waehrend des Laufs unveraendert bleiben soll (das letzte
 * ECHTE Ergebnis bleibt sichtbar), bis die Hintergrund-Task fertig
 * ist und ihn aktualisiert. */
static int scandisk_laeuft = 0;

/* Kurze Pause eines Hintergrund-Tasks (ScanDisk/Defrag): Kernel-Sperre ganz freigeben, andere Tasks und IRQs drankommen lassen, Sperre
 * wieder holen. Der Aufrufer prueft danach selbst, ob sich die Platte veraendert hat. */
static void bg_lock_pause(void) {
    int lt = kernel_lock_ganz_freigeben();
    task_yield();
    kernel_lock_wieder_holen(lt);
    /* In der Pause kann ein Zugriff auf ein ANDERES FAT32-Laufwerk (auch nur lesend, z. B. der Explorer auf der
     * EFI-Partition) dessen Zustand in den FAT32-Treiber geholt haben - ScanDisk/Defrag arbeiten auf C: weiter. */
    vfs_laufwerk_fat32_aktivieren('C');
}

static void scandisk_hintergrund_entry(void) {
    /* kernel_lock() um den GESAMTEN VFS-Zugriff, nicht nur drumherum:
     * scandisk_pruefen() liest/schreibt FAT32-Strukturen direkt, ohne
     * eigene Sperre. Liefe das ungeschuetzt auf einem AP, waehrend
     * der Desktop auf dem BSP gleichzeitig per Syscall (SYS_OPEN
     * etc.) auf dieselben Strukturen zugreift, waere das ein echter
     * Wettlauf um dieselben Daten — nicht nur ein Performance-Thema.
     * Bewusste Entscheidung (siehe Chat-Verlauf, Weg 1 von zwei
     * moeglichen): die Sperre bleibt fuer die GESAMTE Pruefung
     * gehalten, dadurch koennen Maus/Tastatur (laufen ueber denselben
     * gesperrten IRQ-Pfad, siehe idt.c) waehrenddessen spuerbar
     * hakeln — aber das System bleibt korrekt UND anders als vorher
     * lauft wenigstens alles, was NICHT ueber diesen Pfad geht
     * (z.B. das eigene Haupt-Schleifen-Polling des Kernels), auf dem
     * BSP normal weiter. Ein wirklich fluessiger Desktop WAEHREND
     * des Scans bräuchte periodisches Loslassen der Sperre
     * innerhalb von scandisk_pruefen() selbst — bewusst nicht Teil
     * dieses Schritts. */
    kernel_lock();
    scandisk_zwischenhalt = bg_lock_pause;   /* Sperre zwischendurch freigeben, siehe scandisk.c */
    int anzahl = -2;
    /* C: ist FAT32 oder exFAT. FAT32: vorher ausdruecklich C: im FAT32-Treiber aktivieren (sonst stuende dort der Stand
     * eines anderen FAT32-Laufwerks, z. B. der EFI-Partition). exFAT: eigene Pruefung (exfat_werkzeuge.inc). */
    int c_ex = vfs_laufwerk_exfat('C') != 0;
    if (!c_ex && vfs_laufwerk_fat32_aktivieren('C') != 0) anzahl = -3;
    for (int versuch = 0; versuch < 3 && anzahl == -2; versuch++) {
        if (c_ex) { anzahl = scandisk_pruefen_exfat('C', scandisk_probleme, SCANDISK_MAX_PROBLEME); continue; }
        vfs_laufwerk_fat32_aktivieren('C');   /* nach einer Pause koennte ein anderes FAT32-Laufwerk aktiv geworden sein */
        anzahl = scandisk_pruefen(scandisk_probleme, SCANDISK_MAX_PROBLEME);   /* -2: waehrenddessen wurde auf die Platte geschrieben */
    }
    scandisk_zwischenhalt = 0;
    kernel_unlock();

    memset(scandisk_angehakt, 0, sizeof(scandisk_angehakt));
    scandisk_liste.erster = 0; scandisk_liste.zieh = 0;
    if (anzahl < 0) {
        /* Eine gescheiterte Pruefung darf nicht wie "alles in Ordnung" aussehen. */
        scandisk_problem_anzahl = 0;
        text_an(scandisk_fehltext, 0, anzahl == -2 ? "Die Platte wurde waehrend der Pruefung veraendert (3 Versuche)."
                                    : anzahl == -3 ? "C: ist weder FAT32 noch exFAT."
                                                    : "Pruefung nicht moeglich (kein Dateisystem oder zu wenig Speicher).", sizeof(scandisk_fehltext));
        scandisk_status = -4;
    } else {
        scandisk_problem_anzahl = anzahl;
        scandisk_status = 0;
    }
    scandisk_laeuft = 0;
    task_exit();
}

void programm_scandisk_tick(void) {
    /* Waehrend die Hintergrund-Task laeuft, das Fenster regelmaessig
     * neu zeichnen lassen — sonst wuerde "Wird geprueft..." bis zum
     * naechsten OHNEHIN faelligen Redraw (z.B. Mausbewegung) stehen
     * bleiben, statt zeitnah auf "fertig" umzuspringen. Nur waehrend
     * scandisk_laeuft aktiv — ein offenes, aber untaetiges
     * ScanDisk-Fenster soll nicht staendig neu gezeichnet werden. */
    if (scandisk_win_id >= 0 && scandisk_laeuft) wm_mark_dirty();
}

static void scandisk_jetzt_pruefen(void) {
    if (scandisk_laeuft) return;   /* schon am Laufen, siehe scandisk_event() */

    /* "Mittleres SMP" (siehe Chat-Verlauf): laeuft als EIGENE Task
     * statt synchron im Klick-Handler — vorher fror der komplette
     * Desktop fuer die Dauer der Pruefung ein, weil alles auf dem
     * BSP im selben Aufruf lief. task_create_kernel() (task.c)
     * ermittelt jetzt fuer JEDE neue Task selbst dynamisch den
     * gerade freiesten Kern — kein Sonderaufruf mehr noetig, genau
     * wie bei jedem anderen Programm auch. */
    int tid = task_create_kernel("scandisk_bg", scandisk_hintergrund_entry);
    if (tid < 0) return;   /* kein freier Task-Platz — Zustand bleibt wie vorher */
    scandisk_laeuft = 1;
}


/* ─── Zusaetzliche Warnung vor einer Querverweis-Reparatur ─── */

#define SCANDISK_WARNUNG_W 400
#define SCANDISK_WARNUNG_H 200

/* -- TEMP-Ordner (tempordner.h): C:\TEMP und TEMP(B) des angemeldeten Benutzers anzeigen und auf Wunsch leeren -- */
#include "tempordner.h"
static uint32_t sd_temp_dateien;
static uint64_t sd_temp_bytes;
static void scandisk_temp_zaehlen(void) {
    uint32_t d; uint64_t b;
    sd_temp_dateien = 0; sd_temp_bytes = 0;
    if (temp_zaehlen(TEMP_ALLGEMEIN, &d, &b) == 0) { sd_temp_dateien += d; sd_temp_bytes += b; }
    const char* wer = konten_aktueller_benutzer();
    if (wer && wer[0]) {
        char t[160]; temp_ordner_benutzer(wer, t, sizeof t);
        if (temp_zaehlen(t, &d, &b) == 0) { sd_temp_dateien += d; sd_temp_bytes += b; }
    }
}
static int sd_zahl(char* z, int p, int max, uint64_t v) {
    char rev[24]; int ri = 0;
    if (!v) rev[ri++] = '0';
    while (v) { rev[ri++] = (char)('0' + v % 10); v /= 10; }
    while (ri > 0 && p < max - 1) z[p++] = rev[--ri];
    z[p] = 0;
    return p;
}
static void scandisk_temp_text(char* z, int max) {
    int p = text_an(z, 0, tr("TEMP-Ordner: "), max);
    p = sd_zahl(z, p, max, sd_temp_dateien);
    p = text_an(z, p, tr(" Datei(en), "), max);
    if (sd_temp_bytes >= 10ull * 1024 * 1024) { p = sd_zahl(z, p, max, sd_temp_bytes / (1024 * 1024)); p = text_an(z, p, " MB", max); }
    else { p = sd_zahl(z, p, max, (sd_temp_bytes + 1023) / 1024); p = text_an(z, p, " KB", max); }
}
static void scandisk_temp_leeren_fertig(int bestaetigt) {
    if (!bestaetigt) return;
    uint32_t weg = 0, w2 = 0;
    int fehler = temp_leeren(TEMP_ALLGEMEIN, &weg);
    const char* wer = konten_aktueller_benutzer();
    if (wer && wer[0]) { char t[160]; temp_ordner_benutzer(wer, t, sizeof t); fehler += temp_leeren(t, &w2); weg += w2; }
    scandisk_temp_zaehlen();
    char z1[64]; int p = sd_zahl(z1, 0, sizeof z1, weg); text_an(z1, p, tr(" Eintrag/Eintraege geloescht."), sizeof z1);
    char z2[64]; z2[0] = 0;
    if (fehler) { p = sd_zahl(z2, 0, sizeof z2, (uint64_t)fehler); text_an(z2, p, tr(" liessen sich nicht loeschen."), sizeof z2); }
    programm_hinweis_open("ScanDisk", z1, z2, "");
    wm_mark_dirty();
}
static void scandisk_temp_leeren(void) {
    warnung_pruefen(0, "TEMP leeren",
                    "Alle Dateien in C:\\TEMP und im TEMP(B)-Ordner",
                    "des Benutzers endgueltig loeschen? Laufende",
                    "Programme koennen sie gerade benutzen.",
                    scandisk_temp_leeren_fertig);
}
#define SD_TEMP_KNOPF_X 290
#define SD_TEMP_KNOPF_W 150
/* Zeile + Knopf unten, in allen Zustaenden gleich */
static void scandisk_temp_zeichnen(uint32_t x, uint32_t y, uint32_t h, int aktiv) {
    char z[96]; scandisk_temp_text(z, sizeof z);
    wg_text(x, y + (int32_t)h - 12 - WG_KNOPF_H - 18, z, 1);
    wg_knopf(x + SD_TEMP_KNOPF_X, y + (int32_t)h - 12 - WG_KNOPF_H, SD_TEMP_KNOPF_W, WG_KNOPF_H, "TEMP leeren...", 0, aktiv && sd_temp_dateien > 0);
}

static int scandisk_warnung_win_id = -1;
WM_ID_REG(scandisk_warnung_win_id)
static int scandisk_warnung_ausstehend_anzahl = 0;   /* wie viele
    * QUERVERWEIS-Eintraege angehakt sind — nur zur Anzeige */

static void scandisk_reparatur_durchfuehren(void) {
    int versucht = 0, erfolgreich = 0;
    for (int i = 0; i < scandisk_problem_anzahl; i++) {
        if (!scandisk_angehakt[i]) continue;
        versucht++;
        if (scandisk_probleme[i].typ != SCANDISK_EXFAT && vfs_laufwerk_fat32_aktivieren('C') != 0) continue;   /* seit der Pruefung kann ein anderes FAT32-Laufwerk aktiv sein */
        if (scandisk_reparieren(&scandisk_probleme[i]) == 0) erfolgreich++;
    }

    char z1[64];
    char zahl_e[8]; int zi = 0;
    {
        int w = erfolgreich; char rev[8]; int ri = 0;
        if (w == 0) rev[ri++] = '0';
        while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
        while (ri > 0) zahl_e[zi++] = rev[--ri];
        zahl_e[zi] = 0;
    }
    char zahl_v[8]; zi = 0;
    {
        int w = versucht; char rev[8]; int ri = 0;
        if (w == 0) rev[ri++] = '0';
        while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
        while (ri > 0) zahl_v[zi++] = rev[--ri];
        zahl_v[zi] = 0;
    }
    int p1 = text_an(z1, 0, zahl_e, sizeof(z1));
    p1 = text_an(z1, p1, " von ", sizeof(z1));
    p1 = text_an(z1, p1, zahl_v, sizeof(z1));
    p1 = text_an(z1, p1, " Probleme behoben.", sizeof(z1));
    /* exFAT verweigert eine Reparatur, wenn seit der Pruefung jemand geschrieben hat (Liste koennte veraltet sein) */
    if (erfolgreich < versucht) programm_hinweis_open("ScanDisk", z1, "Nicht behoben: Platte inzwischen veraendert", "oder nicht moeglich - es wird neu geprueft.");
    else programm_hinweis_open("ScanDisk", z1, "", "");

    scandisk_jetzt_pruefen();
    wm_mark_dirty();
}

static void scandisk_warnung_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    char kopf[80];
    int kp = text_an(kopf, 0, "Achtung: ", sizeof(kopf));
    char zahl[8]; int zi = 0;
    {
        int wert = scandisk_warnung_ausstehend_anzahl; char rev[8]; int ri = 0;
        if (wert == 0) rev[ri++] = '0';
        while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
        while (ri > 0) zahl[zi++] = rev[--ri];
        zahl[zi] = 0;
    }
    kp = text_an(kopf, kp, zahl, sizeof(kopf));
    text_an(kopf, kp, " Reparatur(en) mit Datenverlust angehakt.", sizeof(kopf));

    wg_text(x + 8, y + 8, kopf, 1);
    wg_text(x + 8, y + 28, "Querverweis: eine der beiden Dateien wird an der", 0);
    wg_text(x + 8, y + 44, "gemeinsamen Stelle abgeschnitten (welche, laesst", 0);
    wg_text(x + 8, y + 60, "sich nicht vorhersagen).", 0);
    wg_text(x + 8, y + 76, "Beschaedigter Eintrag (exFAT): er wird entfernt,", 0);
    wg_text(x + 8, y + 92, "die Datei ist danach weg.", 0);
    wg_text(x + 8, y + 112, "Trotzdem fortfahren?", 0);

    wg_knopf(x + 60, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Ja", 0, 1);
    wg_knopf(x + 170, y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void scandisk_warnung_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        scandisk_warnung_win_id = -1;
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

    if (wg_knopf_getroffen(60, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        scandisk_warnung_win_id = -1;
        scandisk_reparatur_durchfuehren();
    } else if (wg_knopf_getroffen(170, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        scandisk_warnung_win_id = -1;
    }
}

static void scandisk_angehakte_reparieren(void) {
    if (scandisk_status != 0 || scandisk_problem_anzahl == 0) return;

    int versucht = 0, querverweise = 0;
    for (int i = 0; i < scandisk_problem_anzahl; i++) {
        if (!scandisk_angehakt[i]) continue;
        versucht++;
        if (scandisk_problem_verlust(&scandisk_probleme[i])) querverweise++;   /* auch exFAT: Querverweis, kaputter Eintrag */
    }

    if (versucht == 0) {
        programm_hinweis_open("ScanDisk",
            "Keine Zeile angehakt - bitte erst", "die zu reparierenden Probleme",
            "ankreuzen.");
        return;
    }

    if (querverweise > 0) {
        scandisk_warnung_ausstehend_anzahl = querverweise;
        if (scandisk_warnung_win_id < 0) {
            scandisk_warnung_win_id = wm_create_window("ScanDisk - Achtung", 220, 90,
                                                       SCANDISK_WARNUNG_W, SCANDISK_WARNUNG_H, 0);
            if (scandisk_warnung_win_id >= 0) {
                wm_set_paint_callback(scandisk_warnung_win_id, scandisk_warnung_paint);
                wm_set_event_callback(scandisk_warnung_win_id, scandisk_warnung_event);
            }
        }
        return;
    }

    scandisk_reparatur_durchfuehren();
}

static void scandisk_zeilentext(int i, char* z, int max) {
    struct scandisk_problem* pr = &scandisk_probleme[i];
    int p = text_an(z, 0, tr(scandisk_art_name(pr)), max);   /* Teile einzeln uebersetzen (Zahlen dazwischen) */
    p = text_an(z, p, ": ", max);
    text_an(z, p, tr(pr->beschreibung), max);
}

static void scandisk_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    if (scandisk_laeuft) wg_zeiger_bereich((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, CURSOR_ARBEIT);   /* arbeitet im Hintergrund */
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    scandisk_temp_zeichnen(x, y, h, !scandisk_laeuft);   /* waehrend der Pruefung nicht leeren: Schreiben wuerde sie neu starten */

    uint32_t zeile = 14;
    uint32_t ty = y;
    scandisk_liste.zeilen = 0;

    if (scandisk_laeuft) {
        wg_text(x, ty, "Wird im Hintergrund geprueft...", 0);
        ty += zeile;
        wg_text(x, ty, smp_kern_anzahl() > 1
                ? "(laeuft auf einem zusaetzlichen Kern -"
                : "(kein zusaetzlicher Kern vorhanden -", 1);
        ty += zeile;
        wg_text(x, ty, smp_kern_anzahl() > 1
                ? "der Desktop bleibt bedienbar)"
                : "der Desktop wartet mit)", 1);
        wg_knopf(x, y + (int32_t)h - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, "Jetzt pruefen", 0, 0);
        wg_knopf(x + 120, y + (int32_t)h - 12 - WG_KNOPF_H, 160, WG_KNOPF_H, "Angehakte reparieren", 0, 0);
        return;
    }

    if (scandisk_status == -4) {
        wg_text(x, ty, "Keine Pruefung moeglich:", 0);
        ty += zeile;
        wg_text(x, ty, scandisk_fehltext, 0);
        wg_knopf(x, y + (int32_t)h - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, "Jetzt pruefen", 0, 1);
        wg_knopf(x + 120, y + (int32_t)h - 12 - WG_KNOPF_H, 160, WG_KNOPF_H, "Angehakte reparieren", 0, 0);
        return;
    }

    if (scandisk_status == -3) {
        wg_text(x, ty, "Noch nicht geprueft.", 0);
        wg_knopf(x, y + (int32_t)h - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, "Jetzt pruefen", 0, 1);
        wg_knopf(x + 120, y + (int32_t)h - 12 - WG_KNOPF_H, 160, WG_KNOPF_H, "Angehakte reparieren", 0, 0);
        return;
    }

    if (scandisk_problem_anzahl == 0) {
        wg_text(x, ty, "Alles in Ordnung - keine strukturellen", 0);
        ty += zeile;
        wg_text(x, ty, "Probleme gefunden.", 0);
        wg_knopf(x, y + (int32_t)h - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, "Jetzt pruefen", 0, 1);
        wg_knopf(x + 120, y + (int32_t)h - 12 - WG_KNOPF_H, 160, WG_KNOPF_H, "Angehakte reparieren", 0, 0);
        return;
    }

    {
        char zahl[16]; int zi = 0;
        int wert = scandisk_problem_anzahl;
        char rev[16]; int ri = 0;
        if (wert == 0) rev[ri++] = '0';
        while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
        while (ri > 0) zahl[zi++] = rev[--ri];
        zahl[zi] = 0;
        char kopfzeile[64];
        int kp = text_an(kopfzeile, 0, zahl, sizeof(kopfzeile));
        kp = text_an(kopfzeile, kp, " Problem(e) gefunden:", sizeof(kopfzeile));
        wg_text(x, ty, kopfzeile, 1);
    }
    ty += zeile + 4;

    {
        int zeilen = (int)(h - (ty - y) - 12 - WG_KNOPF_H - 18 - 8 - 4) / WG_ZEILE_H;   /* unten: TEMP-Zeile + Knoepfe */
        wg_hakliste_zeichnen(&scandisk_liste, (int32_t)x, (int32_t)y, 0, (int)(ty - y), (int)w - 4, zeilen,
                             scandisk_problem_anzahl, scandisk_angehakt, scandisk_zeilentext);
    }

    wg_knopf(x, y + (int32_t)h - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, "Jetzt pruefen", 0, 1);
    wg_knopf(x + 120, y + (int32_t)h - 12 - WG_KNOPF_H, 160, WG_KNOPF_H, "Angehakte reparieren", 0, 1);
}

#define SCANDISK_SCHLIESSEN 1
#define SCANDISK_PRUEFEN    2
#define SCANDISK_REPARIEREN 3
#define SCANDISK_ALLE       4
#define SCANDISK_KEINE      5

static struct wm_menubar scandisk_menu = {
    .menu_count = 2,
    .menus = {
        { .title = "Datei", .item_count = 2, .items = {
            { "Jetzt pruefen", SCANDISK_PRUEFEN, 1, 0 },
            { "Schliessen", SCANDISK_SCHLIESSEN, 1, 0 },
        }},
        { .title = "Ansicht", .item_count = 3, .items = {
            { "Angehakte reparieren", SCANDISK_REPARIEREN, 1, 0 },
            { "Alle anhaken", SCANDISK_ALLE, 1, 0 },
            { "Alle abhaken", SCANDISK_KEINE, 1, 0 },
        }}
    }
};

static void scandisk_menu_click(int win_id, int item_id) {
    if (item_id == SCANDISK_SCHLIESSEN) {
        wm_destroy_window(win_id);
        scandisk_win_id = -1;
    } else if (item_id == SCANDISK_PRUEFEN) {
        scandisk_jetzt_pruefen();
        wm_mark_dirty();
    } else if (item_id == SCANDISK_REPARIEREN) {
        scandisk_angehakte_reparieren();
    } else if (item_id == SCANDISK_ALLE || item_id == SCANDISK_KEINE) {
        if (!scandisk_laeuft && scandisk_status == 0) alle_setzen(scandisk_angehakt, scandisk_problem_anzahl, item_id == SCANDISK_ALLE);
    }
}

static void scandisk_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        scandisk_win_id = -1;
        return;
    }

    if (!scandisk_laeuft && scandisk_status == 0 &&
        hakliste_ereignis(&scandisk_liste, scandisk_angehakt, id, type, p1, p2)) return;
    if (type != WM_EVENT_CLICK) return;
    if (scandisk_laeuft) return;   /* laeuft im Hintergrund — Knoepfe sind bewusst inaktiv, siehe scandisk_paint() */

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox;
    int32_t ry = p2 - oy;

    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    if (wg_knopf_getroffen(0, (int32_t)ch - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, rx, ry)) {
        scandisk_temp_zaehlen();
        scandisk_jetzt_pruefen();
        wm_mark_dirty();
        return;
    }
    if (sd_temp_dateien > 0 && wg_knopf_getroffen(SD_TEMP_KNOPF_X, (int32_t)ch - 12 - WG_KNOPF_H, SD_TEMP_KNOPF_W, WG_KNOPF_H, rx, ry)) {
        scandisk_temp_leeren();
        return;
    }
    if (scandisk_status == 0 && scandisk_problem_anzahl > 0 &&
        wg_knopf_getroffen(120, (int32_t)ch - 12 - WG_KNOPF_H, 160, WG_KNOPF_H, rx, ry)) {
        scandisk_angehakte_reparieren();
        return;
    }
}

void programm_scandisk_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SYSTEMWERKZEUGE)) return;
    if (scandisk_win_id >= 0) {
        wm_focus_window(scandisk_win_id);
        return;
    }

    scandisk_temp_zaehlen();
    scandisk_win_id = wm_create_window("ScanDisk", 160, 30, 480, 460, 0);
    if (scandisk_win_id >= 0) {
        wm_set_menubar(scandisk_win_id, &scandisk_menu, scandisk_menu_click);
        wm_menubar_knoepfe(scandisk_win_id, 1);
        wm_set_paint_callback(scandisk_win_id, scandisk_paint);
        wm_set_event_callback(scandisk_win_id, scandisk_event);
    }
}

/* ═══════════════════════════════════════════
 * DEFRAGMENTIERUNG (Systemwerkzeuge)
 *
 * Das riskanteste Werkzeug dieser Reihe (siehe defrag.h): kopiert
 * echte Dateiinhalte um, statt nur Metadaten zu pruefen/korrigieren
 * wie ScanDisk. Deshalb IMMER eine Warnung vor jedem einzelnen Lauf,
 * nicht nur bei einem riskanten Sonderfall wie bei ScanDisks
 * Querverweisen — hier ist bereits der NORMALFALL das riskantere
 * Werkzeug.
 * ═══════════════════════════════════════════ */

static int defrag_win_id = -1;
WM_ID_REG(defrag_win_id)
static struct defrag_status defrag_letztes_ergebnis;
/* -3 = noch nie gelaufen, 0 = fertig (siehe defrag_letztes_ergebnis) */
static int defrag_status_anzeige = -3;

/* "Mittleres SMP" (siehe Chat-Verlauf, gleiches Muster wie ScanDisk):
 * laeuft die Defragmentierung gerade im Hintergrund? */
static int defrag_laeuft = 0;

#define DEFRAG_WARNUNG_W 360
#define DEFRAG_WARNUNG_H 215   /* Text bis y+144, darunter die Knoepfe */
static int defrag_warnung_win_id = -1;
WM_ID_REG(defrag_warnung_win_id)

static void defrag_hintergrund_entry(void) {
    /* kernel_lock() um GESAMTEN VFS- UND Fenstermanager-Zugriff —
     * defrag_ausfuehren() verschiebt echte Clusterinhalte direkt auf
     * der Platte, und der Hinweis-Dialog am Ende erstellt ein
     * echtes Fenster (wm.c-Zustand). Beides wird vom Desktop auf dem
     * BSP auch DIREKT angefasst (nicht nur ueber Syscalls, siehe
     * task 0 in kernel.c) — ungeschuetzt waere das ein Wettlauf um
     * dieselben Strukturen. Dieselbe bewusste Einschraenkung wie bei
     * ScanDisk (siehe dort): Sperre bleibt fuer die GESAMTE Dauer
     * gehalten, Maus/Tastatur koennen waehrenddessen spuerbar
     * hakeln, aber das System bleibt korrekt. */
    kernel_lock();

    /* Defrag ordnet C: und kennt nur FAT32. Ist C: exFAT: NICHT laufen - sonst verschoebe es Cluster auf einem anderen
     * FAT32-Laufwerk (bei "EFI + exFAT" die EFI-Partition mit den Startdateien). */
    /* C: ist FAT32 oder exFAT. FAT32: vorher C: im FAT32-Treiber aktivieren - sonst verschoebe Defrag Cluster auf einem
     * anderen FAT32-Laufwerk (bei "EFI + exFAT" die EFI-Partition mit den Startdateien). exFAT: eigene Defragmentierung. */
    int c_ex = vfs_laufwerk_exfat('C') != 0;
    if (!c_ex && vfs_laufwerk_fat32_aktivieren('C') != 0) {
        defrag_status_anzeige = -4;   /* Meldung im Defrag-Fenster (siehe defrag_paint) */
        wm_mark_dirty();
        kernel_unlock();
        defrag_laeuft = 0;
        task_exit();
    }
    defrag_zwischenhalt = bg_lock_pause;   /* Sperre nach jeder verschobenen Datei freigeben, siehe defrag.c */
    int erg = c_ex ? defrag_ausfuehren_exfat('C', &defrag_letztes_ergebnis) : defrag_ausfuehren(&defrag_letztes_ergebnis);
    defrag_zwischenhalt = 0;
    if (erg != 0) {
        programm_hinweis_open("Defragmentierung",
            "Fehlgeschlagen - kein gueltiges", "Dateisystem gemountet?", "");
        wm_mark_dirty();
        kernel_unlock();
        defrag_laeuft = 0;
        task_exit();
    }
    defrag_status_anzeige = 0;

    char z1[72];
    char zv[8]; int zvi = 0;
    { uint32_t w = defrag_letztes_ergebnis.dateien_verschoben; char rev[8]; int ri = 0;
      if (w == 0) rev[ri++] = '0';
      while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
      while (ri > 0) zv[zvi++] = rev[--ri];
      zv[zvi] = 0; }
    int p1 = text_an(z1, 0, zv, sizeof(z1));
    p1 = text_an(z1, p1, " Datei(en) verschoben.", sizeof(z1));

    const char* zweite = defrag_letztes_ergebnis.abgebrochen_fremd
        ? "ABGEBROCHEN: waehrenddessen wurde auf die Platte"
        : (defrag_letztes_ergebnis.fehlgeschlagen > 0)
        ? "Einzelne Dateien konnten nicht verschoben werden"
        : "";
    const char* dritte = defrag_letztes_ergebnis.abgebrochen_fremd
        ? "geschrieben. Der Rest blieb unveraendert."
        : (defrag_letztes_ergebnis.fehlgeschlagen > 0)
        ? "(unveraendert geblieben, kein Datenverlust)."
        : "";
    programm_hinweis_open("Defragmentierung", z1, zweite, dritte);
    wm_mark_dirty();

    kernel_unlock();
    defrag_laeuft = 0;
    task_exit();
}

static void defrag_jetzt_ausfuehren(void) {
    if (defrag_laeuft) return;   /* schon am Laufen */

    /* Gleiches Prinzip wie bei ScanDisk: task_create_kernel() (task.c)
     * ermittelt jetzt fuer JEDE neue Task selbst dynamisch den gerade
     * freiesten Kern. */
    int tid = task_create_kernel("defrag_bg", defrag_hintergrund_entry);
    if (tid < 0) return;
    defrag_laeuft = 1;
}

static void defrag_warnung_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 8, "Achtung: Defragmentierung verschiebt echte", 1);
    wg_text(x + 8, y + 24, "Dateiinhalte auf der Platte.", 1);
    wg_text(x + 8, y + 44, "Jede Verschiebung ist einzeln abgesichert", 0);
    wg_text(x + 8, y + 60, "(kopieren, zurueck lesen, vergleichen, ERST", 0);
    wg_text(x + 8, y + 76, "dann umschalten) - ein Abbruch mittendrin", 0);
    wg_text(x + 8, y + 92, "kostet hoechstens Speicherplatz, nie Daten.", 0);
    wg_text(x + 8, y + 112, "Eine Sicherung laesst sich anlegen unter", 1);
    wg_text(x + 8, y + 128, "Systemsteuerung > Sicherung.", 1);

    wg_knopf(x + 60, y + h - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, "Trotzdem starten", 0, 1);
    wg_knopf(x + 190, y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void defrag_warnung_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        defrag_warnung_win_id = -1;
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

    if (wg_knopf_getroffen(60, (int32_t)ch - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        defrag_warnung_win_id = -1;
        defrag_jetzt_ausfuehren();
    } else if (wg_knopf_getroffen(190, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        defrag_warnung_win_id = -1;
    }
}

static void defrag_starten_angefragt(void) {
    /* C: weder FAT32 noch exFAT: gleich sagen, statt erst vor dem Verschieben von Daten zu warnen */
    { const char* fs = vfs_laufwerk_dateisystem('C'); if (fs && fs[0] != 'F' && fs[0] != 'e') { defrag_status_anzeige = -4; wm_mark_dirty(); return; } }
    if (defrag_warnung_win_id >= 0) {
        wm_focus_window(defrag_warnung_win_id);
        return;
    }
    defrag_warnung_win_id = wm_create_window("Defragmentierung - Achtung", 200, 80,
                                             DEFRAG_WARNUNG_W, DEFRAG_WARNUNG_H, 0);
    if (defrag_warnung_win_id >= 0) {
        wm_set_paint_callback(defrag_warnung_win_id, defrag_warnung_paint);
        wm_set_event_callback(defrag_warnung_win_id, defrag_warnung_event);
    }
}

void programm_defrag_tick(void) {
    /* Gleiches Prinzip wie programm_scandisk_tick() (siehe dort). */
    if (defrag_win_id >= 0 && defrag_laeuft) wm_mark_dirty();
}

static void defrag_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    if (defrag_laeuft) wg_zeiger_bereich((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, CURSOR_ARBEIT);   /* arbeitet im Hintergrund */
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    uint32_t zeile = 14;
    uint32_t ty = y;

    if (vfs_laufwerk_exfat('C')) {   /* exFAT: fragmentierte Dateien an einen freien Platz, kein Zusammenschieben */
        wg_text(x, ty, "Macht fragmentierte Dateien auf C: (exFAT)", 0);
        ty += zeile;
        wg_text(x, ty, "zusammenhaengend; Ordner bleiben liegen.", 0);
    } else {
        wg_text(x, ty, "Macht Dateien zusammenhaengend und packt sie", 0);
        ty += zeile;
        wg_text(x, ty, "luekenlos Richtung Anfang der Platte.", 0);
    }
    ty += zeile + 8;
    ty += zeile + 8;

    if (defrag_laeuft) {
        wg_text(x, ty, "Wird im Hintergrund ausgefuehrt...", 0);
        ty += zeile;
        wg_text(x, ty, smp_kern_anzahl() > 1
                ? "(laeuft auf einem zusaetzlichen Kern -"
                : "(kein zusaetzlicher Kern vorhanden -", 1);
        ty += zeile;
        wg_text(x, ty, smp_kern_anzahl() > 1
                ? "der Desktop bleibt bedienbar)"
                : "der Desktop wartet mit)", 1);
        wg_knopf(x + (int32_t)w - 12 - 150, y + (int32_t)h - 12 - WG_KNOPF_H,
                 150, WG_KNOPF_H, "Jetzt ausfuehren", 0, 0);
        return;
    }

    if (defrag_status_anzeige == -4) {
        wg_text(x, ty, "C: ist weder FAT32 noch exFAT -", 0); ty += zeile;
        wg_text(x, ty, "es wurde nichts veraendert.", 0);
        wg_knopf(x + (int32_t)w - 12 - 150, y + (int32_t)h - 12 - WG_KNOPF_H,
                 150, WG_KNOPF_H, "Jetzt ausfuehren", 0, 1);
        return;
    }
    if (defrag_status_anzeige == -3) {
        wg_text(x, ty, "Noch nicht gelaufen.", 1);
        wg_knopf(x + (int32_t)w - 12 - 150, y + (int32_t)h - 12 - WG_KNOPF_H,
                 150, WG_KNOPF_H, "Jetzt ausfuehren", 0, 1);
        return;
    }

    wg_text(x, ty, "Letztes Ergebnis:", 0);
    ty += zeile;

    char buf[64];
    char zahl[12]; int zi;

    #define DEFRAG_ZEILE(bezeichnung, wert) \
        zi = 0; \
        { uint32_t w2 = (wert); char rev[12]; int ri = 0; \
          if (w2 == 0) rev[ri++] = '0'; \
          while (w2 > 0) { rev[ri++] = (char)('0' + w2 % 10); w2 /= 10; } \
          while (ri > 0) zahl[zi++] = rev[--ri]; \
          zahl[zi] = 0; } \
        { int p = text_an(buf, 0, "  " bezeichnung ": ", sizeof(buf)); \
          text_an(buf, p, zahl, sizeof(buf)); } \
        wg_text(x, ty, buf, 1); \
        ty += zeile;

    DEFRAG_ZEILE("Dateien geprueft", defrag_letztes_ergebnis.dateien_geprueft)
    DEFRAG_ZEILE("Dateien verschoben", defrag_letztes_ergebnis.dateien_verschoben)
    DEFRAG_ZEILE("Cluster verschoben", defrag_letztes_ergebnis.cluster_verschoben)
    DEFRAG_ZEILE("Fehlgeschlagen", defrag_letztes_ergebnis.fehlgeschlagen)
    if (defrag_letztes_ergebnis.uebersprungen) { DEFRAG_ZEILE("Uebersprungen (geoeffnet)", defrag_letztes_ergebnis.uebersprungen) }

    #undef DEFRAG_ZEILE

    wg_knopf(x + (int32_t)w - 12 - 150, y + (int32_t)h - 12 - WG_KNOPF_H,
             150, WG_KNOPF_H, "Jetzt ausfuehren", 0, 1);
}

#define DEFRAG_SCHLIESSEN 1
#define DEFRAG_AUSFUEHREN 2

static struct wm_menubar defrag_menu = {
    .menu_count = 1,
    .menus = {
        { .title = "Datei", .item_count = 2, .items = {
            { "Jetzt ausfuehren", DEFRAG_AUSFUEHREN, 1, 0 },
            { "Schliessen", DEFRAG_SCHLIESSEN, 1, 0 },
        }}
    }
};

static void defrag_menu_click(int win_id, int item_id) {
    if (item_id == DEFRAG_SCHLIESSEN) {
        wm_destroy_window(win_id);
        defrag_win_id = -1;
    } else if (item_id == DEFRAG_AUSFUEHREN) {
        defrag_starten_angefragt();
    }
}

static void defrag_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        defrag_win_id = -1;
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    if (defrag_laeuft) return;   /* laeuft im Hintergrund — Knopf ist bewusst inaktiv, siehe defrag_paint() */

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox;
    int32_t ry = p2 - oy;

    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    if (wg_knopf_getroffen((int32_t)cw - 12 - 150, (int32_t)ch - 12 - WG_KNOPF_H,
                           150, WG_KNOPF_H, rx, ry)) {
        defrag_starten_angefragt();
    }
}

void programm_defrag_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SYSTEMWERKZEUGE)) return;
    if (defrag_win_id >= 0) {
        wm_focus_window(defrag_win_id);
        return;
    }

    defrag_win_id = wm_create_window("Defragmentierung", 180, 40, 420, 280, 0);
    if (defrag_win_id >= 0) {
        wm_set_menubar(defrag_win_id, &defrag_menu, defrag_menu_click);
        wm_menubar_knoepfe(defrag_win_id, 1);
        wm_set_paint_callback(defrag_win_id, defrag_paint);
        wm_set_event_callback(defrag_win_id, defrag_event);
    }
}

/* ═══════════════════════════════════════════
 * SYSTEMSTEUERUNG-APPLET "UPDATES" (Plan Abschnitt 8)
 *
 * Konfiguriert NUR die Quelle und den Auto-Suche-Schalter — die
 * eigentliche Update-Suche/-Installation passiert im Update-Programm
 * selbst (programm_update_open() oben). Getrennt gehalten, genau wie
 * bei "Eigene Treiber": Einstellung hier, Ausfuehrung dort.
 * ═══════════════════════════════════════════ */

static int updatecfg_win_id = -1;
WM_ID_REG(updatecfg_win_id)

static void updatecfg_ordner_eingegeben(const char* text) {
    struct update_einstellungen e;
    update_einstellungen_laden(&e);

    int len = strlen(text);
    if (len >= UPDATE_QUELLORDNER_LAENGE) len = UPDATE_QUELLORDNER_LAENGE - 1;
    memcpy(e.quellordner, text, (uint32_t)len);
    e.quellordner[len] = 0;

    update_einstellungen_speichern(&e);
    wm_mark_dirty();
}

static void updatecfg_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    struct update_einstellungen e;
    update_einstellungen_laden(&e);

    uint32_t zeile = 14;
    uint32_t ty = y;

    /* Hauptschalter, ganz oben — "Der Nutzer hat das letzte Wort,
     * immer": blockiert JEDE Suche (auch die manuelle), nicht nur
     * die automatische wie der Schalter weiter unten, siehe
     * update.h und update_jetzt_suchen() (dort durchgesetzt). */
    wg_haekchen(x, ty, "Updates deaktivieren", e.updates_deaktiviert, 1);
    ty += zeile + 4;
    wg_text(x, ty, "Blockiert jede Suche - auch die manuelle im", 1);
    ty += zeile;
    wg_text(x, ty, "Update-Programm. Jederzeit hier umkehrbar.", 1);
    ty += zeile + 12;

    wg_text(x, ty, "Update-Quelle", 0);
    ty += zeile;

    int std = !e.quellordner[0];
    wg_punkt(x, ty, "Standard (GitHub 95projects)", std, 1);
    ty += zeile;
    wg_punkt(x, ty, "Lokaler Ordner (Festplatte/USB-Stick)",
             !std && e.quelle_typ == UPDATE_QUELLE_LOKAL, 1);
    ty += zeile;
    wg_punkt(x, ty, "Netzwerk (HTTP/HTTPS-Server)",
             !std && e.quelle_typ == UPDATE_QUELLE_NETZWERK, 1);
    ty += zeile + 4;

    if (e.quellordner[0]) {
        char z[100];
        int p = text_an(z, 0, "  ", sizeof(z));
        p = text_an(z, p, e.quellordner, sizeof(z));
        wg_text(x, ty, z, 0);
    } else {
        wg_text(x, ty, "  " UPDATE_STANDARD_URL, 0);
    }
    ty += zeile + 4;
    wg_knopf(x, ty, 160, WG_KNOPF_H,
             e.quelle_typ == UPDATE_QUELLE_NETZWERK ? "Adresse aendern..." : "Ordner aendern...",
             0, 1);
    ty += WG_KNOPF_H + 12;

    wg_text(x, ty, "Gesucht wird nur, wenn du es anstoesst.", 1);
    ty += zeile + 12;

    wg_knopf(x, ty, 170, WG_KNOPF_H, "Update-Programm oeffnen", 0, 1);
}

#define UPDATECFG_DEAKTIVIEREN_Y (0)
#define UPDATECFG_TYP_STD_Y      (14 + 4 + 14 + 14 + 12 + 14)
#define UPDATECFG_TYP_LOKAL_Y    (UPDATECFG_TYP_STD_Y + 14)
#define UPDATECFG_TYP_NETZWERK_Y (UPDATECFG_TYP_LOKAL_Y + 14)
#define UPDATECFG_AENDERN_Y      (UPDATECFG_TYP_NETZWERK_Y + 14 + 4 + 14 + 4)
#define UPDATECFG_OEFFNEN_Y      (UPDATECFG_AENDERN_Y + WG_KNOPF_H + 12 + 14 + 12)

static void updatecfg_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        updatecfg_win_id = -1;
        return;
    }

    if (type == WM_EVENT_CLICK) {
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);
        int32_t rx = p1 - ox;
        int32_t ry = p2 - oy;

        if (wg_haekchen_getroffen(0, UPDATECFG_DEAKTIVIEREN_Y, "Updates deaktivieren", rx, ry)) {
            struct update_einstellungen e;
            update_einstellungen_laden(&e);
            e.updates_deaktiviert = !e.updates_deaktiviert;
            update_einstellungen_speichern(&e);
            wm_mark_dirty();
        } else if (wg_punkt_getroffen(0, UPDATECFG_TYP_STD_Y, "Standard (GitHub 95projects)", rx, ry)) {
            struct update_einstellungen e;
            update_einstellungen_laden(&e);
            e.quellordner[0] = 0;
            update_einstellungen_speichern(&e);
            wm_mark_dirty();
        } else if (wg_punkt_getroffen(0, UPDATECFG_TYP_LOKAL_Y,
                               "Lokaler Ordner (Festplatte/USB-Stick)", rx, ry)) {
            struct update_einstellungen e;
            update_einstellungen_laden(&e);
            e.quelle_typ = UPDATE_QUELLE_LOKAL;
            update_einstellungen_speichern(&e);
            wm_mark_dirty();
            if (!e.quellordner[0])   /* bisher Standard: ohne Angabe bliebe es dabei, also gleich danach fragen */
                programm_eingabe_open("Update-Quelle", "Ordner (z.B. D:\\UPDATE):", "", updatecfg_ordner_eingegeben, 1);
        } else if (wg_punkt_getroffen(0, UPDATECFG_TYP_NETZWERK_Y,
                                      "Netzwerk (HTTP/HTTPS-Server)", rx, ry)) {
            struct update_einstellungen e;
            update_einstellungen_laden(&e);
            e.quelle_typ = UPDATE_QUELLE_NETZWERK;
            update_einstellungen_speichern(&e);
            wm_mark_dirty();
            if (!e.quellordner[0])   /* bisher Standard: ohne Angabe bliebe es dabei, also gleich danach fragen */
                programm_eingabe_open("Update-Quelle", "Adresse (http:// oder https://):", "", updatecfg_ordner_eingegeben, 1);
        } else if (wg_knopf_getroffen(0, UPDATECFG_AENDERN_Y, 160, WG_KNOPF_H, rx, ry)) {
            struct update_einstellungen e;
            update_einstellungen_laden(&e);
            if (e.quelle_typ == UPDATE_QUELLE_NETZWERK) {
                programm_eingabe_open("Update-Quelle",
                    "Adresse (http:// oder https://):", e.quellordner,
                    updatecfg_ordner_eingegeben, 1);
            } else {
                programm_eingabe_open("Update-Quelle",
                    "Ordner (z.B. D:\\UPDATE):", e.quellordner,
                    updatecfg_ordner_eingegeben, 1);
            }
        } else if (wg_knopf_getroffen(0, UPDATECFG_OEFFNEN_Y, 170, WG_KNOPF_H, rx, ry)) {
            programm_update_open();
        }
    }
}

void programm_updatecfg_open(void) {
    if (updatecfg_win_id >= 0) {
        wm_focus_window(updatecfg_win_id);
        return;
    }

    updatecfg_win_id = wm_create_window("Updates", 200, 60, 560, 350, 0);
    if (updatecfg_win_id >= 0) {
        wm_set_paint_callback(updatecfg_win_id, updatecfg_paint);
        wm_set_event_callback(updatecfg_win_id, updatecfg_event);
    }
}

/* ═══════════════════════════════════════════
 * SYSTEMSTEUERUNG-APPLET "USB" — xHCI-BIOS-Handoff vs. BIOS-PS/2-
 * Emulation, siehe usbcfg.h fuer die volle Begruendung (Ruecksprache
 * mit dem Nutzer, Intel-Board mit "PS/2 Emulation" im BIOS).
 * ═══════════════════════════════════════════ */

static int usbcfg_win_id = -1;
WM_ID_REG(usbcfg_win_id)

static void usbcfg_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    struct usb_einstellungen u;
    usb_einstellungen_laden(&u);

    uint32_t zeile = 14;
    uint32_t ty = y;

    wg_text(x, ty, "PS/2-Maus beim letzten Start:", 0);
    ty += zeile;
    wg_text(x, ty, mouse_ps2_bestaetigt()
            ? "  Bestaetigt (echtes ACK erhalten)"
            : "  Nicht bestaetigt (kein ACK oder keine Maus)",
            1);
    ty += zeile + 12;

    wg_haekchen(x, ty, "USB trotzdem verwenden", u.usb_trotz_ps2_erzwingen, 1);
    ty += zeile + 4;
    wg_text(x, ty, "Manche Firmware (BIOS \"PS/2 Emulation\")", 1);
    ty += zeile;
    wg_text(x, ty, "uebersetzt eine USB-Tastatur/-Maus selbst in", 1);
    ty += zeile;
    wg_text(x, ty, "PS/2-Signale - Win95OS' eigener USB-Treiber", 1);
    ty += zeile;
    wg_text(x, ty, "wuerde ihr dafuer aber die Kontrolle ueber den", 1);
    ty += zeile;
    wg_text(x, ty, "Controller entziehen und diese Emulation damit", 1);
    ty += zeile;
    wg_text(x, ty, "zerstoeren. Deshalb: wird oben eine PS/2-Maus", 1);
    ty += zeile;
    wg_text(x, ty, "bestaetigt, laesst Win95OS USB standardmaessig", 1);
    ty += zeile;
    wg_text(x, ty, "in Ruhe - ausser dieser Schalter ist gesetzt", 1);
    ty += zeile;
    wg_text(x, ty, "(z.B. wegen eines USB-Sticks als Laufwerk).", 1);
    ty += zeile + 12;

    wg_text(x, ty, "Wirkt erst nach einem Neustart.", 1);
    ty += zeile + 14;

    wg_text(x, ty, "Thunderbolt/USB4:", 0); ty += zeile;
    if (zg_anzahl(ZG_THUNDERBOLT) == 0) { wg_text(x, ty, "  kein Hostrouter gefunden", 1); ty += zeile; }
    for (int i = 0; i < zg_anzahl(ZG_THUNDERBOLT); i++) { wg_text(x, ty, zg_zeile(ZG_THUNDERBOLT, i), 1); ty += zeile; }
    if (zg_anzahl(ZG_THUNDERBOLT)) { wg_text(x, ty, "  Kein Treiber: nur Geraete, die die Firmware", 1); ty += zeile; wg_text(x, ty, "  selbst freigibt, erscheinen als PCI-Geraete.", 1); ty += zeile; }
    ty += 6;
    wg_text(x, ty, "USB-C-Steuerung:", 0); ty += zeile;
    if (zg_anzahl(ZG_USBC) == 0) { wg_text(x, ty, "  keine UCSI-Schnittstelle in der ACPI", 1); ty += zeile; }
    for (int i = 0; i < zg_anzahl(ZG_USBC); i++) { wg_text(x, ty, zg_zeile(ZG_USBC, i), 1); ty += zeile; }
    if (zg_anzahl(ZG_USBC)) { wg_text(x, ty, "  Rollen und Ladeleistung: noch kein Treiber.", 1); ty += zeile; }
}

#define USBCFG_SCHALTER_Y (14 * 2 + 12)

static void usbcfg_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        usbcfg_win_id = -1;
        return;
    }

    if (type == WM_EVENT_CLICK) {
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);
        int32_t rx = p1 - ox;
        int32_t ry = p2 - oy;

        if (wg_haekchen_getroffen(0, USBCFG_SCHALTER_Y, "USB trotzdem verwenden", rx, ry)) {
            struct usb_einstellungen u;
            usb_einstellungen_laden(&u);
            u.usb_trotz_ps2_erzwingen = !u.usb_trotz_ps2_erzwingen;
            usb_einstellungen_speichern(&u);
            wm_mark_dirty();
        }
    }
}

void programm_usbcfg_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SYSTEMWERKZEUGE)) return;
    if (usbcfg_win_id >= 0) {
        wm_focus_window(usbcfg_win_id);
        return;
    }

    usbcfg_win_id = wm_create_window("USB", 200, 60, 400, 440, 0);
    if (usbcfg_win_id >= 0) {
        wm_set_paint_callback(usbcfg_win_id, usbcfg_paint);
        wm_set_event_callback(usbcfg_win_id, usbcfg_event);
    }
}

/* ═══════════════════════════════════════════
 * SYSTEMSTEUERUNG-APPLET "WIEDERHERSTELLUNG"
 *
 * GRUNDREGEL (Quadrat): nichts hier laeuft von selbst. Beide Haken sind
 * standardmaessig AUS; Sicherung und Neustarts passieren nur auf
 * Knopfdruck. Siehe wiederherstellung.h.
 * ═══════════════════════════════════════════ */

#define WH_Y_STATUS   0
#define WH_Y_HAKEN1   74
#define WH_Y_HAKEN2   130
#define WH_Y_KNOPF1   180
#define WH_Y_KNOPF2   212
#define WH_Y_KNOPF3   244
#define WH_KNOPF_W    300
#define WH_Y_WAHL     228
#define WH_TXT_SICHERN  "Letzte funktionierende Version automatisch sichern"
#define WH_TXT_REPARATUR "Automatische Wiederherstellung anbieten"

static const char* wh_meldung = 0;
static char wh_wahl[WH_GEN_MAX][32];
static int wh_wahl_n = 0;
static int wh_frage = 0;          /* 1 = Rueckfrage "Sicherung zurueckspielen?" offen */
#define WH_X2 282
#undef  WH_KNOPF_W
#define WH_KNOPF_W 270
#define WH_Y_MELD 278

static int wh_an(char* z, int n, const char* t) { while (*t && n < 94) z[n++] = *t++; return n; }
/* "23.12.2026 18:15, v0.3.2" */
static int wh_stand_text(char* z, int n, const struct wh_gen* g) {
    n = wh_an(z, n, g->datum[0] ? g->datum : "?");
    if (g->version[0]) { n = wh_an(z, n, ", v"); n = wh_an(z, n, g->version); }
    else n = wh_an(z, n, tr(", Version unbekannt"));
    return n;
}

void wh_seite_zeichnen(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    uint8_t cfg = wh_cfg_laden();
    int via = wh_via_bootmanager();

    const struct wh_gen* g;
    int gn = wh_staende(&g);
    if (gn > 2) gn = 2;

    wg_text(x, y + WH_Y_STATUS, via ? "Gestartet ueber den Bootmanager: ja"
                                    : "Gestartet ueber den Bootmanager: nein", 0);
    {
        char z[96]; int n = wh_an(z, 0, tr("Dieses System: v")); n = wh_an(z, n, WIN95OS_VERSION); z[n] = 0;
        wg_text(x, y + WH_Y_STATUS + 14, z, 0);
        for (int i = 0; i < gn; i++) {
            n = wh_an(z, 0, tr(i ? "Sicherung 2: " : "Sicherung 1: "));
            n = wh_stand_text(z, n, &g[i]);
            if (g[i].pruef == WH_PRUEF_OK) n = wh_an(z, n, " - ok");
            else if (g[i].pruef == WH_PRUEF_OHNE_SUMME) n = wh_an(z, n, tr(" - ohne Pruefsumme"));
            else if (g[i].pruef == WH_PRUEF_KAPUTT) n = wh_an(z, n, tr(" - BESCHAEDIGT"));
            z[n] = 0;
            wg_text(x, y + WH_Y_STATUS + 28 + i * 14, z, 0);
        }
        if (!gn) wg_text(x, y + WH_Y_STATUS + 28, "Sicherung vorhanden: nein", 0);
    }
    wg_text(x, y + WH_Y_STATUS + 58, "Nichts hier laeuft von selbst, ausser du setzt einen Haken.", 1);

    wg_haekchen(x, y + WH_Y_HAKEN1, WH_TXT_SICHERN, (cfg & WH_AUTO_SICHERN) != 0, 1);
    wg_text(x + 20, y + WH_Y_HAKEN1 + 18, "Nach einem gelungenen Start wird der Kernel", 1);
    wg_text(x + 20, y + WH_Y_HAKEN1 + 32, "nach C:\\WIN95OS\\SICHERUNG kopiert.", 1);

    wg_haekchen(x, y + WH_Y_HAKEN2, WH_TXT_REPARATUR, (cfg & WH_AUTO_REPARATUR) != 0, 1);
    wg_text(x + 20, y + WH_Y_HAKEN2 + 18, "Der Bootmanager zaehlt Fehlstarts und fragt nach", 1);
    wg_text(x + 20, y + WH_Y_HAKEN2 + 32, "dem dritten, ob er wiederherstellen soll.", 1);

    int laeuft = wh_sicherung_laeuft();
    if (wh_frage) {
        wg_text(x, y + WH_Y_KNOPF1, "Kernel und, falls gesichert, Bootloader werden durch die gesicherten", 0);
        wg_text(x, y + WH_Y_KNOPF1 + 14, "Dateien ersetzt; die jetzigen werden nicht zusaetzlich gesichert.", 0);
        wg_text(x, y + WH_Y_KNOPF1 + 28, "Wirkt ab dem naechsten Start.", 1);
        for (int i = 0; i < wh_wahl_n; i++) {
            char z[96]; int n = wh_an(z, 0, i ? "2: " : "1: ");
            for (int k = 0; k < gn; k++) if (!strcmp(g[k].name, wh_wahl[i])) n = wh_stand_text(z, n, &g[k]);
            z[n] = 0;
            wg_knopf(x, y + WH_Y_WAHL + i * 30, 300, WG_KNOPF_H, z, 0, 1);
        }
        wg_knopf(x, y + WH_Y_WAHL + wh_wahl_n * 30 + 6, 140, WG_KNOPF_H, "Abbrechen", 0, 1);
        return;
    }
    wg_knopf(x, y + WH_Y_KNOPF1, WH_KNOPF_W, WG_KNOPF_H, "Sicherung jetzt anlegen", 0, !laeuft);
    wg_knopf(x + WH_X2, y + WH_Y_KNOPF1, WH_KNOPF_W, WG_KNOPF_H, "Sicherung zurueckspielen...", 0, gn && !laeuft);
    wg_knopf(x, y + WH_Y_KNOPF2, WH_KNOPF_W, WG_KNOPF_H, "Neustart: Erweiterter Start...", 0, via && !laeuft);
    wg_knopf(x + WH_X2, y + WH_Y_KNOPF2, WH_KNOPF_W, WG_KNOPF_H, "Neustart: Wiederherstellung...", 0, via && !laeuft);

    wg_knopf(x, y + WH_Y_KNOPF3, WH_KNOPF_W, WG_KNOPF_H, "Erweiterte Sicherung...", 0, 1);
    wg_knopf(x + WH_X2, y + WH_Y_KNOPF3, WH_KNOPF_W, WG_KNOPF_H, "Sicherung pruefen", 0, gn && !laeuft);

    if (laeuft) {
        char z[48];
        int n = 0; const char* t = wh_auftrag_art() == WH_ART_ZURUECK ? "Zurueckspielen laeuft... "
                                 : wh_auftrag_art() == WH_ART_PRUEFEN ? "Pruefung laeuft... " : "Sicherung laeuft... ";
        t = tr(t);
        while (t[n]) { z[n] = t[n]; n++; }
        int p = wh_sicherung_prozent();
        if (p >= 100) z[n++] = '1', z[n++] = '0', z[n++] = '0';
        else { if (p >= 10) z[n++] = (char)('0' + p / 10); z[n++] = (char)('0' + p % 10); }
        z[n++] = ' '; z[n++] = '%'; z[n] = 0;
        wg_text(x, y + WH_Y_MELD, z, 0);
    } else if (wh_meldung && wh_sicherung_ergebnis() == 0) {
        wg_text(x, y + WH_Y_MELD, wh_auftrag_art() == WH_ART_ZURUECK ? "Sicherung zurueckgespielt. Wirkt ab dem naechsten Start."
                                  : wh_auftrag_art() == WH_ART_PRUEFEN ? "Pruefung beendet." : "Sicherung angelegt.", 0);
    } else if (wh_meldung && wh_sicherung_ergebnis() < 0) {
        wg_text(x, y + WH_Y_MELD, wh_auftrag_art() == WH_ART_ZURUECK ? "Zurueckspielen fehlgeschlagen."
                                  : wh_auftrag_art() == WH_ART_PRUEFEN ? "Pruefung fehlgeschlagen." : "Sicherung fehlgeschlagen.", 0);
    } else if (wh_meldung) wg_text(x, y + WH_Y_MELD, wh_meldung, 0);
    else if (!via)
        wg_text(x, y + WH_Y_MELD, "Die Neustart-Knoepfe brauchen den Bootmanager.", 1);
}

/* rx/ry relativ zur Seite */
void wh_seite_klick(int32_t rx, int32_t ry) {
    uint8_t cfg = wh_cfg_laden();
    int via = wh_via_bootmanager(), frei = !wh_sicherung_laeuft();

    if (wg_haekchen_getroffen(0, WH_Y_HAKEN1, WH_TXT_SICHERN, rx, ry)) {
        wh_cfg_speichern(cfg ^ WH_AUTO_SICHERN);
        wh_meldung = 0;
    } else if (wg_haekchen_getroffen(0, WH_Y_HAKEN2, WH_TXT_REPARATUR, rx, ry)) {
        wh_cfg_speichern(cfg ^ WH_AUTO_REPARATUR);
        wh_meldung = 0;
    } else if (wh_frage) {
        for (int i = 0; i < wh_wahl_n; i++)
            if (wg_knopf_getroffen(0, WH_Y_WAHL + i * 30, 300, WG_KNOPF_H, rx, ry)) {
                wh_frage = 0; wh_meldung = "x";
                wh_zurueckspielen_starten(wh_wahl[i]);
                return;
            }
        if (wg_knopf_getroffen(0, WH_Y_WAHL + wh_wahl_n * 30 + 6, 140, WG_KNOPF_H, rx, ry)) wh_frage = 0;
    } else if (frei && wg_knopf_getroffen(0, WH_Y_KNOPF1, WH_KNOPF_W, WG_KNOPF_H, rx, ry)) {
        wh_meldung = "x";   /* Merker: Ergebnis nach Ende anzeigen */
        wh_sicherung_starten();
    } else if (frei && wg_knopf_getroffen(WH_X2, WH_Y_KNOPF1, WH_KNOPF_W, WG_KNOPF_H, rx, ry)) {
        const struct wh_gen* g;
        int gn = wh_staende(&g);
        wh_wahl_n = gn > 2 ? 2 : gn;
        for (int i = 0; i < wh_wahl_n; i++) memcpy(wh_wahl[i], g[i].name, 32);
        wh_frage = wh_wahl_n > 0;
    } else if (frei && wg_knopf_getroffen(WH_X2, WH_Y_KNOPF3, WH_KNOPF_W, WG_KNOPF_H, rx, ry)) {
        if (wh_pruefen_starten() == 0) wh_meldung = "x";
    } else if (wg_knopf_getroffen(0, WH_Y_KNOPF3, WH_KNOPF_W, WG_KNOPF_H, rx, ry)) {
        programm_sicherung_erw_open();
    } else if (via && frei && wg_knopf_getroffen(0, WH_Y_KNOPF2, WH_KNOPF_W, WG_KNOPF_H, rx, ry)) {
        if (wh_neustart_in('E') < 0) wh_meldung = "Neustart nicht moeglich.";
    } else if (via && frei && wg_knopf_getroffen(WH_X2, WH_Y_KNOPF2, WH_KNOPF_W, WG_KNOPF_H, rx, ry)) {
        if (wh_neustart_in('R') < 0) wh_meldung = "Neustart nicht moeglich.";
    }
    wm_mark_dirty();
}

void programm_wiederherstellung_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SYSTEMWERKZEUGE)) return;
    wh_meldung = 0;
    wh_frage = 0;
    wiederherstellung_fenster_open();
}


/* ═══════════════════════════════════════════
 * SYSTEMSTEUERUNG-APPLET "NETZWERK" (Phase 8b)
 *
 * Feste IP-Konfiguration (Plan Abschnitt 13/14, Punkt 7) UND, seit
 * DHCP fertig ist, ein "> Per DHCP konfigurieren"-Knopf statt eines
 * Schalters — bewusst eine einmalige Aktion statt eines dauerhaften
 * "DHCP an/aus"-Zustands, weil ein DHCP-Lease per Definition nicht
 * dauerhaft gespeichert wird (siehe dhcp.h) und ein Schalter, der
 * suggeriert "DHCP ist jetzt permanent aktiv", das falsch abbilden
 * wuerde. Ein Klick fragt einmal, das Ergebnis gilt fuer die
 * laufende Sitzung — genau wie beim 'dhcp'-Shell-Kommando.
 *
 * Ausdruecklich ZUSAETZLICH zum 'ipconfig'-Shell-Kommando, nicht als
 * Ersatz dafuer — "der Nutzer hat das letzte Wort, immer", beide Wege
 * bleiben bestehen. Applet und Kommando teilen sich denselben
 * Unterbau (ip_konfig_setzen()/ip_konfig_speichern() in ip.c), keine
 * doppelte Logik. */

static int netcfg_win_id = -1;
WM_ID_REG(netcfg_win_id)
static int netcfg_details = 0;
static void netcfg_fenster_neu(void);
static char netcfg_dhcp_status[64] = "";
static volatile int netcfg_dhcp_laeuft = 0;
static volatile int netcfg_dhcp_ergebnis = -1;   /* -1 = (noch) kein Ergebnis, 0 = fehlgeschlagen, 1 = ok */

static void netcfg_dhcp_entry(void) {
    kernel_lock();   /* wie scandisk_hintergrund_entry(): Treiber/VFS/Netz sind nur unter der Kernel-Sperre sicher */
    struct netdev* dev = netdev_default();
    int ok = 0;
    if (dev) { dhcp_kooperativ = 1; ok = dhcp_konfigurieren(dev, 1400); dhcp_kooperativ = 0; }
    kernel_unlock();
    netcfg_dhcp_ergebnis = ok ? 1 : 0;
    netcfg_dhcp_laeuft = 0;
    task_exit();
}

/* DHCP als Hintergrund-Task starten (gemeinsam fuer den Knopf im Applet und den automatischen Start beim Booten). Gibt 1 zurueck,
 * wenn ein Lauf gestartet wurde oder schon laeuft. */
static int netcfg_dhcp_starten(const char* status) {
    if (netcfg_dhcp_laeuft) return 1;
    text_an(netcfg_dhcp_status, 0, status, sizeof(netcfg_dhcp_status));
    netcfg_dhcp_ergebnis = -1;
    netcfg_dhcp_laeuft = 1;
    if (task_create_kernel("dhcp_bg", netcfg_dhcp_entry) < 0) {
        netcfg_dhcp_laeuft = 0;
        text_an(netcfg_dhcp_status, 0, "Konnte den DHCP-Vorgang nicht starten.", sizeof(netcfg_dhcp_status));
        return 0;
    }
    return 1;
}

/* Einmal beim ersten Durchlauf der Hauptschleife: DHCP beim Start, WENN eine Ethernet-Karte (kein WLAN) mit Treiber da ist und
 * der Nutzer KEINE feste Adresse gespeichert hat. Eine gespeicherte feste Konfiguration (C:\WIN95OS\NETWORK.CFG, vom Nutzer im
 * Applet oder mit "ipconfig" gesetzt) bleibt unberuehrt -- der Nutzer hat das letzte Wort; DHCP-Ergebnisse werden nie
 * gespeichert. Alles, was hier passiert (oder nicht), steht ehrlich in "Details >>" des Browsers und im Applet. */
static void netcfg_pruef_warte(void) {
    int lt = kernel_lock_ganz_freigeben();
    task_yield();
    __asm__ volatile("pause");
    kernel_lock_wieder_holen(lt);
}

/* ─── Adresspruefung der gespeicherten/eingegebenen festen Adresse + DHCP-Verlaengerung (Hintergrund-Tasks) ─── */
static volatile int netcfg_pruef_laeuft = 0;
static volatile int netcfg_pruef_ergebnis = -99;   /* -99 = keins; sonst ARP_PRUEFUNG_* */
static uint8_t netcfg_pruef_mac[6];
static uint8_t netcfg_pruef_ip[4];

static void netcfg_pruef_entry(void) {
    kernel_lock();
    struct netdev* dev = netdev_default();
    int r = ARP_PRUEFUNG_KEIN_SENDEN;
    uint8_t mac[6] = {0,0,0,0,0,0};
    if (dev) {
        dhcp_kooperativ = 1;   /* gleiches Warte-Muster wie DHCP: Sperre freigeben, yield */
        const struct ip_konfig* k = ip_konfig_get();
        for (int i = 0; i < 4; i++) netcfg_pruef_ip[i] = k->ip[i];
        r = arp_adresse_pruefen(dev, netcfg_pruef_ip, mac, netcfg_pruef_warte);
        dhcp_kooperativ = 0;
        if (r == ARP_PRUEFUNG_KEINE_ANTWORT) arp_ankuendigen(dev, netcfg_pruef_ip);
    }
    for (int i = 0; i < 6; i++) netcfg_pruef_mac[i] = mac[i];
    kernel_unlock();
    netcfg_pruef_ergebnis = r;
    netcfg_pruef_laeuft = 0;
    task_exit();
}

static void netcfg_adresse_pruefen_starten(const char* anlass) {
    (void)anlass;
    if (netcfg_pruef_laeuft) return;
    netcfg_pruef_ergebnis = -99;
    netcfg_pruef_laeuft = 1;
    if (task_create_kernel("arp_pruef", netcfg_pruef_entry) < 0) netcfg_pruef_laeuft = 0;
}

static volatile int netcfg_erneuern_laeuft = 0;
static volatile int netcfg_erneuern_ergebnis = -99;
static void netcfg_erneuern_entry(void) {
    kernel_lock();
    struct netdev* dev = netdev_default();
    int r = 0;
    if (dev) { dhcp_kooperativ = 1; r = dhcp_erneuern(dev, 300); dhcp_kooperativ = 0; }
    kernel_unlock();
    netcfg_erneuern_ergebnis = r;
    netcfg_erneuern_laeuft = 0;
    task_exit();
}

static int netcfg_boot_dhcp_geprueft = 0;
static void netcfg_dhcp_beim_start(void) {
    struct netdev* dev = netdev_default();
    if (!dev) return;   /* keine Netzwerkkarte (oder Offline-Modus): nichts zu melden */
    if (dev->name[0] == 'w') {   /* "wlan_...": WLAN braucht erst "Verbinden" im WLAN-Fenster */
        netz_diag("DHCP beim Start: Standardkarte ist WLAN, uebersprungen:", dev->name, -1, -1);
        return;
    }
    if (ip_konfig_get()->konfiguriert) {
        netz_diag(ip_quelle_get() == IP_QUELLE_FEST ? "DHCP beim Start uebersprungen: feste Adresse aus NETWORK.CFG (ipconfig dhcp loescht sie):"
                                                     : "DHCP beim Start uebersprungen: Adresse schon gesetzt:", dev->name, -1, -1);
        if (ip_quelle_get() == IP_QUELLE_FEST) netcfg_adresse_pruefen_starten("Start");
        return;
    }
    if (ip_konfig_unvollstaendig_gelesen())
        netz_diag("NETWORK.CFG ist unvollstaendig (IP oder Netzmaske leer) und wird nicht angewendet:", dev->name, -1, -1);
    netz_diag("DHCP beim Start: suche Server auf", dev->name, -1, -1);
    netcfg_dhcp_starten("Suche DHCP-Server (Start)...");
}

/* Von der Hauptschleife aufgerufen: Boot-DHCP anstossen und das Ergebnis eines DHCP-Vorgangs anzeigen. */
void programm_netzwerk_tick(void) {
    if (!netcfg_boot_dhcp_geprueft) { netcfg_boot_dhcp_geprueft = 1; netcfg_dhcp_beim_start(); }
    if (netcfg_pruef_ergebnis != -99 && !netcfg_pruef_laeuft) {
        int r = netcfg_pruef_ergebnis; netcfg_pruef_ergebnis = -99;
        char z[sizeof(netcfg_dhcp_status)]; int q = 0;
        if (r == ARP_PRUEFUNG_BELEGT) {
            q = text_an(z, q, "Adresse belegt: Geraet mit MAC ..:", sizeof(z));
            static const char hx[] = "0123456789ABCDEF";
            char m[8] = { hx[netcfg_pruef_mac[4] >> 4], hx[netcfg_pruef_mac[4] & 15], ':', hx[netcfg_pruef_mac[5] >> 4], hx[netcfg_pruef_mac[5] & 15], 0 };
            q = text_an(z, q, m, sizeof(z));
            text_an(z, q, " antwortet.", sizeof(z));
            netz_diag("ADRESSE BELEGT: ein anderes Geraet antwortet auf unsere IP (letztes Byte, MAC-Bytes 4/5):", 0, netcfg_pruef_ip[3],
                      (long)(netcfg_pruef_mac[4] * 256 + netcfg_pruef_mac[5]));
        } else if (r == ARP_PRUEFUNG_KEINE_ANTWORT) {
            text_an(z, 0, "Adresspruefung: keine Antwort (Adresse bleibt gesetzt).", sizeof(z));
            netz_diag("Adresspruefung der festen Adresse: keine Antwort (beweist nicht, dass sie frei ist), letztes Byte:", 0, netcfg_pruef_ip[3], -1);
        } else if (r == ARP_PRUEFUNG_KEIN_SENDEN) {
            text_an(z, 0, "Adresspruefung nicht moeglich: Karte sendet nicht.", sizeof(z));
            netz_diag("Adresspruefung nicht moeglich: keine Karte oder sie hat nichts gesendet", 0, -1, -1);
        } else {
            z[0] = 0;
        }
        if (z[0]) text_an(netcfg_dhcp_status, 0, z, sizeof(netcfg_dhcp_status));
        wm_mark_dirty();
    }
    if (netcfg_erneuern_ergebnis != -99 && !netcfg_erneuern_laeuft) {
        int r = netcfg_erneuern_ergebnis; netcfg_erneuern_ergebnis = -99;
        text_an(netcfg_dhcp_status, 0, r == 1 ? "DHCP-Lease verlaengert." : r == -1 ? "DHCP: Verlaengerung abgelehnt (NAK), Adresse bleibt." : "DHCP: Verlaengerung ohne Antwort, Adresse bleibt.", sizeof(netcfg_dhcp_status));
        wm_mark_dirty();
    }
    if (!netcfg_erneuern_laeuft && !netcfg_dhcp_laeuft && !netcfg_pruef_laeuft && dhcp_erneuerung_faellig()) {
        netcfg_erneuern_laeuft = 1;
        if (task_create_kernel("dhcp_erneuern", netcfg_erneuern_entry) < 0) netcfg_erneuern_laeuft = 0;
    }
    if (netcfg_dhcp_ergebnis < 0) return;
    /* Hat ein anderer Weg (Shell, WLAN, spaeterer Versuch) inzwischen eine Adresse gesetzt, ist "kein Server" nicht mehr wahr. */
    if (!netcfg_dhcp_ergebnis && ip_konfig_get()->konfiguriert && ip_quelle_get() == IP_QUELLE_DHCP) netcfg_dhcp_ergebnis = 1;
    text_an(netcfg_dhcp_status, 0, netcfg_dhcp_ergebnis ? "DHCP erfolgreich (nur diese Sitzung, nicht gespeichert)." : "Kein DHCP-Server gefunden oder abgelehnt.", sizeof(netcfg_dhcp_status));
    {
        const struct ip_konfig* k = ip_konfig_get();
        netz_diag(netcfg_dhcp_ergebnis ? "DHCP: Adresse erhalten, IP letztes Byte:" : "DHCP: kein Server gefunden oder abgelehnt (Kabel/Router?)", 0,
                  netcfg_dhcp_ergebnis ? (long)k->ip[3] : -1, -1);
    }
    netcfg_dhcp_ergebnis = -1;
    wm_mark_dirty();
}

/* Netzlaufwerk verbinden (Netzwerkordner-Plan, Schritt E) — siehe
 * unten bei "NETZLAUFWERK VERBINDEN". */
static char netz_mount_status[80] = "";

/* Aktuell gemountete Netzlaufwerke ermitteln (fuer Anzeige UND
 * Klick-Hittest — DIESELBE Funktion in netcfg_paint() UND
 * netcfg_event() aufgerufen, damit beide garantiert dieselbe
 * Zeilenzahl annehmen und das Layout nicht auseinanderlaeuft). */
static int netz_gemountete_zaehlen(char* buchstaben_out, int max) {
    char alle[8];
    int n = vfs_laufwerke_auflisten(alle, (int)sizeof(alle));
    int m = 0;
    for (int i = 0; i < n && m < max; i++) {
        if (vfs_netzlaufwerk_info(alle[i], 0, 0)) buchstaben_out[m++] = alle[i];
    }
    return m;
}

/* Lokaler Y-Versatz (dieselbe lokale Koordinate wie
 * NETCFG_DHCP_BUTTON_OFFSET) des "Netzlaufwerk verbinden..."-Knopfs
 * — haengt von der Zeilenzahl ab (siehe netcfg_paint()), deshalb kein
 * fester #define wie bei den anderen Feldern. */
static uint32_t netz_button_offset(int netz_zeilen) {
    int zeilen_hoehe = (netz_zeilen > 0 ? netz_zeilen : 1) * 14;
    return 226 + (uint32_t)zeilen_hoehe + 6;
}

#define NETCFG_DHCP_BUTTON_OFFSET 98   /* siehe netcfg_paint(): lokaler Offset relativ zum Feldbereich, gleiche Basis wie NETCFG_ZEILE_* */

/* Eingabe eines Feldes: ungueltig -> Feld bleibt beim alten Wert UND der Status sagt es (Design-Regel 5: eine fehlgeschlagene
 * Aktion sagt, was passiert ist). Gespeichert wird nur eine vollstaendige Konfiguration (IP, Netzmaske, Gateway); sonst gilt sie
 * nur fuer diese Sitzung und der Status nennt, was fehlt. Nach dem Speichern prueft ein Hintergrund-Task per ARP, ob die Adresse
 * schon von einem anderen Geraet benutzt wird (netcfg_adresse_pruefen_starten) -- die Adresse wird dadurch nie veraendert. */
static void netcfg_adresse_pruefen_starten(const char* anlass);

static int netcfg_ungueltig(const char* text, const char* feld) {
    char z[sizeof(netcfg_dhcp_status)];
    int p = text_an(z, 0, "\"", sizeof(z));
    char kurz[24]; int n = 0;
    while (text && text[n] && n < 23) { kurz[n] = text[n]; n++; }
    kurz[n] = 0;
    p = text_an(z, p, kurz, sizeof(z));
    p = text_an(z, p, "\" ist keine gueltige Adresse (", sizeof(z));
    p = text_an(z, p, feld, sizeof(z));
    text_an(z, p, "), nicht uebernommen.", sizeof(z));
    text_an(netcfg_dhcp_status, 0, z, sizeof(netcfg_dhcp_status));
    wm_mark_dirty();
    return 0;
}

static void netcfg_uebernehmen(void) {
    const struct ip_konfig* k = ip_konfig_get();
    int ip_da = k->ip[0] || k->ip[1] || k->ip[2] || k->ip[3];
    int maske_da = k->netzmaske[0] || k->netzmaske[1] || k->netzmaske[2] || k->netzmaske[3];
    int gw_da = k->gateway[0] || k->gateway[1] || k->gateway[2] || k->gateway[3];
    if (!ip_da || !maske_da || !gw_da) {
        const char* fehlt = !ip_da ? "IP-Adresse" : !maske_da ? "Netzmaske" : "Gateway";
        char z[sizeof(netcfg_dhcp_status)];
        int p = text_an(z, 0, "Nicht gespeichert, es fehlt noch: ", sizeof(z));
        text_an(z, p, fehlt, sizeof(z));
        text_an(netcfg_dhcp_status, 0, z, sizeof(netcfg_dhcp_status));
        wm_mark_dirty();
        return;
    }
    if (ip_konfig_speichern() != 0) {
        text_an(netcfg_dhcp_status, 0, "Gilt nur jetzt: Speichern in NETWORK.CFG fehlgeschlagen.", sizeof(netcfg_dhcp_status));
        wm_mark_dirty();
        return;
    }
    text_an(netcfg_dhcp_status, 0, "Gespeichert (C:\\WIN95OS\\SYSTEM\\NETWORK.CFG). Pruefe, ob die Adresse belegt ist...", sizeof(netcfg_dhcp_status));
    netcfg_adresse_pruefen_starten("Eingabe");
    wm_mark_dirty();
}

static void netcfg_ip_eingegeben(const char* text) {
    uint8_t ip[4];
    if (!ip_aus_string(text, ip)) { netcfg_ungueltig(text, "IP-Adresse"); return; }
    const struct ip_konfig* k = ip_konfig_get();
    ip_konfig_setzen(ip, k->netzmaske, k->gateway, k->dns);
    netcfg_uebernehmen();
}

static void netcfg_maske_eingegeben(const char* text) {
    uint8_t maske[4];
    if (!ip_aus_string(text, maske)) { netcfg_ungueltig(text, "Netzmaske"); return; }
    const struct ip_konfig* k = ip_konfig_get();
    ip_konfig_setzen(k->ip, maske, k->gateway, k->dns);
    netcfg_uebernehmen();
}

static void netcfg_gateway_eingegeben(const char* text) {
    uint8_t gw[4];
    if (!ip_aus_string(text, gw)) { netcfg_ungueltig(text, "Gateway"); return; }
    const struct ip_konfig* k = ip_konfig_get();
    ip_konfig_setzen(k->ip, k->netzmaske, gw, k->dns);
    netcfg_uebernehmen();
}

static void netcfg_dns_eingegeben(const char* text) {
    uint8_t dns[4];
    if (!ip_aus_string(text, dns)) { netcfg_ungueltig(text, "DNS-Server"); return; }
    const struct ip_konfig* k = ip_konfig_get();
    ip_konfig_setzen(k->ip, k->netzmaske, k->gateway, dns);
    netcfg_uebernehmen();
}

#define NETCFG_ZEILE_IP      14
#define NETCFG_ZEILE_MASKE   (14 * 2)
#define NETCFG_ZEILE_GATEWAY (14 * 3)
#define NETCFG_ZEILE_DNS     (14 * 4)

static void netcfg_feld_zeichnen(uint32_t x, uint32_t ty, const char* label,
                                 const uint8_t feld[4], int konfiguriert) {
    char z[64];
    int p = text_an(z, 0, label, sizeof(z));
    if (konfiguriert) {
        char ip_text[16];
        ip_zu_string(feld, ip_text);
        p = text_an(z, p, ip_text, sizeof(z));
    } else {
        p = text_an(z, p, "(nicht eingerichtet)", sizeof(z));
    }
    wg_text(x, ty, z, !konfiguriert);
}

static void netcfg_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    if (netcfg_dhcp_laeuft || netcfg_pruef_laeuft || netcfg_erneuern_laeuft) wg_zeiger_bereich((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, CURSOR_ARBEIT);   /* arbeitet im Hintergrund */

    const struct ip_konfig* k = ip_konfig_get();
    int karten = netdev_anzahl();

    uint32_t ty = y;
    if (karten == 0) {
        wg_text(x, ty, "Keine Netzwerkkarte gefunden.", 1);
    } else {
        struct netdev* dev = netdev_get(0);
        char z[48];
        int p = text_an(z, 0, "Karte: ", sizeof(z));
        text_an(z, p, dev ? dev->name : "?", sizeof(z));
        wg_text(x, ty, z, 0);
    }
    ty += 14 + 6;

    netcfg_feld_zeichnen(x, ty + NETCFG_ZEILE_IP - 14, "IP-Adresse:   ", k->ip, k->konfiguriert);
    netcfg_feld_zeichnen(x, ty + NETCFG_ZEILE_MASKE - 14, "Netzmaske:    ", k->netzmaske, k->konfiguriert);
    netcfg_feld_zeichnen(x, ty + NETCFG_ZEILE_GATEWAY - 14, "Gateway:      ", k->gateway, k->konfiguriert);
    netcfg_feld_zeichnen(x, ty + NETCFG_ZEILE_DNS - 14, "DNS-Server:   ", k->dns, k->konfiguriert);

    ty += 14 * 5 + 10;
    wg_text(x, ty, "Zum Aendern auf eine Zeile klicken.", 1);
    ty += 14 + 4;
    wg_knopf(x, ty, 170, WG_KNOPF_H, "Per DHCP konfigurieren", 0, 1);
    ty += WG_KNOPF_H + 4;
    wg_text(x, ty, netcfg_dhcp_status[0] ? netcfg_dhcp_status : "", 1);
    ty += 14 + 6;
    wg_text(x, ty, "Gleichwertig zum 'ipconfig'-Shell-Kommando.", 1);
    ty += 14 + 10;
    wg_text(x, ty, "User-Agent (Browser-Kennung; bei Status 403 einmal kompatibel):", 1);
    ty += 14 + 2;
    wg_text(x, ty, HTTP_USER_AGENT, 0);

    ty += 14 + 10;
    wg_text(x, ty, "Netzlaufwerke:", 1);
    ty += 14 + 2;
    char netz_buchstaben[8];
    int netz_zeilen = netz_gemountete_zaehlen(netz_buchstaben, (int)sizeof(netz_buchstaben));
    if (netz_zeilen == 0) {
        wg_text(x, ty, "(keine)", 1);
        ty += 14;
    } else {
        for (int i = 0; i < netz_zeilen; i++) {
            char z[96];
            int p = 0;
            z[p++] = netz_buchstaben[i]; z[p++] = ':'; z[p++] = ' '; z[p++] = '-'; z[p++] = '>'; z[p++] = ' '; z[p] = 0;
            netzlw_beschreibung(netz_buchstaben[i], z + p, (int)sizeof(z) - p);
            wg_text(x, ty, z, 0);
            ty += 14;
        }
    }
    ty += 6;
    wg_knopf(x, ty, 170, WG_KNOPF_H, "Netzlaufwerk verbinden...", 0, 1);
    ty += WG_KNOPF_H + 4;
    wg_text(x, ty, netz_mount_status, 1);

    /* "Details"-Knopf: LAN-Diagnose (Intel e1000/I219) nur auf Wunsch sichtbar */
    {
        int32_t by = (int32_t)(ty + 14 + 8);
        wg_knopf(x, by, 110, WG_KNOPF_H, netcfg_details ? "<< Details" : "Details >>", 0, 1);
        ty = (uint32_t)by + WG_KNOPF_H + 6;
        if (netcfg_details) {
            char dz[56];
            for (int i = 0; i < 8; i++) {   /* rtl8125: 4 und 5 = Zustand, den das vorherige System hinterlassen hat */
                if (!e1000_diagnose_zeile(i, dz, (int)sizeof(dz)) && !igc_diagnose_zeile(i, dz, (int)sizeof(dz)) && !rtl8125_diagnose_zeile(i, dz, (int)sizeof(dz))) continue;
                wg_text(x, ty, dz, 1);
                ty += 14;
            }
        }
    }
}

static void netcfg_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        netcfg_win_id = -1;
        return;
    }

    if (type == WM_EVENT_CLICK) {
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);
        int32_t rx = p1 - ox;
        int32_t local_y = p2 - oy - (int32_t)(14 + 6);   /* Kopfzeile "Karte: ..." abziehen, siehe netcfg_paint() */

        const struct ip_konfig* k = ip_konfig_get();
        char aktuell[16];

        if (local_y >= (int32_t)NETCFG_ZEILE_IP - 14 && local_y < (int32_t)NETCFG_ZEILE_MASKE - 14) {
            ip_zu_string(k->ip, aktuell);
            programm_eingabe_open("Netzwerk", "IP-Adresse:", k->konfiguriert ? aktuell : "", netcfg_ip_eingegeben, 0);
        } else if (local_y >= (int32_t)NETCFG_ZEILE_MASKE - 14 && local_y < (int32_t)NETCFG_ZEILE_GATEWAY - 14) {
            ip_zu_string(k->netzmaske, aktuell);
            programm_eingabe_open("Netzwerk", "Netzmaske:", k->konfiguriert ? aktuell : "", netcfg_maske_eingegeben, 0);
        } else if (local_y >= (int32_t)NETCFG_ZEILE_GATEWAY - 14 && local_y < (int32_t)NETCFG_ZEILE_DNS - 14) {
            ip_zu_string(k->gateway, aktuell);
            programm_eingabe_open("Netzwerk", "Gateway:", k->konfiguriert ? aktuell : "", netcfg_gateway_eingegeben, 0);
        } else if (local_y >= (int32_t)NETCFG_ZEILE_DNS - 14 && local_y < (int32_t)NETCFG_ZEILE_DNS) {
            ip_zu_string(k->dns, aktuell);
            programm_eingabe_open("Netzwerk", "DNS-Server:", k->konfiguriert ? aktuell : "", netcfg_dns_eingegeben, 0);
        } else if (wg_knopf_getroffen(0, NETCFG_DHCP_BUTTON_OFFSET, 170, WG_KNOPF_H, rx, local_y)) {
            struct netdev* dev = netdev_get(0);
            if (!dev) {
                text_an(netcfg_dhcp_status, 0, "Keine Netzwerkkarte gefunden.", sizeof(netcfg_dhcp_status));
            } else {
                /* Laeuft als Hintergrund-Task (wie ScanDisk): der Desktop bleibt bedienbar, weitere Klicks waehrenddessen
                 * werden ignoriert (vorher: bis zu 6 s Stillstand, und jeder Zusatzklick startete danach einen weiteren Lauf). */
                netcfg_dhcp_starten("Suche DHCP-Server...");
            }
            wm_mark_dirty();
        } else {
            char netz_buchstaben[8];
            int netz_zeilen = netz_gemountete_zaehlen(netz_buchstaben, (int)sizeof(netz_buchstaben));
            if (wg_knopf_getroffen(0, (int32_t)netz_button_offset(netz_zeilen), 170, WG_KNOPF_H, rx, local_y)) {
                netz_mount_status[0] = 0;
                programm_netzlaufwerke_open();
            } else if (wg_knopf_getroffen(0, (int32_t)netz_button_offset(netz_zeilen) + (int32_t)WG_KNOPF_H + 4 + 14 + 8, 110, WG_KNOPF_H, rx, local_y)) {
                netcfg_details = !netcfg_details;
                netcfg_fenster_neu();
            }
        }
    }
}

static void netcfg_fenster_neu(void) {
    if (netcfg_win_id >= 0) wm_destroy_window(netcfg_win_id);
    netcfg_win_id = wm_create_window("Netzwerk", 200, 40, 400, netcfg_details ? 540 : 470, 0);
    if (netcfg_win_id >= 0) {
        wm_set_paint_callback(netcfg_win_id, netcfg_paint);
        wm_set_event_callback(netcfg_win_id, netcfg_event);
    }
    wm_mark_dirty();
}

void programm_netzwerk_open(void) {
    if (!richtlinie_erlaubt(RL_KEIN_NETZWERK)) return;
    if (netcfg_win_id >= 0) {
        wm_focus_window(netcfg_win_id);
        return;
    }

    netcfg_details = 0;
    netcfg_fenster_neu();
}

/* ═══════════════════════════════════════════
 * AKKUSTAND (Phase 9.5, Abschnitt 3.2)
 *
 * Reine Anzeige, keine editierbaren Felder — Klick auf das
 * Tray-Symbol (wm.c:wm_draw_akku_symbol()) oeffnet dieses Fenster.
 * paint() liest bei jedem Aufruf live neu (kein eigener
 * Aktualisieren-Knopf noetig, das Fenster zeichnet ohnehin bei jedem
 * Bildschirmaufbau neu, wie die Uhr im Tray auch).
 * ═══════════════════════════════════════════ */

static int akku_win_id = -1;
static int akku_details = 0;   /* nur fuer die RP2040-Quelle: Spannung/Strom/Quelle erst nach Klick auf "Details >>" */
WM_ID_REG(akku_win_id)

static void akku_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    uint32_t ty = y;

    if (!akku_vorhanden()) {
        wg_text(x, ty, "Kein Akku erkannt.", 1);
        ty += 14 + 6;
        wg_text(x, ty, akku_status_text(), 1);
        wg_knopf(x, y + h - WG_KNOPF_H - 2, 130, WG_KNOPF_H, "Energieoptionen...", 0, 1);
        return;
    }

    int prozent = akku_prozent();
    char z[64];
    int p = text_an(z, 0, "Ladezustand: ", sizeof(z));
    if (prozent >= 0) {
        if (akku_ist_schaetzung()) p = text_an(z, p, "~", sizeof(z));
        p = zahl_an(z, p, (uint64_t)prozent, sizeof(z));
        p = text_an(z, p, " %", sizeof(z));
    } else {
        p = text_an(z, p, "unbekannt", sizeof(z));
    }
    wg_text(x, ty, z, 0);
    ty += 14 + 4;
    if (akku_ist_schaetzung()) { wg_text(x, ty, "Schaetzung aus der Spannung, keine Messung.", 0); ty += 14 + 4; }

    wg_text(x, ty, akku_laedt() ? "Status: wird geladen" : "Status: entlaedt", 0);
    ty += 14 + 4;

    int rest = akku_restlaufzeit_minuten();
    char z2[64];
    int p2 = text_an(z2, 0, "Geschaetzte Restlaufzeit: ", sizeof(z2));
    if (rest >= 0) {
        p2 = zahl_an(z2, p2, (uint64_t)(rest / 60), sizeof(z2));
        p2 = text_an(z2, p2, "h ", sizeof(z2));
        p2 = zahl_an(z2, p2, (uint64_t)(rest % 60), sizeof(z2));
        p2 = text_an(z2, p2, "min", sizeof(z2));
    } else {
        p2 = text_an(z2, p2, "nicht verfuegbar", sizeof(z2));
    }
    wg_text(x, ty, z2, 0);
    ty += 14 + 10;

    wg_text(x, ty, akku_status_text(), 1);
    ty += 14 + 8;
    if (akku_ist_schaetzung()) {
        wg_knopf(x + 140, y + h - WG_KNOPF_H - 2, 90, WG_KNOPF_H, akku_details ? "<< Details" : "Details >>", 0, 1);
        if (akku_details) {
            char d[80]; int q;
            q = text_an(d, 0, tr("Quelle: "), sizeof(d)); q = text_an(d, q, akku_quelle_text(), sizeof(d)); wg_text(x, ty, d, 0); ty += 14 + 2;
            int mv = akku_spannung_mv();
            q = text_an(d, 0, tr("Spannung: "), sizeof(d));
            if (mv >= 0) { q = zahl_an(d, q, (uint64_t)mv, sizeof(d)); q = text_an(d, q, " mV", sizeof(d)); } else q = text_an(d, q, tr("keine Daten"), sizeof(d));
            wg_text(x, ty, d, 0); ty += 14 + 2;
            int ma = akku_strom_ma();
            q = text_an(d, 0, tr("Strom: "), sizeof(d));
            if (mv >= 0) { if (ma < 0) { q = text_an(d, q, "-", sizeof(d)); ma = -ma; } q = zahl_an(d, q, (uint64_t)ma, sizeof(d)); q = text_an(d, q, tr(" mA (negativ = entlaedt)"), sizeof(d)); }
            else q = text_an(d, q, tr("keine Daten"), sizeof(d));
            wg_text(x, ty, d, 0); ty += 14 + 6;
            wg_text(x, ty, "Win95OS steuert weder das Laden noch den", 1); ty += 14;
            wg_text(x, ty, "Schutz der Zellen. Es gibt keine Restlaufzeit.", 1); ty += 14;
            wg_text(x, ty, "Nach einer Schaetzung schaltet Win95OS nie selbst aus.", 1);
        }
    }
    wg_knopf(x, y + h - WG_KNOPF_H - 2, 130, WG_KNOPF_H, "Energieoptionen...", 0, 1);
}

static void akku_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        akku_win_id = -1;
        return;
    }
    if (type == WM_EVENT_CLICK) {
        int32_t ox, oy; wm_client_offset(id, &ox, &oy);
        int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
        if (wg_knopf_getroffen(0, (int32_t)ch - WG_KNOPF_H - 2, 130, WG_KNOPF_H, p1 - ox, p2 - oy)) programm_energie_open();
        else if (akku_ist_schaetzung() && wg_knopf_getroffen(140, (int32_t)ch - WG_KNOPF_H - 2, 90, WG_KNOPF_H, p1 - ox, p2 - oy)) { akku_details = !akku_details; wm_mark_dirty(); }
    }
}

void programm_akku_open(void) {
    if (akku_win_id >= 0) {
        wm_focus_window(akku_win_id);
        return;
    }

    akku_details = 0;
    akku_win_id = wm_create_window("Akkustand", 220, 80, akku_ist_schaetzung() ? 440 : 320, akku_ist_schaetzung() ? 290 : 180, 0);
    if (akku_win_id >= 0) {
        wm_set_paint_callback(akku_win_id, akku_paint);
        wm_set_event_callback(akku_win_id, akku_event);
    }
}

/* ═══════════════════════════════════════════
 * EINGABE-DIALOG
 *
 * Ein kleines Fenster mit Textfeld, OK und Abbrechen. Wird von
 * mehreren Stellen gebraucht: neuer Ordner, neue Datei,
 * umbenennen. Statt das dreimal zu bauen, einmal hier.
 *
 * Der Aufrufer bekommt den eingegebenen Text ueber eine
 * Rueckrufadresse.
 * ═══════════════════════════════════════════ */

static int eingabe_win_id = -1;
WM_ID_REG(eingabe_win_id)
static struct wg_textfeld eingabe_feld;
static const char* eingabe_frage = "";
static const char* eingabe_meldung = "";
static void (*eingabe_fertig)(const char* text) = 0;
static int eingabe_leer_erlaubt = 0;

static void eingabe_bestaetigen(int win_id) {
    if (eingabe_feld.laenge == 0 && !eingabe_leer_erlaubt) {
        eingabe_meldung = "Bitte einen Namen eingeben.";
        wm_mark_dirty();
        return;
    }

    void (*cb)(const char*) = eingabe_fertig;
    static char kopie[128];
    for (uint32_t i = 0; i <= eingabe_feld.laenge; i++) {
        kopie[i] = eingabe_feld.text[i];
    }

    wm_destroy_window(win_id);
    eingabe_win_id = -1;
    eingabe_fertig = 0;

    if (cb) cb(kopie);
}

static void eingabe_paint(int id, uint32_t x, uint32_t y,
                          uint32_t w, uint32_t h) {
    (void)id;

    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 12, y + 12, eingabe_frage, 0);
    wg_textfeld_zeichnen(&eingabe_feld, x + 12, y + 36, w - 24);

    if (eingabe_meldung[0]) {
        wg_text(x + 12, y + 62, eingabe_meldung, 0);
    }

    wg_knopf(x + 12,  y + 86, 80, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + 100, y + 86, 80, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void eingabe_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        eingabe_win_id = -1;
        eingabe_fertig = 0;
        return;
    }

    if (type == WM_EVENT_KEY) {
        int r = wg_textfeld_taste(&eingabe_feld, (char)p1);
        if (r == 2) {
            eingabe_bestaetigen(id);
        } else if (r == 1) {
            eingabe_meldung = "";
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

    if (wg_textfeld_getroffen(12, 36, cw - 24, rx, ry)) {
        eingabe_feld.aktiv = 1;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(12, 86, 80, WG_KNOPF_H, rx, ry)) {
        eingabe_bestaetigen(id);
        return;
    }

    if (wg_knopf_getroffen(100, 86, 80, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        eingabe_win_id = -1;
        eingabe_fertig = 0;
    }
}

void programm_eingabe_open(const char* titel, const char* frage,
                           const char* vorgabe,
                           void (*fertig)(const char* text),
                           int leer_erlaubt) {
    if (eingabe_win_id >= 0) {
        wm_destroy_window(eingabe_win_id);
        eingabe_win_id = -1;
    }

    wg_textfeld_init(&eingabe_feld, vorgabe);
    eingabe_feld.aktiv = 1;
    eingabe_frage  = frage ? frage : "";
    eingabe_meldung = "";
    eingabe_fertig = fertig;
    eingabe_leer_erlaubt = leer_erlaubt;

    eingabe_win_id = wm_create_window(titel ? titel : "Eingabe",
                                      280, 220, 300, 165, 0);
    if (eingabe_win_id >= 0) {
        wm_set_paint_callback(eingabe_win_id, eingabe_paint);
        wm_set_event_callback(eingabe_win_id, eingabe_event);
    }
}

/* ═══════════════════════════════════════════
 * SYSTEM (reine Anzeige — Speicher, Anzeige, Dateisystem, Laufzeit)
 * ═══════════════════════════════════════════ */

static int system_win_id = -1;
WM_ID_REG(system_win_id)

static void system_paint(int id, uint32_t x, uint32_t y,
                         uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;

    uint32_t fg     = 0x00000000;
    uint32_t line_h = 15;
    uint32_t ty     = y;
    char buf[80];
    int pos;

    draw_text_at(x, ty, "System", fg, 0);
    ty += line_h + 6;

    draw_text_at(x, ty, "  x86-64 Long Mode, 4-Level Paging", fg, 0);
    ty += line_h;

    /* Speicher */
    uint64_t frei_mb   = pmm_free_pages()  * 4 / 1024;
    uint64_t gesamt_mb = pmm_ram_pages() * 4 / 1024;

    pos = text_an(buf, 0, "  Speicher: ", sizeof(buf));
    pos = zahl_an(buf, pos, frei_mb, sizeof(buf));
    pos = text_an(buf, pos, " von ", sizeof(buf));
    pos = zahl_an(buf, pos, gesamt_mb, sizeof(buf));
    pos = text_an(buf, pos, " MB frei", sizeof(buf));
    draw_text_at(x, ty, buf, fg, 0);
    ty += line_h;

    /* Anzeige */
    pos = text_an(buf, 0, "  Anzeige: ", sizeof(buf));
    pos = zahl_an(buf, pos, fb_get_width(), sizeof(buf));
    pos = text_an(buf, pos, "x", sizeof(buf));
    pos = zahl_an(buf, pos, fb_get_height(), sizeof(buf));
    pos = text_an(buf, pos, " in Echtfarben", sizeof(buf));
    draw_text_at(x, ty, buf, fg, 0);
    ty += line_h;

    /* Dateisystem */
    {   /* Nov 2026: das tatsaechliche Dateisystem von C: (FAT32 oder exFAT) */
        const char* fs = vfs_laufwerk_dateisystem('C');
        int ex = fs && fs[0] == 'e';
        if (ex) draw_text_at(x, ty, vfs_laufwerk_beschreibbar('C') ? "  Dateisystem: exFAT, les- und schreibbar" : "  Dateisystem: exFAT, nur lesbar", fg, 0);
        else draw_text_at(x, ty, vfs_laufwerk_beschreibbar('C') ? "  Dateisystem: FAT32, les- und schreibbar" : "  Dateisystem: FAT32, nur lesbar", fg, 0);
    }
    ty += line_h;

    /* Laufzeit — PIT laeuft mit 100 Hz (siehe timer.c) */
    uint64_t sekunden_gesamt = timer_get_ticks() / 100;
    uint64_t stunden  = sekunden_gesamt / 3600;
    uint64_t minuten  = (sekunden_gesamt % 3600) / 60;
    uint64_t sekunden = sekunden_gesamt % 60;

    pos = text_an(buf, 0, "  Laufzeit: ", sizeof(buf));
    if (stunden > 0) {
        pos = zahl_an(buf, pos, stunden, sizeof(buf));
        pos = text_an(buf, pos, "h ", sizeof(buf));
    }
    pos = zahl_an(buf, pos, minuten, sizeof(buf));
    pos = text_an(buf, pos, "min ", sizeof(buf));
    pos = zahl_an(buf, pos, sekunden, sizeof(buf));
    pos = text_an(buf, pos, "s", sizeof(buf));
    draw_text_at(x, ty, buf, fg, 0);
    ty += line_h;
}

static void system_event(int id, int type, int p1, int p2) {
    (void)p1; (void)p2;
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        system_win_id = -1;
    }
}

void programm_system_open(void) {
    if (system_win_id >= 0) {
        wm_focus_window(system_win_id);
        return;
    }

    system_win_id = wm_create_window("System", 150, 60, 400, 190, 0);   /* Dez 2026: 340 schnitt "Dateisystem ... beschreibbar" ab */
    if (system_win_id >= 0) {
        wm_set_paint_callback(system_win_id, system_paint);
        wm_set_event_callback(system_win_id, system_event);
    }
}

/* ═══════════════════════════════════════════
 * INFO (Version, Phasenstand, was enthalten ist)
 * ═══════════════════════════════════════════ */

static int info_win_id = -1;
WM_ID_REG(info_win_id)

static void info_paint(int id, uint32_t x, uint32_t y,
                       uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;

    uint32_t fg   = 0x00000000;
    uint32_t grau = 0x00808080;
    uint32_t line_h = 15;
    uint32_t ty = y;

    draw_text_at(x, ty, "Win95OS", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "Ein Betriebssystem von Grund auf", grau, 0);
    ty += line_h;
    char version[32];
    text_an(version, text_an(version, 0, "Version ", sizeof(version)), WIN95OS_VERSION, sizeof(version));
    draw_text_at(x, ty, version, grau, 0);
    ty += line_h + 10;

    draw_text_at(x, ty, "Enthalten", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  UEFI-Bootloader, eigener Kernel, SMP", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Fenster, Menues, Multitasking", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  USB, PS/2 und serielle Eingabegeraete", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  FAT32, exFAT, Netzwerk, Bluetooth, Ton", fg, 0);
    ty += line_h;
    draw_text_at(x, ty, "  Geraete-Manager, Systemsteuerung", fg, 0);
    ty += line_h + 10;

    draw_text_at(x, ty, "Der Nutzer hat das letzte Wort - immer.", grau, 0);
    ty += line_h;
    draw_text_at(x, ty, "Entwickelt von Quadrat", grau, 0);
}

static void info_event(int id, int type, int p1, int p2) {
    (void)p1; (void)p2;
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        info_win_id = -1;
    }
}

void programm_info_open(void) {
    if (info_win_id >= 0) {
        wm_focus_window(info_win_id);
        return;
    }

    info_win_id = wm_create_window("Info", 120, 80, 380, 260, 0);
    if (info_win_id >= 0) {
        wm_set_paint_callback(info_win_id, info_paint);
        wm_set_event_callback(info_win_id, info_event);
    }
}

/* ═══════════════════════════════════════════
 * SYSTEMSTEUERUNG-APPLET "WIN95OS SICHERHEIT" (Virenscanner)
 *
 * Siehe virenscan.h: ein Musterabgleich, kein Rundumschutz. Dasselbe Muster wie ScanDisk: Treffer
 * werden angezeigt und sind ankreuzbar; nichts passiert von selbst. Die Texte sagen, was ein Knopf
 * tut, und geben keine Empfehlungen ab. Der Scan laeuft in kurzen Zeitscheiben aus dem Hauptloop
 * (programm_virenscan_tick), der Desktop bleibt bedienbar.
 * ═══════════════════════════════════════════ */

#define VIR_ROW0   126
#define VIR_ROWH   16
#define VIR_ROWS   11

static int vir_win_id = -1;
WM_ID_REG(vir_win_id)
static struct wg_textfeld vir_feld;
static int vir_ansicht = 0;                 /* 0 Funde, 1 Quarantaene */
static int vir_gescannt = 0;                /* mindestens ein Scan gelaufen */
static uint8_t vir_haken[VS_MAX_QUAR > VS_MAX_FUNDE ? VS_MAX_QUAR : VS_MAX_FUNDE];
static int vir_scroll = 0;
static char vir_meldung[128];
static int vir_bestaetigen_win = -1;
WM_ID_REG(vir_bestaetigen_win)

static int vir_quar_n = 0;
static int vir_anzahl_zeilen(void) { return vir_ansicht == 0 ? vs_fund_anzahl() : vir_quar_n; }

static void vir_kuerzen(char* out, const char* t, int max) {
    int l = (int)strlen(t);
    if (l <= max) { strcpy(out, t); return; }
    out[0] = '.'; out[1] = '.'; out[2] = '.';
    strcpy(out + 3, t + (l - (max - 3)));
}

static void vir_zeile_text(int i, char* out, int out_max) {
    char buf[96]; int p = 0;
    if (vir_ansicht == 0) {
        struct vs_fund* f = vs_fund(i);
        if (!f) { out[0] = 0; return; }
        if (f->status == VS_FUND_QUARANTAENE) p = text_an(buf, p, "[in Quarantaene] ", sizeof(buf));
        else if (f->status == VS_FUND_GELOESCHT) p = text_an(buf, p, "[geloescht] ", sizeof(buf));
        p = text_an(buf, p, f->name, sizeof(buf));
        p = text_an(buf, p, ": ", sizeof(buf));
        char k[96];
        vir_kuerzen(k, f->pfad, 62 - p > 12 ? 62 - p : 12);
        text_an(buf, p, k, sizeof(buf));
    } else {
        struct vs_quar* q = vs_quar_eintrag(i);
        if (!q) { out[0] = 0; return; }
        p = text_an(buf, p, q->qname, sizeof(buf));
        p = text_an(buf, p, " war: ", sizeof(buf));
        char k[96];
        vir_kuerzen(k, q->orig, 62 - p > 12 ? 62 - p : 12);
        text_an(buf, p, k, sizeof(buf));
    }
    int n = 0;
    while (buf[n] && n < out_max - 1) { out[n] = buf[n]; n++; }
    out[n] = 0;
}

static int vir_zeile_aktiv(int i) {
    if (vir_ansicht == 1) return 1;
    struct vs_fund* f = vs_fund(i);
    return f && f->status == VS_FUND_OFFEN;
}

static void vir_scan_starten(void) {
    if (vs_laeuft()) return;
    vir_meldung[0] = 0;
    memset(vir_haken, 0, sizeof(vir_haken));
    vir_scroll = 0;
    vir_ansicht = 0;
    vs_start(vir_feld.text[0] ? vir_feld.text : "C:\\");
    vir_gescannt = 1;
    wm_mark_dirty();
}

void programm_virenscan_tick(void) {
    if (vir_win_id >= 0 && vs_laeuft()) {
        vs_schritt();
        wm_mark_dirty();
    }
}

static void vir_ansicht_wechseln(void) {
    if (vs_laeuft()) return;
    vir_ansicht = !vir_ansicht;
    memset(vir_haken, 0, sizeof(vir_haken));
    vir_scroll = 0;
    vir_meldung[0] = 0;
    if (vir_ansicht == 1) vir_quar_n = vs_quar_laden();
    wm_mark_dirty();
}

static int vir_angehakt_anzahl(void) {
    int n = 0, max = vir_anzahl_zeilen();
    for (int i = 0; i < max; i++) if (vir_haken[i] && vir_zeile_aktiv(i)) n++;
    return n;
}

static void vir_ergebnis_melden(const char* verb, int ok, int fehl, const char* erster_fehler) {
    int p = zahl_an(vir_meldung, 0, (uint64_t)ok, sizeof(vir_meldung));
    p = text_an(vir_meldung, p, " ", sizeof(vir_meldung));
    p = text_an(vir_meldung, p, verb, sizeof(vir_meldung));
    if (fehl > 0) {
        p = text_an(vir_meldung, p, ", ", sizeof(vir_meldung));
        p = zahl_an(vir_meldung, p, (uint64_t)fehl, sizeof(vir_meldung));
        p = text_an(vir_meldung, p, " fehlgeschlagen. ", sizeof(vir_meldung));
        text_an(vir_meldung, p, erster_fehler ? erster_fehler : "", sizeof(vir_meldung));
    } else {
        text_an(vir_meldung, p, ".", sizeof(vir_meldung));
    }
}

static void vir_in_quarantaene(void) {
    if (vs_laeuft() || vir_ansicht != 0) return;
    int ok = 0, fehl = 0; const char* e1 = 0;
    for (int i = 0; i < vs_fund_anzahl(); i++) {
        if (!vir_haken[i] || !vir_zeile_aktiv(i)) continue;
        const char* fe = 0;
        if (vs_quarantaene(vs_fund(i), &fe) == 0) { ok++; vir_haken[i] = 0; }
        else { fehl++; if (!e1) e1 = fe; }
    }
    if (ok + fehl == 0) { text_an(vir_meldung, 0, "Nichts angekreuzt.", sizeof(vir_meldung)); }
    else vir_ergebnis_melden("in die Quarantaene verschoben", ok, fehl, e1);
    wm_mark_dirty();
}

static void vir_zurueckholen(void) {
    if (vs_laeuft() || vir_ansicht != 1) return;
    int ok = 0, fehl = 0; const char* e1 = 0;
    for (int i = vir_quar_n - 1; i >= 0; i--) {     /* rueckwaerts: Eintraege rutschen beim Entfernen nach */
        if (!vir_haken[i]) continue;
        const char* fe = 0;
        if (vs_quar_zurueck(i, &fe) == 0) ok++;
        else { fehl++; if (!e1) e1 = fe; }
    }
    vir_quar_n = vs_quar_laden();
    memset(vir_haken, 0, sizeof(vir_haken));
    if (ok + fehl == 0) text_an(vir_meldung, 0, "Nichts angekreuzt.", sizeof(vir_meldung));
    else vir_ergebnis_melden("zurueckgeholt", ok, fehl, e1);
    wm_mark_dirty();
}

static void vir_loeschen_ausfuehren(void) {
    int ok = 0, fehl = 0; const char* e1 = 0;
    if (vir_ansicht == 0) {
        for (int i = 0; i < vs_fund_anzahl(); i++) {
            if (!vir_haken[i] || !vir_zeile_aktiv(i)) continue;
            const char* fe = 0;
            if (vs_fund_loeschen(vs_fund(i), &fe) == 0) { ok++; vir_haken[i] = 0; }
            else { fehl++; if (!e1) e1 = fe; }
        }
    } else {
        for (int i = vir_quar_n - 1; i >= 0; i--) {
            if (!vir_haken[i]) continue;
            const char* fe = 0;
            if (vs_quar_loeschen(i, &fe) == 0) ok++;
            else { fehl++; if (!e1) e1 = fe; }
        }
        vir_quar_n = vs_quar_laden();
        memset(vir_haken, 0, sizeof(vir_haken));
    }
    vir_ergebnis_melden("endgueltig geloescht", ok, fehl, e1);
    wm_mark_dirty();
}

/* ─── Rueckfrage vor dem Loeschen (sagt, was passiert; Abbrechen ist gleichwertig) ─── */

static void vir_bestaetigen_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    char z[80];
    int p = zahl_an(z, 0, (uint64_t)vir_angehakt_anzahl(), sizeof(z));
    text_an(z, p, vir_ansicht == 0 ? " Datei(en) loeschen?" : " Datei(en) aus der Quarantaene loeschen?", sizeof(z));
    wg_text(x + 8, y + 8, z, 0);
    wg_text(x + 8, y + 28, "Die Dateien werden endgueltig entfernt.", 0);
    wg_text(x + 8, y + 44, "Sie kommen NICHT in den Papierkorb und lassen", 0);
    wg_text(x + 8, y + 60, "sich danach nicht zurueckholen.", 0);
    wg_knopf(x + 60, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Loeschen", 0, 1);
    wg_knopf(x + 170, y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void vir_bestaetigen_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); vir_bestaetigen_win = -1; return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy; (void)cw;
    if (wg_knopf_getroffen(60, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id); vir_bestaetigen_win = -1;
        vir_loeschen_ausfuehren();
    } else if (wg_knopf_getroffen(170, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id); vir_bestaetigen_win = -1;
    }
}

static void vir_loeschen_fragen(void) {
    if (vs_laeuft()) return;
    if (vir_angehakt_anzahl() == 0) {
        text_an(vir_meldung, 0, "Nichts angekreuzt.", sizeof(vir_meldung));
        wm_mark_dirty();
        return;
    }
    if (vir_bestaetigen_win >= 0) { wm_focus_window(vir_bestaetigen_win); return; }
    vir_bestaetigen_win = wm_create_window("Loeschen", 200, 120, 340, 150, 0);
    if (vir_bestaetigen_win >= 0) {
        wm_set_paint_callback(vir_bestaetigen_win, vir_bestaetigen_paint);
        wm_set_event_callback(vir_bestaetigen_win, vir_bestaetigen_event);
    }
}

/* ─── Hauptfenster ─── */

static void vir_knoepfe_geom(uint32_t h, int32_t* ys, int32_t* oben_y) {
    *ys = (int32_t)h - 12 - WG_KNOPF_H;
    *oben_y = 26;
}

static void vir_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    if (vs_laeuft()) wg_zeiger_bereich((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, CURSOR_ARBEIT);   /* arbeitet im Hintergrund */

    int32_t by, oy; vir_knoepfe_geom(h, &by, &oy);
    int laeuft = vs_laeuft();

    wg_text(x, y + 4, "Ordner:", 0);
    wg_textfeld_zeichnen(&vir_feld, x + 64, y, w - 64 - 8);

    wg_knopf(x, y + oy, 110, WG_KNOPF_H, "Jetzt scannen", 0, !laeuft);
    wg_knopf(x + 118, y + oy, 90, WG_KNOPF_H, "Abbrechen", 0, laeuft);
    wg_knopf(x + 216, y + oy, 190, WG_KNOPF_H, vir_ansicht == 0 ? "Quarantaene anzeigen" : "Zu den Funden", 0, !laeuft);

    /* Status */
    char z[120]; int p;
    int32_t ty = y + 58;
    if (laeuft) {
        char k[100];
        vir_kuerzen(k, vs_aktuell(), 60);
        wg_text(x, ty, "Wird geprueft:", 0);
        wg_text(x + 120, ty, k, 1);
        p = zahl_an(z, 0, vs_dateien(), sizeof(z));
        p = text_an(z, p, " Dateien geprueft, ", sizeof(z));
        p = zahl_an(z, p, (uint64_t)vs_fund_anzahl(), sizeof(z));
        text_an(z, p, " Treffer bisher.", sizeof(z));
        wg_text(x, ty + 14, z, 0);
    } else if (vir_gescannt) {
        p = text_an(z, 0, vs_wurde_abgebrochen() ? "Abgebrochen: " : "Fertig: ", sizeof(z));
        p = zahl_an(z, p, vs_dateien(), sizeof(z));
        p = text_an(z, p, " Dateien geprueft, ", sizeof(z));
        p = zahl_an(z, p, (uint64_t)vs_fund_anzahl() + vs_funde_verworfen(), sizeof(z));
        text_an(z, p, " Treffer.", sizeof(z));
        wg_text(x, ty, z, 0);
        if (vs_unlesbar() > 0 || vs_uebersprungen() > 0 || vs_funde_verworfen() > 0) {
            p = 0;
            if (vs_unlesbar() > 0) { p = zahl_an(z, p, vs_unlesbar(), sizeof(z)); p = text_an(z, p, " nicht lesbar (nicht geprueft). ", sizeof(z)); }
            if (vs_uebersprungen() > 0) { p = zahl_an(z, p, vs_uebersprungen(), sizeof(z)); p = text_an(z, p, " Ordner uebersprungen. ", sizeof(z)); }
            if (vs_funde_verworfen() > 0) { p = zahl_an(z, p, vs_funde_verworfen(), sizeof(z)); p = text_an(z, p, " Treffer nicht gelistet.", sizeof(z)); }
            wg_text(x, ty + 14, z, 1);
        }
    } else {
        wg_text(x, ty, "Noch nicht geprueft.", 0);
    }
    p = text_an(z, 0, "Muster: ", sizeof(z));
    p = zahl_an(z, p, (uint64_t)(vs_sig_eingebaut() + vs_sig_benutzer()), sizeof(z));
    p = text_an(z, p, " (", sizeof(z));
    p = zahl_an(z, p, (uint64_t)vs_sig_eingebaut(), sizeof(z));
    p = text_an(z, p, " eingebaut, ", sizeof(z));
    p = zahl_an(z, p, (uint64_t)vs_sig_benutzer(), sizeof(z));
    p = text_an(z, p, " aus VIRENSIG.TXT)", sizeof(z));
    if (vs_sig_ungueltig() > 0) {
        p = text_an(z, p, ", ", sizeof(z));
        p = zahl_an(z, p, (uint64_t)vs_sig_ungueltig(), sizeof(z));
        text_an(z, p, " Zeilen unlesbar", sizeof(z));   /* in VIRENSIG.TXT */
    }
    wg_text(x, ty + 28, z, 1);
    wg_text(x, ty + 42, "Kein Treffer heisst nur: weder Muster noch ELF-Pruefung trafen.", 1);

    /* Liste */
    int max = vir_anzahl_zeilen();
    if (vir_scroll > max - VIR_ROWS) vir_scroll = max - VIR_ROWS;
    if (vir_scroll < 0) vir_scroll = 0;
    fb_draw_rect(x, y + VIR_ROW0 - 4, w - 8, VIR_ROWS * VIR_ROWH + 8, 0x00808080);
    if (max == 0) {
        wg_text(x + 8, y + VIR_ROW0, vir_ansicht == 0
                ? (vir_gescannt && !laeuft ? "Keine Treffer." : "Hier erscheinen die Treffer.")
                : "Die Quarantaene ist leer.", 1);
    }
    for (int r = 0; r < VIR_ROWS && vir_scroll + r < max; r++) {
        int i = vir_scroll + r;
        char t[80];
        vir_zeile_text(i, t, sizeof(t));
        wg_haekchen(x + 6, y + VIR_ROW0 + r * VIR_ROWH, t, vir_haken[i], vir_zeile_aktiv(i));
    }
    if (max > VIR_ROWS) {
        p = text_an(z, 0, "Zeilen ", sizeof(z));
        p = zahl_an(z, p, (uint64_t)(vir_scroll + 1), sizeof(z));
        p = text_an(z, p, "-", sizeof(z));
        p = zahl_an(z, p, (uint64_t)(vir_scroll + VIR_ROWS < max ? vir_scroll + VIR_ROWS : max), sizeof(z));
        p = text_an(z, p, " von ", sizeof(z));
        p = zahl_an(z, p, (uint64_t)max, sizeof(z));
        text_an(z, p, " (Mausrad blaettert)", sizeof(z));
        wg_text(x, y + VIR_ROW0 + VIR_ROWS * VIR_ROWH + 6, z, 1);
    }

    /* Was die Knoepfe tun */
    int32_t iy = y + VIR_ROW0 + VIR_ROWS * VIR_ROWH + 22;
    if (vir_meldung[0]) {
        wg_text(x, iy, vir_meldung, 0);
    } else if (vir_ansicht == 0) {
        wg_text(x, iy, "Quarantaene: verschiebt nach C:\\QUARANTAENE (.QUA), loescht nichts.", 1);
        wg_text(x, iy + 13, "Loeschen: entfernt endgueltig, nicht in den Papierkorb.", 1);
    } else {
        wg_text(x, iy, "Zurueckholen: Datei an den alten Ort, ueberschreibt nichts.", 1);
        wg_text(x, iy + 13, "Loeschen: entfernt endgueltig, nicht in den Papierkorb.", 1);
    }

    int ang = vir_angehakt_anzahl() > 0 && !laeuft;
    if (vir_ansicht == 0) wg_knopf(x, y + by, 210, WG_KNOPF_H, "Angehakte in Quarantaene", 0, ang);
    else wg_knopf(x, y + by, 210, WG_KNOPF_H, "Angehakte zurueckholen", 0, ang);
    wg_knopf(x + 218, y + by, 170, WG_KNOPF_H, "Angehakte loeschen", 0, ang);
}

#define VIR_MENU_SCHLIESSEN 1
#define VIR_MENU_SCAN       2
#define VIR_MENU_ABBRECHEN  3
#define VIR_MENU_ANSICHT    4

static struct wm_menubar vir_menu = {
    .menu_count = 2,
    .menus = {
        { .title = "Datei", .item_count = 1, .items = {
            { "Schliessen", VIR_MENU_SCHLIESSEN, 1, 0 },
        }},
        { .title = "Scan", .item_count = 3, .items = {
            { "Jetzt scannen", VIR_MENU_SCAN, 1, 0 },
            { "Abbrechen", VIR_MENU_ABBRECHEN, 1, 0 },
            { "Quarantaene / Funde umschalten", VIR_MENU_ANSICHT, 1, 0 },
        }}
    }
};

static void vir_schliessen(int id) {
    vs_abbrechen();
    if (vir_bestaetigen_win >= 0) { wm_destroy_window(vir_bestaetigen_win); vir_bestaetigen_win = -1; }
    wm_destroy_window(id);
    vir_win_id = -1;
}

static void vir_menu_click(int win_id, int item_id) {
    if (item_id == VIR_MENU_SCHLIESSEN) vir_schliessen(win_id);
    else if (item_id == VIR_MENU_SCAN) vir_scan_starten();
    else if (item_id == VIR_MENU_ABBRECHEN) { vs_abbrechen(); wm_mark_dirty(); }
    else if (item_id == VIR_MENU_ANSICHT) vir_ansicht_wechseln();
}

static void vir_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { vir_schliessen(id); return; }

    if (type == WM_EVENT_SCROLL) {
        vir_scroll += p1 * 3;
        wm_mark_dirty();
        return;
    }
    if (type == WM_EVENT_KEY) {
        int r = wg_textfeld_taste(&vir_feld, (char)p1);
        if (r == 2) vir_scan_starten();
        else if (r == 1) wm_mark_dirty();
        return;
    }
    if (type != WM_EVENT_CLICK) return;

    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy; (void)cw;
    int32_t by, oben; vir_knoepfe_geom(ch, &by, &oben);
    int laeuft = vs_laeuft();

    if (!laeuft && wg_knopf_getroffen(0, oben, 110, WG_KNOPF_H, rx, ry)) { vir_scan_starten(); return; }
    if (laeuft && wg_knopf_getroffen(118, oben, 90, WG_KNOPF_H, rx, ry)) { vs_abbrechen(); wm_mark_dirty(); return; }
    if (!laeuft && wg_knopf_getroffen(216, oben, 190, WG_KNOPF_H, rx, ry)) { vir_ansicht_wechseln(); return; }

    if (!laeuft && vir_angehakt_anzahl() > 0) {
        if (wg_knopf_getroffen(0, by, 210, WG_KNOPF_H, rx, ry)) {
            if (vir_ansicht == 0) vir_in_quarantaene(); else vir_zurueckholen();
            return;
        }
        if (wg_knopf_getroffen(218, by, 170, WG_KNOPF_H, rx, ry)) { vir_loeschen_fragen(); return; }
    }

    if (!laeuft) {
        int max = vir_anzahl_zeilen();
        for (int r = 0; r < VIR_ROWS && vir_scroll + r < max; r++) {
            int i = vir_scroll + r;
            if (!vir_zeile_aktiv(i)) continue;
            char t[80];
            vir_zeile_text(i, t, sizeof(t));
            if (wg_haekchen_getroffen(6, VIR_ROW0 + r * VIR_ROWH, t, rx, ry)) {
                vir_haken[i] = !vir_haken[i];
                vir_meldung[0] = 0;
                wm_mark_dirty();
                return;
            }
        }
    }
}

void programm_virenscan_open(void) {
    if (vir_win_id >= 0) { wm_focus_window(vir_win_id); return; }
    vir_win_id = wm_create_window("Win95OS Sicherheit", 150, 24, 560, 500, 0);
    if (vir_win_id < 0) return;
    wg_textfeld_init(&vir_feld, "C:\\");
    vir_feld.aktiv = 1;
    vir_ansicht = 0; vir_gescannt = 0; vir_scroll = 0; vir_meldung[0] = 0;
    memset(vir_haken, 0, sizeof(vir_haken));
    vs_signaturen_laden();
    wm_set_menubar(vir_win_id, &vir_menu, vir_menu_click);
    wm_menubar_knoepfe(vir_win_id, 1);
    wm_set_paint_callback(vir_win_id, vir_paint);
    wm_set_event_callback(vir_win_id, vir_event);
}

/* Aus dem Explorer: oeffnet das Sicherheitsfenster und prueft genau diesen Datei- oder Ordnerpfad.
 * Laeuft schon ein Scan, wird er nicht unterbrochen; das Fenster zeigt das ehrlich an. */
void programm_virenscan_pfad_pruefen(const char* pfad) {
    programm_virenscan_open();
    if (vir_win_id < 0) return;
    if (vs_laeuft()) {
        strcpy(vir_meldung, "Ein Scan laeuft bereits - er wurde nicht unterbrochen.");
        wm_mark_dirty();
        return;
    }
    wg_textfeld_init(&vir_feld, pfad);
    vir_scan_starten();
}

/* ═══════════════════════════════════════════
 * SYSTEMSTEUERUNG
 *
 * Explorer-aehnliches Fenster mit fester Icon-Tabelle, wie in
 * PHASE6_PLAN-3.md Abschnitt 7.1 vorgesehen. Applets, die es noch
 * nicht gibt, zeigen einen Hinweis statt still nichts zu tun — die
 * Icons sind also von Anfang an alle neun sichtbar und anklickbar,
 * auch bevor die dahinterliegende Funktion existiert.
 * ═══════════════════════════════════════════ */

#define SYSTST_ICON_SIZE    32
#define SYSTST_CELL_W       150
#define SYSTST_CELL_H       64          /* 37 Eintraege: 10 Zeilen passen auf 768 Bildzeilen */
#define SYSTST_COLS         4
#define SYSTST_ANZAHL       37

static int systst_win_id = -1;
WM_ID_REG(systst_win_id)

/* Symbole der Systemsteuerung: Dez 2026 unveraendert nach symbole.c umgezogen (systst_icon_*), hier nur noch die IDs. */


static int fp_app_win = -1;
static void fp_app_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int n = zg_anzahl(ZG_FINGER);
    uint32_t ty = y + 10;
    if (n == 0) {
        wg_text(x + 12, ty, "Kein Fingerabdruckleser gefunden.", 0);
        ty += 22;
        wg_text(x + 12, ty, "Gesucht wird an USB nach Lesern von", 1); ty += 14;
        wg_text(x + 12, ty, "Goodix, Validity, Egis, Upek, AuthenTec,", 1); ty += 14;
        wg_text(x + 12, ty, "FPC und FocalTech. Einstecken wird erkannt.", 1);
    } else {
        wg_text(x + 12, ty, n == 1 ? "1 Fingerabdruckleser gefunden:" : "Fingerabdruckleser gefunden:", 0);
        ty += 20;
        for (int i = 0; i < n; i++) { wg_text(x + 20, ty, zg_zeile(ZG_FINGER, i), 0); ty += 16; }
        ty += 10;
        wg_text(x + 12, ty, "Fuer diese Leser gibt es noch keinen Treiber:", 0); ty += 16;
        wg_text(x + 12, ty, "Anlernen und Anmelden per Finger sind nicht", 1); ty += 14;
        wg_text(x + 12, ty, "moeglich. Die meisten Laptop-Leser sprechen", 1); ty += 14;
        wg_text(x + 12, ty, "herstellerspezifische, verschluesselte", 1); ty += 14;
        wg_text(x + 12, ty, "Protokolle.", 1); ty += 14;
    }
    wg_knopf(x + 12, y + h - 8 - WG_KNOPF_H, 110, WG_KNOPF_H, "Aktualisieren", 0, 1);
    wg_knopf(x + w - 12 - 90, y + h - 8 - WG_KNOPF_H, 90, WG_KNOPF_H, "Schliessen", 0, 1);
}
static void fp_app_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); fp_app_win = -1; return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    int32_t ky = (int32_t)ch - 8 - WG_KNOPF_H;
    if (wg_knopf_getroffen(12, ky, 110, WG_KNOPF_H, rx, ry)) { wm_mark_dirty(); return; }
    if (wg_knopf_getroffen((int32_t)cw - 12 - 90, ky, 90, WG_KNOPF_H, rx, ry)) { wm_destroy_window(id); fp_app_win = -1; }
}
void programm_fingerabdruck_open(void) {
    if (fp_app_win >= 0) { wm_focus_window(fp_app_win); return; }
    fp_app_win = wm_create_window("Fingerabdruck", 200, 80, 400, 250, 0);
    if (fp_app_win >= 0) { wm_set_paint_callback(fp_app_win, fp_app_paint); wm_set_event_callback(fp_app_win, fp_app_event); }
}

void programm_sprache_open(void);

struct systst_eintrag {
    const char* name;
    int symbol;              /* symbole.h: SYM_... (32x32) */
    void (*oeffnen)(void);   /* NULL = noch nicht implementiert */
};

void programm_fingerabdruck_open(void);
void programm_bildschirme_open(void);
void programm_mobilfunk_open(void);
void programm_kameraeinst_open(void);
static const struct systst_eintrag systst_eintraege[SYSTST_ANZAHL] = {
    { "Sicherheit",       SYM_SICHERHEIT,  programm_sicherheit_open },
    { "Benutzer",         SYM_BENUTZER,   programm_benutzer_open },
    { "Anzeige",          SYM_ANZEIGE,  programm_anzeige_open },
    { "System",           SYM_SYSTEM,   programm_system_open },
    { "Geraete-Manager",  SYM_GERAETE,  programm_geraete_open },
    { "USB",              SYM_USB_EINST,      programm_usbcfg_open },
    { "Bluetooth",        SYM_BLUETOOTH, programm_bluetooth_open },
    { "WLAN",             SYM_WLAN,     programm_wlan_open },
    { "Bildschirmfreigabe", SYM_FREIGABE, programm_freigabe_open },
    { "Software",         SYM_SOFTWARE, programm_software_open },
    { "Maus",             SYM_MAUS,     programm_maus_open },
    { "Tastatur",         SYM_TASTATUR, programm_tastatur_open },
    { "Datum/Uhrzeit",    SYM_UHR,      programm_datum_open },
    { "Info",             SYM_INFO,     programm_info_open },
    { "Systempruefung",   SYM_SYSPRUEF, programm_systempruefung_open },
    { "Updates",          SYM_UPDATE,   programm_updatecfg_open },
    { "Sicherung",        SYM_SICHERUNG, programm_sicherung_open },
    { "Ressourcenmonitor", SYM_RESMON, programm_ressourcenmonitor_open },
    { "ScanDisk",         SYM_SCANDISK, programm_scandisk_open },
    { "Defragmentierung", SYM_DEFRAG, programm_defrag_open },
    { "Netzwerk",         SYM_NETZWERK, programm_netzwerk_open },
    { "Akkustand",        SYM_AKKU, programm_akku_open },
    { "Energieoptionen",  SYM_ENERGIE, programm_energie_open },
    { "Drucker",          SYM_DRUCKER, programm_drucker_open },
    { "Toene",            SYM_TOENE, programm_toene_open },
    { "Wiederherstellung", SYM_WIEDERHERST, programm_wiederherstellung_open },
    { "Festplatten",      SYM_PLATTENVERW, programm_festplatten_open },
    { "Fingerabdruck",    SYM_FINGERABDRUCK, programm_fingerabdruck_open },
    { "Win95OS Sicherheit", SYM_SCHILD, programm_virenscan_open },
    { "Sprache",          SYM_SPRACHE, programm_sprache_open },
    { "Netzlaufwerke",    SYM_NETZWERK, programm_netzlaufwerke_open },
    { "Dateifreigabe",    SYM_FREIGABE, programm_dateifreigabe_open },
    { "Bildschirme",      SYM_ANZEIGE,  programm_bildschirme_open },
    { "Mobilfunk",        SYM_MOBILFUNK, programm_mobilfunk_open },
    { "Uhr",              SYM_RETROWATCH, programm_uhr_open },
    { "Kamera",           SYM_VIDEO,    programm_kameraeinst_open },
};

static int systst_auswahl = -1;                 /* markiertes Applet (erster Klick) */
static int systst_letzter_idx = -1;
static uint64_t systst_letzter_tick = 0;

static void systst_paint(int id, uint32_t x, uint32_t y,
                         uint32_t w, uint32_t h) {
    (void)id; (void)h;

    for (int i = 0; i < SYSTST_ANZAHL; i++) {
        int col = i % SYSTST_COLS;
        int row = i / SYSTST_COLS;
        int32_t ix = x + col * SYSTST_CELL_W + (SYSTST_CELL_W - SYSTST_ICON_SIZE) / 2;
        int32_t iy = y + row * SYSTST_CELL_H + 8;

        symbol_zeichnen(systst_eintraege[i].symbol, 32, ix, iy);

        const char* name = systst_eintraege[i].name;
        int len = strlen(tr(name));
        int text_w = len * FONT_WIDTH;
        int32_t tx = x + col * SYSTST_CELL_W + (SYSTST_CELL_W - text_w) / 2;
        if (tx < (int32_t)x) tx = x + 2;   /* falls Name breiter als Zelle */
        int32_t ty = iy + SYSTST_ICON_SIZE + 4;

        if (i == systst_auswahl) {   /* Win95: Beschriftung dunkelblau, Schrift weiss */
            fb_fill_rect(tx - 2, ty - 2, (uint32_t)(text_w + 4), 14, 0x00000080);
            draw_text_at(tx, ty, name, 0x00FFFFFF, 0);
        } else {
            draw_text_at(tx, ty, name, 0x00000000, 0);
        }
    }

    /* Statuszeile */
    char buf[32];
    int pos = zahl_an(buf, 0, SYSTST_ANZAHL, sizeof(buf));
    pos = text_an(buf, pos, " Objekte", sizeof(buf));
    draw_text_at(x, y + ((SYSTST_ANZAHL + SYSTST_COLS - 1) / SYSTST_COLS) * SYSTST_CELL_H + 6,
                buf, 0x00808080, 0);

    (void)w;
}

static void systst_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        systst_win_id = -1;
        return;
    }

    if (type == WM_EVENT_CLICK) {
        /* p1/p2 sind bereits fenster-relativ (siehe wm.c,
         * WM_HIT_CLIENT: "mx - windows[win_id].x"). wm_client_offset()
         * liefert den ebenfalls fenster-relativen Versatz zum
         * Client-Bereich — beides in derselben Einheit, deshalb
         * einfache Subtraktion. wm_get_client_rect() waere hier
         * falsch: die liefert ABSOLUTE Bildschirmkoordinaten, eine
         * Subtraktion davon macht lokale Koordinaten fast immer
         * negativ (genau das war der Bug: Klicks reagierten nur
         * durch Zufall). */
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);

        int32_t local_x = p1 - ox;
        int32_t local_y = p2 - oy;
        if (local_x < 0 || local_y < 0) return;

        int col = local_x / SYSTST_CELL_W;
        int row = local_y / SYSTST_CELL_H;
        int i = -1;
        if (col >= 0 && col < SYSTST_COLS) i = row * SYSTST_COLS + col;
        if (i < 0 || i >= SYSTST_ANZAHL) { systst_auswahl = -1; systst_letzter_idx = -1; wm_mark_dirty(); return; }

        /* Erster Klick markiert nur (dunkelblau), der Doppelklick oeffnet das Applet. */
        uint64_t jetzt = timer_get_ticks();
        int doppelt = (i == systst_letzter_idx && (jetzt - systst_letzter_tick) < (uint64_t)desktop_doppelklick_zeit_lesen());
        systst_auswahl = i;
        systst_letzter_idx = i;
        systst_letzter_tick = jetzt;
        wm_mark_dirty();
        if (!doppelt) return;
        systst_letzter_idx = -1;

        if (systst_eintraege[i].oeffnen) {
            systst_eintraege[i].oeffnen();
        } else {
            programm_hinweis_open(systst_eintraege[i].name,
                "Dieses Applet ist noch nicht fertig.",
                "Es kommt in einer der naechsten Phasen dazu.",
                0);
        }
    }
}

#define SYSTST_MENU_SCHLIESSEN 1
#define SYSTST_MENU_INFO       2

static struct wm_menubar systst_menu = {
    .menu_count = 2,
    .menus = {
        { .title = "Datei", .item_count = 1, .items = {
            { "Schliessen", SYSTST_MENU_SCHLIESSEN, 1, 0 },
        }},
        { .title = "?", .item_count = 1, .items = {
            { "Info", SYSTST_MENU_INFO, 1, 0 },
        }}
    }
};

static void systst_menu_click(int win_id, int item_id) {
    if (item_id == SYSTST_MENU_SCHLIESSEN) {
        wm_destroy_window(win_id);
        systst_win_id = -1;
    } else if (item_id == SYSTST_MENU_INFO) {
        programm_info_open();
    }
}

void programm_systemsteuerung_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SYSTEMSTEUER)) return;
    if (systst_win_id >= 0) {
        wm_focus_window(systst_win_id);
        return;
    }

    uint32_t breite = SYSTST_COLS * SYSTST_CELL_W + 20;
    uint32_t hoehe  = ((SYSTST_ANZAHL + SYSTST_COLS - 1) / SYSTST_COLS) * SYSTST_CELL_H + 76;

    systst_win_id = wm_create_window("Systemsteuerung", 130, 8,
                                     breite, hoehe, 0);
    if (systst_win_id >= 0) {
        wm_set_menubar(systst_win_id, &systst_menu, systst_menu_click);
        wm_set_paint_callback(systst_win_id, systst_paint);
        wm_set_event_callback(systst_win_id, systst_event);
    }
}

/* ═══════════════════════════════════════════
 * ERSTEINRICHTUNG (Phase 6, Schritt 7)
 *
 * Laeuft, wenn noch keine SYSTEM.DAT existiert. Siehe
 * PHASE6_PLAN-3.md Abschnitt 1. Drei Bildschirme im selben Fenster
 * (ueber erst_schritt umgeschaltet), damit kein zweites/drittes
 * Fenster noetig ist:
 *   ERST_WAHL     — "Ohne Anmeldung" oder "Mit Benutzerkonten"?
 *   ERST_NAME     — nur bei "Mit Benutzerkonten": Name eingeben
 *   ERST_KENNWORT — nur bei "Mit Benutzerkonten": Kennwort (optional)
 *
 * Laeuft MODAL (wm_modal_setzen) — sonst liesse sich die
 * Ersteinrichtung durch einen Klick auf ein Desktop-Icon einfach
 * umgehen, waehrend das Fenster noch offen ist.
 * ═══════════════════════════════════════════ */

#define ERST_W 360
#define ERST_H 240

enum erst_schritt { ERST_WAHL, ERST_NAME, ERST_KENNWORT };

static int erst_win_id = -1;
WM_ID_REG(erst_win_id)
static enum erst_schritt erst_schritt = ERST_WAHL;
static int erst_mit_konten = 1;   /* Vorauswahl lt. Plan-Mockup: "Mit Benutzerkonten" */
static struct wg_textfeld erst_feld;
static char erst_name[KONTEN_MAX_NAME];
static const char* erst_meldung = "";

/* Wird gerufen, sobald feststeht, welches erste Konto entsteht.
 * name==0 heisst "Ohne Anmeldung" (Konto "Standard" ohne Kennwort). */
static void erst_abschliessen(int win_id, const char* name, const char* kennwort) {
    struct systemdaten sys;
    /* Rueckgabe -1 erwartet (Datei existiert ja noch nicht) — die
     * Vorgaben, die konten_laden() dafuer setzt, sind trotzdem
     * brauchbar und werden gleich ueberschrieben. */
    konten_laden(SYSTEM_DAT_PFAD, &sys);

    if (name && name[0]) {
        konten_hinzufuegen(&sys, name, KONTOART_ADMINISTRATOR, kennwort);
        sys.anmeldung_erforderlich = 1;
    } else {
        konten_hinzufuegen(&sys, "Standard", KONTOART_ADMINISTRATOR, 0);
        sys.anmeldung_erforderlich = 0;
    }

    if (konten_speichern(SYSTEM_DAT_PFAD, &sys) != 0) {
        /* NICHT stillschweigend so tun, als waere alles gut
         * gegangen — genau das hat den WIN95OS/Datentraegername-
         * Namenskonflikt beim ersten Test verschleiert: das Fenster
         * schloss und ging zum Desktop, obwohl SYSTEM.DAT nie
         * geschrieben wurde. Fenster bleibt offen, Fehler sichtbar,
         * Nutzer kann es nochmal versuchen. */
        erst_schritt = ERST_WAHL;
        erst_meldung = "Konnte nicht gespeichert werden. Bitte erneut versuchen.";
        wm_mark_dirty();
        return;
    }

    /* Sitzung setzen — profil.c braucht das beim Herunterfahren,
     * um zu wissen, wessen Profil zu speichern ist. */
    konten_anmelden(name && name[0] ? name : "Standard");

    /* Neues Konto -> noch kein Profil auf der Platte. Initiales
     * Profil mit den aktuellen (Standard-)Werten anlegen, statt
     * einfach nichts zu tun — sonst waere DESKTOP.DAT/FARBEN.DAT/
     * WARNUNG.DAT bis zum ersten Herunterfahren gar nicht
     * vorhanden. */
    profil_speichern(konten_aktueller_benutzer());

    wm_destroy_window(win_id);
    erst_win_id = -1;
    wm_modal_aufheben();
}

static void erst_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    uint32_t knopf_x = x + w - 12 - 90;
    uint32_t knopf_y = y + h - 12 - WG_KNOPF_H;

    if (erst_schritt == ERST_WAHL) {
        wg_text(x + 12, y + 8, "Willkommen bei Win95OS", 0);
        wg_text(x + 12, y + 26, "Wie moechten Sie sich anmelden?", 0);

        wg_punkt(x + 16, y + 54, "Ohne Anmeldung starten", !erst_mit_konten, 1);
        wg_text(x + 40, y + 72, "Der Computer startet direkt.", 1);

        wg_punkt(x + 16, y + 98, "Mit Benutzerkonten", erst_mit_konten, 1);
        wg_text(x + 40, y + 116, "Mehrere Personen, eigene", 1);
        wg_text(x + 40, y + 130, "Einstellungen, Kennwortschutz.", 1);

        if (erst_meldung[0]) wg_text(x + 12, y + 148, erst_meldung, 0);

        wg_knopf(knopf_x, knopf_y, 90, WG_KNOPF_H, "Weiter", 0, 1);
    } else if (erst_schritt == ERST_NAME) {
        wg_text(x + 12, y + 8, "Wie sollen wir Sie nennen?", 0);
        wg_textfeld_zeichnen(&erst_feld, x + 12, y + 30, w - 24);
        if (erst_meldung[0]) wg_text(x + 12, y + 58, erst_meldung, 0);

        wg_knopf(knopf_x, knopf_y, 90, WG_KNOPF_H, "Weiter", 0, 1);
    } else {   /* ERST_KENNWORT */
        wg_text(x + 12, y + 8, "Kennwort (optional):", 0);
        wg_textfeld_zeichnen(&erst_feld, x + 12, y + 30, w - 24);
        wg_text(x + 12, y + 58, "Leer lassen fuer kein Kennwort.", 1);

        wg_knopf(knopf_x, knopf_y, 90, WG_KNOPF_H, "Fertig", 0, 1);
    }
}

static void erst_weiter_geklickt(int win_id) {
    if (erst_schritt == ERST_WAHL) {
        if (!erst_mit_konten) {
            erst_abschliessen(win_id, 0, 0);
            return;
        }
        erst_schritt = ERST_NAME;
        wg_textfeld_init(&erst_feld, "");
        erst_feld.aktiv = 1;
        erst_meldung = "";
        wm_mark_dirty();
        return;
    }

    if (erst_schritt == ERST_NAME) {
        if (erst_feld.laenge == 0) {
            erst_meldung = "Bitte einen Namen eingeben.";
            wm_mark_dirty();
            return;
        }
        uint32_t i = 0;
        while (i < erst_feld.laenge && i < KONTEN_MAX_NAME - 1) {
            erst_name[i] = erst_feld.text[i]; i++;
        }
        erst_name[i] = 0;

        erst_schritt = ERST_KENNWORT;
        wg_textfeld_init(&erst_feld, "");
        erst_feld.aktiv = 1;
        erst_feld.maskiert = 1;
        wm_mark_dirty();
        return;
    }

    /* ERST_KENNWORT */
    erst_abschliessen(win_id, erst_name, erst_feld.laenge ? erst_feld.text : 0);
}

static void erst_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        /* Die Ersteinrichtung hat keinen Abbrechen-Weg — irgendein
         * erstes Konto muss entstehen, sonst gibt es nie eine
         * SYSTEM.DAT und der Assistent wuerde bei jedem Neustart
         * wieder aufgehen. Schliessen-Knopf verhaelt sich deshalb
         * wie "Ohne Anmeldung", die harmloseste Variante. */
        erst_abschliessen(id, 0, 0);
        return;
    }

    if (type == WM_EVENT_KEY) {
        if (erst_schritt == ERST_WAHL) return;   /* keine Texteingabe auf diesem Bildschirm */
        int r = wg_textfeld_taste(&erst_feld, (char)p1);
        if (r == 2) {
            erst_weiter_geklickt(id);
        } else if (r == 1) {
            erst_meldung = "";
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

    int32_t knopf_lx = (int32_t)cw - 12 - 90;
    int32_t knopf_ly = (int32_t)ch - 12 - WG_KNOPF_H;

    if (erst_schritt == ERST_WAHL) {
        if (wg_punkt_getroffen(16, 54, "Ohne Anmeldung starten", rx, ry)) {
            erst_mit_konten = 0;
            wm_mark_dirty();
            return;
        }
        if (wg_punkt_getroffen(16, 98, "Mit Benutzerkonten", rx, ry)) {
            erst_mit_konten = 1;
            wm_mark_dirty();
            return;
        }
    } else {
        if (wg_textfeld_getroffen(12, 30, cw - 24, rx, ry)) {
            erst_feld.aktiv = 1;
            wm_mark_dirty();
            return;
        }
    }

    if (wg_knopf_getroffen(knopf_lx, knopf_ly, 90, WG_KNOPF_H, rx, ry)) {
        erst_weiter_geklickt(id);
        return;
    }
}

void programm_ersteinrichtung_open(void) {
    if (erst_win_id >= 0) {
        wm_focus_window(erst_win_id);
        return;
    }

    erst_schritt = ERST_WAHL;
    erst_mit_konten = 1;
    erst_meldung = "";

    uint32_t fb_w = fb_get_width();
    uint32_t fb_h = fb_get_height();
    int32_t px = (fb_w > ERST_W) ? (int32_t)((fb_w - ERST_W) / 2) : 20;
    int32_t py = (fb_h > ERST_H) ? (int32_t)((fb_h - ERST_H) / 2) : 20;

    erst_win_id = wm_create_window("Willkommen bei Win95OS", px, py,
                                   ERST_W, ERST_H, WF_NO_MIN_MAX);
    if (erst_win_id >= 0) {
        wm_set_paint_callback(erst_win_id, erst_paint);
        wm_set_event_callback(erst_win_id, erst_event);
        wm_modal_setzen(erst_win_id);
    }
}

/* ═══════════════════════════════════════════
 * STARTAUSWAHL (Phase 9 — Ergaenzung zum Installer-Plan)
 *
 * Laeuft statt der Ersteinrichtung, wenn das Live-Medium selbst
 * gestartet wurde (LIVEMEDIUM.DAT vorhanden, siehe kernel.c und
 * PHASE9_STATUS.md) — bietet die Wahl zwischen Installieren und
 * einfach Ausprobieren, wie bei einem Linux-Live-Stick. Modal aus
 * demselben Grund wie die Ersteinrichtung: sonst liesse sich die
 * Wahl durch einen Klick auf ein Desktop-Icon umgehen.
 * ═══════════════════════════════════════════ */

#define STARTW_W 380
#define STARTW_H 212

static int startw_win_id = -1;
WM_ID_REG(startw_win_id)

static void startw_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text(x + 12, y + 8, "Willkommen bei Win95OS", 0);
    wg_text(x + 12, y + 28, "Dieses Medium enthaelt sowohl ein Live-System", 1);
    wg_text(x + 12, y + 41, "als auch einen Installations-Assistenten.", 1);
    wg_text(x + 12, y + 54, "Wie moechten Sie fortfahren?", 1);
    wg_text(x + 12, y + 76, "Wiederherstellung: ein installiertes Win95OS", 1);
    wg_text(x + 12, y + 89, "auf einer anderen Platte retten.", 1);
    wg_knopf(x + 12, y + h - 12 - WG_KNOPF_H - 34, 150, WG_KNOPF_H, "Wiederherstellung", 0, 1);

    wg_knopf(x + 12, y + h - 12 - WG_KNOPF_H, 150, WG_KNOPF_H, "Installieren", 0, 1);
    wg_knopf(x + w - 12 - 190, y + h - 12 - WG_KNOPF_H, 190, WG_KNOPF_H, "Live-System ausprobieren", 0, 1);
}

/* Normaler Ablauf NACH der Startauswahl bzw. nach dem Installer auf
 * einem Live-Medium: je nachdem, was auf dem Medium schon liegt --
 * keine SYSTEM.DAT -> Ersteinrichtung, Anmeldung gefordert -> Login,
 * sonst nichts weiter (Desktop steht schon). Vorher rief jeder dieser
 * Wege unbedingt programm_ersteinrichtung_open() auf, was bei einem
 * bereits eingerichteten Live-Medium ein neues Konto angeboten haette. */
/* "Keine Anmeldung noetig": trotzdem gehoert die Sitzung dem ersten Konto. Ohne das war nach jedem Start niemand
 * angemeldet - das Profil (Desktop-Symbole, Farben) wurde weder geladen noch gespeichert, und Aenderungen an den Konten
 * verlangten Administratorrechte. */
void programm_ohne_anmeldung(const char* konto) {
    konten_anmelden(konto && konto[0] ? konto : "Standard");
    profil_laden(konten_aktueller_benutzer());
}

void programm_live_weiter(void) {
    struct systemdaten sys;
    if (konten_laden(SYSTEM_DAT_PFAD, &sys) != 0) {
        programm_ersteinrichtung_open();
    } else if (sys.anmeldung_erforderlich) {
        programm_login_open();
    } else {
        programm_ohne_anmeldung(sys.konten_anzahl > 0 ? sys.konten[0].name : "Standard");
    }
}

static void startw_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        /* Kein Abbrechen-Weg, genau wie bei der Ersteinrichtung
         * (siehe dort) — Schliessen verhaelt sich wie die
         * harmloseste Variante, "Live-System ausprobieren". */
        wm_destroy_window(id);
        startw_win_id = -1;
        wm_modal_aufheben();
        programm_live_weiter();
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

    int32_t knopf_ly = (int32_t)ch - 12 - WG_KNOPF_H;

    if (wg_knopf_getroffen(12, knopf_ly - 34, 150, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        startw_win_id = -1;
        wm_modal_aufheben();
        reparatur_open(1);
        return;
    }
    if (wg_knopf_getroffen(12, knopf_ly, 150, WG_KNOPF_H, rx, ry)) {
        /* DIAGNOSE (2026-09-27, "Installer Fenster oeffnet sich
         * nicht") — siehe setup.c fuer die Fortsetzung. */
        serial_debug_print("[startauswahl] 'Installieren' getroffen (rx=");
        serial_debug_put_hex((uint32_t)rx, 8);
        serial_debug_print(" ry="); serial_debug_put_hex((uint32_t)ry, 8);
        serial_debug_print(")\n");
        wm_destroy_window(id);
        startw_win_id = -1;
        wm_modal_aufheben();
        setup_assistent_open();
        return;
    }
    if (wg_knopf_getroffen((int32_t)cw - 12 - 190, knopf_ly, 190, WG_KNOPF_H, rx, ry)) {
        serial_debug_print("[startauswahl] 'Live-System ausprobieren' getroffen\n");
        wm_destroy_window(id);
        startw_win_id = -1;
        wm_modal_aufheben();
        programm_live_weiter();
        return;
    }
    /* DIAGNOSE: Klick kam an, traf aber KEINEN der beiden Knoepfe --
     * hilft zu unterscheiden zwischen "Knopf-Treffbereich falsch" und
     * "Klick kommt hier gar nicht an". */
    serial_debug_print("[startauswahl] Klick traf keinen Knopf (rx=");
    serial_debug_put_hex((uint32_t)rx, 8);
    serial_debug_print(" ry="); serial_debug_put_hex((uint32_t)ry, 8);
    serial_debug_print(" knopf_ly="); serial_debug_put_hex((uint32_t)knopf_ly, 8);
    serial_debug_print(")\n");
}

void programm_startauswahl_open(void) {
    if (startw_win_id >= 0) {
        wm_focus_window(startw_win_id);
        return;
    }

    uint32_t fb_w = fb_get_width();
    uint32_t fb_h = fb_get_height();
    int32_t px = (fb_w > STARTW_W) ? (int32_t)((fb_w - STARTW_W) / 2) : 20;
    int32_t py = (fb_h > STARTW_H) ? (int32_t)((fb_h - STARTW_H) / 2) : 20;

    startw_win_id = wm_create_window("Win95OS", px, py, STARTW_W, STARTW_H, WF_NO_MIN_MAX);
    if (startw_win_id >= 0) {
        wm_set_paint_callback(startw_win_id, startw_paint);
        wm_set_event_callback(startw_win_id, startw_event);
        wm_modal_setzen(startw_win_id);
    }
}

/* ═══════════════════════════════════════════
 * LOGIN (Phase 6, Schritt 8)
 *
 * Laeuft, wenn SYSTEM.DAT existiert UND anmeldung_erforderlich
 * gesetzt ist. Siehe PHASE6_PLAN-3.md Abschnitt 3.
 *
 * Statt eines Dropdowns (das es als Widget noch nicht gibt) zeigt
 * das Fenster die Kontenliste direkt als wg_liste — ehrlicher als
 * ein Dropdown vorzutaeuschen, das eigentlich eine Liste ist.
 *
 * Laeuft MODAL wie die Ersteinrichtung, aus demselben Grund.
 * ═══════════════════════════════════════════ */

#define LOGIN_W 320
#define LOGIN_H 310

static int login_win_id = -1;
WM_ID_REG(login_win_id)
static struct systemdaten login_sys;
static const char* login_konten_namen[KONTEN_MAX];
static struct wg_liste login_liste;
static struct wg_textfeld login_feld;
static const char* login_meldung = "";
static void login_erfolgreich(int win_id) {
    /* Sitzung setzen — profil.c braucht das beim Herunterfahren,
     * um zu wissen, wessen Profil zu speichern ist. Der Name kommt
     * aus login_sys (frisch von der Platte geladen), nicht aus der
     * Kontenliste des Fensters selbst — beide sind zu diesem
     * Zeitpunkt aber ohnehin synchron. */
    if (login_liste.ausgewaehlt >= 0 &&
        login_liste.ausgewaehlt < login_sys.konten_anzahl) {
        konten_anmelden(login_sys.konten[login_liste.ausgewaehlt].name);
        profil_laden(konten_aktueller_benutzer());
    }

    wm_destroy_window(win_id);
    login_win_id = -1;
    wm_modal_aufheben();
}

static int login_hinweis_zeigen = 0;   /* nach falschem Kennwort den (optionalen) Hinweis zeigen */

static void login_versuchen(int win_id) {
    if (login_liste.ausgewaehlt < 0 ||
        login_liste.ausgewaehlt >= login_sys.konten_anzahl) {
        login_meldung = "Bitte ein Konto auswaehlen.";
        wm_mark_dirty();
        return;
    }

    struct konto* k = &login_sys.konten[login_liste.ausgewaehlt];
    const char* eingabe = login_feld.laenge ? login_feld.text : "";

    /* Kein Versuchszaehler, keine Sperre, keine Wartezeit — siehe
     * Plan Abschnitt 3. Wer das Kennwort hat, kommt durch; wer
     * nicht, versucht es nochmal oder holt jemanden, der es hat. */
    if (konten_kennwort_pruefen(k, eingabe)) {
        /* Altes FNV-Format -> beim ersten erfolgreichen Anmelden auf PBKDF2 umstellen
         * (nur das Kennwort-Format aendert sich, der Nutzer merkt nichts davon). */
        if (k->hat_kennwort && k->version < 2) {
            konten_kennwort_setzen(k, eingabe);
            konten_speichern(SYSTEM_DAT_PFAD, &login_sys);
        }
        login_hinweis_zeigen = 0;
        login_erfolgreich(win_id);
        return;
    }

    login_meldung = "Falsches Kennwort.";
    login_hinweis_zeigen = 1;
    wg_textfeld_init(&login_feld, "");
    login_feld.aktiv = 1;
    login_feld.maskiert = 1;
    wm_mark_dirty();
}

static void login_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 12, y + 8, "Anmeldung bei Win95OS", 0);

    wg_liste_zeichnen(&login_liste, x + 12, y + 28, w - 24, 90);

    wg_text(x + 12, y + 126, "Kennwort:", 0);
    wg_textfeld_zeichnen(&login_feld, x + 12, y + 144, w - 24);

    if (login_meldung[0]) wg_text(x + 12, y + 172, login_meldung, 0);
    if (login_hinweis_zeigen && login_liste.ausgewaehlt >= 0 &&
        login_liste.ausgewaehlt < login_sys.konten_anzahl &&
        login_sys.konten[login_liste.ausgewaehlt].hinweis[0]) {
        /* Hinweis des Kontos (vom Nutzer selbst geschrieben), auf zwei Zeilen umgebrochen. */
        const char* hw = login_sys.konten[login_liste.ausgewaehlt].hinweis;
        char z1[40], z2[40];
        int n = (int)strlen(hw), a = n > 33 ? 33 : n;
        if (n > 33) { while (a > 10 && hw[a] != ' ') a--; }
        int i2 = 0;
        for (int q = 0; q < a && i2 < 39; q++) z1[i2++] = hw[q];
        z1[i2] = 0;
        int st = a; while (hw[st] == ' ') st++;
        i2 = 0;
        for (int q = st; hw[q] && i2 < 39; q++) z2[i2++] = hw[q];
        z2[i2] = 0;
        wg_text(x + 12, y + 190, "Hinweis:", 1);
        wg_text(x + 12, y + 206, z1, 0);
        if (z2[0]) wg_text(x + 12, y + 222, z2, 0);
    }

    wg_knopf(x + 12,  y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + 110, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void login_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        /* Schliessen-Knopf verhaelt sich wie "Abbrechen" — es gibt
         * keinen Weg, den Login-Screen zu umgehen und trotzdem an
         * den Desktop zu kommen (siehe Plan: "Abbrechen faehrt den
         * Rechner herunter"). */
        power_off();
        return;
    }

    if (type == WM_EVENT_KEY) {
        int r = wg_textfeld_taste(&login_feld, (char)p1);
        if (r == 2) {
            login_versuchen(id);
        } else if (r == 1) {
            login_meldung = "";
            login_hinweis_zeigen = 0;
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

    if (wg_liste_klick(&login_liste, 12, 28, cw - 24, 90, rx, ry) >= 0) {
        login_hinweis_zeigen = 0;
        login_meldung = "";
        wm_mark_dirty();
        return;
    }

    if (wg_textfeld_getroffen(12, 144, cw - 24, rx, ry)) {
        login_feld.aktiv = 1;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(12, ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        login_versuchen(id);
        return;
    }

    if (wg_knopf_getroffen(110, ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        power_off();
        return;
    }
}

void programm_login_open(void) {
    if (login_win_id >= 0) {
        wm_focus_window(login_win_id);
        return;
    }

    /* Konten frisch von der Platte laden — nicht auf einen alten
     * Stand im Speicher verlassen, falls sich seit dem letzten Mal
     * etwas geaendert hat (z.B. ueber die Systemsteuerung). */
    konten_laden(SYSTEM_DAT_PFAD, &login_sys);

    for (int i = 0; i < login_sys.konten_anzahl; i++) {
        login_konten_namen[i] = login_sys.konten[i].name;
    }
    wg_liste_init(&login_liste, login_konten_namen, login_sys.konten_anzahl);
    if (login_sys.konten_anzahl > 0) login_liste.ausgewaehlt = 0;

    wg_textfeld_init(&login_feld, "");
    login_feld.aktiv = 1;
    login_feld.maskiert = 1;
    login_meldung = "";

    uint32_t fb_w = fb_get_width();
    uint32_t fb_h = fb_get_height();
    int32_t px = (fb_w > LOGIN_W) ? (int32_t)((fb_w - LOGIN_W) / 2) : 20;
    int32_t py = (fb_h > LOGIN_H) ? (int32_t)((fb_h - LOGIN_H) / 2) : 20;

    login_win_id = wm_create_window("Anmeldung bei Win95OS", px, py,
                                    LOGIN_W, LOGIN_H, WF_NO_MIN_MAX);
    if (login_win_id >= 0) {
        wm_set_paint_callback(login_win_id, login_paint);
        wm_set_event_callback(login_win_id, login_event);
        wm_modal_setzen(login_win_id);
    }
}

/* ═══════════════════════════════════════════
 * SICHERHEIT (Phase 6, Runde 3, Schritt 10)
 *
 * Sechs Warnstufen-Haekchen, siehe PHASE6_PLAN-3.md Abschnitt 6
 * (Wortlaut, Verhalten) und 7.2 (Layout). Stufe 1-4 schalten per
 * einfachem Klick um. Stufe 5/6 verlangen beim ABschalten eine
 * Tippbestaetigung (das bestehende Eingabe-Fenster wird dafuer
 * wiederverwendet) — beim EINschalten nie, das ist immer die
 * ungefaehrlichere Richtung.
 *
 * Arbeitet auf einer Kopie (sich_werte[]), nicht direkt auf
 * profil_warnstufen() — erst "OK" uebernimmt und speichert.
 * "Abbrechen" verwirft die Kopie folgenlos.
 * ═══════════════════════════════════════════ */

#define SICH_W 320
#define SICH_H 300

static int sich_win_id = -1;
WM_ID_REG(sich_win_id)
static int sich_werte[WARNSTUFEN_ANZAHL];
static int sich_deakt_index = -1;   /* Stufe (0-5), die gerade per Tippbestaetigung abgeschaltet wird */

static const char* sich_namen[WARNSTUFEN_ANZAHL] = {
    "Benutzer", "System", "Kernel", "Bootloader",
    "Partitionstabelle", "Direkter Sektorzugriff"
};

static const char* sich_folgen[WARNSTUFEN_ANZAHL] = {
    "Keine Rueckfrage beim Ueberschreiben/Loeschen.",
    "Keine Rueckfrage bei Systemdatei-Aenderungen.",
    "Keine Rueckfrage bei Aenderungen am Systemkern.",
    "Aenderungen am Startprogramm ohne Rueckfrage.",
    "diskpart: Tabellenbefehle ohne JA-Abfrage.",
    "diskpart: format ohne JA-Abfrage.",
};

/* Nur Stufe 5 und 6 (Index 4/5) verlangen eine Tippbestaetigung
 * zum Abschalten (Plan Abschnitt 6.2) — die anderen schalten per
 * einfachem Klick. */
static const char* sich_deakt_wort[WARNSTUFEN_ANZAHL] = {
    0, 0, 0, 0, "PARTITIONSTABELLE", "SEKTORZUGRIFF"
};

/* Baut "N  Name" — dieselbe Beschriftung fuer Zeichnen UND
 * Hit-Test, damit beide garantiert zusammenpassen (wg_haekchen_
 * getroffen() bemisst die Trefferflaeche am Text). */
static void sich_label_bauen(int i, char* out, int out_max) {
    int pos = 0;
    if (pos < out_max - 1) out[pos++] = '1' + (char)i;
    if (pos < out_max - 2) { out[pos++] = ' '; out[pos++] = ' '; }
    const char* n = sich_namen[i];
    int j = 0;
    while (n[j] && pos < out_max - 1) out[pos++] = n[j++];
    out[pos] = 0;
}

static void sich_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 4, "Warnungen", 0);
    fb_draw_rect(x + 4, y + 18, w - 8, WARNSTUFEN_ANZAHL * 16 + 8, 0x00808080);

    for (int i = 0; i < WARNSTUFEN_ANZAHL; i++) {
        char label[48];
        sich_label_bauen(i, label, sizeof(label));
        wg_haekchen(x + 12, y + 24 + i * 16, label, sich_werte[i], 1);
    }

    /* Statuszeile(n) — Feststellung, keine Ermahnung (Plan 7.2) */
    int aus_anzahl = 0;
    int letzter_aus = -1;
    for (int i = 0; i < WARNSTUFEN_ANZAHL; i++) {
        if (!sich_werte[i]) { aus_anzahl++; letzter_aus = i; }
    }

    uint32_t sy = y + 24 + WARNSTUFEN_ANZAHL * 16 + 14;

    if (aus_anzahl == 1) {
        char zeile[48];
        int pos = 0;
        const char* praefix = "Stufe ";
        int k = 0; while (praefix[k]) zeile[pos++] = praefix[k++];
        zeile[pos++] = '1' + (char)letzter_aus;
        const char* suffix = " ist abgeschaltet.";
        k = 0; while (suffix[k]) zeile[pos++] = suffix[k++];
        zeile[pos] = 0;
        wg_text(x + 8, sy, zeile, 0);
        sy += 14;
        wg_text(x + 8, sy, sich_folgen[letzter_aus], 1);
        sy += 14;
    } else if (aus_anzahl > 1) {
        char zeile[40];
        int pos = 0;
        zeile[pos++] = '0' + (char)aus_anzahl;
        const char* suffix = " Warnungen sind abgeschaltet.";
        int k = 0; while (suffix[k]) zeile[pos++] = suffix[k++];
        zeile[pos] = 0;
        wg_text(x + 8, sy, zeile, 0);
        sy += 14;
    }

    /* Immer sichtbar, unabhaengig vom aktuellen Zustand — eine
     * stehende Eigenschaft von Stufe 6, keine Warnung. */
    wg_text(x + 8, sy + 4, "Stufe 6 wird bei jedem Neustart", 1);
    sy += 14;
    wg_text(x + 8, sy + 4, "automatisch wieder aktiviert.", 1);

    wg_knopf(x + (w - 130) / 2, y + h - 76, 130, WG_KNOPF_H, "Alle einschalten", 0, 1);

    wg_knopf(x + 40,  y + h - 12 - WG_KNOPF_H, 80, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + 140, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

/* Callback fuer die Tippbestaetigung — sich_deakt_index sagt,
 * welche Stufe gerade zur Debatte steht (Modul-Zustand, weil
 * programm_eingabe_open() keinen Kontextzeiger durchreicht). */
static void sich_deakt_bestaetigt(const char* text) {
    if (sich_deakt_index < 0 || sich_deakt_index >= WARNSTUFEN_ANZAHL) return;

    const char* erwartet = sich_deakt_wort[sich_deakt_index];
    if (erwartet && text && strcmp(text, erwartet) == 0) {
        sich_werte[sich_deakt_index] = 0;
    }
    /* Falscher Text: Haekchen bleibt an. Keine Fehlermeldung noetig
     * — "nichts passiert" ist hier die ehrliche Antwort, der Nutzer
     * wollte offenbar doch nicht wirklich abschalten. */

    sich_deakt_index = -1;
    wm_mark_dirty();
}

static void sich_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        sich_win_id = -1;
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

    for (int i = 0; i < WARNSTUFEN_ANZAHL; i++) {
        char label[48];
        sich_label_bauen(i, label, sizeof(label));

        if (wg_haekchen_getroffen(12, 24 + i * 16, label, rx, ry)) {
            if (sich_werte[i]) {
                /* Abschalten */
                if (sich_deakt_wort[i]) {
                    /* Stufe 5/6: erst Tippbestaetigung */
                    sich_deakt_index = i;
                    programm_eingabe_open("Warnung dauerhaft abschalten",
                        "Zur Bestaetigung tippen (siehe unten):",
                        "", sich_deakt_bestaetigt, 0);
                } else {
                    sich_werte[i] = 0;
                }
            } else {
                /* Einschalten — nie eine Bestaetigung noetig, das
                 * ist immer die ungefaehrlichere Richtung. */
                sich_werte[i] = 1;
            }
            wm_mark_dirty();
            return;
        }
    }

    if (wg_knopf_getroffen((int32_t)(cw - 130) / 2, (int32_t)ch - 76,
                           130, WG_KNOPF_H, rx, ry)) {
        for (int i = 0; i < WARNSTUFEN_ANZAHL; i++) sich_werte[i] = 1;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 80, WG_KNOPF_H, rx, ry)) {
        /* OK — Kopie uebernehmen und sofort speichern. Nicht erst
         * beim naechsten Herunterfahren: eine Einstellung, die man
         * gerade bewusst per OK bestaetigt hat, soll sofort sitzen,
         * nicht erst bei der naechsten Sitzungsende-Gelegenheit. */
        struct warnstufen* w = profil_warnstufen();
        for (int i = 0; i < WARNSTUFEN_ANZAHL; i++) w->stufe[i] = sich_werte[i];

        const char* wer = konten_aktueller_benutzer();
        if (wer[0]) profil_speichern(wer);

        wm_destroy_window(id);
        sich_win_id = -1;
        return;
    }

    if (wg_knopf_getroffen(140, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        /* Abbrechen — Kopie wird einfach verworfen, an
         * profil_warnstufen() aendert sich nichts. */
        wm_destroy_window(id);
        sich_win_id = -1;
        return;
    }
}

void programm_sicherheit_open(void) {
    if (sich_win_id >= 0) {
        wm_focus_window(sich_win_id);
        return;
    }

    struct warnstufen* w = profil_warnstufen();
    for (int i = 0; i < WARNSTUFEN_ANZAHL; i++) sich_werte[i] = w->stufe[i];
    sich_deakt_index = -1;

    sich_win_id = wm_create_window("Sicherheit", 160, 50, SICH_W, SICH_H, 0);
    if (sich_win_id >= 0) {
        wm_set_paint_callback(sich_win_id, sich_paint);
        wm_set_event_callback(sich_win_id, sich_event);
    }
}

/* ═══════════════════════════════════════════
 * ANZEIGE (Phase 6, Runde 3, Schritt 11)
 *
 * Siehe PHASE6_PLAN-3.md Abschnitt 7.4. Drei Teile:
 *   Hintergrundfarbe — Klick wirkt sofort (Live-Vorschau)
 *   Aufloesung — Auswahl + "Uebernehmen" schreibt ANZEIGE.CFG,
 *                wirkt aber erst nach einem Neustart (UEFI GOP ist
 *                nach ExitBootServices nicht mehr erreichbar,
 *                siehe display.h)
 *   Farbdarstellung — Automatisch/BGRA/RGB, Klick wirkt sofort
 *
 * Hintergrundfarbe und Farbdarstellung merken sich beim Oeffnen
 * ihren Ausgangswert, damit "Abbrechen" die Live-Vorschau wirklich
 * rueckgaengig macht statt nur das Fenster zu schliessen.
 * ═══════════════════════════════════════════ */

#define ANZ_W 560
#define ANZ_SPALTE 340   /* rechte Spalte: Skalierung */
#define ANZ_H 450
#define ANZ_MAX_MODI 64

struct anz_farbe_eintrag { const char* name; uint32_t wert; };

static const struct anz_farbe_eintrag anz_farben[] = {
    { "Teal",    0x00008080 },
    { "Blau",    0x00000080 },
    { "Gruen",   0x00008000 },
    { "Schwarz", 0x00000000 },
    { "Rot",     0x00800000 },
    { "Grau",    0x00808080 },
};
#define ANZ_FARBEN_ANZAHL 6

static int anz_win_id = -1;
WM_ID_REG(anz_win_id)
static uint32_t anz_farbe_alt = 0;
static enum farbdarstellung anz_darstellung_alt = FARBDARSTELLUNG_AUTO;

static char anz_modus_text[ANZ_MAX_MODI][16];
static const char* anz_modus_namen[ANZ_MAX_MODI];
static int anz_modus_anzahl = 0;
static struct wg_liste anz_modus_liste;
static const char* anz_hinweis = "";
static uint32_t anz_skal_alt = 100;
static uint32_t anz_rot_alt = 0;
static int anz_wsch_alt = 1;
static int anz_fp_alt = 1;
static const char* anz_skal_hinweis = "";

/* Bildschirmschoner-Abschnitt (siehe bildschirmschoner.h). Stil wird
 * wie die Farbdarstellung sofort live gesetzt (und bei Abbrechen
 * zurueckgesetzt); das Timeout-Textfeld wird erst bei OK uebernommen,
 * da eine Zahl waehrend der Eingabe (z.B. leer oder "0") kein
 * gueltiger Zwischenzustand ist. */
static enum bildschirmschoner_stil anz_bs_stil_alt = BILDSCHIRMSCHONER_AUS;
static struct wg_textfeld anz_bs_minuten_feld;

static void anz_modi_aufbauen(void) {
    anz_modus_anzahl = 0;
    uint32_t count = display_mode_count();
    if (count > ANZ_MAX_MODI) count = ANZ_MAX_MODI;

    for (uint32_t i = 0; i < count; i++) {
        uint32_t w, h;
        if (!display_get_mode(i, &w, &h)) continue;

        int pos = 0;
        pos = zahl_an(anz_modus_text[anz_modus_anzahl], pos, w, 16);
        pos = text_an(anz_modus_text[anz_modus_anzahl], pos, "x", 16);
        pos = zahl_an(anz_modus_text[anz_modus_anzahl], pos, h, 16);
        anz_modus_namen[anz_modus_anzahl] = anz_modus_text[anz_modus_anzahl];
        anz_modus_anzahl++;
    }

    wg_liste_init(&anz_modus_liste, anz_modus_namen, anz_modus_anzahl);

    uint32_t aktiv = display_active_mode();
    if ((int)aktiv < anz_modus_anzahl) anz_modus_liste.ausgewaehlt = (int)aktiv;
}

static void anz_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    /* Hintergrundfarbe */
    wg_text(x + 8, y + 4, "Hintergrundfarbe", 0);
    uint32_t aktuelle_farbe = wm_desktop_farbe_lesen();
    for (int i = 0; i < ANZ_FARBEN_ANZAHL; i++) {
        int32_t sx = x + 8 + i * 36;
        int32_t sy = y + 22;
        fb_fill_rect(sx, sy, 30, 20, anz_farben[i].wert);
        fb_draw_rect(sx, sy, 30, 20,
                     (anz_farben[i].wert == aktuelle_farbe) ? 0x00FFFFFF : 0x00000000);
        if (anz_farben[i].wert == aktuelle_farbe) {
            fb_draw_rect(sx - 1, sy - 1, 32, 22, 0x00000000);
        }
    }

    /* Aufloesung */
    wg_text(x + 8, y + 54, "Aufloesung", 0);
    wg_liste_zeichnen(&anz_modus_liste, x + 8, y + 70, ANZ_SPALTE - 24, 80);
    wg_knopf(x + 8, y + 156, 100, WG_KNOPF_H, "Uebernehmen", 0, 1);
    if (anz_hinweis[0]) wg_text(x + 116, y + 162, anz_hinweis, 1);

    /* Farbdarstellung */
    wg_text(x + 8, y + 192, "Farbdarstellung", 0);
    enum farbdarstellung fd = profil_farbdarstellung_lesen();
    wg_punkt(x + 12, y + 210, "Automatisch", fd == FARBDARSTELLUNG_AUTO, 1);
    wg_punkt(x + 12, y + 228, "BGRA",        fd == FARBDARSTELLUNG_BGRA, 1);
    wg_punkt(x + 12, y + 246, "RGB",         fd == FARBDARSTELLUNG_RGB,  1);

    /* Bildschirmschoner */
    wg_text(x + 8, y + 276, "Bildschirmschoner", 0);
    enum bildschirmschoner_stil bs = bildschirmschoner_stil_lesen();
    wg_punkt(x + 12, y + 294, "Aus",                bs == BILDSCHIRMSCHONER_AUS,         1);
    wg_punkt(x + 12, y + 312, "Leerer Bildschirm",  bs == BILDSCHIRMSCHONER_LEER,        1);
    wg_punkt(x + 12, y + 330, "Sternenfeld",        bs == BILDSCHIRMSCHONER_STERNENFELD, 1);
    wg_punkt(x + 12, y + 348, "Fliegende Logos",    bs == BILDSCHIRMSCHONER_LOGOS,       1);
    wg_text(x + 8, y + 372, "Warten (1-60 Minuten):", 0);
    wg_textfeld_zeichnen(&anz_bs_minuten_feld, x + 170, y + 368, 50);

    /* Skalierung (rechte Spalte) */
    {
        uint32_t sx = x + ANZ_SPALTE + 8;
        uint32_t proz = fb_skalierung_lesen(), max = fb_skalierung_max();
        char t[48]; int p;
        wg_text(sx, y + 4, "Skalierung", 0);
        wg_knopf(sx, y + 24, 32, WG_KNOPF_H, "-", 0, proz > 100);
        p = zahl_an(t, 0, proz, sizeof(t)); text_an(t, p, " %", sizeof(t));
        wg_text(sx + 44, y + 28, t, 0);
        wg_knopf(sx + 100, y + 24, 32, WG_KNOPF_H, "+", 0, proz < max);
        p = text_an(t, 0, "Logisch: ", sizeof(t)); p = zahl_an(t, p, fb_get_width(), sizeof(t));
        p = text_an(t, p, "x", sizeof(t)); zahl_an(t, p, fb_get_height(), sizeof(t));
        wg_text(sx, y + 60, t, 1);
        p = text_an(t, 0, "Hoechste Stufe: ", sizeof(t)); p = zahl_an(t, p, max, sizeof(t)); text_an(t, p, " %", sizeof(t));
        wg_text(sx, y + 76, t, 1);
        wg_text(sx, y + 92, "(logisch mind. 640x480)", 1);
        wg_text(sx, y + 116, "Ganzzahlige Stufen", 1);
        wg_text(sx, y + 132, "wachsen gleichmaessig,", 1);
        wg_text(sx, y + 148, "die anderen ungleich-", 1);
        wg_text(sx, y + 164, "maessig.", 1);
        wg_knopf(sx, y + 190, 150, WG_KNOPF_H, "Standard (100 %)", 0, proz != 100);
        if (anz_skal_hinweis[0]) wg_text(sx, y + 222, anz_skal_hinweis, 1);

        /* Drehung: nur von Hand, im Uhrzeigersinn; Touchscreens drehen mit */
        uint32_t rot = fb_drehung_lesen();
        wg_text(sx, y + 252, "Drehung", 0);
        wg_punkt(sx + 4, y + 272, "0 Grad",   rot == 0, 1);
        wg_punkt(sx + 4, y + 290, "90 Grad",  rot == 1, 1);
        wg_punkt(sx + 4, y + 308, "180 Grad", rot == 2, 1);
        wg_punkt(sx + 4, y + 326, "270 Grad", rot == 3, 1);
        wg_text(sx, y + 346, "Im Uhrzeigersinn.", 1);
        wg_haekchen(sx, y + 364, "Fensterschatten", wm_fensterschatten_lesen(), 1);
        wg_haekchen(sx, y + 382, "Fensterinhalte merken", wm_fensterpuffer_lesen(), 1);
    }

    wg_knopf(x + 180, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + 290, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

/* Naechste Stufe der Liste ueber/unter der aktuellen (innerhalb 100..Maximum); 0 = keine. */
static uint32_t anz_skal_nachbar(int richtung) {
    uint32_t aktuell = fb_skalierung_lesen(), max = fb_skalierung_max();
    if (richtung > 0) {
        for (int i = 0; i < skalierung_stufen_anzahl; i++)
            if (skalierung_stufen[i] > aktuell) return skalierung_stufen[i] <= max ? skalierung_stufen[i] : 0;
    } else {
        for (int i = skalierung_stufen_anzahl - 1; i >= 0; i--)
            if (skalierung_stufen[i] < aktuell) return skalierung_stufen[i];
    }
    return 0;
}

static void anz_skal_setzen(uint32_t proz) {
    if (skalierung_anwenden(proz) == 0) anz_skal_hinweis = "";
    else anz_skal_hinweis = "Umstellen fehlgeschlagen.";
}

static void anz_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        /* Wie Abbrechen — Live-Vorschau rueckgaengig machen, statt
         * die zuletzt angeklickte (aber nie bestaetigte) Farbe/
         * Darstellung/Bildschirmschoner-Stil stehen zu lassen. */
        wm_desktop_farbe_setzen(anz_farbe_alt);
        profil_farbdarstellung_setzen(anz_darstellung_alt);
        bildschirmschoner_stil_setzen(anz_bs_stil_alt);
        if (fb_drehung_lesen() != anz_rot_alt) skalierung_drehung_anwenden(anz_rot_alt);
        if (fb_skalierung_lesen() != anz_skal_alt) skalierung_anwenden(anz_skal_alt);
        wm_fensterschatten_setzen(anz_wsch_alt);
        if (wm_fensterpuffer_lesen() != anz_fp_alt) wm_fensterpuffer_setzen(anz_fp_alt);
        wm_destroy_window(id);
        anz_win_id = -1;
        return;
    }

    if (type == WM_EVENT_KEY) {
        if (anz_bs_minuten_feld.aktiv) { wg_textfeld_taste(&anz_bs_minuten_feld, (char)p1); wm_mark_dirty(); }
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

    if (wg_haekchen_getroffen(ANZ_SPALTE + 8, 364, "Fensterschatten", rx, ry)) { wm_fensterschatten_setzen(!wm_fensterschatten_lesen()); return; }
    if (wg_haekchen_getroffen(ANZ_SPALTE + 8, 382, "Fensterinhalte merken", rx, ry)) { wm_fensterpuffer_setzen(!wm_fensterpuffer_lesen()); return; }

    /* Farbfelder */
    for (int i = 0; i < ANZ_FARBEN_ANZAHL; i++) {
        int32_t sx = 8 + i * 36;
        int32_t sy = 22;
        if (rx >= sx && rx < sx + 30 && ry >= sy && ry < sy + 20) {
            wm_desktop_farbe_setzen(anz_farben[i].wert);
            wm_mark_dirty();
            return;
        }
    }

    /* Aufloesungsliste */
    /* Skalierung (wirkt sofort wie die anderen Vorschauen; Abbrechen stellt die alte Stufe wieder her) */
    {
        int sx = ANZ_SPALTE + 8;
        if (wg_knopf_getroffen(sx, 24, 32, WG_KNOPF_H, rx, ry)) {
            uint32_t n = anz_skal_nachbar(-1);
            if (n) anz_skal_setzen(n); else anz_skal_hinweis = "Kleinste Stufe: 100 %.";
            wm_mark_dirty(); return;
        }
        if (wg_knopf_getroffen(sx + 100, 24, 32, WG_KNOPF_H, rx, ry)) {
            uint32_t n = anz_skal_nachbar(+1);
            if (n) anz_skal_setzen(n); else anz_skal_hinweis = "Hoechste Stufe erreicht.";
            wm_mark_dirty(); return;
        }
        static const char* const rot_namen[4] = { "0 Grad", "90 Grad", "180 Grad", "270 Grad" };
        for (int r = 0; r < 4; r++) {
            if (wg_punkt_getroffen(sx + 4, 272 + r * 18, rot_namen[r], rx, ry)) {
                if (fb_drehung_lesen() != (uint32_t)r) {
                    if (skalierung_drehung_anwenden((uint32_t)r) == 0) anz_skal_hinweis = "";
                    else anz_skal_hinweis = "Drehen fehlgeschlagen.";
                }
                wm_mark_dirty(); return;
            }
        }
        if (wg_knopf_getroffen(sx, 190, 150, WG_KNOPF_H, rx, ry)) {
            if (fb_skalierung_lesen() != 100) anz_skal_setzen(100); else anz_skal_hinweis = "Schon 100 %.";
            wm_mark_dirty(); return;
        }
    }

    if (wg_liste_klick(&anz_modus_liste, 8, 70, ANZ_SPALTE - 24, 80, rx, ry) >= 0) {
        wm_mark_dirty();
        return;
    }

    /* "Uebernehmen" */
    if (wg_knopf_getroffen(8, 156, 100, WG_KNOPF_H, rx, ry)) {
        if (anz_modus_liste.ausgewaehlt >= 0) {
            if (display_set_mode((uint32_t)anz_modus_liste.ausgewaehlt) == 0) {
                anz_hinweis = "Wirkt nach Neustart.";
            } else {
                anz_hinweis = "Fehlgeschlagen.";
            }
        }
        wm_mark_dirty();
        return;
    }

    /* Farbdarstellung */
    if (wg_punkt_getroffen(12, 210, "Automatisch", rx, ry)) {
        profil_farbdarstellung_setzen(FARBDARSTELLUNG_AUTO);
        wm_mark_dirty();
        return;
    }
    if (wg_punkt_getroffen(12, 228, "BGRA", rx, ry)) {
        profil_farbdarstellung_setzen(FARBDARSTELLUNG_BGRA);
        wm_mark_dirty();
        return;
    }
    if (wg_punkt_getroffen(12, 246, "RGB", rx, ry)) {
        profil_farbdarstellung_setzen(FARBDARSTELLUNG_RGB);
        wm_mark_dirty();
        return;
    }

    /* Bildschirmschoner-Stil — wie Farbdarstellung sofort live gesetzt
     * (siehe Kommentar bei anz_bs_stil_alt). */
    if (wg_punkt_getroffen(12, 294, "Aus", rx, ry)) {
        bildschirmschoner_stil_setzen(BILDSCHIRMSCHONER_AUS);
        wm_mark_dirty();
        return;
    }
    if (wg_punkt_getroffen(12, 312, "Leerer Bildschirm", rx, ry)) {
        bildschirmschoner_stil_setzen(BILDSCHIRMSCHONER_LEER);
        wm_mark_dirty();
        return;
    }
    if (wg_punkt_getroffen(12, 330, "Sternenfeld", rx, ry)) {
        bildschirmschoner_stil_setzen(BILDSCHIRMSCHONER_STERNENFELD);
        wm_mark_dirty();
        return;
    }
    if (wg_punkt_getroffen(12, 348, "Fliegende Logos", rx, ry)) {
        bildschirmschoner_stil_setzen(BILDSCHIRMSCHONER_LOGOS);
        wm_mark_dirty();
        return;
    }
    if (wg_textfeld_getroffen(170, 368, 50, rx, ry)) {
        anz_bs_minuten_feld.aktiv = 1;
        wm_mark_dirty();
        return;
    }
    anz_bs_minuten_feld.aktiv = 0;

    /* OK — Farbe/Darstellung/Bildschirmschoner-Stil sind schon als
     * Live-Vorschau angewandt, jetzt nur noch dauerhaft speichern.
     * Das Timeout-Textfeld wird erst hier ausgewertet (siehe Kommentar
     * bei anz_bs_stil_alt) — leere/ungueltige Eingabe faellt auf den
     * zuletzt gespeicherten Wert zurueck statt auf einen Notwert wie 0,
     * damit ein Vertipper nicht zu einem sofort wieder aktiven Schoner
     * mit Timeout=0 fuehrt. */
    if (wg_knopf_getroffen(180, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        if (skalierung_speichern() != 0) {
            anz_skal_hinweis = "Gilt nur jetzt: Speichern fehlgeschlagen.";
            wm_mark_dirty();
            return;
        }
        int minuten = 0;
        for (uint32_t i = 0; i < anz_bs_minuten_feld.laenge; i++) {
            char zeichen = anz_bs_minuten_feld.text[i];
            if (zeichen < '0' || zeichen > '9') { minuten = 0; break; }
            minuten = minuten * 10 + (zeichen - '0');
        }
        if (minuten >= 1 && minuten <= 60) {
            bildschirmschoner_timeout_minuten_setzen(minuten);
        }
        bildschirmschoner_speichern();

        const char* wer = konten_aktueller_benutzer();
        if (wer[0]) profil_speichern(wer);
        wm_destroy_window(id);
        anz_win_id = -1;
        return;
    }

    /* Abbrechen — Live-Vorschau rueckgaengig machen */
    if (wg_knopf_getroffen(290, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        wm_desktop_farbe_setzen(anz_farbe_alt);
        profil_farbdarstellung_setzen(anz_darstellung_alt);
        bildschirmschoner_stil_setzen(anz_bs_stil_alt);
        if (fb_drehung_lesen() != anz_rot_alt) skalierung_drehung_anwenden(anz_rot_alt);
        if (fb_skalierung_lesen() != anz_skal_alt) skalierung_anwenden(anz_skal_alt);
        wm_fensterschatten_setzen(anz_wsch_alt);
        if (wm_fensterpuffer_lesen() != anz_fp_alt) wm_fensterpuffer_setzen(anz_fp_alt);
        wm_destroy_window(id);
        anz_win_id = -1;
        return;
    }
}

void programm_anzeige_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_ANZEIGE)) return;
    if (anz_win_id >= 0) {
        wm_focus_window(anz_win_id);
        return;
    }

    anz_farbe_alt = wm_desktop_farbe_lesen();
    anz_darstellung_alt = profil_farbdarstellung_lesen();
    anz_hinweis = "";
    anz_skal_alt = fb_skalierung_lesen();
    anz_rot_alt = fb_drehung_lesen();
    anz_wsch_alt = wm_fensterschatten_lesen();
    anz_fp_alt = wm_fensterpuffer_lesen();
    anz_skal_hinweis = "";

    anz_bs_stil_alt = bildschirmschoner_stil_lesen();
    char anz_bs_minuten_text[8];
    int anz_bs_pos = zahl_an(anz_bs_minuten_text, 0, (uint64_t)bildschirmschoner_timeout_minuten_lesen(), 8);
    anz_bs_minuten_text[anz_bs_pos] = 0;
    wg_textfeld_init(&anz_bs_minuten_feld, anz_bs_minuten_text);
    anz_modi_aufbauen();

    anz_win_id = wm_create_window("Anzeige", 150, 30, ANZ_W, ANZ_H, 0);
    if (anz_win_id >= 0) {
        wm_set_paint_callback(anz_win_id, anz_paint);
        wm_set_event_callback(anz_win_id, anz_event);
    }
}

/* ═══════════════════════════════════════════
 * MAUS (Phase 6, Runde 3, Schritt 15)
 * ═══════════════════════════════════════════ */

#define MAUS_W 300
#define MAUS_H 426

static int maus_win_id = -1;
WM_ID_REG(maus_win_id)
static int maus_geschw_alt, maus_haende_alt, maus_doppelklick_alt, maus_zeiger_alt, maus_schatten_alt;
/* Zeigergroessen: Vergroesserungsfaktor je Stufe (Normal, Gross, Sehr gross, Gigantisch, Riesig) */
static const int maus_zeiger_stufe[5] = { 1, 3, 6, 10, 16 };

static void maus_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    int geschw = mouse_geschwindigkeit_lesen();
    int doppelklick = desktop_doppelklick_zeit_lesen();
    int haende = mouse_haende_tauschen_lesen();

    wg_text(x + 8, y + 4, "Geschwindigkeit", 0);
    wg_punkt(x + 12, y + 22, "Langsam", geschw <= 60, 1);
    wg_punkt(x + 12, y + 40, "Normal",  geschw > 60 && geschw < 150, 1);
    wg_punkt(x + 12, y + 58, "Schnell", geschw >= 150, 1);

    wg_text(x + 8, y + 84, "Doppelklickzeit", 0);
    wg_punkt(x + 12, y + 102, "Kurz",   doppelklick <= 50, 1);
    wg_punkt(x + 12, y + 120, "Normal", doppelklick > 50 && doppelklick < 100, 1);
    wg_punkt(x + 12, y + 138, "Lang",   doppelklick >= 100, 1);

    wg_text(x + 8, y + 164, "Haendigkeit", 0);
    wg_punkt(x + 12, y + 182, "Rechtshaender", !haende, 1);
    wg_punkt(x + 12, y + 200, "Linkshaender",  haende, 1);

    int zg = cursor_groesse_lesen();
    wg_text(x + 8, y + 226, "Zeigergroesse", 0);
    wg_punkt(x + 12, y + 244, "Normal",     zg < 2, 1);
    wg_punkt(x + 12, y + 262, "Gross",      zg >= 2 && zg < 5, 1);
    wg_punkt(x + 12, y + 280, "Sehr gross", zg >= 5 && zg < 9, 1);
    wg_punkt(x + 12, y + 298, "Gigantisch", zg >= 9 && zg < 14, 1);
    wg_punkt(x + 12, y + 316, "Riesig", zg >= 14, 1);
    wg_haekchen(x + 12, y + 340, "Zeigerschatten", cursor_schatten_lesen(), 1);
    wg_text(x + 150, y + 4, "Zeigerformen", 0);
    for (int i = 0; i < CURSOR_ANZ; i++) {
        int32_t zx = (int32_t)x + 150 + (i % 3) * 46, zy = (int32_t)y + 22 + (i / 3) * 38;
        fb_fill_rect((uint32_t)zx, (uint32_t)zy, 44, 36, 0x00808080);
        fb_fill_rect((uint32_t)zx + 1, (uint32_t)zy + 1, 42, 34, 0x00C0C0C0);
        cursor_vorschau(zx + 1, zy + 1, 42, 34, (enum cursor_form)i, zg);
    }

    {   /* Stift (Dez 2026) */
        int32_t sy = (int32_t)y + 22 + ((CURSOR_ANZ + 2) / 3) * 38 + 10;
        wg_text(x + 150, (uint32_t)sy, "Stift (Eingabe)", 0);
        int sn = zg_anzahl(ZG_STIFT);
        if (sn == 0) wg_text(x + 150, (uint32_t)sy + 18, "kein Stift-Geraet erkannt", 1);
        else {
            for (int i = 0; i < sn && i < 3; i++) wg_text(x + 150, (uint32_t)sy + 18 + (uint32_t)i * 14, zg_zeile(ZG_STIFT, i), 1);
            wg_text(x + 150, (uint32_t)sy + 18 + (uint32_t)(sn < 3 ? sn : 3) * 14 + 4, "Spitze = Linksklick, Stifttaste = Rechtsklick", 1);
        }
    }

    wg_knopf(x + 40,  y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + 150, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void maus_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        mouse_geschwindigkeit_setzen(maus_geschw_alt);
        mouse_haende_tauschen_setzen(maus_haende_alt);
        desktop_doppelklick_zeit_setzen(maus_doppelklick_alt);
        cursor_groesse_setzen(maus_zeiger_alt);
        cursor_schatten_setzen(maus_schatten_alt);
        wm_destroy_window(id);
        maus_win_id = -1;
        wm_mark_dirty();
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

    if (wg_punkt_getroffen(12, 22, "Langsam", rx, ry)) { mouse_geschwindigkeit_setzen(50);  wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 40, "Normal",  rx, ry)) { mouse_geschwindigkeit_setzen(100); wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 58, "Schnell", rx, ry)) { mouse_geschwindigkeit_setzen(200); wm_mark_dirty(); return; }

    if (wg_punkt_getroffen(12, 102, "Kurz",   rx, ry)) { desktop_doppelklick_zeit_setzen(40);  wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 120, "Normal", rx, ry)) { desktop_doppelklick_zeit_setzen(80);  wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 138, "Lang",   rx, ry)) { desktop_doppelklick_zeit_setzen(120); wm_mark_dirty(); return; }

    if (wg_punkt_getroffen(12, 182, "Rechtshaender", rx, ry)) { mouse_haende_tauschen_setzen(0); wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 200, "Linkshaender",  rx, ry)) { mouse_haende_tauschen_setzen(1); wm_mark_dirty(); return; }

    if (wg_punkt_getroffen(12, 244, "Normal",     rx, ry)) { cursor_groesse_setzen(maus_zeiger_stufe[0]); wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 262, "Gross",      rx, ry)) { cursor_groesse_setzen(maus_zeiger_stufe[1]); wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 280, "Sehr gross", rx, ry)) { cursor_groesse_setzen(maus_zeiger_stufe[2]); wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 298, "Gigantisch", rx, ry)) { cursor_groesse_setzen(maus_zeiger_stufe[3]); wm_mark_dirty(); return; }
    if (wg_haekchen_getroffen(12, 340, "Zeigerschatten", rx, ry)) { cursor_schatten_setzen(!cursor_schatten_lesen()); wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 316, "Riesig", rx, ry)) { cursor_groesse_setzen(maus_zeiger_stufe[4]); wm_mark_dirty(); return; }

    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        const char* wer = konten_aktueller_benutzer();
        if (wer[0]) profil_speichern(wer);
        wm_destroy_window(id);
        maus_win_id = -1;
        return;
    }

    if (wg_knopf_getroffen(150, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        mouse_geschwindigkeit_setzen(maus_geschw_alt);
        mouse_haende_tauschen_setzen(maus_haende_alt);
        desktop_doppelklick_zeit_setzen(maus_doppelklick_alt);
        cursor_groesse_setzen(maus_zeiger_alt);
        cursor_schatten_setzen(maus_schatten_alt);
        wm_destroy_window(id);
        maus_win_id = -1;
        wm_mark_dirty();
        return;
    }
}

void programm_maus_open(void) {
    if (maus_win_id >= 0) {
        wm_focus_window(maus_win_id);
        return;
    }

    maus_geschw_alt = mouse_geschwindigkeit_lesen();
    maus_haende_alt = mouse_haende_tauschen_lesen();
    maus_doppelklick_alt = desktop_doppelklick_zeit_lesen();
    maus_zeiger_alt = cursor_groesse_lesen();
    maus_schatten_alt = cursor_schatten_lesen();

    maus_win_id = wm_create_window("Maus", 180, 60, MAUS_W, MAUS_H, 0);
    if (maus_win_id >= 0) {
        wm_set_paint_callback(maus_win_id, maus_paint);
        wm_set_event_callback(maus_win_id, maus_event);
    }
}

/* ═══════════════════════════════════════════
 * TASTATUR (Phase 6, Runde 3, Schritt 15)
 *
 * Wiederholrate + Verzoegerung als drei feste Voreinstellungen
 * (Kurz/Normal/Lang), die zusammen den einen 0xF3-Parameterbyte
 * ergeben — siehe keyboard.c fuer die Bit-Aufteilung. Layout
 * (DE/US) bewusst NICHT hier: verschoben auf nach Phase 8a (USB),
 * damit sich das an echten Tastaturen testen laesst statt nur
 * gegen PS/2 in QEMU.
 * ═══════════════════════════════════════════ */

#define TAST_W 320
#define TAST_H 540

static int tast_win_id = -1;
WM_ID_REG(tast_win_id)
static uint8_t tast_wiederholrate_alt;
static int tast_layout_alt;
static int tast_scroll;
static int tast_osk_aus_alt;
#define TAST_OSK_Y 300   /* Gruppe "Bildschirmtastatur" */
#define TAST_ZEILEN 8
#define TAST_LIST_Y 112

/* Feste Voreinstellungen — Rate (Bits 0-4) + Verzoegerung (Bits 5-6),
 * siehe PS/2-Spezifikation in keyboard.c. */
#define TAST_LANGSAM 0x7F   /* 2/s,    1000ms Verzoegerung */
#define TAST_NORMAL  0x2B   /* ~10.9/s, 500ms — PS/2-Werksvorgabe */
#define TAST_SCHNELL 0x00   /* 30/s (schnellste), 250ms */

static void tast_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    uint8_t aktuell = keyboard_wiederholrate_lesen();

    wg_text(x + 8, y + 4, "Wiederholrate / Verzoegerung", 0);
    wg_punkt(x + 12, y + 24, "Langsam", aktuell == TAST_LANGSAM, 1);
    wg_punkt(x + 12, y + 42, "Normal",  aktuell == TAST_NORMAL,  1);
    wg_punkt(x + 12, y + 60, "Schnell", aktuell == TAST_SCHNELL, 1);

    wg_text(x + 8, y + 84, "Tastaturlayout", 0);
    int n = keyboard_layout_anzahl();
    int akt = keyboard_layout_aktuell();
    for (int z = 0; z < TAST_ZEILEN; z++) {
        int i = tast_scroll + z;
        if (i >= n) break;
        wg_punkt(x + 12, y + TAST_LIST_Y + z * 20, keyboard_layout_name(i), i == akt, 1);
    }
    wg_knopf(x + 12,  y + TAST_LIST_Y + TAST_ZEILEN * 20 + 2, 60, WG_KNOPF_H, "Hoch", 0, 1);
    wg_knopf(x + 80,  y + TAST_LIST_Y + TAST_ZEILEN * 20 + 2, 60, WG_KNOPF_H, "Runter", 0, 1);

    int osk_aus = osk_deaktiviert();
    wg_gruppe((int32_t)x + 8, (int32_t)y + TAST_OSK_Y, w - 16, 112, "Bildschirmtastatur");
    wg_text(x + 20, y + TAST_OSK_Y + 20, keyboard_physisch_da() ? "Tastatur erkannt: ja" : "Tastatur erkannt: nein", 1);
    wg_haekchen((int32_t)x + 20, (int32_t)y + TAST_OSK_Y + 40, "Komplett deaktivieren", osk_aus, 1);
    wg_knopf(x + 20, y + TAST_OSK_Y + 62, 170, WG_KNOPF_H, osk_sichtbar() ? "Jetzt ausblenden" : "Jetzt anzeigen", 0, !osk_aus);
    wg_text(x + 20, y + TAST_OSK_Y + 90, osk_aus ? "Komplett deaktiviert." : "Automatisch ohne Tastatur.", 1);

    wg_text(x + 8, y + h - 12 - WG_KNOPF_H - 34, "Zum Testen: Taste halten bzw. im", 1);
    wg_text(x + 8, y + h - 12 - WG_KNOPF_H - 20, "Editor tippen.", 1);

    wg_knopf(x + 40,  y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + 170, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void tast_zuruecksetzen(void) {
    keyboard_wiederholrate_setzen(tast_wiederholrate_alt);
    keyboard_layout_setzen(tast_layout_alt);
    osk_deaktiviert_setzen(tast_osk_aus_alt);
}

static void tast_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        tast_zuruecksetzen();
        wm_destroy_window(id);
        tast_win_id = -1;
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

    if (wg_punkt_getroffen(12, 24, "Langsam", rx, ry)) { keyboard_wiederholrate_setzen(TAST_LANGSAM); wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 42, "Normal",  rx, ry)) { keyboard_wiederholrate_setzen(TAST_NORMAL);  wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 60, "Schnell", rx, ry)) { keyboard_wiederholrate_setzen(TAST_SCHNELL); wm_mark_dirty(); return; }

    int n = keyboard_layout_anzahl();
    for (int z = 0; z < TAST_ZEILEN; z++) {
        int i = tast_scroll + z;
        if (i >= n) break;
        if (wg_punkt_getroffen(12, TAST_LIST_Y + z * 20, keyboard_layout_name(i), rx, ry)) {
            keyboard_layout_setzen(i); wm_mark_dirty(); return;
        }
    }
    if (wg_knopf_getroffen(12, TAST_LIST_Y + TAST_ZEILEN * 20 + 2, 60, WG_KNOPF_H, rx, ry)) {
        if (tast_scroll > 0) tast_scroll--;
        wm_mark_dirty(); return;
    }
    if (wg_knopf_getroffen(80, TAST_LIST_Y + TAST_ZEILEN * 20 + 2, 60, WG_KNOPF_H, rx, ry)) {
        if (tast_scroll + TAST_ZEILEN < n) tast_scroll++;
        wm_mark_dirty(); return;
    }

    if (wg_haekchen_getroffen(20, TAST_OSK_Y + 40, "Komplett deaktivieren", rx, ry)) {
        osk_deaktiviert_setzen(!osk_deaktiviert());
        wm_mark_dirty(); return;
    }
    if (wg_knopf_getroffen(20, TAST_OSK_Y + 62, 170, WG_KNOPF_H, rx, ry)) {
        if (!osk_deaktiviert()) osk_umschalten();
        wm_mark_dirty(); return;
    }

    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        tastcfg_speichern(keyboard_layout_aktuell());
        tastcfg_osk_speichern(osk_deaktiviert());
        const char* wer = konten_aktueller_benutzer();
        if (wer[0]) profil_speichern(wer);
        wm_destroy_window(id);
        tast_win_id = -1;
        return;
    }

    if (wg_knopf_getroffen(170, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        tast_zuruecksetzen();
        wm_destroy_window(id);
        tast_win_id = -1;
        return;
    }
}

void programm_tastatur_open(void) {
    if (tast_win_id >= 0) {
        wm_focus_window(tast_win_id);
        return;
    }

    tast_wiederholrate_alt = keyboard_wiederholrate_lesen();
    tast_layout_alt = keyboard_layout_aktuell();
    tast_osk_aus_alt = osk_deaktiviert();
    tast_scroll = 0;

    tast_win_id = wm_create_window("Tastatur", 200, 40, TAST_W, TAST_H, 0);
    if (tast_win_id >= 0) {
        wm_set_paint_callback(tast_win_id, tast_paint);
        wm_set_event_callback(tast_win_id, tast_event);
    }
}

/* ═══════════════════════════════════════════
 * KAMERA: welche der (bis zu zwei) USB-Kameras andere Programme bekommen; Zuordnung hinten/vorne.
 * Gespeichert in C:\WIN95OS\KAMERA.CFG (uvc.c).
 * ═══════════════════════════════════════════ */
#define KAMS_W 420
#define KAMS_H 260
static int kams_win_id = -1;
WM_ID_REG(kams_win_id)
static const char* kams_meldung = "";

static void kams_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int n = uvc_anzahl();
    struct uvc_info hi, vi;
    int h_da = uvc_info(KAM_HINTEN, &hi) == 0 && hi.rolle == KAM_HINTEN;
    int v_da = uvc_info(KAM_VORNE, &vi) == 0 && vi.rolle == KAM_VORNE;
    if (!n) wg_text(x + 8, y + 8, "Keine USB-Kamera angeschlossen.", 0);
    else {
        wg_text(x + 8, y + 8, "Hinten:", 0);  wg_text(x + 72, y + 8, h_da ? hi.name : "-", 0);
        wg_text(x + 8, y + 26, "Vorne:", 0);  wg_text(x + 72, y + 26, v_da ? vi.name : "-", 0);
    }
    wg_text(x + 8, y + 54, "Standardkamera", 0);
    wg_punkt(x + 12, y + 74, "Hinten", uvc_standard_lesen() == KAM_HINTEN, 1);
    wg_punkt(x + 12, y + 94, "Vorne", uvc_standard_lesen() == KAM_VORNE, 1);
    wg_text(x + 8, y + 120, "Gilt fuer andere Programme und Webseiten.", 1);
    wg_text(x + 8, y + 136, "Die Programme Kamera und Konferenz starten damit.", 1);
    wg_text(x + 8, y + 160, kams_meldung, 0);
    wg_knopf(x + 40,  y + h - 12 - WG_KNOPF_H, 130, WG_KNOPF_H, "Vertauschen", 0, n > 0);
    wg_knopf(x + 250, y + h - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, "Schliessen", 0, 1);
}

static void kams_standard(int rolle) {
    kams_meldung = uvc_standard_setzen(rolle) == 0 ? "" : "Liess sich nicht speichern.";
}
static void kams_tauschen(void) {
    int r = uvc_vertauschen();
    if (r >= 0) kams_meldung = r == 0 ? "Zuordnung vertauscht und gespeichert." : "Vertauscht - liess sich nicht speichern.";
}

static void kams_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); kams_win_id = -1; wm_mark_dirty(); return; }
    if (type == WM_EVENT_KEY) {
        char c = (char)p1;
        if (c == 27) { wm_destroy_window(id); kams_win_id = -1; }
        else if (c == 'h' || c == 'H') kams_standard(KAM_HINTEN);
        else if (c == 'v' || c == 'V') kams_standard(KAM_VORNE);
        else if (c == 't' || c == 'T') kams_tauschen();
        wm_mark_dirty(); return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;
    if (wg_punkt_getroffen(12, 74, "Hinten", rx, ry)) kams_standard(KAM_HINTEN);
    else if (wg_punkt_getroffen(12, 94, "Vorne", rx, ry)) kams_standard(KAM_VORNE);
    else if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 130, WG_KNOPF_H, rx, ry)) kams_tauschen();
    else if (wg_knopf_getroffen(250, (int32_t)ch - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, rx, ry)) { wm_destroy_window(id); kams_win_id = -1; }
    wm_mark_dirty();
}

void programm_kameraeinst_open(void) {
    if (kams_win_id >= 0) { wm_focus_window(kams_win_id); return; }
    kams_meldung = "";
    kams_win_id = wm_create_window("Kamera", 220, 140, KAMS_W, KAMS_H, 0);
    if (kams_win_id >= 0) {
        wm_set_paint_callback(kams_win_id, kams_paint);
        wm_set_event_callback(kams_win_id, kams_event);
    }
}

/* ═══════════════════════════════════════════
 * SPRACHE: Deutsch (Vorgabe) oder English (International).
 * Auswahl wirkt sofort als Vorschau; Abbrechen stellt die alte Sprache wieder her,
 * OK speichert systemweit (C:\WIN95OS\SPRACHE.CFG). Siehe sprache.c.
 * ═══════════════════════════════════════════ */
#define SPR_W 380
#define SPR_H 190
static int spr_win_id = -1;
WM_ID_REG(spr_win_id)
static int spr_alt;

static void spr_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text(x + 8, y + 4, "Systemsprache", 0);
    wg_punkt(x + 12, y + 26, "Deutsch", !sprache_englisch(), 1);
    wg_punkt(x + 12, y + 46, "English (International)", sprache_englisch(), 1);
    wg_text(x + 8, y + 76, "Gilt fuer Fenster, Menues und Programme.", 1);
    wg_text(x + 8, y + 92, "Nicht uebersetzte Texte bleiben Deutsch.", 1);
    wg_knopf(x + 40,  y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + 210, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void spr_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        sprache_setzen(spr_alt); wm_destroy_window(id); spr_win_id = -1; wm_mark_dirty(); return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;
    if (wg_punkt_getroffen(12, 26, "Deutsch", rx, ry)) { sprache_setzen(0); wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 46, "English (International)", rx, ry)) { sprache_setzen(1); wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        sprache_speichern(); wm_destroy_window(id); spr_win_id = -1; wm_mark_dirty(); return;
    }
    if (wg_knopf_getroffen(210, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        sprache_setzen(spr_alt); wm_destroy_window(id); spr_win_id = -1; wm_mark_dirty(); return;
    }
}

void programm_sprache_open(void) {
    if (spr_win_id >= 0) { wm_focus_window(spr_win_id); return; }
    spr_alt = sprache_englisch();
    spr_win_id = wm_create_window("Sprache", 220, 120, SPR_W, SPR_H, 0);
    if (spr_win_id >= 0) {
        wm_set_paint_callback(spr_win_id, spr_paint);
        wm_set_event_callback(spr_win_id, spr_event);
    }
}

/* ═══════════════════════════════════════════
 * DATUM/UHRZEIT (Phase 6, Runde 3, Schritt 15)
 *
 * Feste Textform "JJJJ-MM-TT HH:MM:SS" statt sechs einzelner
 * Zahlenfelder — einfacher zu bauen, und mit Notepad-artigem
 * Freitext im selben Stil wie der Rest dieses Kernels konsistent.
 * Kein sscanf() in diesem Freestanding-Kernel, deshalb Parsen von
 * Hand an festen Zeichenpositionen.
 *
 * Die Anzeige ist NICHT live-tickend — dieses Fenster hat keinen
 * eigenen periodischen Neuzeichnen-Mechanismus, nur "Jetzt lesen"
 * aktualisiert bewusst und sichtbar, statt eine Live-Uhr
 * vorzutaeuschen, die es technisch nicht gibt.
 * ═══════════════════════════════════════════ */

#include "zeitabgleich.h"
#define DATUM_NTP_TEXT "Uhrzeit automatisch ueber das Internet stellen"
#define DATUM_W 470
#define DATUM_H 232

static int datum_win_id = -1;
WM_ID_REG(datum_win_id)
static struct wg_textfeld datum_feld;
static const char* datum_meldung = "";
static char datum_anzeige[24] = "";

static void datum_format(const struct rtc_time* t, char* out) {
    int pos = 0;
    uint16_t jahr = t->year;
    out[pos++] = (char)('0' + (jahr / 1000) % 10);
    out[pos++] = (char)('0' + (jahr / 100)  % 10);
    out[pos++] = (char)('0' + (jahr / 10)   % 10);
    out[pos++] = (char)('0' + jahr % 10);
    out[pos++] = '-';
    out[pos++] = (char)('0' + (t->month / 10) % 10);
    out[pos++] = (char)('0' + t->month % 10);
    out[pos++] = '-';
    out[pos++] = (char)('0' + (t->day / 10) % 10);
    out[pos++] = (char)('0' + t->day % 10);
    out[pos++] = ' ';
    out[pos++] = (char)('0' + (t->hours / 10) % 10);
    out[pos++] = (char)('0' + t->hours % 10);
    out[pos++] = ':';
    out[pos++] = (char)('0' + (t->minutes / 10) % 10);
    out[pos++] = (char)('0' + t->minutes % 10);
    out[pos++] = ':';
    out[pos++] = (char)('0' + (t->seconds / 10) % 10);
    out[pos++] = (char)('0' + t->seconds % 10);
    out[pos] = 0;
}

/* Parst "JJJJ-MM-TT HH:MM:SS", genau 19 Zeichen an festen
 * Positionen. Gibt 1 bei Erfolg zurueck, 0 wenn das Format nicht
 * passt (keine Kalenderpruefung hier — die macht rtc_write()). */
static int datum_parsen(const char* s, struct rtc_time* out) {
    int len = 0;
    while (s[len]) len++;
    if (len != 19) return 0;

    for (int i = 0; i < 19; i++) {
        int trenner = (i == 4 || i == 7 || i == 10 || i == 13 || i == 16);
        if (!trenner && (s[i] < '0' || s[i] > '9')) return 0;
    }
    if (s[4] != '-' || s[7] != '-' || s[10] != ' ' ||
        s[13] != ':' || s[16] != ':') return 0;

    out->year    = (uint16_t)((s[0]-'0')*1000 + (s[1]-'0')*100 + (s[2]-'0')*10 + (s[3]-'0'));
    out->month   = (uint8_t)((s[5]-'0')*10 + (s[6]-'0'));
    out->day     = (uint8_t)((s[8]-'0')*10 + (s[9]-'0'));
    out->hours   = (uint8_t)((s[11]-'0')*10 + (s[12]-'0'));
    out->minutes = (uint8_t)((s[14]-'0')*10 + (s[15]-'0'));
    out->seconds = (uint8_t)((s[17]-'0')*10 + (s[18]-'0'));
    return 1;
}

static void datum_jetzt_lesen(void) {
    struct rtc_time t;
    rtc_read(&t);
    datum_format(&t, datum_anzeige);
    wg_textfeld_init(&datum_feld, datum_anzeige);
    datum_feld.aktiv = 1;
    datum_meldung = "";
}

static void datum_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 4, "Aktuell (beim Oeffnen/Lesen):", 0);
    wg_text(x + 8, y + 20, datum_anzeige, 1);

    wg_text(x + 8, y + 44, "Neu (JJJJ-MM-TT HH:MM:SS):", 0);
    wg_textfeld_zeichnen(&datum_feld, x + 8, y + 60, w - 16);

    if (datum_meldung[0]) wg_text(x + 8, y + 88, datum_meldung, 0);

    /* Zeitabgleich ueber das Netz (zeitabgleich.c), optional */
    wg_haekchen(x + 8, y + 110, DATUM_NTP_TEXT, zeitabgleich_an(), 1);
    if (zeitabgleich_an()) {
        wg_text(x + 26, y + 128, zeitabgleich_laeuft() ? "Frage den Zeitserver..." : zeitabgleich_status(), 0);
        wg_text(x + 26, y + 144, "Server:", 0);
        wg_text(x + 86, y + 144, zeitabgleich_server(), 0);
    }

    wg_knopf(x + 8,   y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Jetzt lesen", 0, 1);
    wg_knopf(x + 106, y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Uebernehmen", 0, 1);
    wg_knopf(x + 214, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Schliessen", 0, 1);
}

static void datum_uebernehmen(int id) {
    (void)id;
    struct rtc_time t;
    if (!datum_parsen(datum_feld.text, &t)) {
        datum_meldung = "Format falsch. Beispiel: 2026-08-21 14:30:00";
        wm_mark_dirty();
        return;
    }
    if (rtc_write(&t) != 0) {
        datum_meldung = "Werte unplausibel - nicht uebernommen.";
        wm_mark_dirty();
        return;
    }
    datum_meldung = "Uebernommen.";
    datum_jetzt_lesen();
}

static void datum_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        datum_win_id = -1;
        return;
    }

    if (type == WM_EVENT_KEY) {
        int r = wg_textfeld_taste(&datum_feld, (char)p1);
        if (r == 2) {
            datum_uebernehmen(id);
        } else if (r == 1) {
            datum_meldung = "";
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

    if (wg_textfeld_getroffen(8, 60, cw - 16, rx, ry)) {
        datum_feld.aktiv = 1;
        wm_mark_dirty();
        return;
    }

    if (wg_haekchen_getroffen(8, 110, DATUM_NTP_TEXT, rx, ry)) {
        zeitabgleich_setzen(!zeitabgleich_an());
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(8, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        datum_jetzt_lesen();
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(106, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        datum_uebernehmen(id);
        return;
    }

    if (wg_knopf_getroffen(214, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        datum_win_id = -1;
        return;
    }
}

void programm_datum_open(void) {
    if (datum_win_id >= 0) {
        wm_focus_window(datum_win_id);
        return;
    }

    datum_jetzt_lesen();

    datum_win_id = wm_create_window("Datum/Uhrzeit", 190, 100, DATUM_W, DATUM_H, 0);
    if (datum_win_id >= 0) {
        wm_set_paint_callback(datum_win_id, datum_paint);
        wm_set_event_callback(datum_win_id, datum_event);
    }
}

/* ═══════════════════════════════════════════
 * BENUTZER (Phase 6, Runde 3, Schritt 12)
 *
 * Siehe PHASE6_PLAN-3.md Abschnitt 7.3 und 6.4. Administrator darf
 * alles (Hinzufuegen/Aendern/Loeschen, "Anmeldung erforderlich"),
 * ein einfaches Benutzer- oder Gast-Konto darf nur das eigene
 * Kennwort aendern — bewusst schon hier geprueft, nicht erst mit
 * der allgemeinen Rechteprüfung (Schritt 13, die betrifft die
 * Warnstufen-Dialoge, ein anderer Zustaendigkeitsbereich).
 *
 * Arbeitet auf einer Kopie (ben_sys), erst "OK" schreibt SYSTEM.DAT.
 * ═══════════════════════════════════════════ */

#define BEN_W 320
#define BEN_H 300

enum benutzer_schritt { BEN_LISTE, BEN_KONTOART, BEN_LOESCHEN_BEST, BEN_HERABSTUFEN_BEST };

static int ben_win_id = -1;
WM_ID_REG(ben_win_id)
static enum benutzer_schritt ben_schritt = BEN_LISTE;
static struct systemdaten ben_sys;
static struct wg_liste ben_liste;
static const char* ben_konten_namen[KONTEN_MAX];
static int ben_loeschen_index = -1;
static char ben_neuer_name[KONTEN_MAX_NAME];
static const char* ben_meldung = "";

/* Welche Aktion wartet gerade auf eine bestaetigte Rechteanfrage
 * (siehe rechteanfrage_pruefen weiter unten in dieser Datei)? Noetig,
 * weil die Anfrage asynchron ist — ein eigenes Fenster oeffnet sich,
 * die eigentliche Aktion darf erst im Callback weitergehen, nicht
 * schon beim Klick selbst. */
enum ben_pending {
    BEN_PENDING_NONE,
    BEN_PENDING_HINZUFUEGEN,
    BEN_PENDING_AENDERN,
    BEN_PENDING_LOESCHEN,
    BEN_PENDING_ANMELDUNG_TOGGLE,
};
static enum ben_pending ben_pending = BEN_PENDING_NONE;

static void ben_liste_aufbauen(void) {
    for (int i = 0; i < ben_sys.konten_anzahl; i++) {
        ben_konten_namen[i] = ben_sys.konten[i].name;
    }
    wg_liste_init(&ben_liste, ben_konten_namen, ben_sys.konten_anzahl);
}

/* ─── Hinzufuegen (Admin) ─── */

static void ben_hinzufuegen_kennwort(const char* kennwort) {
    if (konten_hinzufuegen(&ben_sys, ben_neuer_name, KONTOART_BENUTZER, kennwort) != 0) {
        ben_meldung = "Konnte nicht hinzugefuegt werden (Name vergeben?).";
    } else {
        /* "Hinzufuegen" ist eine eigenstaendige, sofort
         * abgeschlossene Aktion (wie bei der Ersteinrichtung) —
         * nicht erst beim spaeteren "OK" des Hauptfensters
         * gespeichert. Sonst waere ein neues Konto komplett
         * verloren, wenn stattdessen "Abbrechen" geklickt wird —
         * genau das war der gemeldete Bug: das Konto existierte
         * nur im Arbeitsspeicher, SYSTEM.DAT wurde nie geschrieben,
         * und den Profilordner (C:\BENUTZER\<NAME>\) gab es
         * dementsprechend erst recht nicht. */
        konten_speichern(SYSTEM_DAT_PFAD, &ben_sys);
        profil_ordner_sicherstellen(ben_neuer_name);   /* nur die Ordner: der Desktop des Anlegenden gehoert nicht dazu */
        ben_meldung = "Konto hinzugefuegt.";
    }
    ben_liste_aufbauen();
    wm_mark_dirty();
}

static void ben_hinzufuegen_name(const char* name) {
    if (!name || !name[0]) return;
    int i = 0;
    while (name[i] && i < KONTEN_MAX_NAME - 1) { ben_neuer_name[i] = name[i]; i++; }
    ben_neuer_name[i] = 0;

    programm_eingabe_open("Neues Konto", "Kennwort (optional):", "",
                          ben_hinzufuegen_kennwort, 1);
}

/* ─── Kennwort aendern (jede Kontoart, nur eigenes bei Nicht-Admin) ─── */

static int ben_kennwort_ziel_index = -1;

static void ben_kennwort_geaendert(const char* kennwort) {
    if (ben_kennwort_ziel_index < 0 || ben_kennwort_ziel_index >= ben_sys.konten_anzahl) return;
    konten_kennwort_setzen(&ben_sys.konten[ben_kennwort_ziel_index], kennwort);
    konten_speichern(SYSTEM_DAT_PFAD, &ben_sys);
    ben_meldung = "Kennwort geaendert.";
    wm_mark_dirty();
}

/* ─── Kontoart aendern (Admin, Schritt "Aendern") ─── */

/* ─── Umbenennen / Hinweis / Profilordner ─── */

static int ben_ziel_konto = -1;          /* Konto, auf das Umbenennen/Hinweis wirkt */
static int ben_loesch_profil = 0;        /* Haekchen "Profilordner mitloeschen" */

static void ben_profil_pfad(const char* name, char* out, int max) {
    profil_ordner_pfad(name, out, max);
    int n = (int)strlen(out);
    if (n > 0 && out[n - 1] == '\\') out[n - 1] = 0;
}

static void ben_umbenannt(const char* neu) {
    extern void programm_hinweis_open(const char*, const char*, const char*, const char*);
    if (ben_ziel_konto < 0 || ben_ziel_konto >= ben_sys.konten_anzahl) return;
    struct konto* k = &ben_sys.konten[ben_ziel_konto];
    if (!neu || strcmp(neu, k->name) == 0) return;
    if (!konten_name_gueltig(neu)) {
        programm_hinweis_open("Umbenennen", "Dieser Name ist nicht moeglich.",
                              "Er darf nicht leer sein und keines", "dieser Zeichen enthalten: \\ / : * ? \" < > |");
        return;
    }
    if (konten_finden(&ben_sys, neu)) {
        programm_hinweis_open("Umbenennen", "Ein Konto mit diesem Namen", "gibt es bereits.", "");
        return;
    }
    char alt_pfad[96], neu_pfad[96];
    ben_profil_pfad(k->name, alt_pfad, sizeof alt_pfad);
    ben_profil_pfad(neu, neu_pfad, sizeof neu_pfad);
    if (vfs_exists(alt_pfad)) {
        if (vfs_exists(neu_pfad)) {
            programm_hinweis_open("Umbenennen", "Der Profilordner des neuen Namens",
                                  "existiert schon. Es wurde nichts", "veraendert.");
            return;
        }
        if (vfs_rename(alt_pfad, neu) != 0) {
            programm_hinweis_open("Umbenennen", "Der Profilordner liess sich nicht",
                                  "umbenennen. Es wurde nichts", "veraendert.");
            return;
        }
    }
    int war_aktuell = (strcmp(konten_aktueller_benutzer(), k->name) == 0);
    int i = 0;
    while (neu[i] && i < KONTEN_MAX_NAME - 1) { k->name[i] = neu[i]; i++; }
    k->name[i] = 0;
    if (war_aktuell) konten_anmelden(k->name);
    konten_speichern(SYSTEM_DAT_PFAD, &ben_sys);
    ben_liste_aufbauen();
    wm_mark_dirty();
}

static void ben_hinweis_gesetzt(const char* text) {
    if (ben_ziel_konto < 0 || ben_ziel_konto >= ben_sys.konten_anzahl) return;
    struct konto* k = &ben_sys.konten[ben_ziel_konto];
    int i = 0;
    while (text && text[i] && i < (int)sizeof(k->hinweis) - 1) { k->hinweis[i] = text[i]; i++; }
    k->hinweis[i] = 0;
    konten_speichern(SYSTEM_DAT_PFAD, &ben_sys);
    wm_mark_dirty();
}

static int ben_admin_anzahl(void);
static enum kontoart ben_herab_art = KONTOART_BENUTZER;   /* Zielart beim Herabstufen des letzten Administrators */

static void ben_kontoart_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    if (ben_liste.ausgewaehlt < 0 || ben_liste.ausgewaehlt >= ben_sys.konten_anzahl) return;
    struct konto* k = &ben_sys.konten[ben_liste.ausgewaehlt];

    wg_text(x + 8, y + 4, k->name, 0);
    wg_text(x + 8, y + 20, "Kontoart:", 0);
    wg_punkt(x + 12, y + 38, "Administrator", k->art == KONTOART_ADMINISTRATOR, 1);
    wg_punkt(x + 12, y + 56, "Benutzer",      k->art == KONTOART_BENUTZER,      1);
    wg_punkt(x + 12, y + 74, "Gast",          k->art == KONTOART_GAST,          1);

    wg_knopf(x + 12, y + 100, 130, WG_KNOPF_H, "Kennwort setzen", 0, 1);
    wg_knopf(x + 12, y + 130, 130, WG_KNOPF_H, "Umbenennen", 0, 1);
    wg_knopf(x + 12, y + 160, 130, WG_KNOPF_H, "Kennworthinweis", 0, 1);

    wg_knopf(x + 40,  y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Zurueck", 0, 1);
}

static void ben_kontoart_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        ben_schritt = BEN_LISTE;
        wm_mark_dirty();
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    if (ben_liste.ausgewaehlt < 0 || ben_liste.ausgewaehlt >= ben_sys.konten_anzahl) return;

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox;
    int32_t ry = p2 - oy;

    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    struct konto* k = &ben_sys.konten[ben_liste.ausgewaehlt];

    if (wg_punkt_getroffen(12, 38, "Administrator", rx, ry)) { k->art = KONTOART_ADMINISTRATOR; wm_mark_dirty(); return; }
    if ((wg_punkt_getroffen(12, 56, "Benutzer", rx, ry) || wg_punkt_getroffen(12, 74, "Gast", rx, ry)) &&
        k->art == KONTOART_ADMINISTRATOR && ben_admin_anzahl() == 1) {
        /* Letzter Administrator: dieselbe Rueckfrage wie beim Loeschen. */
        ben_herab_art = wg_punkt_getroffen(12, 74, "Gast", rx, ry) ? KONTOART_GAST : KONTOART_BENUTZER;
        ben_schritt = BEN_HERABSTUFEN_BEST;
        wm_mark_dirty();
        return;
    }
    if (wg_punkt_getroffen(12, 56, "Benutzer",      rx, ry)) { k->art = KONTOART_BENUTZER;      wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(12, 74, "Gast",          rx, ry)) { k->art = KONTOART_GAST;          wm_mark_dirty(); return; }

    if (wg_knopf_getroffen(12, 130, 130, WG_KNOPF_H, rx, ry)) {
        ben_ziel_konto = ben_liste.ausgewaehlt;
        programm_eingabe_open("Umbenennen", "Neuer Name:", k->name, ben_umbenannt, 0);
        return;
    }
    if (wg_knopf_getroffen(12, 160, 130, WG_KNOPF_H, rx, ry)) {
        ben_ziel_konto = ben_liste.ausgewaehlt;
        programm_eingabe_open("Kennworthinweis", "Hinweis (leer = keiner):", k->hinweis, ben_hinweis_gesetzt, 0);
        return;
    }
    if (wg_knopf_getroffen(12, 100, 130, WG_KNOPF_H, rx, ry)) {
        ben_kennwort_ziel_index = ben_liste.ausgewaehlt;
        char frage[64];
        int pos = 0;
        const char* praefix = "Neues Kennwort fuer ";
        int j = 0; while (praefix[j] && pos < (int)sizeof(frage) - 1) frage[pos++] = praefix[j++];
        j = 0; while (k->name[j] && pos < (int)sizeof(frage) - 1) frage[pos++] = k->name[j++];
        if (pos < (int)sizeof(frage) - 1) frage[pos++] = ':';
        frage[pos] = 0;
        programm_eingabe_open("Kennwort aendern", frage, "", ben_kennwort_geaendert, 1);
        return;
    }

    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        konten_speichern(SYSTEM_DAT_PFAD, &ben_sys);
        ben_schritt = BEN_LISTE;
        wm_mark_dirty();
        return;
    }
}

/* ─── Loeschen-Bestaetigung (Admin, inkl. "letzter Administrator") ─── */

static int ben_admin_anzahl(void) {
    int n = 0;
    for (int i = 0; i < ben_sys.konten_anzahl; i++) {
        if (ben_sys.konten[i].art == KONTOART_ADMINISTRATOR) n++;
    }
    return n;
}

static void ben_konto_entfernen(int index) {
    for (int i = index; i < ben_sys.konten_anzahl - 1; i++) {
        ben_sys.konten[i] = ben_sys.konten[i + 1];
    }
    ben_sys.konten_anzahl--;
}

static void ben_loeschen_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    if (ben_loeschen_index < 0 || ben_loeschen_index >= ben_sys.konten_anzahl) return;
    struct konto* k = &ben_sys.konten[ben_loeschen_index];

    int letzter_admin = (k->art == KONTOART_ADMINISTRATOR && ben_admin_anzahl() == 1);

    if (letzter_admin) {
        wg_text(x + 8, y + 4,  "Letztes Administratorkonto", 0);
        wg_text(x + 8, y + 24, k->name, 1);
        wg_text(x + 8, y + 24, "ist das einzige Konto mit", 1);
        wg_text(x + 8, y + 40, "Administratorrechten.", 1);
        wg_text(x + 8, y + 62, "Win95OS schaltet die Anmeldung", 1);
        wg_text(x + 8, y + 78, "deshalb ab und startet kuenftig", 1);
        wg_text(x + 8, y + 94, "direkt in ein Standardkonto.", 1);
        wg_haekchen(x + 8, y + 116, "Profilordner mitloeschen", ben_loesch_profil, 1);
    } else {
        wg_text(x + 8, y + 4, "Konto loeschen", 0);
        wg_text(x + 8, y + 24, k->name, 1);
        wg_text(x + 8, y + 40, "wird geloescht.", 1);
        wg_text(x + 8, y + 62, "Der Profilordner (Desktop, eigene", 1);
        wg_text(x + 8, y + 78, "Dateien) bleibt sonst erhalten.", 1);
        wg_haekchen(x + 8, y + 100, "Profilordner mitloeschen", ben_loesch_profil, 1);
    }

    wg_knopf(x + 40,  y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Fortfahren", 0, 1);
    wg_knopf(x + 150, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void ben_loeschen_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        ben_schritt = BEN_LISTE;
        wm_mark_dirty();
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

    if (ben_loeschen_index >= 0 && ben_loeschen_index < ben_sys.konten_anzahl) {
        struct konto* kk = &ben_sys.konten[ben_loeschen_index];
        int la = (kk->art == KONTOART_ADMINISTRATOR && ben_admin_anzahl() == 1);
        if (wg_haekchen_getroffen(8, la ? 116 : 100, "Profilordner mitloeschen", rx, ry)) {
            ben_loesch_profil = !ben_loesch_profil;
            wm_mark_dirty();
            return;
        }
    }

    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        if (ben_loeschen_index >= 0 && ben_loeschen_index < ben_sys.konten_anzahl) {
            struct konto* k = &ben_sys.konten[ben_loeschen_index];
            int letzter_admin = (k->art == KONTOART_ADMINISTRATOR && ben_admin_anzahl() == 1);

            if (ben_loesch_profil) {
                char pp[96];
                ben_profil_pfad(k->name, pp, sizeof pp);
                if (vfs_exists(pp)) vfs_loeschen_baum(pp);
            }

            ben_konto_entfernen(ben_loeschen_index);
            if (letzter_admin) ben_sys.anmeldung_erforderlich = 0;

            konten_speichern(SYSTEM_DAT_PFAD, &ben_sys);
            ben_liste_aufbauen();
        }
        ben_schritt = BEN_LISTE;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(150, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        ben_schritt = BEN_LISTE;
        wm_mark_dirty();
        return;
    }
}

/* ─── Rechteanfrage-Callback ─── */

static void ben_rechte_bestaetigt(int bestaetigt) {
    if (!bestaetigt) {
        ben_pending = BEN_PENDING_NONE;
        return;
    }

    switch (ben_pending) {
        case BEN_PENDING_HINZUFUEGEN:
            programm_eingabe_open("Neues Konto", "Name:", "", ben_hinzufuegen_name, 0);
            break;

        case BEN_PENDING_AENDERN:
            ben_schritt = BEN_KONTOART;
            wm_mark_dirty();
            break;

        case BEN_PENDING_LOESCHEN:
            ben_loeschen_index = ben_liste.ausgewaehlt;
            ben_loesch_profil = 0;
            ben_schritt = BEN_LOESCHEN_BEST;
            wm_mark_dirty();
            break;

        case BEN_PENDING_ANMELDUNG_TOGGLE:
            ben_sys.anmeldung_erforderlich = !ben_sys.anmeldung_erforderlich;
            wm_mark_dirty();
            break;

        default:
            break;
    }

    ben_pending = BEN_PENDING_NONE;
}

/* ─── Hauptliste ─── */

/* ─── Herabstufen des letzten Administrators (wie beim Loeschen) ─── */

static void ben_herab_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    if (ben_liste.ausgewaehlt < 0 || ben_liste.ausgewaehlt >= ben_sys.konten_anzahl) return;
    struct konto* k = &ben_sys.konten[ben_liste.ausgewaehlt];
    wg_text(x + 8, y + 4,  "Letztes Administratorkonto", 0);
    wg_text(x + 8, y + 24, k->name, 1);
    wg_text(x + 8, y + 40, "ist das einzige Konto mit", 1);
    wg_text(x + 8, y + 56, "Administratorrechten.", 1);
    wg_text(x + 8, y + 78, "Win95OS schaltet die Anmeldung", 1);
    wg_text(x + 8, y + 94, "deshalb ab und startet kuenftig", 1);
    wg_text(x + 8, y + 110, "direkt in ein Standardkonto.", 1);
    wg_knopf(x + 40,  y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Fortfahren", 0, 1);
    wg_knopf(x + 150, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void ben_herab_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { ben_schritt = BEN_KONTOART; wm_mark_dirty(); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy; (void)cw;
    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        if (ben_liste.ausgewaehlt >= 0 && ben_liste.ausgewaehlt < ben_sys.konten_anzahl) {
            ben_sys.konten[ben_liste.ausgewaehlt].art = ben_herab_art;
            ben_sys.anmeldung_erforderlich = 0;
            konten_speichern(SYSTEM_DAT_PFAD, &ben_sys);
        }
        ben_schritt = BEN_KONTOART;
        wm_mark_dirty();
        return;
    }
    if (wg_knopf_getroffen(150, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        ben_schritt = BEN_KONTOART;
        wm_mark_dirty();
    }
}

static void ben_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (ben_schritt == BEN_KONTOART)  { ben_kontoart_paint(id, x, y, w, h);  return; }
    if (ben_schritt == BEN_LOESCHEN_BEST) { ben_loeschen_paint(id, x, y, w, h); return; }
    if (ben_schritt == BEN_HERABSTUFEN_BEST) { ben_herab_paint(id, x, y, w, h); return; }

    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text(x + 8, y + 4, "Konten", 0);
    wg_liste_zeichnen(&ben_liste, x + 8, y + 20, w - 16, 100);

    /* Buttons immer sichtbar — "nie blockieren, immer den Weg
     * anbieten" (Plan Abschnitt 6.3). Ein Klick als Nicht-
     * Administrator loest die Rechteanfrage aus (siehe ben_event),
     * statt die Buttons einfach zu verstecken. */
    wg_haekchen(x + 8, y + 126, "Anmeldung erforderlich", ben_sys.anmeldung_erforderlich, 1);

    wg_knopf(x + 8,   y + 148, 90, WG_KNOPF_H, "Hinzufuegen", 0, 1);
    wg_knopf(x + 106, y + 148, 90, WG_KNOPF_H, "Aendern", 0, ben_liste.ausgewaehlt >= 0);
    wg_knopf(x + 204, y + 148, 90, WG_KNOPF_H, "Loeschen", 0, ben_liste.ausgewaehlt >= 0);

    wg_knopf(x + 8, y + 176, 130, WG_KNOPF_H, "Mein Kennwort", 0, 1);
    wg_knopf(x + 146, y + 176, 130, WG_KNOPF_H, "Eigener Hinweis", 0, 1);

    if (ben_meldung[0]) wg_text(x + 8, y + h - 60, ben_meldung, 0);

    wg_knopf(x + 40,  y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + 150, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void ben_event(int id, int type, int p1, int p2) {
    if (ben_schritt == BEN_KONTOART)      { ben_kontoart_event(id, type, p1, p2);  return; }
    if (ben_schritt == BEN_LOESCHEN_BEST) { ben_loeschen_event(id, type, p1, p2); return; }
    if (ben_schritt == BEN_HERABSTUFEN_BEST) { ben_herab_event(id, type, p1, p2); return; }

    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        ben_win_id = -1;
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

    if (wg_liste_klick(&ben_liste, 8, 20, cw - 16, 100, rx, ry) >= 0) {
        ben_meldung = "";
        wm_mark_dirty();
        return;
    }

    if (wg_haekchen_getroffen(8, 126, "Anmeldung erforderlich", rx, ry)) {
        ben_pending = BEN_PENDING_ANMELDUNG_TOGGLE;
        rechteanfrage_pruefen(ben_rechte_bestaetigt);
        return;
    }

    if (wg_knopf_getroffen(8, 148, 90, WG_KNOPF_H, rx, ry)) {
        ben_pending = BEN_PENDING_HINZUFUEGEN;
        rechteanfrage_pruefen(ben_rechte_bestaetigt);
        return;
    }

    if (ben_liste.ausgewaehlt >= 0 &&
        wg_knopf_getroffen(106, 148, 90, WG_KNOPF_H, rx, ry)) {
        ben_pending = BEN_PENDING_AENDERN;
        rechteanfrage_pruefen(ben_rechte_bestaetigt);
        return;
    }

    if (ben_liste.ausgewaehlt >= 0 &&
        wg_knopf_getroffen(204, 148, 90, WG_KNOPF_H, rx, ry)) {
        ben_pending = BEN_PENDING_LOESCHEN;
        rechteanfrage_pruefen(ben_rechte_bestaetigt);
        return;
    }

    /* "Eigenes Kennwort aendern" braucht NIE eine Rechteanfrage —
     * das eigene Kennwort darf jede Kontoart jederzeit selbst
     * aendern (Plan Abschnitt 7.3: "Benutzer nur eigenes Kennwort
     * aendern" — das gilt ohne Umweg, nicht als Ausnahme, die erst
     * erlaubt werden muesste). */
    if (wg_knopf_getroffen(8, 176, 130, WG_KNOPF_H, rx, ry)) {
        const char* wer = konten_aktueller_benutzer();
        for (int i = 0; i < ben_sys.konten_anzahl; i++) {
            if (strcmp(ben_sys.konten[i].name, wer) == 0) {
                ben_kennwort_ziel_index = i;
                programm_eingabe_open("Kennwort aendern", "Neues Kennwort:", "",
                                      ben_kennwort_geaendert, 1);
                break;
            }
        }
        return;
    }

    /* Eigener Kennworthinweis: wie das eigene Kennwort fuer jede Kontoart ohne Rechteanfrage. */
    if (wg_knopf_getroffen(146, 176, 130, WG_KNOPF_H, rx, ry)) {
        const char* wer = konten_aktueller_benutzer();
        for (int i = 0; i < ben_sys.konten_anzahl; i++) {
            if (strcmp(ben_sys.konten[i].name, wer) == 0) {
                ben_ziel_konto = i;
                programm_eingabe_open("Kennworthinweis", "Hinweis (leer = keiner):",
                                      ben_sys.konten[i].hinweis, ben_hinweis_gesetzt, 0);
                break;
            }
        }
        return;
    }

    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        konten_speichern(SYSTEM_DAT_PFAD, &ben_sys);
        wm_destroy_window(id);
        ben_win_id = -1;
        return;
    }

    if (wg_knopf_getroffen(150, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        ben_win_id = -1;
        return;
    }
}

void programm_benutzer_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_BENUTZERVERW)) return;
    if (ben_win_id >= 0) {
        wm_focus_window(ben_win_id);
        return;
    }

    konten_laden(SYSTEM_DAT_PFAD, &ben_sys);
    ben_liste_aufbauen();
    ben_schritt = BEN_LISTE;
    ben_meldung = "";
    ben_pending = BEN_PENDING_NONE;

    ben_win_id = wm_create_window("Benutzer", 170, 60, BEN_W, BEN_H, 0);
    if (ben_win_id >= 0) {
        wm_set_paint_callback(ben_win_id, ben_paint);
        wm_set_event_callback(ben_win_id, ben_event);
    }
}

/* ═══════════════════════════════════════════
 * SOFTWARE (Phase 6, "sofort baubar"-Gruppe, Schritt 4 —
 * urspruenglich fuer Runde 1 vorgesehen, aber uebersehen)
 *
 * Siehe PHASE6_PLAN-3.md Abschnitt 7.6. Zwei Gruppen: eingebaute
 * Systemprogramme (nicht entfernbar) und ELF-Programme aus
 * \Programme\ (entfernbar). "Installieren" heisst hier: .ELF nach
 * C:\Programme\ kopieren — kein Installer, keine Registry.
 * ═══════════════════════════════════════════ */

#define SOFT_W 400   /* Dez 2026: breiter fuer den Knopf "Paketquelle..." */
#define SOFT_H 280
#define SOFT_MAX_ELF 16
#define SOFT_SYSTEM_ANZAHL 13
#define SOFT_GESAMT (SOFT_SYSTEM_ANZAHL + SOFT_MAX_ELF + 16 + PAKET_MAX)

struct software_eintrag {
    char name[64];
    int  ist_system;
    void (*starten)(void);
    char pfad[280];     /* nur bei ELF gefuellt */
    uint32_t groesse;
    int  ist_paket;     /* installiertes Programm aus C:\PROGRAMME(Ix64) oder dem Benutzerordner */
    int  bereich;       /* PAKET_BEREICH_* */
    char paket[32];     /* dessen Paketname */
    char version[16];
    char rechte[48];
};

static struct software_eintrag soft_eintraege[SOFT_GESAMT];
static char soft_zeilen_text[SOFT_GESAMT][48];
static const char* soft_zeilen[SOFT_GESAMT];
static int soft_anzahl = 0;
static struct wg_liste soft_liste;
static const char* soft_meldung = "";
static int soft_win_id = -1;
WM_ID_REG(soft_win_id)

void programm_terminal_open(void);
static void soft_liste_aufbauen(void) {
    soft_anzahl = 0;

    struct { const char* name; void (*fn)(void); } system_progs[SOFT_SYSTEM_ANZAHL] = {
        { "Editor",               programm_notepad_open },
        { "Rechner",              programm_calc_open },
        { "Explorer",             programm_explorer_open },
        { "Eingabeaufforderung",  programm_shell_open },
        { "Task-Manager",         programm_taskmgr_open },
        { "Paint",                programm_paint_open },
        { "Systempruefung",       programm_systempruefung_open },
        { "Update",               programm_update_open },
        { "Sicherung",            programm_sicherung_open },
        { "Ressourcenmonitor",    programm_ressourcenmonitor_open },
        { "ScanDisk",             programm_scandisk_open },
        { "Defragmentierung",     programm_defrag_open },
        { "Terminal",             programm_terminal_open },   /* Dez 2026: serielles Terminal (terminal.c) */
    };

    for (int i = 0; i < SOFT_SYSTEM_ANZAHL; i++) {
        struct software_eintrag* e = &soft_eintraege[soft_anzahl];
        int j = 0;
        while (system_progs[i].name[j] && j < 63) { e->name[j] = system_progs[i].name[j]; j++; }
        e->name[j] = 0;
        e->ist_system = 1;
        e->starten = system_progs[i].fn;
        e->pfad[0] = 0;
        e->groesse = 0;
        e->ist_paket = 0; e->paket[0] = 0; e->version[0] = 0; e->rechte[0] = 0;
        soft_anzahl++;
    }

    int dh = vfs_opendir("\\Programme");
    if (dh >= 0) {
        struct vfs_dirent eintrag;
        while (soft_anzahl < SOFT_SYSTEM_ANZAHL + SOFT_MAX_ELF &&
               vfs_readdir(dh, &eintrag) == 0) {
            if (eintrag.attributes & 0x10) continue;   /* Unterordner ueberspringen */

            struct software_eintrag* e = &soft_eintraege[soft_anzahl];
            int j = 0;
            while (eintrag.name[j] && j < 63) { e->name[j] = eintrag.name[j]; j++; }
            e->name[j] = 0;
            e->ist_system = 0;
            e->starten = 0;
            e->groesse = eintrag.size;
            e->ist_paket = 0; e->bereich = 0; e->paket[0] = 0; e->version[0] = 0; e->rechte[0] = 0;

            int p = 0;
            const char* praefix = "\\Programme\\";
            int k = 0; while (praefix[k]) e->pfad[p++] = praefix[k++];
            k = 0; while (eintrag.name[k] && p < 279) e->pfad[p++] = eintrag.name[k++];
            e->pfad[p] = 0;

            soft_anzahl++;
        }
        vfs_closedir(dh);
    }

    /* Portable Programme nur fuer den aktuellen Benutzer */
    {
        char ben[VFS_MAX_PATH];
        int dh3 = programm_portable_benutzerordner(ben, sizeof ben) ? vfs_opendir(ben) : -1;
        if (dh3 >= 0) {
            struct vfs_dirent eintrag; int n3 = 0;
            while (n3 < 16 && soft_anzahl < SOFT_GESAMT && vfs_readdir(dh3, &eintrag) == 0) {
                if (eintrag.attributes & 0x10) continue;
                struct software_eintrag* e = &soft_eintraege[soft_anzahl];
                int j = 0;
                while (eintrag.name[j] && j < 63) { e->name[j] = eintrag.name[j]; j++; }
                e->name[j] = 0;
                e->ist_system = 0; e->starten = 0; e->groesse = eintrag.size;
                e->ist_paket = 0; e->bereich = 1; e->paket[0] = 0; e->version[0] = 0; e->rechte[0] = 0;
                int p = 0;
                for (int k = 0; ben[k] && p < 270; k++) e->pfad[p++] = ben[k];
                e->pfad[p++] = '\\';
                for (int k = 0; eintrag.name[k] && p < 279; k++) e->pfad[p++] = eintrag.name[k];
                e->pfad[p] = 0;
                soft_anzahl++; n3++;
            }
            vfs_closedir(dh3);
        }
    }

    /* Installierte Programme (Pakete) — mit Marke gekennzeichnet */
    {
        static paket_prog pp[PAKET_MAX];
        int np = paket_programme(pp, PAKET_MAX);
        for (int i = 0; i < np && soft_anzahl < SOFT_GESAMT; i++) {
            struct software_eintrag* e = &soft_eintraege[soft_anzahl];
            int j = 0;
            const char* marke = pp[i].bereich ? PAKET_MARKE_B : PAKET_MARKE;
            int maxn = 26 - (int)strlen(marke);
            while (pp[i].titel[j] && j < maxn) { e->name[j] = pp[i].titel[j]; j++; }
            for (int q = 0; marke[q]; q++) e->name[j++] = marke[q];
            e->name[j] = 0;
            e->ist_system = 0; e->starten = 0; e->groesse = 0;
            e->ist_paket = 1; e->bereich = (int)pp[i].bereich;
            int q = 0; while (pp[i].paket[q] && q < 31) { e->paket[q] = pp[i].paket[q]; q++; } e->paket[q] = 0;
            q = 0; while (pp[i].version[q] && q < 15) { e->version[q] = pp[i].version[q]; q++; } e->version[q] = 0;
            q = 0; while (pp[i].rechte[q] && q < 47) { e->rechte[q] = pp[i].rechte[q]; q++; } e->rechte[q] = 0;
            q = 0; while (pp[i].pfad[q] && q < 279) { e->pfad[q] = pp[i].pfad[q]; q++; } e->pfad[q] = 0;
            soft_anzahl++;
        }
    }

    for (int i = 0; i < soft_anzahl; i++) {
        int pos = 0;
        int j = 0;
        while (soft_eintraege[i].name[j] && pos < 26) soft_zeilen_text[i][pos++] = soft_eintraege[i].name[j++];
        while (pos < 26) soft_zeilen_text[i][pos++] = ' ';
        const char* s = soft_eintraege[i].ist_system ? "System" : (soft_eintraege[i].ist_paket ? (soft_eintraege[i].bereich ? "Aktueller Benutzer" : "C:" PAKET_ORDNER) : (soft_eintraege[i].bereich ? "Programme(Be)" : "C:\\Programme"));
        int k = 0; while (s[k] && pos < 47) soft_zeilen_text[i][pos++] = s[k++];
        soft_zeilen_text[i][pos] = 0;
        soft_zeilen[i] = soft_zeilen_text[i];
    }

    wg_liste_init(&soft_liste, soft_zeilen, soft_anzahl);
}

static void soft_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 4, "Installierte Programme", 0);
    wg_liste_zeichnen(&soft_liste, x + 8, y + 20, w - 16, 130);

    int nur_system = (soft_liste.ausgewaehlt >= 0 && soft_liste.ausgewaehlt < soft_anzahl &&
                       soft_eintraege[soft_liste.ausgewaehlt].ist_system);

    wg_knopf(x + 8,   y + 156, 80, WG_KNOPF_H, "Starten",   0, soft_liste.ausgewaehlt >= 0);
    wg_knopf(x + 96,  y + 156, 90, WG_KNOPF_H, "Entfernen", 0, soft_liste.ausgewaehlt >= 0 && !nur_system);
    wg_knopf(x + 194, y + 156, 70, WG_KNOPF_H, "Info",      0, soft_liste.ausgewaehlt >= 0);
    wg_knopf(x + 272, y + 156, w - 280, WG_KNOPF_H, "Paketquelle...", 0, 1);   /* 95get mit Fenster (get95.c) */

    if (soft_meldung[0]) wg_text(x + 8, y + 186, soft_meldung, 0);

    char zeile[32];
    int pos = 0;
    pos = zahl_an(zeile, pos, (uint64_t)soft_anzahl, sizeof(zeile));
    pos = text_an(zeile, pos, " Programme", sizeof(zeile));
    wg_text(x + 8, y + h - 34, zeile, 1);

    wg_knopf(x + (w - 90) / 2, y + h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Schliessen", 0, 1);
}

static void soft_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        soft_win_id = -1;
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

    if (wg_liste_klick(&soft_liste, 8, 20, cw - 16, 130, rx, ry) >= 0) {
        soft_meldung = "";
        wm_mark_dirty();
        return;
    }
    if (wg_knopf_getroffen(272, 156, cw - 280, WG_KNOPF_H, rx, ry)) {
        extern void get95_fenster_oeffnen(void);
        get95_fenster_oeffnen();
        return;
    }

    if (soft_liste.ausgewaehlt >= 0 && soft_liste.ausgewaehlt < soft_anzahl) {
        struct software_eintrag* e = &soft_eintraege[soft_liste.ausgewaehlt];

        if (wg_knopf_getroffen(8, 156, 80, WG_KNOPF_H, rx, ry)) {
            if (e->ist_system) {
                if (e->starten && richtlinie_programm_erlaubt(e->name)) e->starten();
            } else {
                int ergebnis = programm_run_elf(e->pfad);
                if (ergebnis == ELF_ERR_ABGESICHERT) {
                    soft_meldung = "Nicht verfuegbar: Abgesicherter/Offline-Modus.";
                    wm_mark_dirty();
                } else if (ergebnis < 0) {
                    soft_meldung = "Start fehlgeschlagen.";
                    wm_mark_dirty();
                }
            }
            return;
        }

        if (e->ist_paket && wg_knopf_getroffen(96, 156, 90, WG_KNOPF_H, rx, ry)) {
            paket_entfernen_dialog_b(e->paket, e->bereich);
            return;
        }
        if (!e->ist_system && wg_knopf_getroffen(96, 156, 90, WG_KNOPF_H, rx, ry)) {
            if (vfs_delete(e->pfad) == 0) {
                soft_meldung = "Entfernt.";
                soft_liste_aufbauen();
            } else {
                soft_meldung = "Loeschen fehlgeschlagen.";
            }
            wm_mark_dirty();
            return;
        }

        if (wg_knopf_getroffen(194, 156, 70, WG_KNOPF_H, rx, ry)) {
            char z1[64], z2[64], z3[64];

            if (e->ist_paket) {
                char i1[64], i2[64], i3[64];
                int ip = text_an(i1, 0, "Installiertes Programm, Version ", sizeof(i1));
                text_an(i1, ip, e->version[0] ? e->version : "-", sizeof(i1));
                ip = text_an(i2, 0, "Rechte: ", sizeof(i2)); text_an(i2, ip, e->rechte[0] ? e->rechte : "keine", sizeof(i2));
                if (e->bereich) { ip = text_an(i3, 0, "Daten: C:\\BENUTZER\\", sizeof(i3)); ip = text_an(i3, ip, konten_aktueller_benutzer(), sizeof(i3)); ip = text_an(i3, ip, "\\" PAKET_DATEN_B "\\", sizeof(i3)); }
                else ip = text_an(i3, 0, "Daten: C:" PAKET_DATEN "\\", sizeof(i3));
                text_an(i3, ip, e->paket, sizeof(i3));
                programm_hinweis_open(e->name, i1, i2, i3);
                return;
            }
            if (e->ist_system) {
                z1[0] = 0;
                text_an(z1, 0, "Eingebautes Systemprogramm.", sizeof(z1));
                z2[0] = 0;
                z3[0] = 0;
                programm_hinweis_open(e->name, z1, "Kein eigener Pfad, keine", "eigene Groesse.");
            } else {
                /* ELF-Header direkt lesen — elf.h stellt die
                 * Struktur oeffentlich bereit, ein eigener "nur
                 * anschauen"-Aufruf in elf.c war nicht noetig. */
                int fd = vfs_open(e->pfad);
                if (fd < 0) {
                    programm_hinweis_open(e->name, "Datei nicht mehr auffindbar.", "", 0);
                } else {
                    struct elf64_header hdr;
                    int gelesen = vfs_read(fd, &hdr, sizeof(hdr));
                    uint64_t speicherbedarf = 0;

                    if (gelesen == (int)sizeof(hdr) && elf_validate(&hdr) == 0) {
                        for (int i = 0; i < hdr.e_phnum; i++) {
                            struct elf64_phdr ph;
                            vfs_seek(fd, (int32_t)(hdr.e_phoff + (uint64_t)i * sizeof(ph)), 0);
                            if (vfs_read(fd, &ph, sizeof(ph)) == (int)sizeof(ph) &&
                                ph.p_type == PT_LOAD) {
                                speicherbedarf += ph.p_memsz;
                            }
                        }

                        int pos = 0;
                        pos = text_an(z1, pos, "Groesse: ", sizeof(z1));
                        pos = zahl_an(z1, pos, e->groesse, sizeof(z1));
                        text_an(z1, pos, " Bytes", sizeof(z1));

                        pos = 0;
                        pos = text_an(z2, pos, "Segmente: ", sizeof(z2));
                        pos = zahl_an(z2, pos, hdr.e_phnum, sizeof(z2));
                        text_an(z2, pos, ", Speicherbedarf s.u.", sizeof(z2));

                        pos = 0;
                        pos = text_an(z3, pos, "Speicherbedarf: ", sizeof(z3));
                        zahl_an(z3, pos, speicherbedarf, sizeof(z3));

                        programm_hinweis_open(e->name, z1, z2, z3);
                    } else {
                        programm_hinweis_open(e->name, "Kein gueltiges ELF64.", "", 0);
                    }
                    vfs_close(fd);
                }
            }
            return;
        }
    }

    if (wg_knopf_getroffen((int32_t)(cw - 90) / 2, (int32_t)ch - 12 - WG_KNOPF_H,
                           90, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        soft_win_id = -1;
        return;
    }
}

/* Nach Installieren/Entfernen eines Pakets: offene Softwareliste neu aufbauen */
void programm_software_aktualisieren(void) {
    if (soft_win_id < 0) return;
    soft_liste_aufbauen();
    wm_mark_dirty();
}

void programm_software_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SOFTWARE)) return;
    if (soft_win_id >= 0) {
        wm_focus_window(soft_win_id);
        return;
    }

    soft_meldung = "";
    soft_liste_aufbauen();

    soft_win_id = wm_create_window("Software", 170, 60, SOFT_W, SOFT_H, 0);
    if (soft_win_id >= 0) {
        wm_set_paint_callback(soft_win_id, soft_paint);
        wm_set_event_callback(soft_win_id, soft_event);
    }
}

/* ═══════════════════════════════════════════
 * WARNSTUFEN-DIALOG (Phase 6, Runde 3, Schritt 13)
 *
 * EIN wiederverwendbares Fenster fuer alle sechs Stufen, siehe
 * PHASE6_PLAN-3.md Abschnitt 6.2. Unterschiede zwischen den Stufen
 * (Buttonbeschriftung, ob es das "Nicht mehr nachfragen"-Haekchen
 * gibt) werden rein ueber den stufe_index gesteuert, nicht durch
 * sechs getrennte Dialoge — die Widgets (wg_text/wg_haekchen/
 * wg_knopf) sind ohnehin schon da, es braucht nur EINE Zeichenlogik.
 *
 * Ist die betroffene Warnstufe abgeschaltet, wird der Callback
 * SOFORT mit "bestaetigt" aufgerufen, ganz ohne je ein Fenster zu
 * zeigen — der Aufrufer merkt vom Unterschied nichts.
 * ═══════════════════════════════════════════ */

#define WARN_W 340
#define WARN_H 220

static int warn_win_id = -1;
WM_ID_REG(warn_win_id)
static int warn_stufe = -1;   /* Index 0-5 = Stufe 1-6 */
static char warn_zeile1[80] = "";
static char warn_zeile2[80] = "";
static char warn_zeile3[80] = "";
static int warn_haekchen_wert = 0;
static void (*warn_callback)(int bestaetigt) = 0;

static void warn_abschliessen(int id, int bestaetigt) {
    /* "Nicht mehr nachfragen" nur bis Stufe 2 (Index 0/1) moeglich
     * — ab Stufe 3 nur ueber die Systemsteuerung, siehe Plan
     * Abschnitt 6.1 ("Ab Stufe 3 kein 'Nicht mehr nachfragen'"). */
    if (bestaetigt && warn_haekchen_wert && warn_stufe >= 0 && warn_stufe <= 1) {
        profil_warnstufen()->stufe[warn_stufe] = 0;
        const char* wer = konten_aktueller_benutzer();
        if (wer[0]) profil_speichern(wer);
    }

    void (*cb)(int) = warn_callback;
    wm_destroy_window(id);
    warn_win_id = -1;
    warn_callback = 0;

    if (cb) cb(bestaetigt);
}

static void warn_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    uint32_t ty = y + 8;
    if (warn_zeile1[0]) { wg_text(x + 8, ty, warn_zeile1, 0); ty += 16; }
    if (warn_zeile2[0]) { wg_text(x + 8, ty, warn_zeile2, 0); ty += 16; }
    if (warn_zeile3[0]) { wg_text(x + 8, ty, warn_zeile3, 0); ty += 16; }

    int hat_haekchen = (warn_stufe >= 0 && warn_stufe <= 1);
    if (hat_haekchen) {
        wg_haekchen(x + 8, ty + 12, "Nicht mehr nachfragen", warn_haekchen_wert, 1);
    }

    /* Stufe 1: Ja/Nein. Stufe 2: Ja/Abbrechen. Ab Stufe 3:
     * Fortfahren/Abbrechen — "man klickt nicht mehr reflexhaft"
     * (Plan Abschnitt 6.1). */
    const char* ok_text   = (warn_stufe <= 1) ? "Ja" : "Fortfahren";
    const char* nein_text = (warn_stufe == 0) ? "Nein" : "Abbrechen";

    wg_knopf(x + 50,  y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, ok_text, 0, 1);
    wg_knopf(x + 170, y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, nein_text, 0, 1);
}

static void warn_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        warn_abschliessen(id, 0);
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

    uint32_t zeilen = (warn_zeile1[0] ? 1 : 0) + (warn_zeile2[0] ? 1 : 0) + (warn_zeile3[0] ? 1 : 0);
    uint32_t haekchen_y = 8 + zeilen * 16 + 12;

    if (warn_stufe >= 0 && warn_stufe <= 1 &&
        wg_haekchen_getroffen(8, haekchen_y, "Nicht mehr nachfragen", rx, ry)) {
        warn_haekchen_wert = !warn_haekchen_wert;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(50, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        warn_abschliessen(id, 1);
        return;
    }
    if (wg_knopf_getroffen(170, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        warn_abschliessen(id, 0);
        return;
    }
}

void warnung_pruefen(int stufe_index, const char* titel,
                     const char* zeile1, const char* zeile2, const char* zeile3,
                     void (*callback)(int bestaetigt)) {
    struct warnstufen* w = profil_warnstufen();

    if (stufe_index < 0 || stufe_index >= WARNSTUFEN_ANZAHL || !w->stufe[stufe_index]) {
        /* Abgeschaltet (oder ungueltiger Index) -> sofort durch,
         * kein Fenster. */
        if (callback) callback(1);
        return;
    }

    if (warn_win_id >= 0) {
        wm_destroy_window(warn_win_id);
        warn_win_id = -1;
    }

    warn_stufe = stufe_index;
    text_an(warn_zeile1, 0, zeile1 ? zeile1 : "", sizeof(warn_zeile1));
    text_an(warn_zeile2, 0, zeile2 ? zeile2 : "", sizeof(warn_zeile2));
    text_an(warn_zeile3, 0, zeile3 ? zeile3 : "", sizeof(warn_zeile3));
    warn_haekchen_wert = 0;
    warn_callback = callback;

    warn_win_id = wm_create_window(titel ? titel : "Warnung", 160, 90, WARN_W, WARN_H, 0);
    if (warn_win_id >= 0) {
        wm_set_paint_callback(warn_win_id, warn_paint);
        wm_set_event_callback(warn_win_id, warn_event);
        systemklang_abspielen_async(SYSTEMKLANG_WARNUNG);
    } else {
        /* Fenster liess sich nicht erstellen — nicht stillschweigend
         * haengen lassen, lieber durchlassen. */
        warn_callback = 0;
        if (callback) callback(1);
    }
}

/* ═══════════════════════════════════════════
 * RECHTEANFRAGE (Phase 6, Runde 3, Schritt 13, Abschnitt 6.3)
 *
 * "Wenn ein Konto eine Aktion ausloest, fuer die es keine Rechte
 * hat: nie blockieren, immer den Weg anbieten." Ist der aktuell
 * angemeldete Benutzer selbst Administrator, wird sofort
 * durchgelassen — kein Dialog. Sonst: Administrator auswaehlen,
 * Kennwort eingeben. Kein Versuchszaehler, keine Sperre (wie beim
 * Login).
 * ═══════════════════════════════════════════ */

#define RECHT_W 300
#define RECHT_H 270

static int recht_win_id = -1;
WM_ID_REG(recht_win_id)
static struct systemdaten recht_sys;
static const char* recht_admin_namen[KONTEN_MAX];
static int recht_admin_indices[KONTEN_MAX];
static int recht_admin_anzahl = 0;
static struct wg_liste recht_liste;
static struct wg_textfeld recht_feld;
static const char* recht_meldung = "";
static void (*recht_callback)(int bestaetigt) = 0;

static void recht_abschliessen(int id, int bestaetigt) {
    void (*cb)(int) = recht_callback;
    wm_destroy_window(id);
    recht_win_id = -1;
    recht_callback = 0;
    if (cb) cb(bestaetigt);
}

static void recht_versuchen(int id) {
    if (recht_liste.ausgewaehlt < 0 || recht_liste.ausgewaehlt >= recht_admin_anzahl) {
        recht_meldung = "Bitte einen Administrator auswaehlen.";
        wm_mark_dirty();
        return;
    }

    int echter_index = recht_admin_indices[recht_liste.ausgewaehlt];
    struct konto* k = &recht_sys.konten[echter_index];
    const char* eingabe = recht_feld.laenge ? recht_feld.text : "";

    if (konten_kennwort_pruefen(k, eingabe)) {
        recht_abschliessen(id, 1);
        return;
    }

    recht_meldung = "Falsches Kennwort.";
    wg_textfeld_init(&recht_feld, "");
    recht_feld.aktiv = 1;
    recht_feld.maskiert = 1;
    wm_mark_dirty();
}

static void recht_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 4, "Administratorrechte erforderlich", 0);
    wg_text(x + 8, y + 20, "Diese Aktion ist fuer Ihr Konto nicht", 1);
    wg_text(x + 8, y + 34, "freigegeben.", 1);

    wg_text(x + 8, y + 54, "Administrator:", 0);
    wg_liste_zeichnen(&recht_liste, x + 8, y + 70, w - 16, 60);

    wg_text(x + 8, y + 138, "Kennwort:", 0);
    wg_textfeld_zeichnen(&recht_feld, x + 8, y + 154, w - 16);

    if (recht_meldung[0]) wg_text(x + 8, y + 180, recht_meldung, 0);

    wg_knopf(x + 40,  y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Fortfahren", 0, 1);
    wg_knopf(x + 160, y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void recht_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        recht_abschliessen(id, 0);
        return;
    }

    if (type == WM_EVENT_KEY) {
        int r = wg_textfeld_taste(&recht_feld, (char)p1);
        if (r == 2) {
            recht_versuchen(id);
        } else if (r == 1) {
            recht_meldung = "";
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

    if (wg_liste_klick(&recht_liste, 8, 70, cw - 16, 60, rx, ry) >= 0) {
        wm_mark_dirty();
        return;
    }

    if (wg_textfeld_getroffen(8, 154, cw - 16, rx, ry)) {
        recht_feld.aktiv = 1;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        recht_versuchen(id);
        return;
    }

    if (wg_knopf_getroffen(160, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        recht_abschliessen(id, 0);
        return;
    }
}

void rechteanfrage_pruefen(void (*callback)(int bestaetigt)) {
    struct systemdaten sys;
    konten_laden(SYSTEM_DAT_PFAD, &sys);

    const char* wer = konten_aktueller_benutzer();
    for (int i = 0; i < sys.konten_anzahl; i++) {
        if (strcmp(sys.konten[i].name, wer) == 0 &&
            sys.konten[i].art == KONTOART_ADMINISTRATOR) {
            /* Schon Administrator — sofort durch, kein Dialog. */
            if (callback) callback(1);
            return;
        }
    }

    recht_sys = sys;
    recht_admin_anzahl = 0;
    for (int i = 0; i < recht_sys.konten_anzahl; i++) {
        if (recht_sys.konten[i].art == KONTOART_ADMINISTRATOR) {
            recht_admin_indices[recht_admin_anzahl] = i;
            recht_admin_namen[recht_admin_anzahl] = recht_sys.konten[i].name;
            recht_admin_anzahl++;
        }
    }

    if (recht_admin_anzahl == 0) {
        /* Sollte durch das Benutzer-Applet (Sonderfall "letztes
         * Administratorkonto") gar nicht erst vorkommen — aber
         * lieber durchlassen als ohne jeden Administrator
         * unwiderruflich haengenzubleiben. */
        if (callback) callback(1);
        return;
    }

    wg_liste_init(&recht_liste, recht_admin_namen, recht_admin_anzahl);
    recht_liste.ausgewaehlt = 0;
    wg_textfeld_init(&recht_feld, "");
    recht_feld.aktiv = 1;
    recht_feld.maskiert = 1;
    recht_meldung = "";
    recht_callback = callback;

    recht_win_id = wm_create_window("Administratorrechte erforderlich",
                                    170, 80, RECHT_W, RECHT_H, 0);
    if (recht_win_id >= 0) {
        wm_set_paint_callback(recht_win_id, recht_paint);
        wm_set_event_callback(recht_win_id, recht_event);
    } else {
        recht_callback = 0;
        if (callback) callback(0);
    }
}

/* Bounded-Copy-Hilfsbaustein fuer Adressbuch UND Kalender (beide
 * kopieren Textfeld-Inhalt (128 Byte, siehe wg_textfeld) in kuerzere
 * Struktur-Felder — strcpy() waere hier unsicher, da das Ziel oft
 * kleiner als die Quelle ist). */
static void feld_text_kopieren(char* dest, int dest_max, const char* src) {
    int i = 0;
    while (src[i] && i < dest_max - 1) { dest[i] = src[i]; i++; }
    dest[i] = 0;
}

/* ═══════════════════════════════════════════
 * ADRESSBUCH (Phase 9.5, Produktivitaet)
 *
 * Einfache Kontaktliste: Name, Adresse, Telefon, E-Mail — auch ohne
 * funktionierendes E-Mail-Programm sinnvoll als reines Datenfeld
 * (genau wie beim echten Windows 95, das ebenfalls schon vor jeder
 * Internet-Anbindung ein Adressbuch mitbrachte). Eigene Datei pro
 * Benutzer unter C:\BENUTZER\<Name>\KONTAKTE.DAT, analog zu den
 * bestehenden Profildateien (DESKTOP.DAT usw.) — aber im eigenen
 * Format statt SCHLUESSEL=WERT: eine beliebige Anzahl gleichartiger
 * Datensaetze passt nicht gut in das Ein-Wert-pro-Schluessel-Schema
 * von config.c (CONFIG_MAX_ZEILEN=96 waere bei mehr als ein paar
 * Dutzend Kontakten schnell ausgeschoepft). Stattdessen: eine Zeile
 * pro Kontakt, Felder mit '|' getrennt ("Name|Adresse|Telefon|Email").
 * Bewusste, dokumentierte Einschraenkung: Felder duerfen selbst kein
 * '|' und keinen Zeilenumbruch enthalten (bei Namen/Adressen/
 * Telefonnummern/E-Mails in der Praxis nicht zu erwarten) — wird
 * nicht gesondert abgefangen.
 * ═══════════════════════════════════════════ */

#define ADRESSBUCH_MAX_KONTAKTE 64
#define ADRESSBUCH_PUFFER 8192
#define ADRESSBUCH_W 360
#define ADRESSBUCH_H 300

struct kontakt {
    char name[48];
    char adresse[96];
    char telefon[32];
    char email[64];
};

static struct kontakt adressbuch_kontakte[ADRESSBUCH_MAX_KONTAKTE];
static int adressbuch_anzahl = 0;

static int adressbuch_win_id = -1;
WM_ID_REG(adressbuch_win_id)
enum adressbuch_schritt { AB_LISTE, AB_BEARBEITEN, AB_LOESCHEN_BEST };
static enum adressbuch_schritt adressbuch_schritt = AB_LISTE;

static struct wg_liste adressbuch_liste;
static char adressbuch_zeilen_text[ADRESSBUCH_MAX_KONTAKTE][64];
static const char* adressbuch_zeilen[ADRESSBUCH_MAX_KONTAKTE];
/* Listenindex (nach Suchfilter) -> echter Index in adressbuch_kontakte */
static int adressbuch_gefiltert_index[ADRESSBUCH_MAX_KONTAKTE];

static struct wg_textfeld adressbuch_suchfeld;
static const char* adressbuch_meldung = "";

enum adressbuch_feld { AB_FELD_NAME = 0, AB_FELD_ADRESSE, AB_FELD_TELEFON, AB_FELD_EMAIL, AB_FELD_ANZAHL };
static struct wg_textfeld adressbuch_felder[AB_FELD_ANZAHL];
static int adressbuch_bearbeiten_index = -1;   /* -1 = neuer Kontakt */
static int adressbuch_loeschen_index = -1;

static void adressbuch_datei_pfad(char* out, int out_max) {
    const char* wer = konten_aktueller_benutzer();
    char ordner[260];
    profil_ordner_pfad(wer, ordner, sizeof(ordner));

    int pos = 0, i = 0;
    while (ordner[i] && pos < out_max - 1) out[pos++] = ordner[i++];
    const char* datei = "KONTAKTE.DAT";
    i = 0;
    while (datei[i] && pos < out_max - 1) out[pos++] = datei[i++];
    out[pos] = 0;
}

static void adressbuch_sortieren(void) {
    /* Einfache Bubble-Sort — bei bis zu ADRESSBUCH_MAX_KONTAKTE
     * Eintraegen voellig ausreichend, kein Grund fuer etwas
     * Schnelleres. */
    for (int i = 0; i < adressbuch_anzahl - 1; i++) {
        for (int j = 0; j < adressbuch_anzahl - 1 - i; j++) {
            if (strcmp(adressbuch_kontakte[j].name, adressbuch_kontakte[j + 1].name) > 0) {
                struct kontakt tmp = adressbuch_kontakte[j];
                adressbuch_kontakte[j] = adressbuch_kontakte[j + 1];
                adressbuch_kontakte[j + 1] = tmp;
            }
        }
    }
}

static int adressbuch_laden(void) {
    char pfad[280];
    adressbuch_datei_pfad(pfad, sizeof(pfad));

    adressbuch_anzahl = 0;
    if (!vfs_exists(pfad)) return 0;   /* erstes Mal — leeres Adressbuch, kein Fehler */

    int fd = vfs_open(pfad);
    if (fd < 0) return -1;

    static char puffer[ADRESSBUCH_PUFFER];
    int gelesen = vfs_read(fd, puffer, ADRESSBUCH_PUFFER - 1);
    vfs_close(fd);
    if (gelesen < 0) return -1;
    puffer[gelesen] = 0;

    int i = 0;
    while (i < gelesen && adressbuch_anzahl < ADRESSBUCH_MAX_KONTAKTE) {
        int start = i;
        while (i < gelesen && puffer[i] != '\n') i++;
        int ende = i;
        if (i < gelesen) i++;   /* '\n' selbst ueberspringen */
        if (ende == start) continue;   /* leere Zeile ueberspringen */

        struct kontakt* k = &adressbuch_kontakte[adressbuch_anzahl];
        memset(k, 0, sizeof(*k));

        char* felder[4] = { k->name, k->adresse, k->telefon, k->email };
        int feld_max[4] = { (int)sizeof(k->name), (int)sizeof(k->adresse),
                            (int)sizeof(k->telefon), (int)sizeof(k->email) };
        int feld_idx = 0, feld_pos = 0;

        for (int p = start; p < ende && feld_idx < 4; p++) {
            char c = puffer[p];
            if (c == '|') {
                felder[feld_idx][feld_pos] = 0;
                feld_idx++;
                feld_pos = 0;
            } else if (feld_pos < feld_max[feld_idx] - 1) {
                felder[feld_idx][feld_pos++] = c;
            }
        }
        if (feld_idx < 4) felder[feld_idx][feld_pos] = 0;

        adressbuch_anzahl++;
    }
    return 0;
}

static int adressbuch_speichern(void) {
    char pfad[280];
    adressbuch_datei_pfad(pfad, sizeof(pfad));

    static char puffer[ADRESSBUCH_PUFFER];
    int pos = 0;
    for (int i = 0; i < adressbuch_anzahl; i++) {
        struct kontakt* k = &adressbuch_kontakte[i];
        pos = text_an(puffer, pos, k->name, ADRESSBUCH_PUFFER);
        pos = text_an(puffer, pos, "|", ADRESSBUCH_PUFFER);
        pos = text_an(puffer, pos, k->adresse, ADRESSBUCH_PUFFER);
        pos = text_an(puffer, pos, "|", ADRESSBUCH_PUFFER);
        pos = text_an(puffer, pos, k->telefon, ADRESSBUCH_PUFFER);
        pos = text_an(puffer, pos, "|", ADRESSBUCH_PUFFER);
        pos = text_an(puffer, pos, k->email, ADRESSBUCH_PUFFER);
        pos = text_an(puffer, pos, "\n", ADRESSBUCH_PUFFER);
    }

    if (vfs_exists(pfad)) vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return -1;
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int geschrieben = vfs_write(fd, puffer, pos);
    vfs_close(fd);
    return (geschrieben == pos) ? 0 : -1;
}

/* Baut die sichtbare (gefilterte) Liste aus adressbuch_kontakte auf —
 * bei leerem Suchfeld sind das alle Kontakte. Case-sensitiv, bewusst
 * einfach gehalten (kein Gross-/Kleinschreibungs-Hilfsbaustein im
 * Projekt vorhanden). */
static void adressbuch_liste_aufbauen(void) {
    int gefiltert_anzahl = 0;
    const char* suche = adressbuch_suchfeld.text;

    for (int i = 0; i < adressbuch_anzahl; i++) {
        struct kontakt* k = &adressbuch_kontakte[i];
        int treffer = (suche[0] == 0) ||
                      strstr(k->name, suche) || strstr(k->adresse, suche) ||
                      strstr(k->telefon, suche) || strstr(k->email, suche);
        if (!treffer) continue;

        int idx = gefiltert_anzahl;
        int pos = 0;
        pos = text_an(adressbuch_zeilen_text[idx], pos, k->name, 64);
        if (k->telefon[0]) {
            pos = text_an(adressbuch_zeilen_text[idx], pos, "  (", 64);
            pos = text_an(adressbuch_zeilen_text[idx], pos, k->telefon, 64);
            (void)pos;
            text_an(adressbuch_zeilen_text[idx], pos, ")", 64);
        }
        adressbuch_zeilen[idx] = adressbuch_zeilen_text[idx];
        adressbuch_gefiltert_index[idx] = i;
        gefiltert_anzahl++;
    }

    wg_liste_init(&adressbuch_liste, adressbuch_zeilen, gefiltert_anzahl);
}

/* ─── Bearbeiten (Neu/Aendern) ─── */

static void adressbuch_bearbeiten_start(int index) {
    adressbuch_bearbeiten_index = index;
    if (index >= 0) {
        struct kontakt* k = &adressbuch_kontakte[index];
        wg_textfeld_init(&adressbuch_felder[AB_FELD_NAME], k->name);
        wg_textfeld_init(&adressbuch_felder[AB_FELD_ADRESSE], k->adresse);
        wg_textfeld_init(&adressbuch_felder[AB_FELD_TELEFON], k->telefon);
        wg_textfeld_init(&adressbuch_felder[AB_FELD_EMAIL], k->email);
    } else {
        for (int i = 0; i < AB_FELD_ANZAHL; i++) wg_textfeld_init(&adressbuch_felder[i], "");
    }
    for (int i = 0; i < AB_FELD_ANZAHL; i++) adressbuch_felder[i].aktiv = 0;
    adressbuch_felder[AB_FELD_NAME].aktiv = 1;
    adressbuch_meldung = "";
    adressbuch_schritt = AB_BEARBEITEN;
    wm_mark_dirty();
}

static void adressbuch_bearbeiten_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 4, adressbuch_bearbeiten_index >= 0 ? "Kontakt bearbeiten" : "Neuer Kontakt", 0);

    wg_text(x + 8, y + 24, "Name:", 0);
    wg_textfeld_zeichnen(&adressbuch_felder[AB_FELD_NAME], x + 8, y + 38, w - 16);
    wg_text(x + 8, y + 62, "Adresse:", 0);
    wg_textfeld_zeichnen(&adressbuch_felder[AB_FELD_ADRESSE], x + 8, y + 76, w - 16);
    wg_text(x + 8, y + 100, "Telefon:", 0);
    wg_textfeld_zeichnen(&adressbuch_felder[AB_FELD_TELEFON], x + 8, y + 114, w - 16);
    wg_text(x + 8, y + 138, "E-Mail:", 0);
    wg_textfeld_zeichnen(&adressbuch_felder[AB_FELD_EMAIL], x + 8, y + 152, w - 16);

    if (adressbuch_meldung[0]) wg_text(x + 8, y + 180, adressbuch_meldung, 0);

    wg_knopf(x + 8,   y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Speichern", 0, 1);
    wg_knopf(x + 106, y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void adressbuch_speichern_klick(void) {
    if (adressbuch_felder[AB_FELD_NAME].text[0] == 0) {
        adressbuch_meldung = "Bitte einen Namen eingeben.";
        wm_mark_dirty();
        return;
    }

    struct kontakt* k;
    if (adressbuch_bearbeiten_index >= 0) {
        k = &adressbuch_kontakte[adressbuch_bearbeiten_index];
    } else {
        if (adressbuch_anzahl >= ADRESSBUCH_MAX_KONTAKTE) {
            adressbuch_meldung = "Adressbuch ist voll.";
            wm_mark_dirty();
            return;
        }
        k = &adressbuch_kontakte[adressbuch_anzahl++];
    }

    feld_text_kopieren(k->name, sizeof(k->name), adressbuch_felder[AB_FELD_NAME].text);
    feld_text_kopieren(k->adresse, sizeof(k->adresse), adressbuch_felder[AB_FELD_ADRESSE].text);
    feld_text_kopieren(k->telefon, sizeof(k->telefon), adressbuch_felder[AB_FELD_TELEFON].text);
    feld_text_kopieren(k->email, sizeof(k->email), adressbuch_felder[AB_FELD_EMAIL].text);

    adressbuch_sortieren();
    if (adressbuch_speichern() != 0) {
        adressbuch_meldung = "Konnte nicht gespeichert werden.";
        wm_mark_dirty();
        return;
    }

    adressbuch_liste_aufbauen();
    adressbuch_schritt = AB_LISTE;
    wm_mark_dirty();
}

static void adressbuch_bearbeiten_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        adressbuch_schritt = AB_LISTE;
        wm_mark_dirty();
        return;
    }

    if (type == WM_EVENT_KEY) {
        for (int i = 0; i < AB_FELD_ANZAHL; i++) {
            if (adressbuch_felder[i].aktiv) {
                wg_textfeld_taste(&adressbuch_felder[i], (char)p1);
                break;
            }
        }
        wm_mark_dirty();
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

    static const int32_t ab_feld_y[AB_FELD_ANZAHL] = { 38, 76, 114, 152 };
    for (int i = 0; i < AB_FELD_ANZAHL; i++) {
        if (wg_textfeld_getroffen(8, ab_feld_y[i], (int32_t)cw - 16, rx, ry)) {
            for (int j = 0; j < AB_FELD_ANZAHL; j++) adressbuch_felder[j].aktiv = (i == j);
            wm_mark_dirty();
            return;
        }
    }

    if (wg_knopf_getroffen(8, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        adressbuch_speichern_klick();
        return;
    }
    if (wg_knopf_getroffen(106, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        adressbuch_schritt = AB_LISTE;
        wm_mark_dirty();
        return;
    }
}

/* ─── Loeschen-Bestaetigung ─── */

static void adressbuch_kontakt_entfernen(int index) {
    for (int i = index; i < adressbuch_anzahl - 1; i++) adressbuch_kontakte[i] = adressbuch_kontakte[i + 1];
    adressbuch_anzahl--;
}

static void adressbuch_loeschen_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    if (adressbuch_loeschen_index < 0 || adressbuch_loeschen_index >= adressbuch_anzahl) return;
    struct kontakt* k = &adressbuch_kontakte[adressbuch_loeschen_index];

    wg_text(x + 8, y + 4, "Kontakt loeschen", 0);
    wg_text(x + 8, y + 24, k->name, 1);
    wg_text(x + 8, y + 40, "wird geloescht.", 1);

    wg_knopf(x + 40,  y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Fortfahren", 0, 1);
    wg_knopf(x + 150, y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void adressbuch_loeschen_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        adressbuch_schritt = AB_LISTE;
        wm_mark_dirty();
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

    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        if (adressbuch_loeschen_index >= 0 && adressbuch_loeschen_index < adressbuch_anzahl) {
            adressbuch_kontakt_entfernen(adressbuch_loeschen_index);
            adressbuch_speichern();
            adressbuch_liste_aufbauen();
        }
        adressbuch_schritt = AB_LISTE;
        wm_mark_dirty();
        return;
    }
    if (wg_knopf_getroffen(150, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        adressbuch_schritt = AB_LISTE;
        wm_mark_dirty();
        return;
    }
}

/* ─── Hauptliste ─── */

static void adressbuch_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (adressbuch_schritt == AB_BEARBEITEN) { adressbuch_bearbeiten_paint(id, x, y, w, h); return; }
    if (adressbuch_schritt == AB_LOESCHEN_BEST) { adressbuch_loeschen_paint(id, x, y, w, h); return; }

    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text(x + 8, y + 4, "Suchen:", 0);
    wg_textfeld_zeichnen(&adressbuch_suchfeld, x + 8, y + 18, w - 16);

    wg_liste_zeichnen(&adressbuch_liste, x + 8, y + 46, w - 16, 130);

    int ausgewaehlt = adressbuch_liste.ausgewaehlt >= 0;
    wg_knopf(x + 8,   y + 204, 80, WG_KNOPF_H, "Neu", 0, 1);
    wg_knopf(x + 96,  y + 204, 90, WG_KNOPF_H, "Bearbeiten", 0, ausgewaehlt);
    wg_knopf(x + 194, y + 204, 90, WG_KNOPF_H, "Loeschen", 0, ausgewaehlt);

    char zeile[32];
    int pos = 0;
    pos = zahl_an(zeile, pos, (uint64_t)adressbuch_anzahl, sizeof(zeile));
    text_an(zeile, pos, " Kontakte", sizeof(zeile));
    wg_text(x + 8, y + 180, zeile, 1);

    if (adressbuch_meldung[0]) wg_text(x + 100, y + 180, adressbuch_meldung, 0);

    wg_knopf(x + (int32_t)(w - 90) / 2, y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Schliessen", 0, 1);
}

static void adressbuch_event(int id, int type, int p1, int p2) {
    if (adressbuch_schritt == AB_BEARBEITEN) { adressbuch_bearbeiten_event(id, type, p1, p2); return; }
    if (adressbuch_schritt == AB_LOESCHEN_BEST) { adressbuch_loeschen_event(id, type, p1, p2); return; }

    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        adressbuch_win_id = -1;
        return;
    }

    if (type == WM_EVENT_KEY) {
        int r = wg_textfeld_taste(&adressbuch_suchfeld, (char)p1);
        if (r == 1) adressbuch_liste_aufbauen();
        wm_mark_dirty();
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

    if (wg_textfeld_getroffen(8, 18, (int32_t)cw - 16, rx, ry)) {
        adressbuch_suchfeld.aktiv = 1;
        wm_mark_dirty();
        return;
    }

    if (wg_liste_klick(&adressbuch_liste, 8, 46, cw - 16, 130, rx, ry) >= 0) {
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(8, 204, 80, WG_KNOPF_H, rx, ry)) {
        adressbuch_bearbeiten_start(-1);
        return;
    }

    if (adressbuch_liste.ausgewaehlt >= 0 &&
        wg_knopf_getroffen(96, 204, 90, WG_KNOPF_H, rx, ry)) {
        int echter_index = adressbuch_gefiltert_index[adressbuch_liste.ausgewaehlt];
        adressbuch_bearbeiten_start(echter_index);
        return;
    }

    if (adressbuch_liste.ausgewaehlt >= 0 &&
        wg_knopf_getroffen(194, 204, 90, WG_KNOPF_H, rx, ry)) {
        adressbuch_loeschen_index = adressbuch_gefiltert_index[adressbuch_liste.ausgewaehlt];
        adressbuch_schritt = AB_LOESCHEN_BEST;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen((int32_t)(cw - 90) / 2, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        adressbuch_win_id = -1;
        return;
    }
}

void programm_adressbuch_open(void) {
    if (adressbuch_win_id >= 0) {
        wm_focus_window(adressbuch_win_id);
        return;
    }

    const char* wer = konten_aktueller_benutzer();
    if (!wer[0]) {
        programm_hinweis_open("Adressbuch",
            "Es ist niemand angemeldet.",
            "Das Adressbuch ist erst mit einem",
            "Benutzerkonto verfuegbar.");
        return;
    }

    adressbuch_laden();
    wg_textfeld_init(&adressbuch_suchfeld, "");
    adressbuch_suchfeld.aktiv = 0;
    adressbuch_liste_aufbauen();
    adressbuch_schritt = AB_LISTE;
    adressbuch_meldung = "";

    adressbuch_win_id = wm_create_window("Adressbuch", 160, 80, ADRESSBUCH_W, ADRESSBUCH_H, 0);
    if (adressbuch_win_id >= 0) {
        wm_set_paint_callback(adressbuch_win_id, adressbuch_paint);
        wm_set_event_callback(adressbuch_win_id, adressbuch_event);
    }
}

/* ═══════════════════════════════════════════
 * KALENDER (Phase 9.5, Produktivitaet)
 *
 * Monatsansicht mit Terminen (Titel, Uhrzeit, optionale Notiz),
 * basierend auf der RTC (rtc.h). Pro Benutzer gespeichert, gleiches
 * Ordnerschema wie das Adressbuch: C:\BENUTZER\<Name>\TERMINE.DAT,
 * eine Zeile pro Termin ("JJJJ-MM-TT|HH:MM|Titel|Notiz"), Uhrzeit
 * darf leer bleiben (= ganztaegig). Gleiche bewusste Einschraenkung
 * wie beim Adressbuch: Felder duerfen kein '|'/keinen Zeilenumbruch
 * enthalten.
 *
 * "Der Nutzer hat das letzte Wort — immer": der Start-Hinweis bei
 * anstehenden Terminen ist ein einzelner Textzeile in der
 * Monatsansicht selbst, KEIN Popup-Fenster, das erst weggeklickt
 * werden muesste — informieren, nicht bevormunden.
 * ═══════════════════════════════════════════ */

#define TERMIN_MAX 200
#define KALENDER_PUFFER 16384
#define KALENDER_W 400
#define KALENDER_H 340

#define KAL_SPALTEN  7
#define KAL_ZELLE_W  52
#define KAL_ZELLE_H  26
#define KAL_GRID_X   8
#define KAL_GRID_Y   48
#define KAL_KOPF_H   16

struct termin {
    int  jahr, monat, tag;
    char uhrzeit[6];   /* "HH:MM" oder leer = ganztaegig */
    char titel[48];
    char notiz[96];
};

static struct termin kalender_termine[TERMIN_MAX];
static int kalender_termine_anzahl = 0;

static int kalender_win_id = -1;
WM_ID_REG(kalender_win_id)
enum kalender_schritt { KAL_MONAT, KAL_TAG, KAL_BEARBEITEN, KAL_LOESCHEN_BEST };
static enum kalender_schritt kalender_schritt = KAL_MONAT;

static int kalender_jahr, kalender_monat;              /* aktuell angezeigter Monat */
static int kalender_heute_jahr, kalender_heute_monat, kalender_heute_tag;
static int kalender_tag_ausgewaehlt = 0;                /* 1..31, nur in KAL_TAG/KAL_BEARBEITEN gueltig */

static int kalender_tag_termine_index[TERMIN_MAX];      /* Indizes der Termine des ausgewaehlten Tages */
static int kalender_tag_termine_anzahl = 0;
static struct wg_liste kalender_tag_liste;
static char kalender_tag_zeilen_text[TERMIN_MAX][48];
static const char* kalender_tag_zeilen[TERMIN_MAX];

static struct wg_textfeld kalender_feld_uhrzeit, kalender_feld_titel, kalender_feld_notiz;
static int kalender_bearbeiten_index = -1;
static int kalender_loeschen_index = -1;
static const char* kalender_meldung = "";
static char kalender_start_hinweis[64] = "";

static const char* const kal_monatsnamen[12] = {
    "Januar", "Februar", "Maerz", "April", "Mai", "Juni",
    "Juli", "August", "September", "Oktober", "November", "Dezember"
};

static int kal_schaltjahr(int jahr) {
    return (jahr % 4 == 0 && jahr % 100 != 0) || (jahr % 400 == 0);
}

static int kal_tage_im_monat(int jahr, int monat) {
    static const int tage[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (monat == 2 && kal_schaltjahr(jahr)) return 29;
    return tage[monat - 1];
}

/* Sakamoto-Algorithmus. Rueckgabe: 0 = Sonntag ... 6 = Samstag. */
static int kal_wochentag(int jahr, int monat, int tag) {
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (monat < 3) jahr -= 1;
    return (jahr + jahr / 4 - jahr / 100 + jahr / 400 + t[monat - 1] + tag) % 7;
}

/* Wie kal_wochentag(), aber Montag-first (0 = Montag ... 6 = Sonntag)
 * — im deutschsprachigen Raum ueblicher Wochenbeginn. */
static int kal_wochentag_mo_first(int jahr, int monat, int tag) {
    return (kal_wochentag(jahr, monat, tag) + 6) % 7;
}

static int kal_ziffer2_an(char* buf, int pos, int wert, int max) {
    if (pos < max - 1) buf[pos++] = (char)('0' + (wert / 10) % 10);
    if (pos < max - 1) buf[pos++] = (char)('0' + wert % 10);
    buf[pos] = 0;
    return pos;
}

static int kal_ziffer4_an(char* buf, int pos, int wert, int max) {
    if (pos < max - 1) buf[pos++] = (char)('0' + (wert / 1000) % 10);
    if (pos < max - 1) buf[pos++] = (char)('0' + (wert / 100) % 10);
    if (pos < max - 1) buf[pos++] = (char)('0' + (wert / 10) % 10);
    if (pos < max - 1) buf[pos++] = (char)('0' + wert % 10);
    buf[pos] = 0;
    return pos;
}

static void kalender_datei_pfad(char* out, int out_max) {
    const char* wer = konten_aktueller_benutzer();
    char ordner[260];
    profil_ordner_pfad(wer, ordner, sizeof(ordner));

    int pos = 0, i = 0;
    while (ordner[i] && pos < out_max - 1) out[pos++] = ordner[i++];
    const char* datei = "TERMINE.DAT";
    i = 0;
    while (datei[i] && pos < out_max - 1) out[pos++] = datei[i++];
    out[pos] = 0;
}

static int kalender_laden(void) {
    char pfad[280];
    kalender_datei_pfad(pfad, sizeof(pfad));

    kalender_termine_anzahl = 0;
    if (!vfs_exists(pfad)) return 0;

    int fd = vfs_open(pfad);
    if (fd < 0) return -1;

    static char puffer[KALENDER_PUFFER];
    int gelesen = vfs_read(fd, puffer, KALENDER_PUFFER - 1);
    vfs_close(fd);
    if (gelesen < 0) return -1;
    puffer[gelesen] = 0;

    int i = 0;
    while (i < gelesen && kalender_termine_anzahl < TERMIN_MAX) {
        int start = i;
        while (i < gelesen && puffer[i] != '\n') i++;
        int ende = i;
        if (i < gelesen) i++;
        if (ende - start < 10) continue;   /* zu kurz fuer "JJJJ-MM-TT", ueberspringen */

        struct termin* t = &kalender_termine[kalender_termine_anzahl];
        memset(t, 0, sizeof(*t));

        const char* z = &puffer[start];
        t->jahr  = (z[0] - '0') * 1000 + (z[1] - '0') * 100 + (z[2] - '0') * 10 + (z[3] - '0');
        t->monat = (z[5] - '0') * 10 + (z[6] - '0');
        t->tag   = (z[8] - '0') * 10 + (z[9] - '0');

        int p = start + 10;
        if (p < ende && puffer[p] == '|') p++;

        char* felder[3] = { t->uhrzeit, t->titel, t->notiz };
        int feld_max[3] = { (int)sizeof(t->uhrzeit), (int)sizeof(t->titel), (int)sizeof(t->notiz) };
        int feld_idx = 0, feld_pos = 0;
        for (; p < ende && feld_idx < 3; p++) {
            char c = puffer[p];
            if (c == '|') {
                felder[feld_idx][feld_pos] = 0;
                feld_idx++;
                feld_pos = 0;
            } else if (feld_pos < feld_max[feld_idx] - 1) {
                felder[feld_idx][feld_pos++] = c;
            }
        }
        if (feld_idx < 3) felder[feld_idx][feld_pos] = 0;

        kalender_termine_anzahl++;
    }
    return 0;
}

static int kalender_speichern(void) {
    char pfad[280];
    kalender_datei_pfad(pfad, sizeof(pfad));

    static char puffer[KALENDER_PUFFER];
    int pos = 0;
    for (int i = 0; i < kalender_termine_anzahl; i++) {
        struct termin* t = &kalender_termine[i];
        pos = kal_ziffer4_an(puffer, pos, t->jahr, KALENDER_PUFFER);
        pos = text_an(puffer, pos, "-", KALENDER_PUFFER);
        pos = kal_ziffer2_an(puffer, pos, t->monat, KALENDER_PUFFER);
        pos = text_an(puffer, pos, "-", KALENDER_PUFFER);
        pos = kal_ziffer2_an(puffer, pos, t->tag, KALENDER_PUFFER);
        pos = text_an(puffer, pos, "|", KALENDER_PUFFER);
        pos = text_an(puffer, pos, t->uhrzeit, KALENDER_PUFFER);
        pos = text_an(puffer, pos, "|", KALENDER_PUFFER);
        pos = text_an(puffer, pos, t->titel, KALENDER_PUFFER);
        pos = text_an(puffer, pos, "|", KALENDER_PUFFER);
        pos = text_an(puffer, pos, t->notiz, KALENDER_PUFFER);
        pos = text_an(puffer, pos, "\n", KALENDER_PUFFER);
    }

    if (vfs_exists(pfad)) vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return -1;
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int geschrieben = vfs_write(fd, puffer, pos);
    vfs_close(fd);
    return (geschrieben == pos) ? 0 : -1;
}

static int kalender_tag_hat_termin(int jahr, int monat, int tag) {
    for (int i = 0; i < kalender_termine_anzahl; i++) {
        struct termin* t = &kalender_termine[i];
        if (t->jahr == jahr && t->monat == monat && t->tag == tag) return 1;
    }
    return 0;
}

static void kalender_start_hinweis_pruefen(void) {
    int n = 0;
    for (int i = 0; i < kalender_termine_anzahl; i++) {
        struct termin* t = &kalender_termine[i];
        if (t->jahr == kalender_heute_jahr && t->monat == kalender_heute_monat &&
            t->tag == kalender_heute_tag) n++;
    }
    if (n == 0) { kalender_start_hinweis[0] = 0; return; }
    int pos = 0;
    pos = zahl_an(kalender_start_hinweis, pos, (uint64_t)n, sizeof(kalender_start_hinweis));
    text_an(kalender_start_hinweis, pos, n == 1 ? " Termin heute." : " Termine heute.",
           sizeof(kalender_start_hinweis));
}

static void kalender_tag_liste_aufbauen(void) {
    kalender_tag_termine_anzahl = 0;
    for (int i = 0; i < kalender_termine_anzahl; i++) {
        struct termin* t = &kalender_termine[i];
        if (t->jahr == kalender_jahr && t->monat == kalender_monat && t->tag == kalender_tag_ausgewaehlt) {
            kalender_tag_termine_index[kalender_tag_termine_anzahl++] = i;
        }
    }

    /* Nach Uhrzeit sortieren (Bubble-Sort, an einem Tag sind nur
     * wenige Termine zu erwarten) — eine leere Uhrzeit ("ganztaegig")
     * sortiert durch den Zeichenvergleich automatisch an den Anfang. */
    for (int a = 0; a < kalender_tag_termine_anzahl - 1; a++) {
        for (int b = 0; b < kalender_tag_termine_anzahl - 1 - a; b++) {
            struct termin* t1 = &kalender_termine[kalender_tag_termine_index[b]];
            struct termin* t2 = &kalender_termine[kalender_tag_termine_index[b + 1]];
            if (strcmp(t1->uhrzeit, t2->uhrzeit) > 0) {
                int tmp = kalender_tag_termine_index[b];
                kalender_tag_termine_index[b] = kalender_tag_termine_index[b + 1];
                kalender_tag_termine_index[b + 1] = tmp;
            }
        }
    }

    for (int i = 0; i < kalender_tag_termine_anzahl; i++) {
        struct termin* t = &kalender_termine[kalender_tag_termine_index[i]];
        int pos = 0;
        if (t->uhrzeit[0]) {
            pos = text_an(kalender_tag_zeilen_text[i], pos, t->uhrzeit, 48);
            pos = text_an(kalender_tag_zeilen_text[i], pos, "  ", 48);
        } else {
            pos = text_an(kalender_tag_zeilen_text[i], pos, "Ganztaegig  ", 48);
        }
        text_an(kalender_tag_zeilen_text[i], pos, t->titel, 48);
        kalender_tag_zeilen[i] = kalender_tag_zeilen_text[i];
    }
    wg_liste_init(&kalender_tag_liste, kalender_tag_zeilen, kalender_tag_termine_anzahl);
}

/* ─── Loeschen-Bestaetigung ─── */

static void kalender_termin_entfernen(int index) {
    for (int i = index; i < kalender_termine_anzahl - 1; i++) kalender_termine[i] = kalender_termine[i + 1];
    kalender_termine_anzahl--;
}

static void kalender_loeschen_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    if (kalender_loeschen_index < 0 || kalender_loeschen_index >= kalender_termine_anzahl) return;
    struct termin* t = &kalender_termine[kalender_loeschen_index];

    wg_text(x + 8, y + 4, "Termin loeschen", 0);
    wg_text(x + 8, y + 24, t->titel, 1);
    wg_text(x + 8, y + 40, "wird geloescht.", 1);

    wg_knopf(x + 40,  y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Fortfahren", 0, 1);
    wg_knopf(x + 150, y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void kalender_loeschen_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        kalender_schritt = KAL_TAG;
        wm_mark_dirty();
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

    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        if (kalender_loeschen_index >= 0 && kalender_loeschen_index < kalender_termine_anzahl) {
            kalender_termin_entfernen(kalender_loeschen_index);
            kalender_speichern();
            kalender_tag_liste_aufbauen();
        }
        kalender_schritt = KAL_TAG;
        wm_mark_dirty();
        return;
    }
    if (wg_knopf_getroffen(150, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        kalender_schritt = KAL_TAG;
        wm_mark_dirty();
        return;
    }
}

/* ─── Bearbeiten (Neu/Aendern) ─── */

static int kalender_uhrzeit_gueltig(const char* s) {
    if (s[0] == 0) return 1;   /* leer = ganztaegig, gueltig */
    int len = 0;
    while (s[len]) len++;
    if (len != 5) return 0;
    if (s[0] < '0' || s[0] > '9') return 0;
    if (s[1] < '0' || s[1] > '9') return 0;
    if (s[2] != ':') return 0;
    if (s[3] < '0' || s[3] > '5') return 0;
    if (s[4] < '0' || s[4] > '9') return 0;
    int stunden = (s[0] - '0') * 10 + (s[1] - '0');
    return (stunden <= 23);
}

static void kalender_bearbeiten_start(int index) {
    kalender_bearbeiten_index = index;
    if (index >= 0) {
        struct termin* t = &kalender_termine[index];
        wg_textfeld_init(&kalender_feld_uhrzeit, t->uhrzeit);
        wg_textfeld_init(&kalender_feld_titel, t->titel);
        wg_textfeld_init(&kalender_feld_notiz, t->notiz);
    } else {
        wg_textfeld_init(&kalender_feld_uhrzeit, "");
        wg_textfeld_init(&kalender_feld_titel, "");
        wg_textfeld_init(&kalender_feld_notiz, "");
    }
    kalender_feld_uhrzeit.aktiv = 0;
    kalender_feld_titel.aktiv = 1;
    kalender_feld_notiz.aktiv = 0;
    kalender_meldung = "";
    kalender_schritt = KAL_BEARBEITEN;
    wm_mark_dirty();
}

static void kalender_bearbeiten_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 4, kalender_bearbeiten_index >= 0 ? "Termin bearbeiten" : "Neuer Termin", 0);

    char taginfo[32];
    int pos = 0;
    pos = zahl_an(taginfo, pos, (uint64_t)kalender_tag_ausgewaehlt, sizeof(taginfo));
    pos = text_an(taginfo, pos, ". ", sizeof(taginfo));
    text_an(taginfo, pos, kal_monatsnamen[kalender_monat - 1], sizeof(taginfo));
    wg_text(x + 8, y + 20, taginfo, 1);

    wg_text(x + 8, y + 42, "Uhrzeit (HH:MM, leer = ganztaegig):", 0);
    wg_textfeld_zeichnen(&kalender_feld_uhrzeit, x + 8, y + 56, 80);

    wg_text(x + 8, y + 82, "Titel:", 0);
    wg_textfeld_zeichnen(&kalender_feld_titel, x + 8, y + 96, w - 16);

    wg_text(x + 8, y + 120, "Notiz (optional):", 0);
    wg_textfeld_zeichnen(&kalender_feld_notiz, x + 8, y + 134, w - 16);

    if (kalender_meldung[0]) wg_text(x + 8, y + 160, kalender_meldung, 0);

    wg_knopf(x + 8,   y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Speichern", 0, 1);
    wg_knopf(x + 106, y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void kalender_speichern_klick(void) {
    if (kalender_feld_titel.text[0] == 0) {
        kalender_meldung = "Bitte einen Titel eingeben.";
        wm_mark_dirty();
        return;
    }
    if (!kalender_uhrzeit_gueltig(kalender_feld_uhrzeit.text)) {
        kalender_meldung = "Uhrzeit muss HH:MM sein oder leer bleiben.";
        wm_mark_dirty();
        return;
    }

    struct termin* t;
    if (kalender_bearbeiten_index >= 0) {
        t = &kalender_termine[kalender_bearbeiten_index];
    } else {
        if (kalender_termine_anzahl >= TERMIN_MAX) {
            kalender_meldung = "Kalender ist voll.";
            wm_mark_dirty();
            return;
        }
        t = &kalender_termine[kalender_termine_anzahl++];
        t->jahr = kalender_jahr;
        t->monat = kalender_monat;
        t->tag = kalender_tag_ausgewaehlt;
    }

    feld_text_kopieren(t->uhrzeit, sizeof(t->uhrzeit), kalender_feld_uhrzeit.text);
    feld_text_kopieren(t->titel, sizeof(t->titel), kalender_feld_titel.text);
    feld_text_kopieren(t->notiz, sizeof(t->notiz), kalender_feld_notiz.text);

    if (kalender_speichern() != 0) {
        kalender_meldung = "Konnte nicht gespeichert werden.";
        wm_mark_dirty();
        return;
    }

    kalender_tag_liste_aufbauen();
    kalender_start_hinweis_pruefen();
    kalender_schritt = KAL_TAG;
    wm_mark_dirty();
}

static void kalender_bearbeiten_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        kalender_schritt = KAL_TAG;
        wm_mark_dirty();
        return;
    }
    if (type == WM_EVENT_KEY) {
        if (kalender_feld_uhrzeit.aktiv) wg_textfeld_taste(&kalender_feld_uhrzeit, (char)p1);
        else if (kalender_feld_titel.aktiv) wg_textfeld_taste(&kalender_feld_titel, (char)p1);
        else if (kalender_feld_notiz.aktiv) wg_textfeld_taste(&kalender_feld_notiz, (char)p1);
        wm_mark_dirty();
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

    if (wg_textfeld_getroffen(8, 56, 80, rx, ry)) {
        kalender_feld_uhrzeit.aktiv = 1; kalender_feld_titel.aktiv = 0; kalender_feld_notiz.aktiv = 0;
        wm_mark_dirty();
        return;
    }
    if (wg_textfeld_getroffen(8, 96, (int32_t)cw - 16, rx, ry)) {
        kalender_feld_uhrzeit.aktiv = 0; kalender_feld_titel.aktiv = 1; kalender_feld_notiz.aktiv = 0;
        wm_mark_dirty();
        return;
    }
    if (wg_textfeld_getroffen(8, 134, (int32_t)cw - 16, rx, ry)) {
        kalender_feld_uhrzeit.aktiv = 0; kalender_feld_titel.aktiv = 0; kalender_feld_notiz.aktiv = 1;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(8, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        kalender_speichern_klick();
        return;
    }
    if (wg_knopf_getroffen(106, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        kalender_schritt = KAL_TAG;
        wm_mark_dirty();
        return;
    }
}

/* ─── Tagesansicht ─── */

static void kalender_tag_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    char titel[40];
    int pos = 0;
    pos = zahl_an(titel, pos, (uint64_t)kalender_tag_ausgewaehlt, sizeof(titel));
    pos = text_an(titel, pos, ". ", sizeof(titel));
    pos = text_an(titel, pos, kal_monatsnamen[kalender_monat - 1], sizeof(titel));
    pos = text_an(titel, pos, " ", sizeof(titel));
    kal_ziffer4_an(titel, pos, kalender_jahr, sizeof(titel));
    wg_text(x + 8, y + 4, titel, 0);

    wg_liste_zeichnen(&kalender_tag_liste, x + 8, y + 24, w - 16, 150);

    int ausgewaehlt = kalender_tag_liste.ausgewaehlt >= 0;
    wg_knopf(x + 8,   y + 180, 80, WG_KNOPF_H, "Neu", 0, 1);
    wg_knopf(x + 96,  y + 180, 90, WG_KNOPF_H, "Bearbeiten", 0, ausgewaehlt);
    wg_knopf(x + 194, y + 180, 90, WG_KNOPF_H, "Loeschen", 0, ausgewaehlt);

    if (kalender_meldung[0]) wg_text(x + 8, y + 210, kalender_meldung, 0);

    wg_knopf(x + 8, y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Zurueck", 0, 1);
}

static void kalender_tag_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        kalender_schritt = KAL_MONAT;
        wm_mark_dirty();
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

    if (wg_liste_klick(&kalender_tag_liste, 8, 24, cw - 16, 150, rx, ry) >= 0) {
        kalender_meldung = "";
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(8, 180, 80, WG_KNOPF_H, rx, ry)) {
        kalender_bearbeiten_start(-1);
        return;
    }

    if (kalender_tag_liste.ausgewaehlt >= 0 &&
        wg_knopf_getroffen(96, 180, 90, WG_KNOPF_H, rx, ry)) {
        int echter_index = kalender_tag_termine_index[kalender_tag_liste.ausgewaehlt];
        kalender_bearbeiten_start(echter_index);
        return;
    }

    if (kalender_tag_liste.ausgewaehlt >= 0 &&
        wg_knopf_getroffen(194, 180, 90, WG_KNOPF_H, rx, ry)) {
        kalender_loeschen_index = kalender_tag_termine_index[kalender_tag_liste.ausgewaehlt];
        kalender_schritt = KAL_LOESCHEN_BEST;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(8, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        kalender_schritt = KAL_MONAT;
        wm_mark_dirty();
        return;
    }
}

/* ─── Monatsansicht ─── */

static void kalender_monat_umschalten(int delta) {
    kalender_monat += delta;
    if (kalender_monat < 1) { kalender_monat = 12; kalender_jahr--; }
    if (kalender_monat > 12) { kalender_monat = 1; kalender_jahr++; }
    wm_mark_dirty();
}

static void kalender_monat_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_knopf(x + 8, y + 4, 24, 20, "<", 0, 1);
    wg_knopf(x + 36, y + 4, 60, 20, "Heute", 0, 1);
    wg_knopf(x + (int32_t)w - 32, y + 4, 24, 20, ">", 0, 1);

    char titel[32];
    int pos = 0;
    pos = text_an(titel, pos, kal_monatsnamen[kalender_monat - 1], sizeof(titel));
    pos = text_an(titel, pos, " ", sizeof(titel));
    kal_ziffer4_an(titel, pos, kalender_jahr, sizeof(titel));
    wg_text(x + 104, y + 8, titel, 0);

    if (kalender_start_hinweis[0]) wg_text(x + 8, y + 28, kalender_start_hinweis, 1);

    static const char* const wtag_namen[7] = { "Mo", "Di", "Mi", "Do", "Fr", "Sa", "So" };
    for (int c = 0; c < KAL_SPALTEN; c++) {
        wg_text(x + KAL_GRID_X + c * KAL_ZELLE_W + 16, y + KAL_GRID_Y, wtag_namen[c], 1);
    }

    int erster = kal_wochentag_mo_first(kalender_jahr, kalender_monat, 1);
    int tage = kal_tage_im_monat(kalender_jahr, kalender_monat);

    for (int tag = 1; tag <= tage; tag++) {
        int index = erster + tag - 1;
        int row = index / KAL_SPALTEN;
        int col = index % KAL_SPALTEN;
        int32_t zx = x + KAL_GRID_X + col * KAL_ZELLE_W;
        int32_t zy = y + KAL_GRID_Y + KAL_KOPF_H + row * KAL_ZELLE_H;

        int ist_heute = (kalender_jahr == kalender_heute_jahr &&
                         kalender_monat == kalender_heute_monat &&
                         tag == kalender_heute_tag);

        if (ist_heute) {
            /* Rahmen statt Vollfarbe — wg_text kennt keine weisse
             * Variante fuer farbigen Untergrund, ein dunkler
             * Vollton-Hintergrund wuerde die schwarze Ziffer
             * unleserlich machen. Ein Rahmen markiert "heute"
             * trotzdem klar. */
            fb_fill_rect(zx + 1, zy + 1, KAL_ZELLE_W - 2, 2, WG_AUSWAHL);
            fb_fill_rect(zx + 1, zy + KAL_ZELLE_H - 3, KAL_ZELLE_W - 2, 2, WG_AUSWAHL);
            fb_fill_rect(zx + 1, zy + 1, 2, KAL_ZELLE_H - 2, WG_AUSWAHL);
            fb_fill_rect(zx + KAL_ZELLE_W - 3, zy + 1, 2, KAL_ZELLE_H - 2, WG_AUSWAHL);
        }

        char tagtext[8];
        int tp = 0;
        zahl_an(tagtext, tp, (uint64_t)tag, sizeof(tagtext));
        wg_text(zx + 6, zy + 4, tagtext, 0);

        if (kalender_tag_hat_termin(kalender_jahr, kalender_monat, tag)) {
            fb_fill_rect(zx + KAL_ZELLE_W - 12, zy + KAL_ZELLE_H - 10, 6, 6, 0x00CC0000);
        }
    }

    wg_knopf(x + (int32_t)w - 98, y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Schliessen", 0, 1);
}

static void kalender_monat_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        kalender_win_id = -1;
        return;
    }
    if (type != WM_EVENT_CLICK) return;

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox;
    int32_t ry = p2 - oy;
    int32_t cx0, cy0; uint32_t cw, ch;
    wm_get_client_rect(id, &cx0, &cy0, &cw, &ch);
    (void)cx0; (void)cy0;

    if (wg_knopf_getroffen(8, 4, 24, 20, rx, ry)) { kalender_monat_umschalten(-1); return; }
    if (wg_knopf_getroffen(36, 4, 60, 20, rx, ry)) {
        kalender_jahr = kalender_heute_jahr;
        kalender_monat = kalender_heute_monat;
        wm_mark_dirty();
        return;
    }
    if (wg_knopf_getroffen((int32_t)cw - 32, 4, 24, 20, rx, ry)) { kalender_monat_umschalten(1); return; }

    if (wg_knopf_getroffen((int32_t)cw - 98, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        kalender_win_id = -1;
        return;
    }

    if (ry >= KAL_GRID_Y + KAL_KOPF_H) {
        int col = (rx - KAL_GRID_X) / KAL_ZELLE_W;
        int row = (ry - KAL_GRID_Y - KAL_KOPF_H) / KAL_ZELLE_H;
        if (col >= 0 && col < KAL_SPALTEN && row >= 0) {
            int erster = kal_wochentag_mo_first(kalender_jahr, kalender_monat, 1);
            int tag = row * KAL_SPALTEN + col - erster + 1;
            int tage = kal_tage_im_monat(kalender_jahr, kalender_monat);
            if (tag >= 1 && tag <= tage) {
                kalender_tag_ausgewaehlt = tag;
                kalender_tag_liste_aufbauen();
                kalender_schritt = KAL_TAG;
                wm_mark_dirty();
            }
        }
    }
}

/* ─── Dispatcher ─── */

static void kalender_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    switch (kalender_schritt) {
        case KAL_TAG:          kalender_tag_paint(id, x, y, w, h); return;
        case KAL_BEARBEITEN:   kalender_bearbeiten_paint(id, x, y, w, h); return;
        case KAL_LOESCHEN_BEST:kalender_loeschen_paint(id, x, y, w, h); return;
        case KAL_MONAT:
        default:               kalender_monat_paint(id, x, y, w, h); return;
    }
}

static void kalender_event(int id, int type, int p1, int p2) {
    switch (kalender_schritt) {
        case KAL_TAG:          kalender_tag_event(id, type, p1, p2); return;
        case KAL_BEARBEITEN:   kalender_bearbeiten_event(id, type, p1, p2); return;
        case KAL_LOESCHEN_BEST:kalender_loeschen_event(id, type, p1, p2); return;
        case KAL_MONAT:
        default:               kalender_monat_event(id, type, p1, p2); return;
    }
}

void programm_kalender_open(void) {
    if (kalender_win_id >= 0) {
        wm_focus_window(kalender_win_id);
        return;
    }

    const char* wer = konten_aktueller_benutzer();
    if (!wer[0]) {
        programm_hinweis_open("Kalender",
            "Es ist niemand angemeldet.",
            "Der Kalender ist erst mit einem",
            "Benutzerkonto verfuegbar.");
        return;
    }

    struct rtc_time jetzt;
    rtc_read(&jetzt);
    kalender_heute_jahr = jetzt.year;
    kalender_heute_monat = jetzt.month;
    kalender_heute_tag = jetzt.day;
    kalender_jahr = kalender_heute_jahr;
    kalender_monat = kalender_heute_monat;
    kalender_tag_ausgewaehlt = 0;

    kalender_laden();
    kalender_start_hinweis_pruefen();
    kalender_schritt = KAL_MONAT;

    kalender_win_id = wm_create_window("Kalender", 140, 60, KALENDER_W, KALENDER_H, 0);
    if (kalender_win_id >= 0) {
        wm_set_paint_callback(kalender_win_id, kalender_paint);
        wm_set_event_callback(kalender_win_id, kalender_event);
    }
}

/* ═══════════════════════════════════════════
 * WORDPAD (Phase 9.5, Abschnitt "Produktivitaet")
 * ═══════════════════════════════════════════
 *
 * Aehnlich aufgebaut wie Notepad (eingebautes Programm, Klartext-
 * Puffer, Anhaengen/Backspace am Ende ohne Cursor-Bewegung oder
 * Textauswahl in der Mitte des Texts — siehe Notepad-Kommentar bei
 * notepad_event weiter oben), aber mit echter Formatierung: Fett,
 * Kursiv und einer zweiten Schriftgroesse ("Gross") je Zeichen, sowie
 * Absatz-Ausrichtung (Links/Zentriert/Rechts).
 *
 * WICHTIGE, EHRLICHE EINSCHRAENKUNG (siehe auch PHASE9_5_STATUS.md):
 * Das Projekt hat nur einen einzigen echten Bitmap-Zeichensatz
 * (8x16, font.c) plus jetzt eine zweite, eigens gerasterte Groesse
 * (16x24, font_gross.c). Fett und Kursiv sind KEINE eigenen
 * Schriftschnitte, sondern aus der Normal-Bitmap synthetisiert
 * (Dilation fuer Fett, Zeilenweise-Verschiebung fuer Kursiv) — genau
 * die Technik, die auch echte Schriftsysteme unter "Faux Bold" /
 * "Oblique" verwenden, wenn ein Schriftschnitt fehlt. Der Nutzer hat
 * das ausdruecklich so entschieden (echte Bitmap-Technik statt reinem
 * Hochskalieren), siehe Projektverlauf.
 *
 * Formatierung wirkt — wie bei Notepad das Fehlen einer Cursor-
 * Bewegung — nur auf neu getippten Text ab der aktuellen Schreib-
 * position, nicht rueckwirkend auf bereits Getipptes. Um Getipptes
 * anders zu formatieren, muss es geloescht und neu getippt werden.
 * Genauso wirkt Ausrichtung auf den Absatz, in dem gerade getippt
 * wird (kann aber jederzeit waehrend des Tippens umgeschaltet werden).
 */

#define WORDPAD_BUF_SIZE      4096
#define WORDPAD_MAX_ABSAETZE  200
#define WORDPAD_PUFFER        8192
#define WORDPAD_W  480
#define WORDPAD_H  380
#define WP_LEISTE_H 26

#define WP_ATTR_FETT   0x01
#define WP_ATTR_KURSIV 0x02
#define WP_ATTR_GROSS  0x04

enum wp_ausrichtung { WP_LINKS = 0, WP_ZENTRIERT = 1, WP_RECHTS = 2 };

enum wordpad_pend_t { WP_PENDING_NONE, WP_PENDING_NEU, WP_PENDING_OEFFNEN,
                       WP_PENDING_SCHLIESSEN };

#define WP_FENSTER_MAX 4
struct wp_z {
    char    text[WORDPAD_BUF_SIZE];
    uint8_t attrib[WORDPAD_BUF_SIZE];
    int     len;
    uint8_t absatz_ausrichtung[WORDPAD_MAX_ABSAETZE];
    /* Absatz, in dem gerade getippt wird (0-basiert) */
    int     aktueller_absatz;
    int     win_id;
    char    pfad[260];
    int     geaendert;
    /* Werkzeugleisten-Zustand: gilt fuer das naechste getippte Zeichen. */
    int     akt_fett, akt_kursiv, akt_gross;
    enum wordpad_pend_t pending;
    int     cur, anker, wunsch;          /* Schreibmarke, Markierungsanker, gemerkte Spalte */
    int32_t ax, ay; int avail_w;         /* Textbereich beim letzten Zeichnen (fuer die Maus) */
    int oben, gesamt, rows, sb_zieh;     /* erster sichtbarer Absatz, Absaetze insgesamt, sichtbare Zeilen, Schieber gegriffen (Versatz+1) */
    int links, breit, sbh_zieh;          /* waagerecht: erster sichtbarer Pixel, breiteste Zeile in Pixeln, Schieber gegriffen (Versatz+1) */
};
static struct wp_z wp_slots[WP_FENSTER_MAX] = {
    { .win_id = -1 }, { .win_id = -1 }, { .win_id = -1 }, { .win_id = -1 } };
static struct wp_z* wp = &wp_slots[0];
static struct wp_z* wp_frage_z = 0;     /* fuer wen die Abfrage offen ist */
static struct wp_z* wp_dialog_z = 0;    /* fuer wen Oeffnen/Speichern offen ist */
#define wordpad_text                 (wp->text)
#define wordpad_attrib               (wp->attrib)
#define wordpad_len                  (wp->len)
#define wordpad_absatz_ausrichtung   (wp->absatz_ausrichtung)
#define wordpad_aktueller_absatz     (wp->aktueller_absatz)
#define wordpad_win_id               (wp->win_id)
#define wordpad_pfad                 (wp->pfad)
#define wordpad_geaendert            (wp->geaendert)
#define wordpad_akt_fett             (wp->akt_fett)
#define wordpad_akt_kursiv           (wp->akt_kursiv)
#define wordpad_akt_gross            (wp->akt_gross)
#define wordpad_pending              (wp->pending)
static void wp_waehle(int id) {
    for (int i = 0; i < WP_FENSTER_MAX; i++) if (wp_slots[i].win_id == id) { wp = &wp_slots[i]; return; }
}

static void wordpad_schliessen_pruefen(void);
static void wordpad_oeffnen(void);
static void wordpad_speichern(void);

/* ─── Schrift-Rendering mit Fett/Kursiv/Gross ───
 *
 * Einheitlicher Zeilen-Puffer fuer beide Schriftgroessen: bis zu
 * FONT_GROSS_HEIGHT (24) Zeilen a 16 Bit, Bit (breite-1) = linkestes
 * Pixel. Fuer die Normal-Schrift (8 breit, 16 hoch) bleiben die
 * ueberzaehligen Bits/Zeilen schlicht ungenutzt (0). */

static void wp_glyph_laden(char c, int gross, uint16_t* zeilen,
                           int* breite, int* hoehe) {
    if (gross) {
        const uint16_t* g = font_gross_get_glyph(c);
        for (int i = 0; i < FONT_GROSS_HEIGHT; i++) zeilen[i] = g[i];
        *breite = FONT_GROSS_WIDTH;
        *hoehe = FONT_GROSS_HEIGHT;
    } else {
        const uint8_t* g = font_get_glyph(c);
        for (int i = 0; i < FONT_HEIGHT; i++) zeilen[i] = (uint16_t)g[i];
        for (int i = FONT_HEIGHT; i < FONT_GROSS_HEIGHT; i++) zeilen[i] = 0;
        *breite = FONT_WIDTH;
        *hoehe = FONT_HEIGHT;
    }
}

/* "Faux Bold": jede Zeile mit der um 1 Bit nach rechts verschobenen
 * Kopie verodern — verdickt jeden Strich um ein Pixel. */
static void wp_fett_anwenden(uint16_t* zeilen, int hoehe) {
    for (int i = 0; i < hoehe; i++) {
        zeilen[i] = zeilen[i] | (zeilen[i] >> 1);
    }
}

/* "Oblique": obere Zeilen staerker nach rechts verschieben als
 * untere — ergibt eine nach rechts geneigte Schraeglage. */
static void wp_kursiv_anwenden(uint16_t* zeilen, int hoehe) {
    int max_shift = hoehe / 6;
    if (max_shift < 1) max_shift = 1;
    for (int i = 0; i < hoehe; i++) {
        int shift = max_shift - (i * max_shift) / (hoehe - 1);
        zeilen[i] = zeilen[i] >> shift;
    }
}

/* Zeichnet ein einzelnes WordPad-Zeichen mit Attributen und gibt
 * die gezeichnete Breite in Pixeln zurueck. */
static int wp_zeichen_zeichnen(uint32_t x, uint32_t y, char c, uint8_t attrib,
                               uint32_t fg) {
    uint16_t zeilen[FONT_GROSS_HEIGHT];
    int breite, hoehe;
    int gross = (attrib & WP_ATTR_GROSS) != 0;
    wp_glyph_laden(c, gross, zeilen, &breite, &hoehe);
    if (attrib & WP_ATTR_FETT)   wp_fett_anwenden(zeilen, hoehe);
    if (attrib & WP_ATTR_KURSIV) wp_kursiv_anwenden(zeilen, hoehe);

    for (int gy = 0; gy < hoehe; gy++) {
        uint16_t zeile = zeilen[gy];
        for (int gx = 0; gx < breite; gx++) {
            if (zeile & (1 << (breite - 1 - gx))) {
                fb_put_pixel(x + gx, y + gy, fg);
            }
        }
    }
    return breite;
}

static int wp_zeichen_breite(uint8_t attrib) {
    return (attrib & WP_ATTR_GROSS) ? FONT_GROSS_WIDTH : FONT_WIDTH;
}

/* ─── Zeichnen ───
 *
 * Jede Zeile im Fenster entspricht genau einem Absatz (kein
 * automatischer Zeilenumbruch — bei variabler Zeichenbreite durch
 * Fett/Kursiv/Gross waere reiner Spalten-Umbruch wie bei Notepad
 * nicht mehr sinnvoll moeglich; zu lange Absaetze werden schlicht
 * am rechten Rand abgeschnitten, bewusste, dokumentierte
 * Vereinfachung). Zeilenhoehe ist immer FONT_GROSS_HEIGHT (24), auch
 * fuer reine Normal-Schrift-Zeilen — damit Normal- und Gross-Zeichen
 * in derselben Zeile eine gemeinsame, einfache Zeilenhoehe haben. */

/* Textbearbeitung (textedit.c): Zeilen = Absaetze, kein Umbruch (cols so gross, dass nie umgebrochen wird) */
static struct te_zustand wp_te(void) {
    struct te_zustand t = { wordpad_text, &wordpad_len, WORDPAD_BUF_SIZE, &wp->cur, &wp->anker, 1 << 20, &wp->wunsch };
    t.attr = wordpad_attrib;
    t.attr_neu = (uint8_t)((wordpad_akt_fett ? WP_ATTR_FETT : 0) | (wordpad_akt_kursiv ? WP_ATTR_KURSIV : 0) | (wordpad_akt_gross ? WP_ATTR_GROSS : 0));
    t.absatz = wordpad_absatz_ausrichtung; t.absatz_n = WORDPAD_MAX_ABSAETZE;
    return t;
}
static void wp_absatz_nachfuehren(void) {
    int z, s; te_position(wordpad_text, wordpad_len, 1 << 20, wp->cur, &z, &s);
    wordpad_aktueller_absatz = z < WORDPAD_MAX_ABSAETZE ? z : WORDPAD_MAX_ABSAETZE - 1;
}
/* Maus: Textstelle unter dem Punkt (Zeilenbreiten und Ausrichtung wie beim Zeichnen) */
static void wordpad_maus(int ctx, int art, int32_t mx, int32_t my) {
    wp_waehle(ctx);
    int zeile = (my < wp->ay ? 0 : (my - wp->ay) / FONT_GROSS_HEIGHT) + wp->oben;
    int i = 0, row = 0;
    while (row < zeile) {                       /* Anfang des Absatzes "zeile" */
        while (i < wordpad_len && wordpad_text[i] != '\n') i++;
        if (i >= wordpad_len) break;
        i++; row++;
    }
    int start = i, bw = 0;
    while (i < wordpad_len && wordpad_text[i] != '\n') { bw += wp_zeichen_breite(wordpad_attrib[i]); i++; }
    int ende = i;
    uint8_t ausr = (row < WORDPAD_MAX_ABSAETZE) ? wordpad_absatz_ausrichtung[row] : WP_LINKS;
    int32_t zx = wp->ax - wp->links;
    if (ausr == WP_ZENTRIERT && bw < wp->avail_w) zx += (wp->avail_w - bw) / 2;
    else if (ausr == WP_RECHTS && bw < wp->avail_w) zx += wp->avail_w - bw;
    int idx = ende;
    for (int j = start; j < ende; j++) { int cw = wp_zeichen_breite(wordpad_attrib[j]); if (mx < zx + cw / 2) { idx = j; break; } zx += cw; }
    if (art == 0 && !keyboard_shift_gehalten()) wp->anker = idx;
    wp->cur = idx; wp->wunsch = -1;
    wp_absatz_nachfuehren();
    wm_mark_dirty();
}

static void wordpad_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    wp_waehle(id);
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    const uint32_t gw = w;   /* ganze Breite (Werkzeugleiste); der Text lässt rechts Platz für die Bildlaufleiste */
    if (w > WG_ROLLBALKEN_B + 40) w -= WG_ROLLBALKEN_B;
    const uint32_t gh = h;   /* ganze Hoehe; unten sitzt die waagerechte Leiste */
    if (h > WP_LEISTE_H + 60) h -= WG_ROLLBALKEN_B;
    wg_zeiger_bereich((int32_t)x, (int32_t)(y + WP_LEISTE_H), (int32_t)w, (int32_t)h - WP_LEISTE_H, CURSOR_TEXT);

    /* Werkzeugleiste */
    fb_fill_rect(x, y, gw, WP_LEISTE_H, WG_HINTERGRUND);
    wg_haekchen(x + 6,   y + 6, "F", wordpad_akt_fett, 1);
    wg_haekchen(x + 70,  y + 6, "K", wordpad_akt_kursiv, 1);
    wg_haekchen(x + 140, y + 6, "Gr", wordpad_akt_gross, 1);

    uint8_t ausr_aktuell = (wordpad_aktueller_absatz < WORDPAD_MAX_ABSAETZE)
        ? wordpad_absatz_ausrichtung[wordpad_aktueller_absatz] : WP_LINKS;
    wg_punkt(x + 220, y + 6, "Links",  ausr_aktuell == WP_LINKS, 1);
    wg_punkt(x + 300, y + 6, "Mitte",  ausr_aktuell == WP_ZENTRIERT, 1);
    wg_punkt(x + 370, y + 6, "Rechts", ausr_aktuell == WP_RECHTS, 1);

    fb_fill_rect(x, y + WP_LEISTE_H, w, 1, 0x00808080);

    uint32_t tx = x + 4;
    uint32_t ty = y + WP_LEISTE_H + 4;
    uint32_t max_rows = (h > WP_LEISTE_H + 4) ? (h - WP_LEISTE_H - 4) / FONT_GROSS_HEIGHT : 0;
    uint32_t avail_w = (w > 8) ? w - 8 : 0;

    int i = 0;
    uint32_t row = 0;
    int32_t cursor_x = -1, cursor_y = -1;
    wp->ax = (int32_t)tx; wp->ay = (int32_t)ty; wp->avail_w = (int)avail_w;
    wg_maus_flaeche((int32_t)x, (int32_t)(y + WP_LEISTE_H), (int32_t)w, (int32_t)h - WP_LEISTE_H, wordpad_maus, id);
    if (wp->cur > wordpad_len) wp->cur = wordpad_len;
    if (wp->anker > wordpad_len) wp->anker = wordpad_len;
    int sa = 0, se = 0;
    { struct te_zustand t = wp_te(); if (!te_markiert(&t, &sa, &se)) sa = se = 0; }

    /* Bildlauf: Absaetze insgesamt, erste sichtbare Zeile begrenzen, die davor liegenden Absaetze ueberspringen */
    { int n = 1; for (int k = 0; k < wordpad_len; k++) if (wordpad_text[k] == '\n') n++; wp->gesamt = n; }
    wp->rows = (int)max_rows;
    { int grenze = wp->gesamt - (int)max_rows; if (grenze < 0) grenze = 0; if (wp->oben > grenze) wp->oben = grenze; if (wp->oben < 0) wp->oben = 0; }
    /* Breiteste Zeile (Pixel) fuer die waagerechte Leiste */
    { int bmax = 0, bz = 0; for (int k = 0; k <= wordpad_len; k++) { if (k == wordpad_len || wordpad_text[k] == '\n') { if (bz > bmax) bmax = bz; bz = 0; } else bz += wp_zeichen_breite(wordpad_attrib[k]); }
      wp->breit = bmax + 8; }
    { int grenze = wp->breit - (int)avail_w; if (grenze < 0) grenze = 0; if (wp->links > grenze) wp->links = grenze; if (wp->links < 0) wp->links = 0; }
    if (gh > h) wg_rollbalken_h_zeichnen((int32_t)x, (int32_t)(y + h), w, wp->breit, (int)avail_w, wp->links);
    if (h > WP_LEISTE_H + 1) wg_rollbalken_zeichnen((int32_t)(x + w), (int32_t)(y + WP_LEISTE_H + 1), h - WP_LEISTE_H - 1, wp->gesamt, wp->rows, wp->oben);
    for (int k = 0; k < wp->oben && i < wordpad_len; k++) { while (i < wordpad_len && wordpad_text[i] != '\n') i++; if (i < wordpad_len) i++; }
    const int absatz0 = wp->oben;

    while (row < max_rows) {
        int start = i;
        int zeilenbreite = 0;
        while (i < wordpad_len && wordpad_text[i] != '\n') {
            zeilenbreite += wp_zeichen_breite(wordpad_attrib[i]);
            i++;
        }
        int ende = i;

        uint8_t ausr = (absatz0 + (int)row < WORDPAD_MAX_ABSAETZE) ? wordpad_absatz_ausrichtung[absatz0 + (int)row] : WP_LINKS;
        int32_t zx = (int32_t)tx;
        if (ausr == WP_ZENTRIERT && (uint32_t)zeilenbreite < avail_w) {
            zx = (int32_t)(tx + (avail_w - zeilenbreite) / 2);
        } else if (ausr == WP_RECHTS && (uint32_t)zeilenbreite < avail_w) {
            zx = (int32_t)(tx + (avail_w - zeilenbreite));
        }
        zx -= wp->links;

        for (int j = start; j < ende; j++) {
            if (j == wp->cur) { cursor_x = (int32_t)zx; cursor_y = (int32_t)ty; }
            int mk = (j >= sa && j < se);
            int cb = wp_zeichen_breite(wordpad_attrib[j]);
            if (zx >= (int32_t)tx && zx + cb <= (int32_t)(tx + avail_w)) {   /* nur ganz sichtbare Zeichen */
                if (mk) fb_fill_rect((uint32_t)zx, ty, (uint32_t)cb, FONT_GROSS_HEIGHT, COLOR_NAVY);
                wp_zeichen_zeichnen((uint32_t)zx, ty, wordpad_text[j], wordpad_attrib[j], mk ? 0x00FFFFFF : 0x00000000);
            }
            zx += cb;
        }
        if (ende == wp->cur) { cursor_x = (int32_t)zx; cursor_y = (int32_t)ty; }
        if (ende < wordpad_len && ende >= sa && ende < se && zx >= (int32_t)tx && zx + 6 <= (int32_t)(tx + avail_w)) fb_fill_rect((uint32_t)zx, ty, 6, FONT_GROSS_HEIGHT, COLOR_NAVY);   /* markierter Zeilenumbruch */

        row++;
        ty += FONT_GROSS_HEIGHT;

        if (i < wordpad_len && wordpad_text[i] == '\n') { i++; }
        else break;
    }

    if (sa == se && cursor_x >= (int32_t)tx && cursor_x < (int32_t)(tx + avail_w) && (timer_get_ticks() / 50) % 2 == 0) {
        fb_fill_rect((uint32_t)cursor_x, (uint32_t)cursor_y, 2, FONT_GROSS_HEIGHT, 0x00000000);
    }
}

static void wordpad_event(int id, int type, int p1, int p2) {
    wp_waehle(id);
    switch (type) {
        case WM_EVENT_KEY: {
            /* Schreibmarke, Markierung, Pfeile, Entf, Strg+A/C/X/V: textedit.c. Zwischenablage = Klartext der systemweiten Ablage
             * (Formatierung geht beim Kopieren verloren); eingefuegter Text bekommt die Formatierung der Werkzeugleiste. */
            struct te_zustand t = wp_te();
            int r = te_taste(&t, p1, keyboard_ctrl_gehalten(), keyboard_shift_gehalten());
            if (r == 1) wordpad_geaendert = 1;
            if (r) {
                wp_absatz_nachfuehren();
                if (wp->rows > 0) {   /* Schreibmarke im sichtbaren Bereich halten */
                    int zr, sp; te_position(wordpad_text, wordpad_len, 1 << 20, wp->cur, &zr, &sp);
                    if (zr < wp->oben) wp->oben = zr;
                    else if (zr >= wp->oben + wp->rows) wp->oben = zr - wp->rows + 1;
                    int b = wp->cur; while (b > 0 && wordpad_text[b - 1] != '\n') b--;   /* Schreibmarke waagerecht sichtbar halten */
                    int px = 0; for (int k = b; k < wp->cur; k++) px += wp_zeichen_breite(wordpad_attrib[k]);
                    if (px < wp->links) wp->links = px;
                    else if (px + 8 > wp->links + wp->avail_w) wp->links = px + 8 - wp->avail_w;
                    if (wp->links < 0) wp->links = 0;
                }
                wm_mark_dirty();
            }
            break;
        }

        case WM_EVENT_SCROLL:   /* Mausrad: 3 Zeilen je Raste (positiv = nach unten); mit Umschalt waagerecht */
            if (keyboard_shift_gehalten()) { wp->links += p1 * 48; if (wp->links < 0) wp->links = 0; }
            else { wp->oben += p1 * 3; if (wp->oben < 0) wp->oben = 0; }
            wm_mark_dirty();
            break;

        case WM_EVENT_MOVE:
            if (wp->sbh_zieh) {
                if (mouse_button_held(MOUSE_LEFT)) {
                    int32_t ox, oy, cx0, cy0; uint32_t cw, ch;
                    wm_client_offset(id, &ox, &oy); wm_get_client_rect(id, &cx0, &cy0, &cw, &ch);
                    wp->links = wg_rollbalken_h_ziehen(0, cw - WG_ROLLBALKEN_B, wp->breit, wp->avail_w, wp->sbh_zieh - 1, p1 - ox);
                    wm_mark_dirty();
                } else wp->sbh_zieh = 0;
            }
            if (wp->sb_zieh) {
                if (mouse_button_held(MOUSE_LEFT)) {
                    int32_t ox, oy, cx0, cy0; uint32_t cw, ch;
                    wm_client_offset(id, &ox, &oy); wm_get_client_rect(id, &cx0, &cy0, &cw, &ch);
                    wp->oben = wg_rollbalken_ziehen(WP_LEISTE_H + 1, ch - WP_LEISTE_H - 1 - (ch > WP_LEISTE_H + 60 ? WG_ROLLBALKEN_B : 0), wp->gesamt, wp->rows, wp->sb_zieh - 1, p2 - oy);
                    wm_mark_dirty();
                } else wp->sb_zieh = 0;
            }
            break;

        case WM_EVENT_CLICK: {
            int32_t ox, oy;
            wm_client_offset(id, &ox, &oy);
            int32_t rx = p1 - ox;
            int32_t ry = p2 - oy;
            {   /* Bildlaufleiste: Pfeile = 1 Zeile, Spur = 1 Seite, Schieber = ziehen */
                int32_t cx0, cy0; uint32_t cw, ch; wm_get_client_rect(id, &cx0, &cy0, &cw, &ch);
                int hpos = wp->links, hzv;
                if (ch > WP_LEISTE_H + 60 && wg_rollbalken_h_klick(0, (int32_t)ch - WG_ROLLBALKEN_B, cw - WG_ROLLBALKEN_B, wp->breit, wp->avail_w, 16, &hpos, &hzv, rx, ry)) {
                    wp->links = hpos; wp->sbh_zieh = hzv >= 0 ? hzv + 1 : 0; wm_mark_dirty(); break;
                }
                int pos = wp->oben, zv;
                if (ch > WP_LEISTE_H + 1 && wg_rollbalken_klick((int32_t)cw - WG_ROLLBALKEN_B, WP_LEISTE_H + 1, ch - WP_LEISTE_H - 1 - (ch > WP_LEISTE_H + 60 ? WG_ROLLBALKEN_B : 0),
                                                               wp->gesamt, wp->rows, 1, &pos, &zv, rx, ry)) {
                    wp->oben = pos; wp->sb_zieh = zv >= 0 ? zv + 1 : 0; wm_mark_dirty(); break;
                }
            }

            if (wg_haekchen_getroffen(6, 6, "F", rx, ry)) {
                wordpad_akt_fett = !wordpad_akt_fett;
                wm_mark_dirty(); break;
            }
            if (wg_haekchen_getroffen(70, 6, "K", rx, ry)) {
                wordpad_akt_kursiv = !wordpad_akt_kursiv;
                wm_mark_dirty(); break;
            }
            if (wg_haekchen_getroffen(140, 6, "Gr", rx, ry)) {
                wordpad_akt_gross = !wordpad_akt_gross;
                wm_mark_dirty(); break;
            }
            if (wg_punkt_getroffen(220, 6, "Links", rx, ry)) {
                if (wordpad_aktueller_absatz < WORDPAD_MAX_ABSAETZE)
                    wordpad_absatz_ausrichtung[wordpad_aktueller_absatz] = WP_LINKS;
                wordpad_geaendert = 1; wm_mark_dirty(); break;
            }
            if (wg_punkt_getroffen(300, 6, "Mitte", rx, ry)) {
                if (wordpad_aktueller_absatz < WORDPAD_MAX_ABSAETZE)
                    wordpad_absatz_ausrichtung[wordpad_aktueller_absatz] = WP_ZENTRIERT;
                wordpad_geaendert = 1; wm_mark_dirty(); break;
            }
            if (wg_punkt_getroffen(370, 6, "Rechts", rx, ry)) {
                if (wordpad_aktueller_absatz < WORDPAD_MAX_ABSAETZE)
                    wordpad_absatz_ausrichtung[wordpad_aktueller_absatz] = WP_RECHTS;
                wordpad_geaendert = 1; wm_mark_dirty(); break;
            }
            break;
        }

        case WM_EVENT_CLOSE:
            wordpad_schliessen_pruefen();
            break;
    }
}

/* ─── Datei-Ein-/Ausgabe — eigenes Format ───
 *
 * "WPAD1"-Kennungszeile, danach eine Zeile pro Absatz:
 *   <L|M|R>:<Text mit eingestreuten Formatierungsmarken>
 * Marken: ~F~ (Fett um-), ~K~ (Kursiv um-), ~G~ (Gross um-) — jede
 * Marke schaltet den jeweiligen Zustand um, beginnend bei "aus" am
 * Absatzanfang (Formatierung wird also nicht ueber Absatzgrenzen
 * hinweg uebernommen). Bewusste, dokumentierte Einschraenkung (wie
 * das "|" bei Adressbuch/Kalender): die exakten Dreierfolgen "~F~",
 * "~K~", "~G~" duerfen im eigentlichen Text nicht vorkommen — ein
 * einzelnes "~" ist unproblematisch, da nur die volle Dreierfolge
 * als Marke erkannt wird. Ausfuehrlich als eigenstaendiger Host-Test
 * geprueft (Rundtrip fuer leeres Dokument, mehrere Absaetze,
 * wechselnde Attribute, einzelne Tilden, leere Absaetze — siehe
 * PHASE9_5_STATUS.md). */

static const char* wordpad_dateiname_only(void) {
    int letzter_bs = -1;
    for (int i = 0; wordpad_pfad[i]; i++) {
        if (wordpad_pfad[i] == '\\') letzter_bs = i;
    }
    return &wordpad_pfad[letzter_bs + 1];
}

static void wordpad_titel_aktualisieren(void) {
    if (wordpad_win_id < 0) return;
    char titel[80];
    int pos = 0;
    pos = text_an(titel, pos, "WordPad - ", sizeof(titel));
    pos = text_an(titel, pos, wordpad_pfad[0] ? wordpad_dateiname_only() : "Unbenannt",
                  sizeof(titel));
    wm_set_title(wordpad_win_id, titel);
}

static int wordpad_datei_schreiben(const char* pfad) {
    static char puffer[WORDPAD_PUFFER];
    int pos = 0;
    pos = text_an(puffer, pos, "WPAD1\n", WORDPAD_PUFFER);

    int i = 0;
    int absatz = 0;
    while (i <= wordpad_len) {
        uint8_t ausr = (absatz < WORDPAD_MAX_ABSAETZE) ? wordpad_absatz_ausrichtung[absatz] : WP_LINKS;
        char praefix[3] = { (char)((ausr == WP_ZENTRIERT) ? 'M' : (ausr == WP_RECHTS) ? 'R' : 'L'), ':', 0 };
        pos = text_an(puffer, pos, praefix, WORDPAD_PUFFER);

        uint8_t akt_attrib = 0;
        while (i < wordpad_len && wordpad_text[i] != '\n') {
            uint8_t attrib = wordpad_attrib[i];
            if ((attrib & WP_ATTR_FETT)   != (akt_attrib & WP_ATTR_FETT))   pos = text_an(puffer, pos, "~F~", WORDPAD_PUFFER);
            if ((attrib & WP_ATTR_KURSIV) != (akt_attrib & WP_ATTR_KURSIV)) pos = text_an(puffer, pos, "~K~", WORDPAD_PUFFER);
            if ((attrib & WP_ATTR_GROSS)  != (akt_attrib & WP_ATTR_GROSS))  pos = text_an(puffer, pos, "~G~", WORDPAD_PUFFER);
            akt_attrib = attrib;

            char zeichen[2] = { wordpad_text[i], 0 };
            pos = text_an(puffer, pos, zeichen, WORDPAD_PUFFER);
            i++;
        }
        pos = text_an(puffer, pos, "\n", WORDPAD_PUFFER);

        if (i < wordpad_len && wordpad_text[i] == '\n') { i++; absatz++; }
        else break;
    }

    if (vfs_exists(pfad)) vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return -1;
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int geschrieben = vfs_write(fd, puffer, pos);
    vfs_close(fd);
    return (geschrieben == pos) ? 0 : -1;
}

static int wordpad_datei_laden(const char* pfad) {
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;

    static char puffer[WORDPAD_PUFFER];
    int gelesen = vfs_read(fd, puffer, WORDPAD_PUFFER - 1);
    vfs_close(fd);
    if (gelesen < 0) return -1;
    puffer[gelesen] = 0;

    wordpad_len = 0; wp->cur = wp->anker = 0; wp->oben = 0; wp->sb_zieh = 0; wp->links = 0; wp->sbh_zieh = 0;
    wordpad_aktueller_absatz = 0;
    for (int i = 0; i < WORDPAD_MAX_ABSAETZE; i++) wordpad_absatz_ausrichtung[i] = WP_LINKS;

    int i = 0;
    while (i < gelesen && puffer[i] != '\n') i++;   /* "WPAD1"-Kennungszeile ueberspringen */
    if (i < gelesen) i++;

    int absatz = 0;
    while (i < gelesen && absatz < WORDPAD_MAX_ABSAETZE) {
        uint8_t ausr = WP_LINKS;
        if (i < gelesen && (puffer[i] == 'M' || puffer[i] == 'R' || puffer[i] == 'L')) {
            if (puffer[i] == 'M') ausr = WP_ZENTRIERT;
            else if (puffer[i] == 'R') ausr = WP_RECHTS;
            i++;
        }
        if (i < gelesen && puffer[i] == ':') i++;

        wordpad_absatz_ausrichtung[absatz] = ausr;

        uint8_t akt_attrib = 0;
        while (i < gelesen && puffer[i] != '\n') {
            if (puffer[i] == '~' && i + 2 < gelesen && puffer[i + 2] == '~' &&
                (puffer[i + 1] == 'F' || puffer[i + 1] == 'K' || puffer[i + 1] == 'G')) {
                if (puffer[i + 1] == 'F') akt_attrib ^= WP_ATTR_FETT;
                else if (puffer[i + 1] == 'K') akt_attrib ^= WP_ATTR_KURSIV;
                else akt_attrib ^= WP_ATTR_GROSS;
                i += 3;
                continue;
            }
            if (wordpad_len < WORDPAD_BUF_SIZE - 1) {
                wordpad_text[wordpad_len] = puffer[i];
                wordpad_attrib[wordpad_len] = akt_attrib;
                wordpad_len++;
            }
            i++;
        }
        if (i < gelesen && puffer[i] == '\n') i++;

        if (wordpad_len < WORDPAD_BUF_SIZE - 1) {
            wordpad_text[wordpad_len] = '\n';
            wordpad_attrib[wordpad_len] = 0;
            wordpad_len++;
        }
        absatz++;
    }
    /* Das zuletzt angehaengte '\n' wieder abziehen — wordpad_speichern()
     * schreibt JEDEN Absatz inkl. des letzten mit abschliessendem
     * Zeilenumbruch in die Datei (siehe dort), sonst haette jedes
     * geladene Dokument eine zusaetzliche leere Zeile am Ende. Host-
     * seitig als Teil des Rundtrip-Tests geprueft. */
    if (wordpad_len > 0 && wordpad_text[wordpad_len - 1] == '\n') {
        wordpad_len--;
    }
    wordpad_aktueller_absatz = (absatz > 0) ? absatz - 1 : 0;
    wp->cur = wp->anker = wordpad_len;       /* Schreibmarke ans Ende, wie bisher */
    return 0;
}

static void wordpad_datei_oeffnen_direkt(const char* pfad) {
    if (wordpad_datei_laden(pfad) == 0) {
        int i = 0;
        while (pfad[i] && i < (int)sizeof(wordpad_pfad) - 1) { wordpad_pfad[i] = pfad[i]; i++; }
        wordpad_pfad[i] = 0;
        wordpad_geaendert = 0;
        wordpad_titel_aktualisieren();
        wm_redraw_all();
    } else {
        programm_hinweis_open("WordPad", "Datei konnte nicht",
                              "geladen werden.", 0);
    }
}

static void wordpad_pending_ausfuehren(void) {
    enum wordpad_pend_t aktion = wordpad_pending;
    wordpad_pending = WP_PENDING_NONE;

    switch (aktion) {
        case WP_PENDING_NEU:
            wordpad_len = 0; wp->cur = wp->anker = 0; wp->oben = 0; wp->sb_zieh = 0; wp->links = 0; wp->sbh_zieh = 0;
            wordpad_aktueller_absatz = 0;
            memset(wordpad_attrib, 0, sizeof(wordpad_attrib));
            for (int i = 0; i < WORDPAD_MAX_ABSAETZE; i++) wordpad_absatz_ausrichtung[i] = WP_LINKS;
            wordpad_akt_fett = wordpad_akt_kursiv = wordpad_akt_gross = 0;
            wordpad_pfad[0] = 0;
            wordpad_geaendert = 0;
            wordpad_titel_aktualisieren();
            wm_redraw_all();
            break;

        case WP_PENDING_OEFFNEN:
            wordpad_oeffnen();
            break;

        case WP_PENDING_SCHLIESSEN:
            { int zid_ = wordpad_win_id; wordpad_win_id = -1; wm_destroy_window(zid_); }
            break;

        default:
            break;
    }
}

static void wordpad_speichern_callback(int bestaetigt, const char* pfad) {
    if (wp_dialog_z && wp_dialog_z->win_id >= 0) wp = wp_dialog_z;
    if (!bestaetigt) { wordpad_pending = WP_PENDING_NONE; return; }

    if (wordpad_datei_schreiben(pfad) == 0) {
        wordpad_geaendert = 0;
        int i = 0;
        while (pfad[i] && i < (int)sizeof(wordpad_pfad) - 1) { wordpad_pfad[i] = pfad[i]; i++; }
        wordpad_pfad[i] = 0;
        wordpad_titel_aktualisieren();
        wordpad_pending_ausfuehren();
    } else {
        programm_hinweis_open("WordPad", "Datei konnte nicht",
                              "gespeichert werden.", 0);
        wordpad_pending = WP_PENDING_NONE;
    }
}

static void wordpad_speichern_unter(void) {
    wp_dialog_z = wp;
    dialog_datei_speichern("*.WPD",
        wordpad_pfad[0] ? wordpad_dateiname_only() : "UNBENANNT.WPD",
        wordpad_speichern_callback);
}

static void wordpad_speichern(void) {
    if (wordpad_pfad[0] == 0) {
        wordpad_speichern_unter();
        return;
    }
    if (wordpad_datei_schreiben(wordpad_pfad) == 0) {
        wordpad_geaendert = 0;
    } else {
        programm_hinweis_open("WordPad", "Datei konnte nicht",
                              "gespeichert werden.", 0);
    }
    wordpad_pending_ausfuehren();
}

static void wordpad_oeffnen_callback(int bestaetigt, const char* pfad) {
    if (wp_dialog_z && wp_dialog_z->win_id >= 0) wp = wp_dialog_z;
    if (!bestaetigt) return;
    wordpad_datei_oeffnen_direkt(pfad);
}

static void wordpad_oeffnen(void) {
    wp_dialog_z = wp;
    dialog_datei_oeffnen("*.WPD", wordpad_oeffnen_callback);
}

/* ─── Ungespeichert-Abfrage ───
 *
 * Eigene Kopie desselben Drei-Wege-Musters wie bei Notepad
 * (frage_paint/frage_event dort) statt Wiederverwendung — Notepads
 * Variante ist eng an dessen eigene Typen/Funktionen gebunden. Mit
 * jetzt zwei Konsumenten waere eine Verallgemeinerung ueberlegenswert
 * (das war schon im Notepad-Code als moegliche Zukunft vermerkt),
 * aber nicht ohne Not an bereits getestetem Notepad-Code aendern —
 * das bleibt bewusst offen fuer spaeter. */

#define WP_FRAGE_W 300
#define WP_FRAGE_H 170

static int wp_frage_win_id = -1;
WM_ID_REG(wp_frage_win_id)

static void wp_frage_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    if (wp_frage_z && wp_frage_z->win_id >= 0) wp = wp_frage_z;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    char z1[64];
    int pos = text_an(z1, 0, "Die Aenderungen an ", sizeof(z1));
    pos = text_an(z1, pos, wordpad_pfad[0] ? wordpad_dateiname_only() : "Unbenannt", sizeof(z1));
    text_an(z1, pos, " wurden", sizeof(z1));

    wg_text(x + 8, y + 8, z1, 0);
    wg_text(x + 8, y + 24, "noch nicht gespeichert.", 0);
    wg_text(x + 8, y + 48, "Moechten Sie sie speichern?", 0);

    wg_knopf(x + 16,  y + (int32_t)h - 12 - WG_KNOPF_H, 70, WG_KNOPF_H, "Ja", 0, 1);
    wg_knopf(x + 96,  y + (int32_t)h - 12 - WG_KNOPF_H, 70, WG_KNOPF_H, "Nein", 0, 1);
    wg_knopf(x + 176, y + (int32_t)h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void wp_frage_event(int id, int type, int p1, int p2) {
    if (wp_frage_z && wp_frage_z->win_id >= 0) wp = wp_frage_z;
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        wp_frage_win_id = -1;
        wordpad_pending = WP_PENDING_NONE;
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

    if (wg_knopf_getroffen(16, (int32_t)ch - 12 - WG_KNOPF_H, 70, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        wp_frage_win_id = -1;
        wordpad_speichern();
        return;
    }
    if (wg_knopf_getroffen(96, (int32_t)ch - 12 - WG_KNOPF_H, 70, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        wp_frage_win_id = -1;
        wordpad_pending_ausfuehren();
        return;
    }
    if (wg_knopf_getroffen(176, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id);
        wp_frage_win_id = -1;
        wordpad_pending = WP_PENDING_NONE;
        return;
    }
}

static void wordpad_ungespeichert_fragen(enum wordpad_pend_t aktion) {
    if (!wordpad_geaendert) {
        wordpad_pending = aktion;
        wordpad_pending_ausfuehren();
        return;
    }

    if (wp_frage_win_id >= 0) {      /* nur eine Abfrage gleichzeitig */
        wm_focus_window(wp_frage_win_id);
        return;
    }
    wordpad_pending = aktion;
    wp_frage_z = wp;

    wp_frage_win_id = wm_create_window("WordPad", 180, 100, WP_FRAGE_W, WP_FRAGE_H, 0);
    if (wp_frage_win_id >= 0) {
        wm_set_paint_callback(wp_frage_win_id, wp_frage_paint);
        wm_set_event_callback(wp_frage_win_id, wp_frage_event);
    } else {
        wordpad_pending_ausfuehren();
    }
}

static void wordpad_schliessen_pruefen(void) {
    wordpad_ungespeichert_fragen(WP_PENDING_SCHLIESSEN);
}

/* ── Menueleiste ── */

#define WP_NEU              1
#define WP_OEFFNEN          2
#define WP_SPEICHERN        3
#define WP_SPEICHERN_UNTER  5
#define WP_DRUCKEN          6
#define WP_BEENDEN          4
#define WP_UEBER           10

static struct wm_menubar wordpad_menu = {
    .menu_count = 2,
    .menus = {
        {
            .title = "Datei",
            .item_count = 8,
            .items = {
                { "Neu",                WP_NEU,             1, 0 },
                { "Oeffnen...",         WP_OEFFNEN,         1, 0 },
                { "Speichern",          WP_SPEICHERN,       1, 0 },
                { "Speichern unter...", WP_SPEICHERN_UNTER, 1, 0 },
                { "-",                  0,                  0, 0 },
                { "Drucken",            WP_DRUCKEN,         1, 0 },
                { "-",                  0,                  0, 0 },
                { "Beenden",            WP_BEENDEN,         1, 0 },
            }
        },
        {
            .title = "?",
            .item_count = 1,
            .items = {
                { "Ueber WordPad", WP_UEBER, 1, 0 },
            }
        }
    }
};

static void wordpad_menu_click(int win_id, int item_id) {
    wp_waehle(win_id);
    switch (item_id) {
        case WP_NEU:              wordpad_ungespeichert_fragen(WP_PENDING_NEU); break;
        case WP_OEFFNEN:          wordpad_ungespeichert_fragen(WP_PENDING_OEFFNEN); break;
        case WP_SPEICHERN:        wordpad_speichern(); break;
        case WP_SPEICHERN_UNTER:  wordpad_speichern_unter(); break;
        case WP_DRUCKEN:
            /* Druckt reinen Text — die PDF-Erzeugung (pdf_schreiben.c)
             * kennt bisher nur eine Schriftvariante, Fett/Kursiv/Gross
             * gehen beim Drucken verloren. Dokumentierte Einschraenkung,
             * siehe PHASE9_5_STATUS.md; PDFs Standard-14-Schriftarten
             * haetten zwar auch Courier-Bold/-Oblique, das an
             * pdf_schreiben.c anzubinden war fuer diese Runde nicht
             * mehr im Rahmen. */
            wordpad_text[wordpad_len] = 0;
            druckdialog_text_fmt("WordPad", wordpad_text, wordpad_len, wordpad_attrib, wordpad_absatz_ausrichtung, WORDPAD_MAX_ABSAETZE);
            break;
        case WP_BEENDEN:          wordpad_schliessen_pruefen(); break;
        case WP_UEBER:            programm_about_open(); break;
        default: break;
    }
}

static struct wp_z* wp_freier_slot(void) {
    for (int i = 0; i < WP_FENSTER_MAX; i++) if (wp_slots[i].win_id < 0) return &wp_slots[i];
    return 0;
}

void programm_wordpad_open(void) {
    struct wp_z* z = wp_freier_slot();
    if (!z) {
        programm_hinweis_open("WordPad", "Es sind schon 4 Fenster offen",
                              "(mehr gibt es nicht).", 0);
        return;
    }
    wp = z;
    wordpad_len = 0; wp->cur = wp->anker = 0; wp->oben = 0; wp->sb_zieh = 0; wp->links = 0; wp->sbh_zieh = 0;
    memset(wordpad_attrib, 0, sizeof(wordpad_attrib));
    for (int i = 0; i < WORDPAD_MAX_ABSAETZE; i++) wordpad_absatz_ausrichtung[i] = WP_LINKS;
    wordpad_aktueller_absatz = 0;
    wordpad_pfad[0] = 0;
    wordpad_geaendert = 0;
    wordpad_pending = WP_PENDING_NONE;
    wordpad_akt_fett = wordpad_akt_kursiv = wordpad_akt_gross = 0;

    int versatz = (int)(z - wp_slots) * 28;
    int neu_id = wm_create_window("WordPad - Unbenannt", 60 + versatz, 30 + versatz, WORDPAD_W, WORDPAD_H, 0);
    z->win_id = neu_id;   /* nicht ueber das Makro: wm_create_window kann wp wechseln */
    wp = z;
    if (neu_id >= 0) {
        wm_set_menubar(neu_id, &wordpad_menu, wordpad_menu_click);
        wm_set_paint_callback(neu_id, wordpad_paint);
        wm_set_event_callback(neu_id, wordpad_event);
        wm_redraw_all();
    }
}

/* Aus dem Explorer (Doppelklick auf .WPD): schon offene Datei nur nach
 * vorn holen, sonst neues Fenster (bei vier offenen: Hinweis). */
void programm_wordpad_open_pfad(const char* pfad) {
    for (int i = 0; i < WP_FENSTER_MAX; i++) {
        if (wp_slots[i].win_id >= 0 && strcmp(wp_slots[i].pfad, pfad) == 0) {
            wm_focus_window(wp_slots[i].win_id);
            return;
        }
    }
    if (!wp_freier_slot()) { programm_wordpad_open(); return; }
    programm_wordpad_open();
    wordpad_datei_oeffnen_direkt(pfad);
}

/* ═══════════════════════════════════════════
 * DRUCKER: Verwaltung, Druckdialog und Warteschlange stehen in drucker_ui.c (Nov 2026);
 * hier bleibt nur der Weg vom Editor/WordPad dorthin.
 * ═══════════════════════════════════════════ */
static void drucker_dokument_drucken(const char* text, int text_len) {
    druckdialog_text("Editor", text, text_len, 0);
}

/* ═══════════════════════════════════════════
 * TOENE (Phase 10a, PHASE10_PLAN.md Abschnitt 6 "Systemsteuerung ->
 * Toene")
 * ═══════════════════════════════════════════
 *
 * Ereignis -> WAV-Zuordnung, Lautstaerke, "Systemklaenge aktiviert" —
 * siehe kernel/systemklaenge.h fuer die eigentliche Speicherung
 * (C:\WIN95OS\TOENE.DAT) und welche Ereignisse bereits an eine echte
 * Auslosestelle angeschlossen sind.
 *
 * Aenderungen an den Zuordnungen werden erst bei OK uebernommen (in
 * einem lokalen "Staging"-Array bearbeitet) — Lautstaerke dagegen wirkt
 * sofort beim Ziehen (wie bei Anzeige/Maus), Abbrechen stellt sie auf
 * den Stand beim Oeffnen zurueck. Zwei verschiedene Undo-Strategien
 * fuer zwei verschiedene Dinge: eine Dateizuordnung hat keine
 * "hoerbare Vorschau von selbst" wie Lautstaerke, ein sofortiges
 * Schreiben nach TOENE.DAT bei jedem Klick waere unnoetig.
 */

#define TOENE_W 380
#define TOENE_H 540          /* mit aufgeklappten Details (Dez 2026: 482 war zu niedrig, OK/Abbrechen lagen ueber der Diagnose) */
#define TOENE_H_KLEIN 350    /* normale Ansicht (Dez 2026: 316 war zu niedrig, OK/Abbrechen lagen ueber "Details >>") */
static int toene_details = 0;

static int toene_win_id = -1;
WM_ID_REG(toene_win_id)
static char toene_staging_pfade[SYSTEMKLANG_ANZAHL][SYSTEMKLANG_PFAD_MAX];
static int toene_staging_aktiviert;
static uint8_t toene_lautstaerke_alt;   /* Snapshot beim Oeffnen, fuer Abbrechen */
static char toene_zeilen_puffer[SYSTEMKLANG_ANZAHL][80];
static const char* toene_zeilen_zeiger[SYSTEMKLANG_ANZAHL];
static struct wg_liste toene_liste;
static char toene_meldung[64] = "";
static char toene_diag1[48] = "";   /* Treiber-Diagnose nach Fehler (hda_diagnose_zeile) */
static char toene_diag2[48] = "";
static char toene_diag3[48] = "";

static void toene_zeile_aktualisieren(int i) {
    const char* datei = toene_staging_pfade[i];
    const char* basis = datei;
    for (const char* p = datei; *p; p++) {
        if (*p == '\\' || *p == '/') basis = p + 1;
    }
    int pos = text_an(toene_zeilen_puffer[i], 0, systemklang_anzeigename((enum systemklang_ereignis)i), sizeof(toene_zeilen_puffer[i]));
    pos = text_an(toene_zeilen_puffer[i], pos, ": ", sizeof(toene_zeilen_puffer[i]));
    text_an(toene_zeilen_puffer[i], pos, basis[0] ? basis : "(kein Klang)", sizeof(toene_zeilen_puffer[i]));
}

#define TOENE_SLIDER_H 16

static void toene_slider_zeichnen(int32_t x, int32_t y, uint32_t w, uint8_t prozent) {
    fb_draw_bevel_sunken(x, y, w, TOENE_SLIDER_H);
    uint32_t knopf_w = 8;
    uint32_t bereich = (w > knopf_w) ? (w - knopf_w) : 0;
    uint32_t knopf_x = (bereich * prozent) / 100u;
    fb_fill_rect(x + (int32_t)knopf_x, y + 1, knopf_w, TOENE_SLIDER_H - 2, 0x00808080);
    fb_draw_rect(x + (int32_t)knopf_x, y + 1, knopf_w, TOENE_SLIDER_H - 2, 0x00000000);
}

/* Ganzer Regler reagiert auf Klick (nicht nur der Knopf) — kein
 * Ziehen (Dragging) unterstuetzt, siehe widgets.h: Bausteine hier
 * werten nur einzelne Klicks aus, kein WM_EVENT_MOUSEMOVE-Strom.
 * Fuer eine Lautstaerke reicht Klick-zum-Setzen aus. */
static int toene_slider_getroffen(int32_t x, int32_t y, uint32_t w, int32_t mx, int32_t my, uint8_t* prozent_out) {
    if (mx < x || mx >= x + (int32_t)w || my < y || my >= y + TOENE_SLIDER_H) return 0;
    uint32_t rel = (uint32_t)(mx - x);
    uint32_t p = (w > 0) ? (rel * 100u) / w : 0;
    if (p > 100) p = 100;
    *prozent_out = (uint8_t)p;
    return 1;
}

static void toene_geladen_in_staging(void) {
    for (int i = 0; i < SYSTEMKLANG_ANZAHL; i++) {
        text_an(toene_staging_pfade[i], 0, systemklang_pfad((enum systemklang_ereignis)i), sizeof(toene_staging_pfade[i]));
        toene_zeile_aktualisieren(i);
        toene_zeilen_zeiger[i] = toene_zeilen_puffer[i];
    }
}

static void toene_zuordnen_callback(int bestaetigt, const char* pfad) {
    if (!bestaetigt) return;
    int i = toene_liste.ausgewaehlt;
    if (i < 0 || i >= SYSTEMKLANG_ANZAHL) return;
    text_an(toene_staging_pfade[i], 0, pfad, sizeof(toene_staging_pfade[i]));
    toene_zeile_aktualisieren(i);
    wm_mark_dirty();
}

static void toene_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 8, "Ereignisse:", 0);
    wg_liste_zeichnen(&toene_liste, x + 8, y + 24, w - 16, 6 * WG_ZEILE_H + 4);

    int32_t reihe_y = y + 24 + (int32_t)(6 * WG_ZEILE_H + 4) + 8;
    wg_knopf(x + 8,   reihe_y, 110, WG_KNOPF_H, "Zuordnen...", 0, toene_liste.ausgewaehlt >= 0);
    wg_knopf(x + 126, reihe_y, 90,  WG_KNOPF_H, "Entfernen",   0, toene_liste.ausgewaehlt >= 0);
    wg_knopf(x + 224, reihe_y, 90,  WG_KNOPF_H, "Testen",      0, toene_liste.ausgewaehlt >= 0);

    int32_t lautst_y = reihe_y + WG_KNOPF_H + 16;
    wg_text(x + 8, lautst_y, "Lautstaerke:", 0);
    toene_slider_zeichnen(x + 110, lautst_y - 2, 200, audio_get_volume());

    if (toene_meldung[0]) wg_text(x + 8, lautst_y + 22, toene_meldung, 0);
    wg_haekchen(x + 8, lautst_y + 40, "Systemklaenge aktiviert", toene_staging_aktiviert, 1);
    wg_knopf(x + 8, lautst_y + 64, 110, WG_KNOPF_H, toene_details ? "<< Details" : "Details >>", 0, 1);

    {   /* Fehler sehen alle Nutzer; "ok" braucht niemand zu lesen */
        int erg = systemklang_letztes_ergebnis();
        if (erg > 0) {
            const char* t = erg == 5 ? "Letzter Klang: FEHLER Hardware/Format"
                                     : "Letzter Klang: FEHLER Datei/Format";
            wg_text(x + 128, lautst_y + 68, t, 0x00CC0000);
        }
    }
    if (toene_details) {
        int32_t d = lautst_y + 94;
        if (toene_diag1[0]) wg_text(x + 8, d, toene_diag1, 0);
        if (toene_diag2[0]) wg_text(x + 8, d + 14, toene_diag2, 0);
        if (toene_diag3[0]) wg_text(x + 8, d + 28, toene_diag3, 0);
        int erg = systemklang_letztes_ergebnis();
        if (erg == 0) wg_text(x + 8, d + 42, "Letzter Klang: ok (Daten gesendet)", 0);
        wg_text(x + 8, d + 56, hda_info_zeile(0), 0);
        wg_text(x + 8, d + 70, hda_info_zeile(1), 0);
        wg_text(x + 8, d + 84, hda_info_zeile(2), 0);
        wg_text(x + 8, d + 98, hda_info_zeile(3), 0);
        for (int i = 0; i < 6; i++) wg_text(x + 8, d + 118 + 14 * i, hda_versuch_zeile(i), 0);
    }

    wg_knopf(x + 8,   y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + 106, y + (int32_t)h - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);

    if (!audio_verfuegbar()) {
        wg_text(x + 8, y + (int32_t)h - 12 - WG_KNOPF_H - 18, "Keine Audio-Hardware gefunden.", 1);
    }
}

static void toene_event(int id, int type, int p1, int p2);
/* Kein Fenster-Resize im WM: Fenster mit der anderen Hoehe neu anlegen
 * (Staging-Daten sind statisch und bleiben erhalten). */
static void toene_fenster_neu(void) {
    if (toene_win_id >= 0) wm_destroy_window(toene_win_id);
    toene_win_id = wm_create_window("Toene", 180, 90, TOENE_W, toene_details ? TOENE_H : TOENE_H_KLEIN, 0);
    if (toene_win_id >= 0) {
        wm_set_paint_callback(toene_win_id, toene_paint);
        wm_set_event_callback(toene_win_id, toene_event);
    }
    wm_mark_dirty();
}

static void toene_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        audio_set_volume(toene_lautstaerke_alt);   /* Abbrechen-Verhalten, siehe Kommentar oben */
        wm_destroy_window(id);
        toene_win_id = -1;
        return;
    }
    if (type != WM_EVENT_CLICK) return;

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    uint32_t listen_h = 6 * WG_ZEILE_H + 4;
    if (wg_liste_klick(&toene_liste, 8, 24, cw - 16, listen_h, rx, ry) >= 0) {
        wm_mark_dirty();
        return;
    }

    int32_t reihe_y = 24 + (int32_t)listen_h + 8;
    if (wg_knopf_getroffen(8, reihe_y, 110, WG_KNOPF_H, rx, ry)) {
        if (toene_liste.ausgewaehlt >= 0) dialog_datei_oeffnen("*.WAV", toene_zuordnen_callback);
        return;
    }
    if (wg_knopf_getroffen(126, reihe_y, 90, WG_KNOPF_H, rx, ry)) {
        int i = toene_liste.ausgewaehlt;
        if (i >= 0 && i < SYSTEMKLANG_ANZAHL) {
            toene_staging_pfade[i][0] = 0;
            toene_zeile_aktualisieren(i);
            wm_mark_dirty();
        }
        return;
    }
    if (wg_knopf_getroffen(224, reihe_y, 90, WG_KNOPF_H, rx, ry)) {
        int i = toene_liste.ausgewaehlt;
        if (i >= 0 && i < SYSTEMKLANG_ANZAHL) {
            if (toene_staging_pfade[i][0]) {
                int r = systemklang_datei_async(toene_staging_pfade[i]);
                text_an(toene_meldung, 0, (r == 0) ? "Wiedergabe gestartet." : "Nicht moeglich (laeuft schon ein Klang?)", sizeof(toene_meldung));
                text_an(toene_diag1, 0, hda_diagnose_zeile(0), sizeof(toene_diag1));
                text_an(toene_diag2, 0, hda_diagnose_zeile(1), sizeof(toene_diag2));
                text_an(toene_diag3, 0, hda_diagnose_zeile(2), sizeof(toene_diag3));
            } else {
                text_an(toene_meldung, 0, "Kein Klang zugeordnet.", sizeof(toene_meldung));
            }
            wm_mark_dirty();
        }
        return;
    }

    int32_t lautst_y = reihe_y + WG_KNOPF_H + 16;
    uint8_t neue_lautstaerke;
    if (toene_slider_getroffen(110, lautst_y - 2, 200, rx, ry, &neue_lautstaerke)) {
        audio_set_volume(neue_lautstaerke);
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(8, lautst_y + 64, 110, WG_KNOPF_H, rx, ry)) {
        toene_details = !toene_details;
        toene_fenster_neu();
        return;
    }

    if (wg_haekchen_getroffen(8, lautst_y + 40, "Systemklaenge aktiviert", rx, ry)) {
        toene_staging_aktiviert = !toene_staging_aktiviert;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen(8, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        for (int i = 0; i < SYSTEMKLANG_ANZAHL; i++) {
            systemklang_pfad_setzen((enum systemklang_ereignis)i, toene_staging_pfade[i]);
        }
        systemklaenge_aktiviert_setzen(toene_staging_aktiviert);
        systemklaenge_speichern();
        wm_destroy_window(id);
        toene_win_id = -1;
        return;
    }
    if (wg_knopf_getroffen(106, (int32_t)ch - 12 - WG_KNOPF_H, 90, WG_KNOPF_H, rx, ry)) {
        audio_set_volume(toene_lautstaerke_alt);
        wm_destroy_window(id);
        toene_win_id = -1;
        return;
    }
}

void programm_toene_open(void) {
    if (toene_win_id >= 0) { wm_focus_window(toene_win_id); return; }

    toene_geladen_in_staging();
    toene_staging_aktiviert = systemklaenge_aktiviert();
    toene_lautstaerke_alt = audio_get_volume();
    toene_meldung[0] = 0; toene_diag1[0] = 0; toene_diag2[0] = 0; toene_diag3[0] = 0;
    wg_liste_init(&toene_liste, toene_zeilen_zeiger, SYSTEMKLANG_ANZAHL);

    toene_details = 0;
    toene_fenster_neu();
}

/* ═══ Startmenue "Programme": dynamische Untermenues ═══
 * art 0 = installierte Programme (Pakete, C:\PROGRAMME(Ix64)), art 1 = portable .ELF aus \Programme.
 * Wird beim Aufklappen der Kategorie neu gelesen (startmenu_dyn_neu), nicht bei jedem Zeichnen. */
#define STARTDYN_MAX 48
#define STARTDYN_NAME 24
/* Listen (Nov 2026, Startmenue mit Untermenues je Benutzergruppe):
   0 = installierte Programme fuer alle Benutzer, 1 = portable fuer alle Benutzer,
   2 = installierte nur fuer den aktuellen Benutzer, 3 = portable nur fuer den aktuellen Benutzer */
#define STARTDYN_LISTEN 4
static char  startdyn_name[STARTDYN_LISTEN][STARTDYN_MAX][STARTDYN_NAME];
static char  startdyn_pfad[STARTDYN_LISTEN][STARTDYN_MAX][VFS_MAX_PATH];
static int   startdyn_n[STARTDYN_LISTEN];

static void startdyn_titel(char* out, const char* src, int ohne_elf) {
    int n = 0; while (src[n]) n++;
    if (ohne_elf && n > 4 && (cmp_ohne_gross_lokal(src + n - 4, ".ELF") == 0 || cmp_ohne_gross_lokal(src + n - 4, ".EXE") == 0)) n -= 4;
    int alle_gross = 1;
    for (int i = 0; i < n; i++) if (src[i] >= 'a' && src[i] <= 'z') alle_gross = 0;
    int p = 0;
    for (int i = 0; i < n && p < STARTDYN_NAME - 1; i++) {
        char c = src[i];
        if (ohne_elf && alle_gross && i > 0 && c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out[p++] = c;
    }
    out[p] = 0;
}

static void startdyn_einfuegen_ab(int art, int von, const char* titel, const char* pfad) {   /* alphabetisch sortiert, ab Index von */
    if (startdyn_n[art] >= STARTDYN_MAX) return;
    int pos = startdyn_n[art];
    while (pos > von && cmp_ohne_gross_lokal(startdyn_name[art][pos - 1], titel) > 0) pos--;
    for (int i = startdyn_n[art]; i > pos; i--) {
        for (int q = 0; q < STARTDYN_NAME; q++) startdyn_name[art][i][q] = startdyn_name[art][i - 1][q];
        for (int q = 0; q < VFS_MAX_PATH; q++) startdyn_pfad[art][i][q] = startdyn_pfad[art][i - 1][q];
    }
    int q = 0; while (titel[q] && q < STARTDYN_NAME - 1) { startdyn_name[art][pos][q] = titel[q]; q++; } startdyn_name[art][pos][q] = 0;
    q = 0; while (pfad[q] && q < VFS_MAX_PATH - 1) { startdyn_pfad[art][pos][q] = pfad[q]; q++; } startdyn_pfad[art][pos][q] = 0;
    startdyn_n[art]++;
}
static void startdyn_einfuegen(int art, const char* titel, const char* pfad) { startdyn_einfuegen_ab(art, 0, titel, pfad); }

void startmenu_dyn_neu(void) {
    for (int i = 0; i < STARTDYN_LISTEN; i++) startdyn_n[i] = 0;
    {
        static paket_prog pp[PAKET_MAX];
        int np = paket_programme(pp, PAKET_MAX);
        for (int i = 0; i < np; i++) {
            char t[STARTDYN_NAME]; startdyn_titel(t, pp[i].titel, 0);
            startdyn_einfuegen(pp[i].bereich ? 2 : 0, t, pp[i].pfad);
        }
    }
    /* Portable Programme: \Programme (alle Benutzer) und C:\BENUTZER\<Name>\Programme(Be) (nur aktueller Benutzer) */
    {
        const char* wer = konten_aktueller_benutzer();
        int benutzer_da = wer && wer[0];
        char ben[VFS_MAX_PATH]; ben[0] = 0;
        if (benutzer_da) { profil_ordner_pfad(wer, ben, sizeof ben); int l = (int)strlen(ben); const char* t = "Programme(Be)"; for (int k = 0; t[k] && l < VFS_MAX_PATH - 1; k++) ben[l++] = t[k]; ben[l] = 0; }
        for (int pass = 0; pass < (benutzer_da ? 2 : 1); pass++) {
            const char* basis = pass == 0 ? "\\Programme" : ben;
            int liste = pass == 0 ? 1 : 3;
            int dh = vfs_opendir(basis);
            if (dh < 0) continue;
            struct vfs_dirent e;
            while (startdyn_n[liste] < STARTDYN_MAX && vfs_readdir(dh, &e) == 0) {
                if (e.attributes & 0x10) continue;
                int n = 0; while (e.name[n]) n++;
                if (n < 5 || (cmp_ohne_gross_lokal(e.name + n - 4, ".ELF") != 0 && cmp_ohne_gross_lokal(e.name + n - 4, ".EXE") != 0)) continue;   /* .EXE = Windows-Programm */
                char t[STARTDYN_NAME]; startdyn_titel(t, e.name, 1);
                char pf[VFS_MAX_PATH]; int p = 0;
                for (int k = 0; basis[k] && p < VFS_MAX_PATH - 2; k++) pf[p++] = basis[k];
                pf[p++] = '\\';
                for (int k = 0; e.name[k] && p < VFS_MAX_PATH - 1; k++) pf[p++] = e.name[k];
                pf[p] = 0;
                startdyn_einfuegen(liste, t, pf);
            }
            vfs_closedir(dh);
        }
    }
}

int startmenu_dyn_anzahl(int art) { return (art >= 0 && art < STARTDYN_LISTEN) ? startdyn_n[art] : 0; }
const char* startmenu_dyn_name(int art, int i) {
    if (art < 0 || art >= STARTDYN_LISTEN || i < 0 || i >= startdyn_n[art]) return "";
    return startdyn_name[art][i];
}
const char* startmenu_dyn_pfad(int art, int i) {   /* Dez 2026: fuer das Symbol im Startmenue (symbole.c) */
    if (art < 0 || art >= STARTDYN_LISTEN || i < 0 || i >= startdyn_n[art]) return "";
    return startdyn_pfad[art][i];
}
void startmenu_dyn_starten(int art, int i) {
    if (art < 0 || art >= STARTDYN_LISTEN || i < 0 || i >= startdyn_n[art]) return;
    if (!startdyn_pfad[art][i][0]) return;
    int r = programm_run_elf(startdyn_pfad[art][i]);
    if (r == ELF_ERR_ABGESICHERT)
        programm_hinweis_open(startdyn_name[art][i], "Nicht verfuegbar:", "Abgesicherter/Offline-Modus.", "");
    else if (r < 0)
        programm_hinweis_open(startdyn_name[art][i], "Das Programm liess sich nicht starten.", elf_fehlertext(r), "");
}
