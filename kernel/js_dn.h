/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef JS_DN_H
#define JS_DN_H

/*
 * DOM-Dienste fuer die JavaScript-Anbindung (js_dom.c). Reine C-Schnittstelle ohne Kernel-Header, damit qjs_dom.c
 * (mit QuickJS und der Mini-libc) sie benutzen kann. Knoten sind undurchsichtige Zeiger (struct dom_node*).
 * Zeichenketten, die als "char*" zurueckkommen, gehoeren dem Aufrufer und werden mit dn_frei() freigegeben;
 * "const char*" gelten bis zur naechsten Aenderung des Baums.
 */
#include <stddef.h>

struct dom_node;
#define DN_TREFFER_MAX 8192

void dn_start(struct dom_node* doc, const char* url);
void dn_ende(void);
extern struct dom_node* dn_dok;
extern int dn_dirty;
extern void (*dn_wrapper_frei)(struct dom_node*);   /* wird vor dem Freigeben jedes Knotens gerufen */
extern struct dom_node* dn_fokus_alt;
extern char dn_fokus_wert[200];

void  dn_frei(char* p);
void  dn_msg(const char* zeile);
void  dn_fehler_zaehlen(void);
const char* dn_url(void);
void  dn_url_setzen(const char* u);
unsigned long long dn_ms(void);            /* Millisekunden seit dem Start (100-Hz-Zeitgeber) */
int   dn_wa_oeffnen(unsigned rate);          /* Web Audio: Ausgang oeffnen (0 ok, -1 keine Hardware, -2 belegt, -3 Speicher) */
unsigned dn_wa_schreiben(const short* frames, unsigned n);   /* interleaved Stereo int16; angenommene Frames, 0xFFFFFFFF = nicht offen */
unsigned dn_wa_gefuellt(void);
void  dn_wa_schliessen(void);
const char* dn_zw_lesen(void);              /* Text der System-Zwischenablage oder NULL */
void  dn_zw_setzen(const char* text);
unsigned long long dn_wall_ms(void);       /* Uhrzeit (RTC) in ms seit 1970 */

void  dn_jsobj_reset(void);                /* alle Wrapper-Zeiger im Baum loeschen */
void* dn_jsobj(struct dom_node* n);
void  dn_jsobj_setzen(struct dom_node* n, void* p);

int   dn_typ(struct dom_node* n);          /* 1 Element, 3 Text, 8 Kommentar, 9 Dokument, 11 Fragment */
const char* dn_tag(struct dom_node* n);    /* klein geschrieben */
struct dom_node* dn_eltern(struct dom_node* n);
struct dom_node* dn_erstes(struct dom_node* n);
struct dom_node* dn_letztes(struct dom_node* n);
struct dom_node* dn_naechstes(struct dom_node* n);
struct dom_node* dn_vorheriges(struct dom_node* n);

const char* dn_attr(struct dom_node* n, const char* name);
void  dn_attr_set(struct dom_node* n, const char* name, const char* wert);
void  dn_attr_del(struct dom_node* n, const char* name);
int   dn_attr_nr(struct dom_node* n, int i, const char** name, const char** wert);

struct dom_node* dn_schatten_neu(struct dom_node* host);
struct dom_node* dn_schatten_wurzel(struct dom_node* host);
struct dom_node* dn_schatten_host(struct dom_node* root);
struct dom_node* dn_wurzel_von(struct dom_node* n);        /* Schattenwurzel, in deren Baum n liegt (sonst 0) */
void  dn_kinder_leeren(struct dom_node* e);                /* alle Kinder entfernen (wie innerHTML = '') */
void  dn_schatten_adopt(struct dom_node* root, const char* t);
int   dn_anhaengen(struct dom_node* e, struct dom_node* k);
int   dn_vor(struct dom_node* e, struct dom_node* k, struct dom_node* ref);
void  dn_loesen(struct dom_node* k);
int   dn_vorfahr(struct dom_node* a, struct dom_node* n);
struct dom_node* dn_klon(struct dom_node* n, int tief);
struct dom_node* dn_neu_el(const char* tag);
struct dom_node* dn_neu_text(const char* s);
struct dom_node* dn_neu_komm(const char* s);
struct dom_node* dn_neu_xml(int kind, const char* name, const char* data);
void  dn_attr_set_roh(struct dom_node* n, const char* name, const char* wert);
/* eigenes Dokument (DOMParser, createHTMLDocument): ganzer HTML-Text, xml = XHTML-Regeln; Wurzel DOM_DOKUMENT */
struct dom_node* dn_neu_dok(const char* html, int xml);
/* Element liegt in einem <svg> (und nicht in dessen <foreignObject>) */
int dn_im_svg(struct dom_node* n);

