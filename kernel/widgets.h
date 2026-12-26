/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WIDGETS_H
#define WIDGETS_H

#include <stdint.h>

/*
 * Dialogelemente im Win95-Stil
 *
 * Bisher hat jedes Programm seine Knöpfe und Auswahlfelder selbst
 * gezeichnet und die Klicks selbst ausgewertet. Bei drei Programmen
 * geht das noch; ab der Systemsteuerung mit ihren neun Applets
 * wäre es Verschwendung.
 *
 * Diese Bausteine übernehmen beides: Zeichnen und Treffer prüfen.
 * Die Programme behalten ihren Zustand selbst — die Bausteine
 * merken sich nichts, außer dem Textfeld, das einen Puffer braucht.
 *
 * Alle Koordinaten sind relativ zum Zeichenursprung des Fensters,
 * so wie ihn der Paint-Callback bekommt.
 */

/* ─── Farben (0x00RRGGBB) ─── */
#define WG_HINTERGRUND   0x00C0C0C0
#define WG_TEXT          0x00000000
#define WG_TEXT_GRAU     0x00808080
#define WG_FELD          0x00FFFFFF
#define WG_AUSWAHL       0x00000080
#define WG_AUSWAHL_TEXT  0x00FFFFFF

/* ─── Maße ─── */
#define WG_ZEILE_H       16     /* Höhe einer Listenzeile */
#define WG_KNOPF_H       24
#define WG_FELD_H        20
#define WG_KAESTCHEN     13     /* Kantenlänge von Häkchen/Punkt */

/* ═══ Knopf ═══ */
void wg_knopf(int32_t x, int32_t y, uint32_t w, uint32_t h,
              const char* text, int gedrueckt, int aktiv);

/* Dreistufige Rueckmeldung (Win95): normal / Zeiger darueber (grauer Rahmen) /
 * gedrueckt (versenkt). Der Zustand kommt vom Fenstersystem (nur im Kernel;
 * in Userspace-Programmen bleibt alles beim Alten). */
void wg_maus_zustand(int32_t mx, int32_t my, int links_unten, int32_t start_x, int32_t start_y, int start_gueltig);
void wg_reg_leeren(void);
void wg_reg_bereich_leeren(int32_t x, int32_t y, int32_t w, int32_t h);
void wg_reg_fenster(int id);
/* Fenster-Zwischenpuffer (wm.c): wird ein Fensterinhalt nicht neu gezeichnet, sondern aus dem Puffer kopiert,
 * fehlen die beim Zeichnen gemachten Anmeldungen (Knoepfe, Zeigerformen) bzw. stehen nach einem Verschieben an
 * der alten Stelle. Schnappschuss nach dem Zeichnen (relativ zu ox/oy), Zurueckspielen beim Kopieren. */
#define WG_SCHNAPP_KN 64
#define WG_SCHNAPP_ZB 32
struct wg_reg_schnapp {
    int n_kn, n_zb;
    struct { int32_t x, y, w, h; } kn[WG_SCHNAPP_KN];
    struct { int32_t x, y, w, h; int form; } zb[WG_SCHNAPP_ZB];
    int voll;   /* 1 = mehr Anmeldungen als Platz: Puffer dieses Fensters nicht benutzen */
};
void wg_reg_schnappschuss(int fenster, int32_t ox, int32_t oy, struct wg_reg_schnapp* s);
void wg_reg_zurueckspielen(int fenster, int32_t ox, int32_t oy, const struct wg_reg_schnapp* s);
/* Dauerhafte Anmeldungen (Listen-Mausrad, Mausfelder, Textfelder) eines Fensters um dx/dy verschieben. */
void wg_fenster_versetzen(int fenster, int32_t dx, int32_t dy);
void wg_zeiger_bereich(int32_t x, int32_t y, int32_t w, int32_t h, int form);   /* Form = enum cursor_form */
void wg_zeiger_rahmen_ende(void);   /* nur Benutzerraum (w95lib) */
int  wg_zeiger_form(int32_t mx, int32_t my, int fenster_id);                  /* -1 = keine */
int  wg_reg_treffer(int32_t mx, int32_t my, int fenster_id, int32_t* x, int32_t* y, int32_t* w, int32_t* h);
int  wg_reg_gedrueckt_gezeichnet(void);   /* 1 = der gedrueckte Zustand wurde seit dem letzten Druecken gezeichnet */
void wg_reg_gezeichnet_zuruecksetzen(void);

