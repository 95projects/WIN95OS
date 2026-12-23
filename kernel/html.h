/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HTML_H
#define HTML_H

#include <stdint.h>
#include "style.h"

/*
 * HTML-Parser (Phase 10b, Browser — siehe PHASE10_PLAN.md Abschnitt 10)
 *
 * Ein pragmatischer Teilmenge-Parser, nicht die HTML5-Spezifikation.
 * Baut aus rohem HTML-Text einen Baum aus dom_node-Knoten auf, den
 * spaeter css.c (Phase 10b, Schritt 8) und layout.c (Schritt 5)
 * weiterverarbeiten.
 *
 * Bewusste Vereinfachungen (siehe Plan):
 *   - Fehlende End-Tags werden toleriert (<p> ohne </p> ist ueblich)
 *   - "Void"-Elemente (br, img, hr, ...) werden nie auf den
 *     Eltern-Stapel gelegt, auch ohne "/>"-Syntax
 *   - Nur die gaengigen Entities werden aufgeloest, der Rest wird
 *     unveraendert durchgereicht
 *   - <script>/<style>-Inhalte werden als reiner, unverarbeiteter
 *     Text erfasst (kein JS-Tokenizing, kein CSS hier — css.c liest
 *     <style>-Knoten separat aus)
 */

struct browser_bild;
struct cv_zustand;

/* Veraenderlicher Zustand eines Formularelements (siehe formular.c); wird erst beim ersten Layout angelegt. */
struct form_zustand {
    char* wert;     /* kmalloc, NUL-terminiert (Text/Textbereich/Auswahlwert) */
    int   len, cap;
    int   cursor;
    int   anker; char hat_sel;   /* Markierung: von anker bis cursor (nur wenn hat_sel) */
    int   checked;  /* Haken/Auswahlpunkt */
    int   auswahl;  /* <select>: Nummer der gewaehlten Option */
    int   maxlen;   /* maxlength (UTF-16-Einheiten), -1 = keine Grenze */
    char  nutzer;   /* letzte Aenderung kam vom Nutzer (fuer minlength) */
};

enum dom_node_typ {
    DOM_DOKUMENT,     /* Wurzelknoten, genau einer pro Baum */
    DOM_ELEMENT,
    DOM_TEXT,
    DOM_KOMMENTAR
};

#define DOM_TAG_MAX 64

/* Name und Wert werden genau in ihrer Laenge angelegt (kmalloc): echte Seiten haben zehntausende
 * Attribute, feste 224 Byte je Attribut fuellten den Heap schon bei mittelgrossen Seiten. */
struct dom_attribut {
    char* name;
    char* wert;
    struct dom_attribut* naechstes;
};

/* Zerlegter Teil eines Inline-Elements mit Hintergrund/Rahmen (eine pro Zeile), siehe layout.c */
struct ibox {
    int32_t x, y, w, h;
    uint8_t erste, letzte;
    struct ibox* naechstes;
};

enum { SF_ROOT = 1, SF_HOST = 2, SF_FLAT = 4, SF_SLOTA = 8, SF_XML = 16, SF_CDATA = 32, SF_PI = 64, SF_DOCTYPE = 128 };   /* dom_node.sflag */

/* Layout-Markierungen (dom_node.lflags) */
enum {
    LF_FIXED = 1,        /* position:fixed: Koordinaten sind Fensterkoordinaten (ohne Bildlauf) */
    LF_ERSATZ = 2,       /* ersetztes Element (img, video, Steuerelement, ...) */
    LF_ATOM = 4,         /* unteilbare Inline-Box (inline-block, ersetztes Element) */
    LF_BESCHNITT = 8,    /* Inhalt wird an der Padding-Kante abgeschnitten (overflow) */
    LF_FLIESSEND = 16,   /* Inline-Element mit Fragmenten (ibox) */
    LF_STAPEL = 32,      /* bildet einen Stapelkontext (z-index, opacity, position) */
    LF_VERSTECKT = 64,   /* visibility:hidden o.ae.: Box vorhanden, aber nicht gezeichnet */
    LF_BR = 128          /* <br> */
};

struct bruch { int32_t x, y, w, h; };

struct dom_node {
    enum dom_node_typ typ;

    char tag[DOM_TAG_MAX];        /* nur DOM_ELEMENT — immer kleingeschrieben */
    char* text;                   /* nur DOM_TEXT/DOM_KOMMENTAR — kmalloc, NUL-terminiert */
    struct dom_attribut* attribute;  /* nur DOM_ELEMENT */

    struct dom_node* eltern;
    struct dom_node* erstes_kind;
    struct dom_node* letztes_kind;    /* fuer schnelles Anhaengen, siehe html.c */
    struct dom_node* naechstes_geschwister;