char* dn_textcontent(struct dom_node* n);
void  dn_textcontent_set(struct dom_node* n, const char* s);
const char* dn_data(struct dom_node* n);
void  dn_data_set(struct dom_node* n, const char* s);
char* dn_innerhtml(struct dom_node* n);
char* dn_outerhtml(struct dom_node* n);
void  dn_innerhtml_set(struct dom_node* n, const char* s);
void  dn_html_einfuegen(struct dom_node* e, struct dom_node* ref, const char* s);   /* geparste Knoten vor ref (0 = ans Ende) */
void  dn_schreiben(const char* html);       /* document.write */

int   dn_passt(struct dom_node* n, const char* sel);
int   dn_suche(struct dom_node* wurzel, const char* sel, int nur_erstes);   /* Anzahl; Ergebnis in dn_treffer */
extern struct dom_node* dn_treffer[DN_TREFFER_MAX];
struct dom_node* dn_id(struct dom_node* wurzel, const char* id);
struct dom_node* dn_dok_finden(const char* tag);

const char* dn_wert(struct dom_node* n);           /* 0 = kein Feld */
int   dn_wert_set(struct dom_node* n, const char* s);
int   dn_haken(struct dom_node* n);
void  dn_haken_set(struct dom_node* n, int v);
int   dn_sel(struct dom_node* n);
void  dn_sel_set(struct dom_node* n, int i);
int   dn_ist_feld(struct dom_node* n);
int   dn_ist_steuer(struct dom_node* n);
struct dom_node* dn_fokus(void);
void  dn_fokus_set(struct dom_node* n);
void  dn_formular_reset(struct dom_node* f);
int   dn_klick_std(struct dom_node* n);            /* Standardaktion eines Klicks; 1 = Haken/Auswahlpunkt hat sich geaendert */
void  dn_submit(struct dom_node* n);
void  dn_nav(const char* url);
void  dn_tab(const char* url);   /* window.open: Adresse in neuem Tab oeffnen */
int   dn_schrift(const char* name, int stil, const uint8_t* d, uint32_t n);   /* FontFace-Daten registrieren */
void  dn_anker(const char* url, const char* id);   /* Seite soll zum Anker springen (id leer = Seitenanfang); url = neue Adresse */
void  dn_geom(struct dom_node* n, int* x, int* y, int* w, int* h);
/* Bearbeitung (contenteditable): Auswahl anzeigen, eine Zeile hoch/runter, Zeilenanfang/-ende. Byte-Positionen. */
void  dn_edit_auswahl(struct dom_node* an, int ab, struct dom_node* fn, int fb);   /* an = 0: Auswahl loeschen */
int   dn_edit_zeile(struct dom_node* n, int byte, int art, struct dom_node** zn, int* zb);   /* art: -1 hoch, 1 runter, 2 Zeilenanfang, 3 Zeilenende */
int   dn_cstil(struct dom_node* n, const char* prop, char* out, int max);   /* berechneter Stil aus dem letzten Durchlauf; 0 = unbekannt */
int   dn_scroll_get(struct dom_node* n, int* v);   /* 1 = Bildlaufbereich; v[7] = x, y, scrollWidth, scrollHeight, clientWidth, clientHeight, scroll-behavior:smooth */
void  dn_scroll_set(struct dom_node* n, int x, int y, int sanft);
void  dn_scroll_sichtbar(struct dom_node* n);

#endif