/* Trifft ein Klick den Knopf? */
int  wg_knopf_getroffen(int32_t x, int32_t y, uint32_t w, uint32_t h,
                        int32_t mx, int32_t my);

/* ═══ Häkchenfeld ═══ */
void wg_haekchen(int32_t x, int32_t y, const char* text,
                 int gesetzt, int aktiv);
int  wg_haekchen_getroffen(int32_t x, int32_t y, const char* text,
                           int32_t mx, int32_t my);

/* ═══ Auswahlpunkt (nur einer je Gruppe) ═══ */
void wg_punkt(int32_t x, int32_t y, const char* text,
              int gesetzt, int aktiv);
int  wg_punkt_getroffen(int32_t x, int32_t y, const char* text,
                        int32_t mx, int32_t my);

/* ═══ Textfeld ═══
 *
 * Der Zustand gehört dem Programm. Das Feld zeichnet nur und
 * verarbeitet Tastendrücke.
 */
struct wg_textfeld {
    char     text[128];
    uint32_t laenge;
    uint32_t cursor;        /* Schreibmarke */
    int      aktiv;         /* hat die Eingabe? */
    int      maskiert;      /* 1 = Zeichen als '*' zeichnen (Kennwortfelder) */
    /* Markierung (dunkelblau). Gilt nur, solange cursor/laenge so stehen wie beim letzten Setzen; aendert ein Programm Text oder
     * Schreibmarke direkt, verfaellt sie von selbst. Nicht von Hand setzen: wg_textfeld_markieren(). */
    uint32_t anker;         /* anderes Ende der Markierung */
    uint32_t sel_cursor;    /* Schreibmarke beim Setzen */
    uint32_t sel_laenge;    /* Textlaenge beim Setzen */
};

void wg_textfeld_init(struct wg_textfeld* f, const char* vorgabe);
void wg_textfeld_zeichnen(struct wg_textfeld* f, int32_t x, int32_t y,
                          uint32_t w);
int  wg_textfeld_getroffen(int32_t x, int32_t y, uint32_t w,
                           int32_t mx, int32_t my);

/* Tastendruck verarbeiten. Rückgabe: 1 = Eingabe verändert,
 * 2 = Eingabetaste gedrückt, 0 = nichts passiert.
 * Wie in Windows 95: Pfeile (mit Strg wortweise), Pos1/Ende, Entf, Rücktaste, Umschalt = markieren,
 * Strg+A alles, Strg+C kopieren, Strg+X ausschneiden, Strg+V einfügen (systemweite Zwischenablage; Kennwortfelder kopieren nie).
 * Eingaben ersetzen die Markierung. Rückgabe 1 auch, wenn sich nur Schreibmarke/Markierung bewegt hat (neu zeichnen). */
int  wg_textfeld_taste(struct wg_textfeld* f, char c);
/* Markierung setzen (anker .. cursor) bzw. lesen (1 = es ist etwas markiert) bzw. alles markieren */
void wg_textfeld_markieren(struct wg_textfeld* f, uint32_t anker, uint32_t cursor);
int  wg_textfeld_markierung(const struct wg_textfeld* f, uint32_t* von, uint32_t* bis);
void wg_textfeld_alles(struct wg_textfeld* f);
/* Maus: Druck setzt die Schreibmarke (Doppelklick = Wort), Ziehen markiert. fenster = Nummer wie bei wg_reg_fenster,
 * mx/my = Koordinaten wie beim Zeichnen. art 0 = Druck, 1 = Bewegung bei gedrueckter Taste, 2 = Loslassen. 1 = ein Textfeld war betroffen. */