    /* Layout-Ergebnisse (layout.c): Rahmenbox (border box) in Dokumentkoordinaten. */
    int32_t x, y, w, h;
    int32_t bl, bl2;              /* erste/letzte Grundlinie, Abstand von y; -1 = keine */
    int32_t cw, ch;               /* Inhaltsbox (content box): Groesse */
    int32_t cox, coy;             /* Inhaltsbox: Abstand von x/y (Rahmen + Innenabstand) */
    int32_t minc, maxc;           /* Zwischenspeicher: min-/max-content-Breite, -1 = unbekannt */
    int32_t sx, sy;               /* Position vor dem Verschieben (relative/sticky) */

    /* Nur bei DOM_TEXT: ein Textknoten kann beim Zeilenumbruch ueber MEHRERE sichtbare Zeilen verteilt werden;
     * jedes Fragment ist ein zusammenhaengender Textabschnitt einer Zeile. render.c zeichnet jedes einzeln. */
    struct text_fragment* fragmente;
    int sel_von, sel_bis;         /* Textauswahl (render.c): markierter Bereich [sel_von, sel_bis) in text; leer = nichts */

    /* Inline-Elemente mit Hintergrund/Rahmen: Teile je Zeile */
    struct ibox* ibox;

    /* Shadow DOM (layout.c: Komposition): Host -> Schattenwurzel und umgekehrt; "flache" Verkettung fuer Elemente, die in einen Slot eingesetzt sind bzw.
     * Kinder einer Schattenwurzel (fparent = Host oder Slot, fnext = naechstes im flachen Baum, ffirst bei Slots mit zugewiesenen Knoten). */
    struct dom_node* shadow;
    struct dom_node *ffirst, *fnext, *fparent;
    uint8_t sflag;                /* SF_* */
    uint32_t shash;               /* Schattenwurzel: Pruefsumme des Stiltextes, aus dem ssheet entstand */
    void* ssheet;                 /* Schattenwurzel: eigenes Stylesheet (css_stylesheet*) */
    char* sadopt;                 /* Schattenwurzel: Text aus adoptedStyleSheets */

    /* ::before / ::after: vom Layout erzeugte, NICHT im Baum verkettete Knoten (eltern zeigt auf das Element) */
    struct dom_node* before;
    struct dom_node* after;
    struct dom_node* senk;        /* writing-mode senkrecht (Wurzel eines senkrechten Flusses): anonymer, gedrehter Innenblock, siehe layout.c */
    uint8_t pseudo;               /* 0 normal, 1 = ::before, 2 = ::after, 3 = senkrechter Innenblock */
    uint8_t lflags;
    uint8_t scr_flags;            /* Bildlaufbereich (overflow:auto/scroll): 1 = senkrecht, 2 = waagerecht, 4 = Masse gueltig */
    int32_t scr_x, scr_y;         /* Bildlaufstand des Elements */
    int32_t scr_w, scr_h;         /* Inhaltsgroesse (ab linker/oberer Innenkante) */
    int32_t cq_mw, cq_mh;         /* Container-Abfragen: gemessene Inhaltsgroesse des letzten Layouts */
    int32_t cq_uw, cq_uh;         /* ... und die Groesse, mit der @container zuletzt ausgewertet wurde */
    uint8_t cq_used;
    uint8_t sp_n;                 /* Mehrspaltensatz: Anzahl der Spalten (0 = keiner), Spaltenbreite und -abstand */
    int32_t sp_w, sp_g;
    struct bruch* br;             /* Mehrspaltensatz: Fortsetzungen eines ueber Spaltenwechsel reichenden Blocks (Rahmenbox, Seitenkoordinaten) */
    uint8_t br_n;
    uint8_t gelegt;               /* Layout dieses Teilbaums liegt vor (bei erneutem Layout werden Fragmente zuerst verworfen) */

    /* Nur <img>: geladenes Bild (browserbild.h) bzw. Ladezustand.
     * bild_status: 0 = noch nicht geladen, 1 = geladen, 2 = Fehler/nicht darstellbar,
     * 3 = bewusst uebersprungen (z.B. 1x1-Zaehlpixel). */
    struct browser_bild* bild;
    int bild_status;
    /* CSS-Hintergrundbild (background-image: url(...)), siehe browser.c / render.c; Status wie bild_status */
    struct browser_bild* bgbild;
    int bgbild_status;
    /* Mauszeiger-Bild (cursor: url(...)): ARGB-Bitmap <= 32x32, siehe browserbild_zeiger() */
    struct browser_bild* curbild;
    int curbild_status;
    /* Nur <canvas>: 2D-Zeichenflaeche (canvas.c), wird beim ersten getContext angelegt */
    struct cv_zustand* cvz;
    /* Nur <svg>: Zwischenspeicher des gezeichneten Bildes (svg.c) */
    void* svgz;
    /* Elemente in/an <svg>: SVG-Darstellungseigenschaften aus dem Seitenstil ("fill:red;stroke:..."), von css.c je Stilberechnung neu gesetzt */
    char* svgcss;

