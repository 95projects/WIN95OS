/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CSS_H
#define CSS_H

#include "html.h"

/*
 * CSS-Engine des Browsers: Parser, Selektoren, Kaskade.
 *
 * Unterstuetzt (Auswahl): Typ-, Klassen-, ID-, Attribut-Selektoren, Nachfahren-/Kind-/Geschwister-Kombinatoren,
 * :not/:is/:where, :first-child/:last-child/:nth-child/:only-child/:root/:empty/:checked/:disabled/...,
 * ::before/::after (content: "Text"), Spezifitaet, !important, @media (Breite/Hoehe/Farbschema), @supports,
 * @import-Zeilen werden uebersprungen, Variablen (--x, var()), calc()/min()/max()/clamp(), Einheiten
 * px/em/rem/%/vw/vh/pt/..., Farben (Name, #hex, rgb(), hsl(), alpha), Kurzschreibweisen (margin, padding,
 * border, background, font, flex, grid-*...). Vorgabe-Stylesheet des Browsers (user agent) und
 * HTML-Attribute (bgcolor, width, align, ...) werden vor den Autorenregeln angewandt.
 *
 * Zusaetzlich: transform/translate/rotate/scale, filter, backdrop-filter, transition-*, animation-* mit @keyframes, column-Eigenschaften, break-inside.
 * Nicht unterstuetzt: :hover/:focus (greifen nie), Schriftarten (es gibt nur eine Bitmap-Schrift, siehe text.h), Zaehler.
 */

struct css_stylesheet;

/* Parst CSS-Text (mehrere Stylesheets einfach hintereinander). Gibt 0 bei Speicherfehler zurueck. */
struct css_stylesheet* css_parsen(const char* text);
void css_stylesheet_freigeben(struct css_stylesheet* sheet);

/* Sichtbarer Bereich (fuer @media, vw/vh) */
void css_viewport_setzen(int breite, int hoehe);
void css_zoom_setzen(int prozent);   /* Seitenzoom 25..500 %, wirkt beim naechsten Layout */
int  css_zoom_prozent(void);

/* Beginnt einen neuen Stilberechnungs-Durchlauf (gibt den Arbeitsspeicher des letzten frei). */
void css_durchlauf_beginnen(struct css_stylesheet* autor);

/* Berechnet den Stil von knoten aus Vorgabe-Stylesheet, HTML-Attributen, Autorenregeln und style="..."
 * unter Beachtung der Vererbung. parent = Stil des Elternknotens (0 fuer die Wurzel). Fuer Textknoten wird nur
 * geerbt. pseudo: 0 = Element, 1 = ::before, 2 = ::after (liefert 0, wenn es keine passende Regel gibt). */
int css_stil_berechnen(struct dom_node* knoten, const struct style* parent, struct style* out, int pseudo);

/* Zustand fuer :hover / :active (Fokus kommt aus formular.h: form_fokus). Wechsel merkt sich ein Flag, das der Browser abholt
 * (css_zustand_geaendert_holen) und dann neu layoutet -- aber nur, wenn es solche Regeln gibt (css_zustandsregeln_da). */
struct dom_node;
void css_zustand_setzen(struct dom_node* hover, struct dom_node* active);
/* Welche Teile des Baums aendern sich, wenn sich fuer e die Zustaende (ZZ_*) aendern? Liefert ZA_*-Bits. */
#define ZZ_HOVER  1
#define ZZ_ACTIVE 2
#define ZZ_FOKUS  4
#define ZA_SELBST 1   /* e selbst */
#define ZA_UNTER  2   /* auch Nachfahren */
#define ZA_GESCHW 4   /* nachfolgende Geschwister */
#define ZA_VOLL   8   /* :has() u. ae.: nur ein ganzes Layout hilft */
int  css_zustand_art(struct css_stylesheet* autor, struct dom_node* e, int zustaende);
void css_zustand_melden(void);                 /* z. B. Fokus gewechselt */
int  css_zustandsregeln_da(void);
extern int (*css_besucht_fn)(struct dom_node* a);   /* :visited / :link; 0 = nichts besucht */
void css_zustand_vergessen(struct dom_node* n);   /* Knoten wird freigegeben (html.c) */
extern void (*css_knoten_vergessen_fn)(struct dom_node* n);
void css_zustandsregeln_loeschen(void);        /* beim Seitenwechsel */
int  css_zustand_geaendert_holen(void);        /* 1 = seit dem letzten Aufruf geaendert (setzt zurueck) */
extern struct dom_node* css_z_hover;
extern struct dom_node* css_z_active;

/* Einzelnen Deklarationstext ("a:b;c:d") auf einen Stil anwenden (fuer style="..." und JavaScript). */
void css_inline_anwenden(const char* text, struct style* stil);

/* Nummer i der @import-Adressen eines Stylesheets (Laenge als Rueckgabe, 0 = keine) */
int css_import_holen(struct css_stylesheet* sheet, int i, const char** url);

/* Passt der Selektor (Liste) auf das Element? (querySelector/matches) */
int css_selektor_passt(struct dom_node* knoten, const char* selektor);

struct css_sel;
struct css_sel* css_sel_parsen(const char* selektor);
int  css_sel_passt(const struct css_sel* s, struct dom_node* n);
void css_sel_frei(struct css_sel* s);

/* Stylesheet einer Schattenwurzel setzen (Schatten-DOM): eigener Gueltigkeitsbereich */
struct dom_node;
void css_schatten_sheet(struct dom_node* root, const char* text);

/* Schluesselbilder (@keyframes): Zugriff fuer die Animationsverwaltung (cssanim.c) */
struct css_kf;
struct style;
const struct css_kf* css_kf_finden(const char* name, int nl);
int  css_kf_anzahl(const struct css_kf* k);
int  css_kf_offset(const struct css_kf* k, int i);
int  css_kf_stufe_anwenden(const struct css_kf* k, int i, struct style* st, const struct style* parent, int* props, int maxp);
int  css_wert_anwenden(struct style* st, const struct style* parent, const char* name, int nlen, const char* val, int vlen);

#endif /* CSS_H */