int  wg_textfeld_maus(int fenster, int32_t mx, int32_t my, int art);
void wg_textfeld_fenster_vergessen(int fenster);
int  wg_textfeld_aktiv_in(int fenster);
/* Eigene Eingabeflaeche (z.B. Editor-Textbereich): beim Zeichnen anmelden. Druck, Ziehen und Loslassen in der Flaeche rufen cb(ctx, art, mx, my)
 * (art 0 Druck, 1 Ziehen, 2 Loslassen; Koordinaten wie beim Zeichnen). Gilt fuer das Fenster aus wg_reg_fenster. */
void wg_maus_flaeche(int32_t x, int32_t y, int32_t w, int32_t h, void (*cb)(int ctx, int art, int32_t mx, int32_t my), int ctx);
/* Anbindung an System (Kernel: clipboard.c/keyboard; Benutzerraum: w95lib). Ohne Anbindung: keine Zwischenablage, keine Umschalt-/Strg-Tasten. */
int  wg_hook_mods(void);                          /* Bit0 Strg, Bit1 Umschalt */
uint64_t wg_hook_ticks(void);                     /* 100 Hz */
void wg_hook_zw_setzen(const char* text);
const char* wg_hook_zw_lesen(void);               /* NULL = kein Text in der Ablage */

/* ═══ Liste ═══
 *
 * Zeigt Einträge untereinander, einer kann ausgewählt sein.
 * Bei mehr Einträgen als Platz wird gescrollt.
 */
struct wg_liste {
    const char** eintraege;
    int          anzahl;
    int          ausgewaehlt;    /* -1 = keiner */
    int          erster;         /* oberster sichtbarer Eintrag */
    int          sichtbar;       /* wie viele passen hinein */
    int          sel_gesehen;    /* Auswahl, fuer die zuletzt "sichtbar halten" lief (damit Rad-Scrollen nicht zurueckspringt) */
};

void wg_liste_init(struct wg_liste* l, const char** eintraege, int anzahl);
/* Fuellfarbe von Listen, Textfeldern und Haekchen/Punkten (Vorgabe WG_FELD = weiss). Fenster mit komplett grauem Hintergrund setzen WG_HINTERGRUND
 * waehrend des Zeichnens und stellen WG_FELD danach wieder her. */
extern uint32_t wg_feld_farbe;
void wg_liste_zeichnen(struct wg_liste* l, int32_t x, int32_t y,
                       uint32_t w, uint32_t h);

/* Klick verarbeiten. Rückgabe: Index des getroffenen Eintrags,
 * oder -1 wenn daneben. */
int  wg_liste_klick(struct wg_liste* l, int32_t x, int32_t y,
                    uint32_t w, uint32_t h, int32_t mx, int32_t my);

/* Um n Zeilen rollen (negativ = nach oben) */
void wg_liste_rollen(struct wg_liste* l, int n);

/* Mausrad fuer Listen: alle von wg_liste_zeichnen() gezeichneten Listen
 * merken sich Fenster + Bildschirmrechteck. wm_handle_wheel() ruft
 * wg_liste_rad() auf, bevor es dem Fenster ein WM_EVENT_SCROLL schickt —
 * Rueckgabe 1 = eine Liste unter dem Zeiger hat gescrollt (3 Zeilen je
 * Raste, positiv = nach unten). wg_zeichen_fenster setzt der
 * Fenstermanager vor jedem on_paint(); wg_liste_fenster_vergessen()
 * raeumt vor dem Neuzeichnen die alten Eintraege dieses Fensters ab. */
extern int wg_zeichen_fenster;
void wg_liste_fenster_vergessen(int win);
int  wg_liste_rad(int win, int32_t mx, int32_t my, int rasten);