    /* Nur input/textarea/select/button: Zustand (siehe formular.c) */
    struct form_zustand* form;

    /* JavaScript-Wrapperobjekt dieses Knotens (QuickJS, siehe qjs_dom.c); 0 = keins */
    void* jsobj;

    /* Uebergaenge/Animationen (cssanim.c) */
    void* anim;

    /* Berechneter Stil (css.c). MUSS das letzte Feld bleiben: Text- und Kommentarknoten werden OHNE dieses Feld
     * angelegt (Speicher!) -- nur DOM_ELEMENT und DOM_DOKUMENT haben einen Stil, siehe dom_stil(). */
    struct style stil;
};

#define DOM_KNOTEN_KURZ ((unsigned long)&((struct dom_node*)0)->stil)

/* Stil, der fuer den Knoten gilt (Textknoten: der des Elternelements) */
static inline const struct style* dom_stil(const struct dom_node* n) {
    while (n->typ != DOM_ELEMENT && n->typ != DOM_DOKUMENT && n->eltern) n = n->eltern;
    return &n->stil;
}
/* 1, wenn der Knoten oder ein Vorfahre display:none hat (nur nach einem Layout aussagekraeftig) */
static inline int dom_versteckt(const struct dom_node* n) {
    for (; n; n = n->eltern) if (n->typ == DOM_ELEMENT && n->stil.display == STYLE_DISPLAY_NONE) return 1;
    return 0;
}

struct text_fragment {
    int start;      /* Offset in knoten->text, wo dieses Fragment beginnt */
    int len;        /* Laenge in Zeichen */
    int32_t x, y;   /* Dokumentposition (linke obere Ecke der Schriftbox) */
    int32_t w;      /* Breite in Pixeln */
    int32_t ell_rand;   /* line-clamp: "..." am Zeilenende, hoechstens bis zu dieser x-Kante (0 = keine Auslassungspunkte) */
    uint8_t rtl;        /* Bidi (Nov 2026): Text von rechts nach links zeichnen */
    struct text_fragment* naechstes;
};

/* Baut den DOM-Baum aus rohem HTML-Text. Der Text wird NICHT
 * kopiert, muss also so lange gueltig bleiben, wie der Baum benutzt
 * wird (typischer Aufrufer: erst die ganze Datei/Antwort in einen
 * Puffer lesen, dann parsen — der Puffer bleibt Eigentum des
 * Aufrufers). Gibt den Wurzelknoten zurueck (DOM_DOKUMENT), oder 0
 * bei einem Speicherfehler. */
struct dom_node* html_parsen(const char* text);

/* Wie html_parsen, ergaenzt aber fehlende <html>/<head>/<body>-Elemente (fuer ganze Seiten; nicht fuer Teilstuecke) */
struct dom_node* html_dokument_parsen(const char* text);
/* XHTML-Modus: selbstschliessende Tags ("<div/>") sind geschlossen. Vom Aufrufer vor dem Parsen gesetzt (Adresse endet auf .xht/.xhtml
   oder Content-Type application/xhtml+xml) und danach wieder auf 0. */
extern int html_xml_modus;
int html_xml_url(const char* url);

/* Attributwert eines Elements holen, oder 0 falls nicht vorhanden.
 * Name wird exakt (kleingeschrieben) verglichen. */
const char* dom_attribut_holen(struct dom_node* element, const char* name);

/* Ganzen Baum wieder freigeben (rekursiv) — vor dem Laden einer
 * neuen Seite aufrufen, sonst haeuft sich der Speicherverbrauch mit
 * jeder aufgerufenen Seite an. */
extern void (*html_schatten_haken)(struct dom_node* wurzel);
void html_baum_freigeben(struct dom_node* wurzel);
int html_unicode_nach_latin1(unsigned long cp);   /* -1 = weglassen */
int html_utf8_nach_latin1(char* puffer, int len);  /* in place, gibt neue Laenge zurueck */
int html_utf8_nach_latin1_ex(char* puffer, int len, int skript);  /* skript=1: Puffer ist JavaScript (keine Anfuehrungszeichen aus Nicht-ASCII) */

/* Debug-Hilfe (Phase-10b-Plan, Schritt 3: "Ausgabe des Baums als
 * Text zur Kontrolle — spart spaeter Stunden"). Schreibt eine
 * eingerueckte Baumdarstellung ueber console_printf(). */
void html_baum_ausgeben(struct dom_node* knoten, int tiefe);

#endif /* HTML_H */