/* ═══ Vertikale Bildlaufleiste (Pfeile oben/unten, Spur, ziehbarer Schieber) ═══
 * Einheiten frei waehlbar (Zeilen, Pixel): gesamt = Gesamtumfang,
 * sichtbar = was gleichzeitig passt, pos = erstes sichtbares (0..gesamt-sichtbar). */
#define WG_ROLLBALKEN_B 16
void wg_rollbalken_zeichnen(int32_t x, int32_t y, uint32_t h, int gesamt, int sichtbar, int pos);
/* Klick: Rueckgabe 1 = die Leiste wurde getroffen, *pos ist angepasst (Pfeil = +-schritt,
 * Spur = +-sichtbar). Wurde der Schieber gegriffen, steht in *zieh_versatz der Abstand
 * Griffpunkt-Schieberoberkante (sonst -1) — fuer wg_rollbalken_ziehen(). */
int  wg_rollbalken_klick(int32_t x, int32_t y, uint32_t h, int gesamt, int sichtbar, int schritt,
                         int* pos, int* zieh_versatz, int32_t mx, int32_t my);
/* Waehrend des Ziehens: neue pos aus der Mausposition my. */
int  wg_rollbalken_ziehen(int32_t y, uint32_t h, int gesamt, int sichtbar, int zieh_versatz, int32_t my);
/* Waagerechte Leiste (Hoehe WG_ROLLBALKEN_B), gleiche Bedeutung der Parameter mit x/w/mx statt y/h/my */
void wg_rollbalken_h_zeichnen(int32_t x, int32_t y, uint32_t w, int gesamt, int sichtbar, int pos);
int  wg_rollbalken_h_klick(int32_t x, int32_t y, uint32_t w, int gesamt, int sichtbar, int schritt,
                           int* pos, int* zieh_versatz, int32_t mx, int32_t my);
int  wg_rollbalken_h_ziehen(int32_t x, uint32_t w, int gesamt, int sichtbar, int zieh_versatz, int32_t mx);

/* Haekchenliste mit Bildlaufleiste: beliebig viele Zeilen, Haekchen je Zeile. Koordinaten beim Zeichnen: ox/oy =
 * Ursprung des Fensterinhalts, lx/ly = Lage darin; Klick, Ziehen und Rad rechnen mit Fensterinhalt-Koordinaten. */
#define WG_HAKLISTE_H(zeilen) ((zeilen) * WG_ZEILE_H + 4)
struct wg_hakliste {
    int erster, zieh;                 /* oberste sichtbare Zeile; zieh: Schiebergriff + 1 (0 = nicht gezogen) */
    int lx, ly, w, zeilen, anzahl;    /* zuletzt gezeichnet (zeilen 0 = nicht sichtbar) */
};
void wg_hakliste_zeichnen(struct wg_hakliste* l, int32_t ox, int32_t oy, int lx, int ly, int w, int zeilen,
                          int anzahl, const int* gesetzt, void (*text)(int i, char* out, int max));
/* Rueckgabe: Index der umgeschalteten Zeile, -2 = gerollt, -1 = daneben */
int  wg_hakliste_klick(struct wg_hakliste* l, int* gesetzt, int32_t mx, int32_t my);
void wg_hakliste_rad(struct wg_hakliste* l, int rasten);
int  wg_hakliste_ziehen(struct wg_hakliste* l, int32_t my);   /* 1 = gerollt */

/* ═══ Rahmen mit Beschriftung ═══ */
void wg_gruppe(int32_t x, int32_t y, uint32_t w, uint32_t h,
               const char* titel);

/* ═══ Beschriftung ═══ */
uint32_t wg_text_breite(const char* t);   /* Breite des uebersetzten Texts in Pixeln */
void wg_text(int32_t x, int32_t y, const char* text, int grau);

#endif /* WIDGETS_H */
