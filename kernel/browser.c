/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "richtlinien.h"
#include "canvas.h"
#include "browser.h"
#include "cursor.h"
#include "wfont.h"
#include "oauth_fang.h"
#include "dialog.h"
#include "dl.h"
#include "browserdaten.h"
#include "explorer.h"
#include "tempordner.h"
#include "html.h"
#include "layout.h"
#include "render.h"
#include "style.h"
#include "css.h"
#include "wm.h"
#include "framebuffer.h"
#include "widgets.h"
#include "font.h"
#include "heap.h"
#include "string.h"
#include "vfs.h"
#include "http.h"
#include "httpcache.h"
#include "zeichensatz.h"
#include "clipboard.h"
#include "utf8.h"
#include "druckauftrag.h"
#include "drucker_ui.h"
#include "pdf_schreiben.h"
#include "tcp.h"
#include "vorlader.h"
#include "netstrom.h"
#include "cssanim.h"
#include "svg.h"
#include "netdev.h"
#include "timer.h"
#include "serial.h"
#include "programme.h"
#include "browserbild.h"
#include "haenger.h"
#include "task.h"
#include "formular.h"
#include "smp_lock.h"
#include "js_dom.h"
#include "validierung.h"
#include "js_dn.h"
#include "cookies.h"
#include "webspeicher.h"
#include "videoplayer.h"
#include "mse.h"
#include "vidstream.h"
#include "werbeblocker.h"
#include "videoquelle.h"
#include "keyboard.h"
#include "mouse.h"
#include "hoeflich.h"
#include "sprache.h"

/* Jede moegliche Aenderung des Seiteninhalts meldet sich ueber wm_mark_dirty(): hier wird dabei der Zeichen-Zwischenspeicher (render.c) verworfen.
 * Reiner Fenster-Bildlauf ruft (wm_mark_dirty)() bzw. gar nichts und darf so den verschobenen Puffer weiterverwenden. */
#define wm_mark_dirty() do { render_ungueltig(); (wm_mark_dirty)(); } while (0)

/*
 * Browser-Fenster (Phase 10b, Schritt 6 "Darstellung im Fenster" +
 * Schritt 7 "Links und Verlauf" + Schritt 9 "HTTP" + Schritt 1
 * "file://" + Schritt 10 "Feinschliff") — siehe html.c/style.c/
 * layout.c/render.c fuer die eigentliche Verarbeitung, hier nur das
 * Fenster drumherum: Werkzeugleiste, Adressleiste, Statuszeile,
 * Bildlauf-Leiste, Klick-auf-Link-Erkennung, Vor-/Zurueck-Verlauf,
 * Favoriten, und das Laden per HTTP oder lokalem VFS-Pfad/file://.
 *
 * Ein Pfad/eine URL wird anhand des Vorspanns unterschieden:
 * "http://..." oder "https://..." -> Netzwerk (http_get(), siehe
 * unten — behandelt beide Schemata intern gleich, https:// nutzt
 * TLS 1.2/1.3 mit echter Zertifikatspruefung, siehe tls.h/Phase 11),
 * "file://..." -> lokaler VFS-Pfad (umgewandelt, siehe
 * browser_file_url_zu_vfs_pfad()), alles andere (kein Schema
 * erkannt) -> ebenfalls ein lokaler VFS-Pfad, direkt wie geschrieben
 * (z.B. "C:\WWW\SEITE.HTM" ohne jedes Praefix funktioniert weiterhin,
 * aus Bequemlichkeit).
 *
 * Relative Links (href="seite2.htm", href="/pfad/x.htm") werden
 * gegen die aktuelle Seiten-URL aufgeloest (siehe
 * browser_url_aufloesen()) — funktioniert fuer http://, https:// UND
 * file:// gleichermassen (die Schema-Laenge wird dynamisch bestimmt,
 * siehe browser_schema_laenge() — http:// und file:// sind zufaellig
 * gleich lang, https:// ist ein Zeichen laenger). Ein relativer Link
 * auf einer Seite OHNE erkanntes Schema (reiner VFS-Pfad) wird als
 * VFS-Pfad-relativ behandelt.
 */

#define BROWSER_SCROLLLEISTE_BREITE 16
#define BROWSER_PFEIL_HOEHE 16
#define BROWSER_SCROLL_SCHRITT 30
#define BROWSER_LEISTE_H 26                 /* Zeile mit Zurueck/Vor/Adresse */
#define BROWSER_TAB_HOEHE 22                /* Zeile mit den Registerkarten (Tabs) darunter */
#define BROWSER_WERKZEUGLEISTE_HOEHE (BROWSER_LEISTE_H + BROWSER_TAB_HOEHE)
#define BROWSER_STATUSZEILE_HOEHE 16
#define BROWSER_KNOPF_BREITE 32
#define BROWSER_LOS_BREITE 40

static int browser_win_id = -1;
WM_ID_REG(browser_win_id)
static struct dom_node* browser_dokument = 0;
static char* browser_html_puffer = 0;   /* html_parsen() kopiert den Text NICHT, muss also am Leben bleiben */
static struct css_stylesheet* browser_stylesheet = 0;   /* aus <style>-Inhalten der aktuellen Seite, siehe css_aus_dokument_sammeln() */
static int browser_dokument_hoehe = 0;
#define BROWSER_CSS_MAX 32   /* Stylesheets je Seite (Microsoft/Store-Seiten haben ueber 12) */
static char* browser_css_ext[BROWSER_CSS_MAX]; static int browser_css_ext_n = 0;   /* geladene externe Stylesheets der Seite */

/* ─── Bilder (<img>) ───
 * Nach dem Anzeigen der Seite werden die Bilder nacheinander im HINTERGRUND nachgeladen (ein
 * Kernel-Task pro Bild, siehe browser_bild_task_entry()): die Oberflaeche bleibt waehrend Download
 * und Dekodierung bedienbar, jedes fertige Bild erscheint sofort (Layout neu, neu zeichnen).
 * Navigation bricht den laufenden Task ab und verwirft die Warteschlange. */
#define BROWSER_BILD_MAX 48                              /* Bilder pro Seite */
#define BROWSER_HG_MAX 32                                /* CSS-Hintergrundbilder pro Seite */
#define BROWSER_BILD_SPEICHER_MAX (24u * 1024u * 1024u)  /* Summe der fertigen Bitmaps pro Seite */
static struct dom_node* browser_bild_liste[BROWSER_BILD_MAX];
static int browser_bild_anzahl = 0;
static int browser_bild_pos = 0;
static struct dom_node* browser_hg_liste[BROWSER_HG_MAX];   /* Elemente mit background-image: url(...) */
static int browser_hg_anzahl = 0, browser_hg_pos = 0;
static int browser_bg_hg = 0;                    /* 1 = der laufende Bild-Task laedt ein Hintergrundbild, 2 = ein Mauszeiger-Bild (cursor: url) */
static int browser_kursor_modus = 0;             /* 1: Bilder als Zeiger (ARGB, hoechstens 32x32) dekodieren */
static uint8_t browser_hg_art[BROWSER_HG_MAX];   /* je Eintrag der Liste: 0 = background-image, 1 = cursor: url() */
static int browser_bild_vorbereitet = 0;    /* (alt, ungenutzt) */
static char browser_bild_info[48];
static struct dom_node* browser_video_aktiv = 0;   /* <video>, das im Seitenfenster abgespielt wird (Zeiger gilt nur fuer die aktuelle Seite) */
static int browser_video_strom_meldung = 0;        /* 1 = die Statuszeile zeigt gerade eine Meldung des Stroms */
static char browser_video_meldung[100];   /* Meldung/Fortschritt zum <video>-Klick (Statuszeile) */
static uint64_t browser_bild_bytes = 0;
static int32_t browser_bildlauf_y = 0;
static int32_t browser_bildlauf_x = 0;   /* horizontales Scrollen (Seite breiter als das Fenster) */
/* Adressen echter Seiten sind lang (Suche, Produktseiten, Weiterleitungen) - deutlich mehr als ein Dateipfad */
#define BROWSER_URL_MAX 1024
static char browser_pfad[BROWSER_URL_MAX];
static char browser_status_zeile[200];   /* z.B. Fehlermeldung beim Laden */
/* Datei-Download (dl.c): die Seiten-Task erkennt eine Datei (statt einer Seite) und meldet sie hier; die Hauptschleife fragt dann nach dem Ziel */
static volatile int browser_dl_angebot = 0;
static volatile int browser_dl_pdf = 0;      /* das Angebot ist eine PDF-Antwort: ohne Dialog nach C:\TEMP laden und in PDF.ELF oeffnen */
static char browser_dl_url[1024];
static char browser_dl_name[100];
static uint64_t browser_dl_laenge = 0;
static char browser_hover_url[BROWSER_URL_MAX];   /* Ziel des Links unter dem Mauszeiger, leer = keiner (Statuszeile) */
static struct wg_textfeld browser_adressleiste;

#define BROWSER_VERLAUF_MAX 32
static char browser_verlauf[BROWSER_VERLAUF_MAX][BROWSER_URL_MAX];
static int browser_verlauf_anzahl = 0;
/* Vorwaerts-Verlauf — getrennt vom Rueckwaerts-Stapel oben. Wird bei
 * JEDER neuen (nicht per Zurueck/Vorwaerts erreichten) Navigation
 * geleert, genau wie bei einem echten Browser: einmal einen neuen
 * Link angeklickt, ist die alte "Vorwaerts"-Spur verworfen. */
static char browser_vorwaerts[BROWSER_VERLAUF_MAX][BROWSER_URL_MAX];
static int browser_vorwaerts_anzahl = 0;

#define BROWSER_FAVORITEN_MAX 32
#define BROWSER_FAVORITEN_PFAD "C:\\WIN95OS\\SYSTEM\\FAVORIT.DAT"
static char browser_favoriten[BROWSER_FAVORITEN_MAX][VFS_MAX_PATH];
static int browser_favoriten_anzahl = 0;
static int browser_favoriten_geladen = 0;   /* erst beim ersten Bedarf von der Platte lesen */
static void browser_favoriten_menu_aktualisieren(void);

extern void css_prop_leeren(void);
static int browser_bg_laeuft;               /* Definition + Erklaerung weiter unten (Hintergrund-Task) */
static int browser_bg_gen;
/* Laufenden Bild-Task abbrechen und seine Warteschlange verwerfen. Schon beim START einer Navigation
 * gerufen (nicht erst beim Freigeben des alten Dokuments): sonst wuerde http_get() der neuen Seite
 * bis zum Ende des alten Bild-Downloads warten. */
static void browser_bilder_abbrechen(void) {
    browser_bg_gen++;                       /* Ergebnis eines noch laufenden Bild-Tasks wird damit verworfen ... */
    if (browser_bg_laeuft) netdev_bg_abbrechen(1);   /* ... und der Task bricht seinen Download ab */
    browser_bild_pos = browser_bild_anzahl; browser_hg_pos = browser_hg_anzahl;
}

static int atoi_k(const char* t) { int v = 0, n = 0; if (*t == '-') { n = 1; t++; } while (*t >= '0' && *t <= '9') v = v * 10 + (*t++ - '0'); return n ? -v : v; }
static int strcasecmp_k(const char* a, const char* b) { for (; *a && *b; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 1; } return *a != *b; }
static void browser_seite_abbrechen(void);
static void browser_tab_mit_adresse(const char* url);
static void browser_tab_benannt(const char* name, const char* url);
static int br_fh_schritt(int richtung);
static void browser_js_nachlauf(void);
static void browser_anim_tick(void);
static void browser_netz_verwerfen(void);
static int browser_ist_javascript(const char* s) { const char* p = "javascript:"; while (*p) { if (*s != *p) return 0; s++; p++; } return 1; }
/* Text fuer "Details >>" in der Statuszeile: Netzdiagnose (DNS/Download/Speicher) und Skriptmeldungen */
static const char* browser_details_text(void) {
    static char t[6400];
    const char* dg = netz_diag_text(); int p = 0;
    for (int i = 0; dg[i] && p < 1100; i++) t[p++] = dg[i];
    if (jsd_aktiv()) { const char* m = jsd_meldungen(); for (int i = 0; m[i] && p < (int)sizeof t - 1; i++) t[p++] = m[i]; }
    { const char* m = dl_details(); for (int i = 0; m[i] && p < (int)sizeof t - 1; i++) t[p++] = m[i]; }
    if (p < (int)sizeof t - 1400) { const char* k = "\nAnfragen (zuletzt):\n"; for (int i = 0; k[i]; i++) t[p++] = k[i]; p += http_log_text(t + p, (int)sizeof t - p - 800); }   /* Platz fuer den TCP-Zustand lassen */
    /* ganz unten (dort steht der Bildlauf): Gesamtzustand von TCP, um Haenger auf echter Hardware einzugrenzen */
    if (p < (int)sizeof t - 700) { if (p && t[p - 1] != '\n') t[p++] = '\n'; p += tcp_zustand_text(t + p, (int)sizeof t - p - 1); }
    t[p] = 0; return t;
}
/* Rollbalken eigener Bildlaufbereiche (overflow:auto/scroll): gerade gezogener Griff */
static struct dom_node* br_sb_n;
/* Textauswahl auf der Seite (render.c): Anker und Ende der Markierung, Ziehen mit der Maus */
static struct dom_node *br_sel_an, *br_sel_fn, *br_sel_wurzel; static int br_sel_ai, br_sel_fi, br_sel_zieht;
static void br_blase_tick(void);
static int br_such_offen, br_such_nr, br_such_anz;   /* Suchleiste (Strg+F), siehe "Suchen auf der Seite" */
static void br_zoom_vorbereiten(const char* url);
static void br_sel_loeschen(void) {
    if (br_sel_wurzel && br_sel_wurzel == browser_dokument) render_auswahl_loeschen(browser_dokument);
    br_sel_an = br_sel_fn = 0; br_sel_wurzel = 0; br_sel_zieht = 0;
}
static struct dom_node* br_form_zieh;
/* Doppelklick markiert das Wort, Dreifachklick den Absatz (naechster Blockvorfahr) */
static struct dom_node* br_sel_text_erst(struct dom_node* n) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ == DOM_TEXT && k->text && k->text[0]) return k;
        if (k->typ == DOM_ELEMENT) { struct dom_node* r = br_sel_text_erst(k); if (r) return r; }
    }
    return 0;
}
static struct dom_node* br_sel_text_letzt(struct dom_node* n) {
    struct dom_node* letzt = 0;
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ == DOM_TEXT && k->text && k->text[0]) letzt = k;
        else if (k->typ == DOM_ELEMENT) { struct dom_node* r = br_sel_text_letzt(k); if (r) letzt = r; }
    }
    return letzt;
}
static int br_wortzeichen(const char* t, int i) { unsigned char c = (unsigned char)t[i]; return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c >= 0x80; }
static void br_sel_mehrfach(struct dom_node* tn, int ti, int rx, int ry) {
    static uint64_t t0; static int x0, y0, anz;
    uint64_t t = timer_get_ticks();
    int dx = rx - x0, dy = ry - y0;
    if (anz > 0 && t - t0 <= 50 && dx > -5 && dx < 5 && dy > -5 && dy < 5) anz++; else anz = 1;
    t0 = t; x0 = rx; y0 = ry;
    if (anz == 2 && tn->text) {
        int len = (int)strlen(tn->text); if (ti > len) ti = len;
        int a = ti, e = ti;
        if (a < len && !br_wortzeichen(tn->text, a) && a > 0 && br_wortzeichen(tn->text, a - 1)) a--, e--;   /* am Wortende */
        if (e < len && br_wortzeichen(tn->text, e)) {
            while (a > 0 && br_wortzeichen(tn->text, a - 1)) a--;
            while (e < len && br_wortzeichen(tn->text, e)) e++;
        } else if (e < len) { e++; }
        br_sel_an = tn; br_sel_ai = a; br_sel_fn = tn; br_sel_fi = e; br_sel_zieht = 0;
    } else if (anz >= 3) {
        struct dom_node* b = tn->eltern;
        while (b && b->typ == DOM_ELEMENT && (b->stil.display == STYLE_DISPLAY_INLINE || b->stil.display == STYLE_DISPLAY_CONTENTS) && b->eltern) b = b->eltern;
        struct dom_node* e1 = b ? br_sel_text_erst(b) : 0, *e2 = b ? br_sel_text_letzt(b) : 0;
        if (e1 && e2) { br_sel_an = e1; br_sel_ai = 0; br_sel_fn = e2; br_sel_fi = (int)strlen(e2->text); br_sel_zieht = 0; }
        anz = 3;
    }
}
   /* Eingabefeld, in dem gerade mit der Maus markiert wird */
static int br_sb_achse, br_sb_start, br_sb_m0;

/* JavaScript-Mausereignisse: Element unter dem Zeiger (mouseover/out/enter/leave/move) */
/* Zustand (:hover/:active/:focus), den die Stile der Seite gerade abbilden, und Elemente, die noch ein ganzes Layout brauchen */
#define BR_Z_MAX 32
static struct dom_node* br_z_alt[3];
static struct dom_node* br_z_offen[BR_Z_MAX];
static int br_z_noffen;
static uint64_t br_z_ms;
static struct dom_node* br_js_hover;
static unsigned long long br_js_maus_ms;
/* Bildlauf per Skript (window.scrollTo & Co.), sanft animiert; scroll-/scrollend-Ereignisse */
static int br_vp_aktiv, br_vp_sx, br_vp_sy, br_vp_tx, br_vp_ty;
static unsigned long long br_vp_t0;
static int br_vp_zuletzt_x, br_vp_zuletzt_y;
static struct dom_node* br_se_n; static int br_se_fenster; static unsigned long long br_se_ms;

static void br_frame_texte_freigeben(void);
static void browser_dokument_freigeben(void) {
    br_sb_n = 0; br_js_hover = 0; render_scroll_geaendert(); render_scroll_anim_verwerfen(); br_vp_aktiv = 0; br_se_n = 0; br_se_fenster = 0; br_vp_zuletzt_x = br_vp_zuletzt_y = 0;
    ns_alle_beenden();
    browser_bilder_abbrechen();
    browser_netz_verwerfen();
    browser_seite_abbrechen();
    browser_bild_anzahl = 0; browser_bild_pos = 0; browser_bild_vorbereitet = 0; browser_hg_anzahl = 0; browser_hg_pos = 0;
    browser_bild_info[0] = 0; browser_bild_bytes = 0; browser_video_meldung[0] = 0;
    br_sel_an = br_sel_fn = 0; br_sel_wurzel = 0; br_sel_zieht = 0;   /* Seitentext-Markierung gehoert zur alten Seite */
    css_prop_leeren(); render_highlight_loeschen();   /* registrierte Eigenschaften und Hervorhebungen gehoeren zur alten Seite */
    form_fokus_setzen(0);
    css_zustand_setzen(0, 0); css_zustandsregeln_loeschen();   /* :hover/:active/:focus gehoeren zur alten Seite */
    br_z_alt[0] = br_z_alt[1] = br_z_alt[2] = 0; br_z_noffen = 0;
    jsd_ende();                      /* JavaScript vor dem Baum beenden (hat Zeiger in den Baum) */
    mse_neu_sitzung();               /* MediaSource-Puffer der alten Seite verwerfen (Player gestoppt) */
    programm_videoplayer_seite_stop(); vs_schliessen(); browser_video_aktiv = 0;
    if (browser_dokument) {
        html_baum_freigeben(browser_dokument);
        browser_dokument = 0;
    }
    br_frame_texte_freigeben();       /* Texte der Frame-Dokumente (die Baeume sind mit dem Dokument freigegeben) */
    if (browser_html_puffer) {
        kfree(browser_html_puffer);
        browser_html_puffer = 0;
    }
    if (browser_stylesheet) {
        css_stylesheet_freigeben(browser_stylesheet);
        browser_stylesheet = 0;
    }
}

/* Geht den Baum durch, sammelt den Textinhalt JEDES <style>-Elements
 * (es kann mehrere geben) und haengt sie zu EINEM CSS-Text zusammen
 * — reicht fuer css_parsen(), das ganz normal mehrere Regelbloecke
 * hintereinander versteht. cmp_ohne_gross lokal, statt eine
 * gemeinsame Header-Datei nur dafuer einzufuehren. */
static int browser_cmp_ohne_gross(const char* a, const char* b) {
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a - 'A' + 'a') : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b - 'A' + 'a') : *b;
        if (ca != cb) return (int)ca - (int)cb;
        a++; b++;
    }
    return (int)*a - (int)*b;
}

static int browser_style_laenge_sammeln(struct dom_node* knoten) {
    int summe = 0;
    for (struct dom_node* k = knoten; k; k = k->naechstes_geschwister) {
        if (k->typ == DOM_ELEMENT && browser_cmp_ohne_gross(k->tag, "style") == 0) {
            for (struct dom_node* t = k->erstes_kind; t; t = t->naechstes_geschwister) {
                if (t->typ == DOM_TEXT && t->text) summe += (int)strlen(t->text) + 1;
            }
        }
        if (k->typ == DOM_ELEMENT && browser_cmp_ohne_gross(k->tag, "noscript") == 0) continue;   /* Skripte laufen -> <noscript>-Stile gelten nicht */
        summe += browser_style_laenge_sammeln(k->erstes_kind);
    }
    return summe;
}

static void browser_style_text_sammeln(struct dom_node* knoten, char* ziel, int* pos) {
    for (struct dom_node* k = knoten; k; k = k->naechstes_geschwister) {
        if (k->typ == DOM_ELEMENT && browser_cmp_ohne_gross(k->tag, "style") == 0) {
            for (struct dom_node* t = k->erstes_kind; t; t = t->naechstes_geschwister) {
                if (t->typ == DOM_TEXT && t->text) {
                    int len = (int)strlen(t->text);
                    memcpy(ziel + *pos, t->text, (size_t)len);
                    *pos += len;
                    ziel[(*pos)++] = '\n';
                }
            }
        }
        if (k->typ == DOM_ELEMENT && browser_cmp_ohne_gross(k->tag, "noscript") == 0) continue;
        browser_style_text_sammeln(k->erstes_kind, ziel, pos);
    }
}

/* Baut EIN Stylesheet aus allen <style>-Elementen im Dokument — 0,
 * falls keine vorhanden sind (dann arbeitet layout.c einfach nur mit
 * dem eingebauten Vorgabe-Stylesheet aus style.c weiter, siehe
 * layout_ausfuehren()). */
static void browser_neu_layout_nachholen(void);
static void browser_neu_layout_ex(int drosseln);
static void br_zustand_tick(void);
static uint64_t g_layout_ende = 0, g_layout_dauer = 0;
static void br_knoten_vergessen(struct dom_node* n) {
    if (br_js_hover == n) br_js_hover = 0;
    if (br_se_n == n) br_se_n = 0;
    for (int i = 0; i < 3; i++) if (br_z_alt[i] == n) br_z_alt[i] = 0;
    for (int i = 0; i < br_z_noffen; i++) if (br_z_offen[i] == n) br_z_offen[i] = br_z_offen[--br_z_noffen];
}
static void br_zustand_merken(void) { br_z_alt[0] = css_z_hover; br_z_alt[1] = css_z_active; br_z_alt[2] = form_fokus; br_z_noffen = 0; }
static uint64_t g_css_hash = 0;      /* Pruefsumme des CSS-Textes, aus dem browser_stylesheet zuletzt gebaut wurde */
static uint64_t browser_css_hash(const char* t, int n) { uint64_t h = 1469598103934665603ULL; for (int i = 0; i < n; i++) { h ^= (uint8_t)t[i]; h *= 1099511628211ULL; } return h ^ (uint64_t)n; }
/* Liefert den zusammengesetzten CSS-Text (kmalloc, vom Aufrufer freizugeben) oder 0 */
static char* browser_css_text_bauen(struct dom_node* wurzel, int* laenge_out) {
    int laenge = browser_style_laenge_sammeln(wurzel);
    for (int i = 0; i < browser_css_ext_n; i++) laenge += (int)strlen(browser_css_ext[i]) + 1;
    const char* wbcss = wb_css();
    laenge += (int)strlen(wbcss);
    if (laenge == 0) return 0;
    char* puffer = (char*)kmalloc((size_t)laenge + 1);
    if (!puffer) return 0;
    int pos = 0;
    for (int i = 0; i < browser_css_ext_n; i++) {
        int l = (int)strlen(browser_css_ext[i]);
        memcpy(puffer + pos, browser_css_ext[i], (size_t)l);
        pos += l; puffer[pos++] = '\n';
    }
    browser_style_text_sammeln(wurzel, puffer, &pos);
    { int wl = (int)strlen(wbcss); memcpy(puffer + pos, wbcss, (size_t)wl); pos += wl; }
    puffer[pos] = 0;
    *laenge_out = pos;
    return puffer;
}
static struct css_stylesheet* browser_css_aus_dokument_sammeln(struct dom_node* wurzel) {
    int laenge = browser_style_laenge_sammeln(wurzel);
    for (int i = 0; i < browser_css_ext_n; i++) laenge += (int)strlen(browser_css_ext[i]) + 1;
    const char* wbcss = wb_css();
    laenge += (int)strlen(wbcss);
    if (laenge == 0) return 0;

    char* puffer = (char*)kmalloc((size_t)laenge + 1);
    if (!puffer) return 0;

    int pos = 0;
    for (int i = 0; i < browser_css_ext_n; i++) {   /* externe zuerst, <style> der Seite danach (hat bei gleicher Spezifitaet Vorrang) */
        int l = (int)strlen(browser_css_ext[i]);
        memcpy(puffer + pos, browser_css_ext[i], (size_t)l);
        pos += l; puffer[pos++] = '\n';
    }
    browser_style_text_sammeln(wurzel, puffer, &pos);
    { int wl = (int)strlen(wbcss); memcpy(puffer + pos, wbcss, (size_t)wl); pos += wl; }   /* Werbeblocker: Ausblenden zuletzt, !important */
    puffer[pos] = 0;

    g_css_hash = browser_css_hash(puffer, pos);
    struct css_stylesheet* sheet = css_parsen(puffer);
    kfree(puffer);   /* css_parsen() kopiert alle Werte in eigene Deklarationen, der Rohtext wird nicht mehr gebraucht */
    return sheet;
}

/* Client-Breite abzueglich der Bildlauf-Leiste — das ist die Breite,
 * mit der layout_ausfuehren() rechnet UND render_baum() zeichnet.
 * Muss an beiden Stellen identisch verwendet werden, sonst passt der
 * Zeilenumbruch nicht zur tatsaechlich gezeichneten Breite. */
static int32_t browser_inhalt_breite(uint32_t fenster_breite) {
    int32_t b = (int32_t)fenster_breite - BROWSER_SCROLLLEISTE_BREITE;
    return b > 0 ? b : 0;
}
/* Hoehe des sichtbaren Bereichs fuer vh, height:100% und position:fixed merken (vor jedem Layout) */
static void browser_vh_setzen(uint32_t client_hoehe) {
    int32_t ih = (int32_t)client_hoehe - BROWSER_WERKZEUGLEISTE_HOEHE - BROWSER_STATUSZEILE_HOEHE;
    layout_viewport_hoehe_setzen(ih > 0 ? ih : 0);
}

/* Fuer JavaScript (innerWidth/innerHeight/scrollX/scrollY, IntersectionObserver): sichtbarer Bereich und Bildlauf */
static int32_t browser_max_bildlauf(int32_t sichtbereich_hoehe);
static int32_t browser_max_bildlauf_x(int32_t sichtbereich_breite);
static void browser_viewport(int* w, int* h, int* sx, int* sy);
static void browser_vp_scrollen(int x, int y, int sanft) {
    int w, h, sx, sy; browser_viewport(&w, &h, &sx, &sy);
    int mx = browser_max_bildlauf_x(w), my = browser_max_bildlauf(h);
    if (x < 0) x = 0; if (x > mx) x = mx; if (y < 0) y = 0; if (y > my) y = my;
    if (!sanft) { browser_bildlauf_x = x; browser_bildlauf_y = y; br_vp_aktiv = 0; wm_mark_dirty(); return; }
    br_vp_sx = sx; br_vp_sy = sy; br_vp_tx = x; br_vp_ty = y; br_vp_t0 = 0; br_vp_aktiv = 1;
}

static void browser_viewport(int* w, int* h, int* sx, int* sy) {
    int32_t cx, cy; uint32_t cw = 500, ch = 300;
    if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
    int32_t iw = browser_inhalt_breite(cw), ih = (int32_t)ch - BROWSER_WERKZEUGLEISTE_HOEHE - BROWSER_STATUSZEILE_HOEHE;
    *w = iw > 0 ? iw : 0; *h = ih > 0 ? ih : 0; *sx = browser_bildlauf_x; *sy = browser_bildlauf_y;
}
static int32_t browser_max_bildlauf(int32_t sichtbereich_hoehe) {
    int32_t max = browser_dokument_hoehe - sichtbereich_hoehe;
    return max > 0 ? max : 0;
}

/* Hoehe der waagerechten Leiste: nur wenn die Seite breiter ist als der sichtbare Bereich */
static int32_t browser_hleiste(int32_t inhalt_breite) {
    return layout_breite() > inhalt_breite ? BROWSER_SCROLLLEISTE_BREITE : 0;
}
static int32_t browser_max_bildlauf_x(int32_t inhalt_breite) {
    int32_t m = layout_breite() - inhalt_breite;
    return m > 0 ? m : 0;
}
/* Beide Verschiebungen nach einem Layout/Fenstergroessenwechsel in den gueltigen Bereich bringen */
static void browser_bildlauf_klemmen(uint32_t cw, int32_t inhalt_h_voll) {
    int32_t ib = browser_inhalt_breite(cw);
    int32_t mb = browser_max_bildlauf(inhalt_h_voll - browser_hleiste(ib));
    if (browser_bildlauf_y > mb) browser_bildlauf_y = mb;
    if (browser_bildlauf_y < 0) browser_bildlauf_y = 0;
    int32_t mx = browser_max_bildlauf_x(ib);
    if (browser_bildlauf_x > mx) browser_bildlauf_x = mx;
    if (browser_bildlauf_x < 0) browser_bildlauf_x = 0;
}

static int browser_ist_http(const char* s) {
    return (s[0]=='h'||s[0]=='H') && (s[1]=='t'||s[1]=='T') && (s[2]=='t'||s[2]=='T') &&
           (s[3]=='p'||s[3]=='P') && s[4]==':' && s[5]=='/' && s[6]=='/';
}

/* "https://" — TLS-Anbindung siehe Phase 11 (tls.h/tls.c), http_get()
 * behandelt http:// und https:// intern gleich (siehe http.c). Eine
 * eigene Pruefung noetig, weil https:// ANDERS LANG ist als http://
 * (8 statt 7 Zeichen) — browser_url_aufloesen() muss das bei der
 * Host-Ende-Berechnung beruecksichtigen, siehe schema_laenge() dort. */
static int browser_ist_https(const char* s) {
    return (s[0]=='h'||s[0]=='H') && (s[1]=='t'||s[1]=='T') && (s[2]=='t'||s[2]=='T') &&
           (s[3]=='p'||s[3]=='P') && (s[4]=='s'||s[4]=='S') && s[5]==':' && s[6]=='/' && s[7]=='/';
}

/* "file://" ist absichtlich GENAUSO lang wie "http://" (je 7 Zeichen)
 * — die Verzeichnis-relative Aufloesung in browser_url_aufloesen()
 * kann dieselbe Indexrechnung fuer beide Schemata verwenden, siehe
 * dort. */
static int browser_ist_file(const char* s) {
    return (s[0]=='f'||s[0]=='F') && (s[1]=='i'||s[1]=='I') && (s[2]=='l'||s[2]=='L') &&
           (s[3]=='e'||s[3]=='E') && s[4]==':' && s[5]=='/' && s[6]=='/';
}

static int browser_ist_netzwerk(const char* s) {
    return browser_ist_http(s) || browser_ist_https(s);
}

/* "player:<Adresse>" - werbefreier Player (videoquelle.c): die Seite wird nicht vom Anbieter geladen, sondern aus der Videoadresse erzeugt. */
static int browser_ist_player(const char* s) {
    return s[0]=='p' && s[1]=='l' && s[2]=='a' && s[3]=='y' && s[4]=='e' && s[5]=='r' && s[6]==':' && s[7] != 0;
}

/* "about:<name>" - interne Seiten (Verlauf, Downloads, Favoriten, Berechtigungen ...): aus browserdaten.c erzeugt, kein Netzwerk */
static int browser_ist_intern(const char* s) {
    return s[0]=='a' && s[1]=='b' && s[2]=='o' && s[3]=='u' && s[4]=='t' && s[5]==':' && s[6] != 0 && strcmp(s, "about:blank") != 0;
}

static int browser_ist_url_schema(const char* s) {
    return browser_ist_http(s) || browser_ist_https(s) || browser_ist_file(s);
}

/* Laenge des erkannten Schema-Vorspanns ("http://"=7, "https://"=8,
 * "file://"=7) — browser_url_aufloesen() braucht das, um den Host-
 * Teil korrekt abzuschneiden (frueher hartkodiert auf 7, das war nur
 * richtig, solange http:// und file:// die einzigen beiden Schemata
 * waren, siehe Chat-Verlauf). Nur aufrufen, wenn
 * browser_ist_url_schema() vorher schon "ja" gesagt hat. */
static int browser_schema_laenge(const char* s) {
    if (browser_ist_https(s)) return 8;
    return 7;   /* http:// oder file:// */
}

/* Wandelt eine "file://"-URL in einen VFS-Pfad um: Schema
 * abschneiden, ein optionales drittes '/' vor dem Laufwerksbuchstaben
 * ueberspringen (die Form "file:///C:/WWW/X.HTM" ist genauso ueblich
 * wie "file://C:/WWW/X.HTM"), dann '/' durch '\' ersetzen. */
static void browser_file_url_zu_vfs_pfad(const char* url, char* ziel, int ziel_max) {
    const char* s = url + 7;   /* nach "file://" */
    if (s[0] == '/') s++;
    int i = 0;
    while (s[i] && i < ziel_max - 1) {
        ziel[i] = (s[i] == '/') ? '\\' : s[i];
        i++;
    }
    ziel[i] = 0;
}

/* Schon ein vollstaendiges Ziel, nichts mehr aufzuloesen: eine
 * "http://"- oder "file://"-URL, oder ein VFS-Pfad mit
 * Laufwerksbuchstaben ("C:\..."). */
static int browser_ist_absolutes_ziel(const char* s) {
    if (browser_ist_url_schema(s)) return 1;
    if (((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':') return 1;
    return 0;
}

/* Loest href gegen die aktuelle Seite (basis) auf — funktioniert
 * fuer BEIDE Faelle (HTTP-URL als Basis: URL-Aufloesung; lokaler
 * VFS-Pfad als Basis: Pfad-Aufloesung), je nachdem, was basis gerade
 * ist. Ohne das waeren relative Links (die absolute Mehrheit echter
 * Weblinks) praktisch unbrauchbar — nur absolute Links haetten
 * funktioniert.
 *
 * BEWUSST NICHT unterstuetzt: "../" (Elternverzeichnis-Aufstieg) —
 * ein solcher Link wird einfach an das aktuelle Verzeichnis
 * angehaengt statt korrekt aufzuloesen. Fuer die meisten Webseiten
 * (die ueberwiegend nach unten oder host-absolut verlinken) reicht
 * das, aber es ist eine echte, bekannte Luecke. */
/* Lokaler Pfad: Trenner '/' und '\\' gemischt, "." und ".." aufloesen, doppelte Trenner entfernen; Ergebnis mit '\\' (z. B. "C:\\a\\b"). */
static void browser_pfad_normal(const char* in, char* out, int max) {
    int w = 0, r = 0, n = 0; int starts[64];
    if (in[0] && in[1] == ':') { out[w++] = in[0]; out[w++] = ':'; r = 2; }
    while (in[r]) {
        while (in[r] == '\\' || in[r] == '/') r++;
        if (!in[r]) break;
        int a = r; while (in[r] && in[r] != '\\' && in[r] != '/') r++;
        int l = r - a;
        if (l == 1 && in[a] == '.') continue;
        if (l == 2 && in[a] == '.' && in[a + 1] == '.') { if (n > 0) w = starts[--n]; continue; }
        if (n < 64 && w + l + 2 < max) { starts[n++] = w; out[w++] = '\\'; for (int k = 0; k < l; k++) out[w++] = in[a + k]; }
    }
    out[w] = 0;
}
static void browser_url_aufloesen_roh(const char* basis, const char* href, char* ziel, int ziel_max) {
    if (browser_ist_absolutes_ziel(href) || !basis[0]) {
        int i = 0;
        while (href[i] && i < ziel_max - 1) { ziel[i] = href[i]; i++; }
        ziel[i] = 0;
        return;
    }

    if (browser_ist_url_schema(basis)) {
        int host_ende = browser_schema_laenge(basis);
        while (basis[host_ende] && basis[host_ende] != '/') host_ende++;

        int i = 0;
        if (href[0] == '?' || href[0] == '#') {
            /* nur Abfrage bzw. Sprungmarke: dieselbe Seite, ohne alte Abfrage/Marke */
            while (basis[i] && basis[i] != '#' && !(basis[i] == '?' && href[0] == '?') && i < ziel_max - 1) { ziel[i] = basis[i]; i++; }
        } else if (href[0] == '/') {
            /* Host-absolut: nur Schema+Host kopieren, OHNE
             * abschliessenden Schraegstrich — href bringt seinen
             * eigenen '/' schon mit. */
            while (i < host_ende && i < ziel_max - 1) { ziel[i] = basis[i]; i++; }
        } else {
            /* Verzeichnis-relativ: bis EINSCHLIESSLICH des letzten
             * '/' kopieren (sonst fehlt der Trenner vor href, siehe
             * Testfall in der Entwicklungshistorie). */
            int letzter_slash = host_ende;
            for (int k = host_ende; basis[k]; k++) if (basis[k] == '/') letzter_slash = k;
            while (i <= letzter_slash && i < ziel_max - 1) { ziel[i] = basis[i]; i++; }
        }
        int j = 0;
        while (href[j] && i < ziel_max - 1) ziel[i++] = href[j++];
        ziel[i] = 0;
        return;
    }

    /* Lokaler VFS-Pfad als Basis */
    int i = 0;
    if (href[0] != '#' && href[0] != '?') {
        /* Pfad aufbauen (Trenner '/' oder '\\'), dann "." und ".." aufloesen; Abfrage/Marke (? #) bleibt unveraendert am Ende */
        char tmp[BROWSER_URL_MAX]; int t = 0;
        int dir_ende = -1;
        for (int k = 0; basis[k] && basis[k] != '#' && basis[k] != '?'; k++) if (basis[k] == '\\' || basis[k] == '/') dir_ende = k;
        if (href[0] == '\\' || href[0] == '/') { if (basis[1] == ':') { tmp[t++] = basis[0]; tmp[t++] = ':'; } }
        else for (int k = 0; k <= dir_ende && t < (int)sizeof tmp - 2; k++) tmp[t++] = basis[k];
        int hs = 0; while (href[hs] && href[hs] != '?' && href[hs] != '#') hs++;
        for (int k = 0; k < hs && t < (int)sizeof tmp - 2; k++) tmp[t++] = href[k];
        tmp[t] = 0;
        browser_pfad_normal(tmp, ziel, ziel_max - 1);
        int w = 0; while (ziel[w]) w++;
        for (int k = hs; href[k] && w < ziel_max - 1; k++) ziel[w++] = href[k];
        ziel[w] = 0;
        return;
    }
    if (href[0] == '\\') {
        /* Laufwerksbuchstaben ("C:") von basis uebernehmen, Rest = href */
        while (i < 2 && basis[i] && i < ziel_max - 1) { ziel[i] = basis[i]; i++; }
    } else {
        int letzter_slash = -1;
        for (int k = 0; basis[k]; k++) if (basis[k] == '\\') letzter_slash = k;
        while (i <= letzter_slash && i < ziel_max - 1) { ziel[i] = basis[i]; i++; }
    }
    int j = 0;
    while (href[j] && i < ziel_max - 1) ziel[i++] = href[j++];
    ziel[i] = 0;
}


/* Vollstaendige Aufloesung: zusaetzlich "//host/pfad" (Schema der Seite uebernehmen) und
 * "./" bzw. "../" im Pfad von http(s)-Adressen. */
static void browser_url_aufloesen(const char* basis, const char* href, char* ziel, int ziel_max) {
    if (href[0] == '/' && href[1] == '/' && browser_ist_netzwerk(basis)) {
        int p = 0;
        int sl = browser_ist_https(basis) ? 6 : 5;   /* "https:" / "http:" */
        while (p < sl && p < ziel_max - 1) { ziel[p] = basis[p]; p++; }
        int j = 0;
        while (href[j] && p < ziel_max - 1) ziel[p++] = href[j++];
        ziel[p] = 0;
    } else {
        browser_url_aufloesen_roh(basis, href, ziel, ziel_max);
    }
    if (!browser_ist_netzwerk(ziel)) return;

    /* Pfad normalisieren: Segmente "." entfernen, ".." steigt auf. Ende = '?' / '#' / Stringende. */
    int host_ende = browser_schema_laenge(ziel);
    while (ziel[host_ende] && ziel[host_ende] != '/' && ziel[host_ende] != '?' && ziel[host_ende] != '#') host_ende++;
    if (ziel[host_ende] != '/') return;
    int ende = host_ende;
    while (ziel[ende] && ziel[ende] != '?' && ziel[ende] != '#') ende++;
    char rest[320]; int rl = 0;
    for (int k = ende; ziel[k] && rl < (int)sizeof(rest) - 1; k++) rest[rl++] = ziel[k];
    rest[rl] = 0;

    int w = host_ende;            /* Schreibposition (hinter dem Host) */
    int r = host_ende;            /* Leseposition am '/' */
    while (r < ende) {
        /* ziel[r] == '/': Segment lesen */
        int seg = r + 1, se = seg;
        while (se < ende && ziel[se] != '/') se++;
        int sl2 = se - seg;
        if (sl2 == 1 && ziel[seg] == '.') {
            /* "." -> weglassen */
        } else if (sl2 == 2 && ziel[seg] == '.' && ziel[seg + 1] == '.') {
            if (w > host_ende) { w--; while (w > host_ende && ziel[w] != '/') w--; }   /* letztes Segment entfernen */
        } else {
            if (w < ziel_max - 1) ziel[w++] = '/';
            for (int k = seg; k < se && w < ziel_max - 1; k++) ziel[w++] = ziel[k];
        }
        r = se;
        if (r >= ende) {
            /* Endete der Pfad auf "/." oder "/..", bleibt ein abschliessender '/' */
            if (sl2 == 1 && ziel[seg] == '.' && w < ziel_max - 1) { if (w == host_ende || ziel[w - 1] != '/') ziel[w++] = '/'; }
            else if (sl2 == 2 && ziel[seg] == '.' && ziel[seg + 1] == '.' && w < ziel_max - 1) { if (w == host_ende || ziel[w - 1] != '/') ziel[w++] = '/'; }
        }
    }
    if (w == host_ende && w < ziel_max - 1) ziel[w++] = '/';
    for (int k = 0; rest[k] && w < ziel_max - 1; k++) ziel[w++] = rest[k];
    ziel[w] = 0;
}


/* ─── Bilder nachladen ─── */
static int browser_attr_zahl(struct dom_node* n, const char* name) {
    const char* v = dom_attribut_holen(n, name);
    if (!v) return 0;
    int r = 0;
    while (*v >= '0' && *v <= '9') { r = r * 10 + (*v - '0'); v++; if (r > 100000) return 0; }
    if (*v == '%') return 0;
    return r;
}

/* Erste url(...) aus einem background-image-Wert, gegen die Seitenadresse aufgeloest. 0 = keine/nicht ladbar (data:) */
static int browser_hg_url(const char* bi, char* out, int max) {
    for (const char* p = bi; *p; p++) {
        if ((p[0] | 32) != 'u' || (p[1] | 32) != 'r' || (p[2] | 32) != 'l' || p[3] != '(') continue;
        p += 4;
        while (*p == ' ') p++;
        char q = (*p == '"' || *p == '\'') ? *p++ : 0;
        char roh[BROWSER_URL_MAX]; int n = 0;
        while (*p && n < (int)sizeof roh - 1 && (q ? *p != q : (*p != ')' && *p != ' '))) roh[n++] = *p++;
        roh[n] = 0;
        if (!n) return 0;
        if (roh[0] == 'd' && roh[1] == 'a' && roh[2] == 't' && roh[3] == 'a' && roh[4] == ':') { out[0] = 0; return 2; }   /* data:-Adresse: wird aus dem Wert selbst gelesen */
        browser_url_aufloesen(browser_pfad, roh, out, max);
        return 1;
    }
    return 0;
}


/* ─── srcset / <picture> ─── */
static int browser_praefix_ci(const char* a, const char* b) { while (*b) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (x != y) return 0; a++; b++; } return 1; }
static int browser_sicht_breite(void) {
    int32_t cx, cy; uint32_t cw = 500, ch = 300;
    if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
    return browser_inhalt_breite(cw);
}
static int browser_zahl_in(const char* p, const char* e, int* out) {
    int v = 0, n = 0; while (p < e && *p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; n++; if (v > 100000) break; }
    *out = v; return n;
}
/* media-Angabe einer <source>: (min-width: Npx) / (max-width: Npx) mit "and"; unbekanntes zaehlt als erfuellt, print/dark nicht */
static int browser_media_passt(const char* m, int breite) {
    if (!m || !m[0]) return 1;
    for (const char* p = m; *p; p++) {
        if (browser_praefix_ci(p, "print")) return 0;
        if (browser_praefix_ci(p, "prefers-color-scheme") && strstr(p, "dark")) return 0;
        int minw = browser_praefix_ci(p, "min-width"), maxw = browser_praefix_ci(p, "max-width");
        if (minw || maxw) {
            const char* q = p + 9; while (*q == ' ' || *q == ':') q++;
            int v; if (!browser_zahl_in(q, q + 8, &v)) continue;
            const char* u = q; while (*u >= '0' && *u <= '9') u++;
            if (u[0] == 'e' && u[1] == 'm') v *= 16;
            if (minw && breite < v) return 0;
            if (maxw && breite > v) return 0;
        }
    }
    return 1;
}
/* Wahl aus einer srcset-Liste fuer die Zielbreite (Pixel). Rueckgabe: 1 = gefunden */
static int browser_srcset_waehlen(const char* ss, int ziel, char* out, int max) {
    int best_n = 0; char best[BROWSER_URL_MAX]; int best_w = 0, best_x = 0, best_ist_w = 0, hat = 0;
    const char* p = ss;
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\t' || *p == '\r') p++;
        if (!*p) break;
        const char* u = p; while (*p && *p != ' ' && *p != ',' && *p != '\n' && *p != '\t') p++;
        int ul = (int)(p - u);
        if (ul > 0 && p[-1] == ',') { ul--; }       /* "a.jpg," ohne Leerzeichen */
        const char* d = p; while (*d == ' ') d++;
        int w = 0, x = 100, ist_w = 0;
        if (*d >= '0' && *d <= '9') {
            int v; int n = browser_zahl_in(d, d + 10, &v);
            if (d[n] == 'w') { w = v; ist_w = 1; x = 0; d += n + 1; }
            else if (d[n] == 'x' || d[n] == '.') { int teil = 0; const char* q = d + n; if (*q == '.') { q++; int f; int fn = browser_zahl_in(q, q + 3, &f); teil = fn == 1 ? f * 10 : fn == 2 ? f : f / 10; q += fn; } x = v * 100 + teil; if (*q == 'x') q++; d = q; }
        }
        p = d; while (*p && *p != ',') p++;
        if (ul <= 0 || ul >= BROWSER_URL_MAX) continue;
        if (ul >= 5 && u[0] == 'd' && u[1] == 'a' && u[2] == 't' && u[3] == 'a' && u[4] == ':') continue;
        /* besser, wenn: bei w: kleinster Wert >= ziel (sonst groesster); bei x: kleinster Wert >= 1x (sonst groesster) */
        int besser = 0;
        if (!hat) besser = 1;
        else if (ist_w) { int a = w >= ziel, b = best_w >= ziel; besser = (a && !b) || (a && b && w < best_w) || (!a && !b && w > best_w); }
        else { int a = x >= 100, b = best_x >= 100; besser = (a && !b) || (a && b && x < best_x) || (!a && !b && x > best_x); }
        if (besser) { memcpy(best, u, (size_t)ul); best[ul] = 0; best_n = ul; best_w = w; best_x = x; best_ist_w = ist_w; hat = 1; }
    }
    (void)best_ist_w;
    if (!hat || best_n >= max) return 0;
    memcpy(out, best, (size_t)best_n + 1);
    return 1;
}
static int browser_bildtyp_ok(const char* t) {   /* type= einer <source>: nur Formate, die browserbild.c kann */
    if (!t || !t[0]) return 1;
    return strstr(t, "png") || strstr(t, "jpeg") || strstr(t, "jpg") || strstr(t, "gif") || strstr(t, "bmp") || strstr(t, "webp") || strstr(t, "avif");
}
/* Quelle eines <img>: <picture><source> (erste passende), dann srcset, dann src. 0 = keine */
static int browser_img_quelle(struct dom_node* n, char* out, int max) {
    if (browser_cmp_ohne_gross(n->tag, "image") == 0) {            /* SVG <image href=...> */
        const char* h = dom_attribut_holen(n, "href"); if (!h) h = dom_attribut_holen(n, "xlink:href");
        if (!h || !h[0] || (h[0] == 'd' && h[1] == 'a' && h[2] == 't' && h[3] == 'a' && h[4] == ':')) return 0;   /* data: malt svg.c selbst */
        int i = 0; while (h[i] && i < max - 1) { out[i] = h[i]; i++; } out[i] = 0; return 1;
    }
    int breite = browser_sicht_breite();
    int ziel = browser_attr_zahl(n, "width"); if (ziel <= 0) ziel = breite;
    if (n->eltern && n->eltern->typ == DOM_ELEMENT && browser_cmp_ohne_gross(n->eltern->tag, "picture") == 0) {
        for (struct dom_node* k = n->eltern->erstes_kind; k && k != n; k = k->naechstes_geschwister) {
            if (k->typ != DOM_ELEMENT || browser_cmp_ohne_gross(k->tag, "source") != 0) continue;
            const char* ss = dom_attribut_holen(k, "srcset");
            if (!ss || !ss[0] || !browser_bildtyp_ok(dom_attribut_holen(k, "type")) || !browser_media_passt(dom_attribut_holen(k, "media"), breite)) continue;
            if (browser_srcset_waehlen(ss, ziel, out, max)) return 1;
        }
    }
    const char* ss = dom_attribut_holen(n, "srcset");
    const char* src = dom_attribut_holen(n, "src");
    if (ss && ss[0] && browser_srcset_waehlen(ss, ziel, out, max)) return 1;
    if (src && src[0]) { int i = 0; while (src[i] && i < max - 1) { out[i] = src[i]; i++; } out[i] = 0; return 1; }
    return 0;
}

static void browser_bilder_sammeln(struct dom_node* k) {
    if (!k) return;
    if (k->typ == DOM_ELEMENT && k->stil.bg_image && browser_hg_anzahl < BROWSER_HG_MAX && !k->bgbild && k->bgbild_status == 0) {
        char u[BROWSER_URL_MAX]; int versteckt = 0;
        for (struct dom_node* p = k; p; p = p->eltern) if (p->typ == DOM_ELEMENT && p->stil.display == STYLE_DISPLAY_NONE) { versteckt = 1; break; }
        if (!versteckt && browser_hg_url(k->stil.bg_image, u, sizeof u)) { browser_hg_art[browser_hg_anzahl] = 0; browser_hg_liste[browser_hg_anzahl++] = k; }
    }
    if (k->typ == DOM_ELEMENT && k->stil.cursor_url && browser_hg_anzahl < BROWSER_HG_MAX && !k->curbild && k->curbild_status == 0 && !(k->eltern && k->eltern->typ == DOM_ELEMENT && k->eltern->stil.cursor_url == k->stil.cursor_url)) {
        char u[BROWSER_URL_MAX]; int versteckt = 0;
        for (struct dom_node* p = k; p; p = p->eltern) if (p->typ == DOM_ELEMENT && p->stil.display == STYLE_DISPLAY_NONE) { versteckt = 1; break; }
        if (!versteckt && browser_hg_url(k->stil.cursor_url, u, sizeof u)) { browser_hg_art[browser_hg_anzahl] = 1; browser_hg_liste[browser_hg_anzahl++] = k; }
    }
    if (k->typ == DOM_ELEMENT && (browser_cmp_ohne_gross(k->tag, "img") == 0 || (browser_cmp_ohne_gross(k->tag, "image") == 0 && k->eltern)) && browser_bild_anzahl < BROWSER_BILD_MAX) {
        char srcpuf[BROWSER_URL_MAX]; const char* src = browser_img_quelle(k, srcpuf, sizeof srcpuf) ? srcpuf : 0;
        int versteckt = 0;
        for (struct dom_node* p = k; p; p = p->eltern) {
            if (p->typ == DOM_ELEMENT && p->stil.display == STYLE_DISPLAY_NONE) { versteckt = 1; break; }
        }
        int ist_data = src && src[0]=='d' && src[1]=='a' && src[2]=='t' && src[3]=='a' && src[4]==':';
        (void)ist_data;
        if (src && src[0] && !versteckt) browser_bild_liste[browser_bild_anzahl++] = k;
        else k->bild_status = 2;
    }
    for (struct dom_node* kind = k->erstes_kind; kind; kind = kind->naechstes_geschwister) browser_bilder_sammeln(kind);
    if ((k->sflag & SF_HOST) && k->shadow) browser_bilder_sammeln(k->shadow);      /* Schattenbaum (iframe-Inhalt, Web Components) */
}

/* ─── Service Worker im Lader ───
 * Hintergrund-Tasks (Seitenaufruf, Skripte, Stylesheets, Bilder) fragen vor dem Netz den zustaendigen Service Worker (FetchEvent). Die Antwort kommt vom
 * Service Worker, den die Hauptschleife bedient (jsd_sw_tick); wartend bearbeitet der Task dessen Netzanfragen selbst (es gibt nur EINEN Netz-Task).
 * Zustaendig ist die aktivierte Registrierung, deren Scope die Adresse der Seite umfasst (beim Seitenaufruf: die Zieladresse). Nur GET. */
static char browser_sw_client[BROWSER_URL_MAX];        /* Seite, deren Unterressourcen gerade geladen werden */
struct nz_slot;
extern const char* dn_url(void);
static void nz_text(char* d, int max, const char* a, const char* b);
static int nz_vor_ci(const char* a, const char* pre);
static void nz_ausfuehren(struct nz_slot* s);
static int nz_sw_inline(void);
static void browser_bg_warten_kurz(void) {
    timer_lebenszeichen();
    int lt = kernel_lock_ganz_freigeben();
    task_yield();
    __asm__ volatile("pause");
    kernel_lock_wieder_holen(lt);
}
/* 1 = vom Service Worker beantwortet (Koerper in puffer), 0 = nicht behandelt, -1 = Netzwerkfehler (respondWith(Response.error()) oder Fehler im Service Worker) */
static int browser_sw_abfangen(const char* url, int art, uint8_t* puffer, uint32_t cap, struct http_antwort* ant, char* url_out, int url_max, char* kopf_out, int kopf_max) {
    if (!jsd_sw_aktiv()) return 0;
    const char* client = art == 0 ? "" : (browser_sw_client[0] ? browser_sw_client : dn_url());
    int tid = jsd_sw_lader_start(url, art, client);
    if (tid <= 0) return 0;
    uint64_t start = timer_get_ticks();
    while (!jsd_sw_lader_fertig(tid)) {
        if (netdev_bg_abbruch()) { jsd_sw_lader_abbruch(tid); return 0; }
        if (timer_get_ticks() - start > 40000) { jsd_sw_lader_abbruch(tid); return 0; }
        if (nz_sw_inline()) continue;
        browser_bg_warten_kurz();
    }
    int st = 0, trunc = 0; uint32_t len = 0;
    int r = jsd_sw_lader_ergebnis(tid, puffer, cap, &st, &len, &trunc, url_out, url_max, kopf_out, kopf_max);
    if (r == 1) { ant->status_code = st; ant->body_len = len; ant->body_abgeschnitten = trunc; }
    return r;
}
/* Wie http_get(), aber mit Service Worker davor (art siehe jsd_sw_lader_start). Weiterleitungen des Service Workers werden verfolgt. */
static int browser_get_sw(struct netdev* dev, const char* url, uint8_t* puffer, uint32_t cap, struct http_antwort* ant, int art) {
    /* Werbeblocker: Skripte, Stylesheets und Bilder (nicht die Seite selbst, art 0) an Werbe-Adressen werden nicht gesendet. */
    if (art != 0 && wb_blockiert(url)) {
        wb_zaehlen();
        ant->status_code = 403; ant->body_len = 0; ant->body_abgeschnitten = 0;
        return 1;
    }
    if (art != 0 && !jsd_sw_aktiv() && vorlader_holen(url, puffer, cap, ant)) return 1;   /* schon gleichzeitig vorgeladen */
    char u[BROWSER_URL_MAX]; nz_text(u, sizeof u, url, 0);
    for (int n = 0; n < 6; n++) {
        char uo[BROWSER_URL_MAX], kopf[4096]; kopf[0] = 0; uo[0] = 0;
        int r = browser_sw_abfangen(u, art, puffer, cap, ant, uo, sizeof uo, kopf, sizeof kopf);
        if (r == 0) return http_get(dev, u, puffer, cap, ant);
        if (r < 0) { http_synth_fehler(); ant->status_code = 0; ant->body_len = 0; ant->body_abgeschnitten = 0; return 0; }
        int st = ant->status_code;
        if (st == 301 || st == 302 || st == 303 || st == 307 || st == 308) {
            char loc[BROWSER_URL_MAX]; loc[0] = 0;
            for (const char* p = kopf; *p; ) {
                const char* e = p; while (*e && *e != '\n') e++;
                if (nz_vor_ci(p, "location:")) { const char* v = p + 9; while (v < e && *v == ' ') v++; const char* ve = e; while (ve > v && (ve[-1] == '\r' || ve[-1] == ' ')) ve--; int l = (int)(ve - v); if (l > (int)sizeof loc - 1) l = (int)sizeof loc - 1; memcpy(loc, v, (size_t)l); loc[l] = 0; }
                p = *e ? e + 1 : e;
            }
            if (loc[0]) { char nu[BROWSER_URL_MAX]; browser_url_aufloesen(u, loc, nu, sizeof nu); nz_text(u, sizeof u, nu, 0); continue; }
        }
        http_synth_setzen(uo[0] ? uo : u, kopf);
        return 1;
    }
    http_synth_fehler(); return 0;
}
/* Lokaler Dateipfad aus einer Adresse: Abfrage/Marke abschneiden, %XX dekodieren, '/' -> '\\' */
static void browser_lokal_pfad(const char* url, char* ziel, int max) {
    char vp[BROWSER_URL_MAX];
    const char* q = url;
    if (browser_ist_file(url)) { browser_file_url_zu_vfs_pfad(url, vp, sizeof vp); q = vp; }
    int o = 0;
    for (int i = 0; q[i] && q[i] != '?' && q[i] != '#' && o < max - 1; i++) {
        char c = q[i];
        if (c == '%' && q[i + 1] && q[i + 2]) {
            int h1 = q[i + 1] >= '0' && q[i + 1] <= '9' ? q[i + 1] - '0' : (q[i + 1] | 32) >= 'a' && (q[i + 1] | 32) <= 'f' ? (q[i + 1] | 32) - 'a' + 10 : -1;
            int h2 = q[i + 2] >= '0' && q[i + 2] <= '9' ? q[i + 2] - '0' : (q[i + 2] | 32) >= 'a' && (q[i + 2] | 32) <= 'f' ? (q[i + 2] | 32) - 'a' + 10 : -1;
            if (h1 >= 0 && h2 >= 0) { c = (char)(h1 * 16 + h2); i += 2; }
        }
        ziel[o++] = c == '/' ? '\\' : c;
    }
    ziel[o] = 0;
}
/* Datei (Netz oder lokal) in den Puffer holen. 0 = ok. */
static int browser_bild_datei_holen(const char* url, uint8_t* puffer, uint32_t cap, uint32_t* n_out) {
    if (browser_ist_netzwerk(url)) {
        struct netdev* dev = netdev_default();
        if (!dev) return -1;
        struct http_antwort ant;
        int ok = browser_get_sw(dev, url, puffer, cap, &ant, 3);
        if (!ok || ant.status_code != 200 || ant.body_abgeschnitten || ant.body_len == 0) return -1;
        *n_out = ant.body_len;
        return 0;
    }
    char vp[VFS_MAX_PATH];
    browser_lokal_pfad(url, vp, sizeof vp);
    const char* pfad = vp;
    struct vfs_dirent info;
    if (vfs_stat(pfad, &info) != 0 || info.size == 0 || info.size > cap) return -1;
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int g = vfs_read(fd, puffer, info.size);
    vfs_close(fd);
    if (g <= 0) return -1;
    *n_out = (uint32_t)g;
    return 0;
}

/* Datei holen und dekodieren (Netz ODER lokal). Laeuft entweder im Hintergrund-Task oder (lokale
 * Dateien) direkt in der Hauptschleife. Liefert das fertige Bitmap oder 0. */
static struct browser_bild* browser_bild_holen_und_dekodieren(const char* url, int aw, int ah, int max_w) {
    uint64_t seiten = 0;
    uint8_t* puf = (uint8_t*)browserbild_puffer(BROWSERBILD_MAX_DATEI, &seiten);
    if (!puf) return 0;
    uint32_t len = 0;
    struct browser_bild* b = 0;
    if (browser_bild_datei_holen(url, puf, BROWSERBILD_MAX_DATEI, &len) == 0 && !netdev_bg_abbruch()) {
        const char* fehler = 0;
        /* Im Hintergrund-Task (haelt die Kernel-Sperre) ohne Sperre rechnen, siehe browserbild.c (SMP-Phase 4); in der Hauptschleife normal. */
        if (browser_kursor_modus) b = browserbild_zeiger(puf, len, &fehler);
        else b = netdev_ist_bg_task() ? browserbild_dekodieren_ohne_sperre(puf, len, aw, ah, max_w, &fehler)
                                 : browserbild_dekodieren(puf, len, aw, ah, max_w, &fehler);
        if (!b && fehler) { serial_debug_print("[browser] Bild nicht darstellbar: "); serial_debug_print(fehler); serial_debug_print("\n"); }
    }
    browserbild_puffer_frei(puf, seiten);
    return b;
}

/* Ergebnis in den Baum eintragen (nur Hauptschleife!): Layout neu, neu zeichnen. */
static void browser_hg_anwenden(struct dom_node* n, struct browser_bild* b) {
    if (b) { n->bgbild = b; n->bgbild_status = 1; browser_bild_bytes += (uint64_t)b->w * (uint64_t)b->h * 4; }
    else n->bgbild_status = 2;
    wm_mark_dirty();        /* Hintergruende aendern die Groesse nicht: kein neues Layout */
}

static void browser_kursor_anwenden(struct dom_node* n, struct browser_bild* b) {
    if (b) { n->curbild = b; n->curbild_status = 1; } else n->curbild_status = 2;
    wm_mark_dirty();
}

static void browser_bild_anwenden(struct dom_node* n, struct browser_bild* b) {
    int32_t cx, cy; uint32_t cw = 500, ch = 300;
    if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
    if (b) {
        n->bild = b; n->bild_status = 1;
        browser_bild_bytes += (uint64_t)b->w * (uint64_t)b->h * 4 * (uint64_t)(b->nf > 1 ? b->nf : 1);
        browser_vh_setzen(ch);
        browser_dokument_hoehe = layout_ausfuehren(browser_dokument, 0, 0, browser_inhalt_breite(cw), browser_stylesheet);
        int32_t inhalt_h = (int32_t)ch - BROWSER_WERKZEUGLEISTE_HOEHE - BROWSER_STATUSZEILE_HOEHE;
        browser_bildlauf_klemmen(cw, inhalt_h);
    } else {
        n->bild_status = 2;
    }
    wm_mark_dirty();
}

/* Auftrag fuer EIN Bild vorbereiten. 0 = schon erledigt (Zaehlpixel, Speichergrenze ...), 1 = Auftrag steht. */

/* ─── data:-Adressen (Bilder, auch SVG) ─── */
static int browser_b64w(char c) { if (c >= 'A' && c <= 'Z') return c - 'A'; if (c >= 'a' && c <= 'z') return c - 'a' + 26; if (c >= '0' && c <= '9') return c - '0' + 52; if (c == '+' || c == '-') return 62; if (c == '/' || c == '_') return 63; return -1; }
static int browser_hexw(char c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; if (c >= 'A' && c <= 'F') return c - 'A' + 10; return -1; }
/* data:[typ][;base64],Daten (d bis e, e = 0: bis NUL) in out dekodieren; 0 = ok */
static int browser_data_dekodieren(const char* d, const char* e, uint8_t* out, uint32_t cap, uint32_t* n_out) {
    if (!e) e = d + strlen(d);
    if (e - d < 6) return -1;
    d += 5;
    const char* komma = d; while (komma < e && *komma != ',') komma++;
    if (komma >= e) return -1;
    int b64 = 0; for (const char* p = d; p + 6 <= komma; p++) if (browser_praefix_ci(p, ";base64")) b64 = 1;
    uint32_t n = 0; const char* p = komma + 1;
    if (b64) {
        uint32_t acc = 0; int bits = 0;
        for (; p < e; p++) {
            if (*p == '=') break;
            int v = browser_b64w(*p); if (v < 0) { if (*p == '%' && p + 2 < e) { int h = browser_hexw(p[1]), l = browser_hexw(p[2]); if (h >= 0 && l >= 0 && (h * 16 + l) == '=') break; } continue; }
            acc = (acc << 6) | (uint32_t)v; bits += 6;
            if (bits >= 8) { bits -= 8; if (n >= cap) return -1; out[n++] = (uint8_t)(acc >> bits); }
        }
    } else {
        for (; p < e; p++) {
            if (n >= cap) return -1;
            if (*p == '%' && p + 2 < e + 0 && browser_hexw(p[1]) >= 0 && browser_hexw(p[2]) >= 0) { out[n++] = (uint8_t)(browser_hexw(p[1]) * 16 + browser_hexw(p[2])); p += 2; }
            else out[n++] = (uint8_t)*p;
        }
    }
    if (n == 0) return -1;
    *n_out = n; return 0;
}
static struct browser_bild* browser_bild_aus_data(const char* d, const char* e, int aw, int ah, int max_w) {
    if (!e) e = d + strlen(d);
    uint64_t seiten = 0; uint32_t cap = (uint32_t)(e - d) + 16;
    if (cap > BROWSERBILD_MAX_DATEI) return 0;
    uint8_t* puf = (uint8_t*)browserbild_puffer(cap, &seiten);
    if (!puf) return 0;
    uint32_t n = 0; struct browser_bild* b = 0;
    if (browser_data_dekodieren(d, e, puf, cap, &n) == 0) {
        const char* fehler = 0;
        b = browser_kursor_modus ? browserbild_zeiger(puf, n, &fehler) : browserbild_dekodieren(puf, n, aw, ah, max_w, &fehler);
        if (!b && fehler) { serial_debug_print("[browser] data:-Bild nicht darstellbar: "); serial_debug_print(fehler); serial_debug_print("\n"); }
    }
    browserbild_puffer_frei(puf, seiten);
    return b;
}
/* Anfang und Ende (exklusiv) der data:-Adresse im ersten url(...) eines background-image-Wertes; 0 = keine */
static const char* browser_hg_data(const char* bi, const char** ende) {
    for (const char* p = bi; *p; p++) {
        if ((p[0] | 32) != 'u' || (p[1] | 32) != 'r' || (p[2] | 32) != 'l' || p[3] != '(') continue;
        p += 4; while (*p == ' ') p++;
        char q = (*p == '"' || *p == '\'') ? *p++ : 0;
        if (!browser_praefix_ci(p, "data:")) return 0;
        const char* e = p; while (*e && (q ? *e != q : (*e != ')' && *e != ' '))) e++;
        *ende = e; return p;
    }
    return 0;
}

static int browser_bild_vorbereiten(struct dom_node* n, char* url, int url_max, int* aw, int* ah, int* max_w) {
    char srcpuf[BROWSER_URL_MAX];
    const char* src = browser_img_quelle(n, srcpuf, sizeof srcpuf) ? srcpuf : 0;
    if (!src) { n->bild_status = 2; return 0; }
    *aw = browser_attr_zahl(n, "width"); *ah = browser_attr_zahl(n, "height");
    if (browser_cmp_ohne_gross(n->tag, "image") == 0) *aw = *ah = 0;                    /* SVG-Bild: Eigengroesse, svg.c passt an */
    if (*aw > 0 && *aw <= 2 && *ah > 0 && *ah <= 2) { n->bild_status = 3; return 0; }   /* Zaehlpixel */
    if (browser_bild_bytes >= BROWSER_BILD_SPEICHER_MAX) { n->bild_status = 2; return 0; }
    browser_url_aufloesen(browser_pfad, src, url, url_max);
    int32_t cx, cy; uint32_t cw = 500, ch = 300;
    if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
    *max_w = browser_inhalt_breite(cw) - 8;
    return 1;
}

/* ─── Hintergrund-Task fuer Netzwerkbilder ───
 * Pro Bild ein Kernel-Task. Er fasst das DOM NICHT an: er bekommt URL und Masse, holt und dekodiert
 * (kooperativ: Kernel-Sperre frei + yield in den Warteschleifen und im Decoder, siehe netdev.h) und
 * legt nur das fertige Bitmap ab. Die Hauptschleife traegt es ein -- falls die Seite inzwischen
 * gewechselt hat (Generation), wird es verworfen. Navigation setzt das Abbruch-Flag. */
static int browser_bg_laeuft = 0;
static int browser_bg_gen = 0;                    /* wird bei jedem Seitenwechsel erhoeht */
static int browser_bg_gen_auftrag = 0;
static struct dom_node* browser_bg_knoten = 0;
static char browser_bg_url[320];
static int browser_bg_aw, browser_bg_ah, browser_bg_max_w;
static struct browser_bild* volatile browser_bg_bild = 0;
static volatile int browser_bg_fertig = 0;

static void browser_bild_task_entry(void) {
    kernel_lock();
    browser_kursor_modus = browser_bg_hg == 2;
    struct browser_bild* b = browser_bild_holen_und_dekodieren(browser_bg_url, browser_bg_aw, browser_bg_ah, browser_bg_max_w);
    browser_kursor_modus = 0;
    browser_bg_bild = b;
    netdev_bg_task_setzen(-1);      /* loescht auch das Abbruch-Flag */
    browser_bg_fertig = 1;
    kernel_unlock();
    task_exit();
}

static void browser_info_zahl(char* z, int* p, int v) {
    char t[12]; int l = 0;
    if (v <= 0) t[l++] = '0';
    while (v > 0) { t[l++] = (char)('0' + v % 10); v /= 10; }
    while (l) z[(*p)++] = t[--l];
}

/* Aus der Hauptschleife: Ergebnis eintragen, dann das naechste Bild anstossen. */
static int browser_seite_laeuft;
static volatile int browser_aufbau_laeuft, browser_aufbau_fertig;   /* Seitenaufbau in der Hintergrund-Task (siehe browser_seite_aufbauen) */
static int browser_seite_wartet;
static void browser_seite_tick(void);
/* ─── Netzdienst fuer Skripte (fetch / XMLHttpRequest) ───
 * Skripte reichen Anfragen ueber jsd_netz_start() ein; die Hauptschleife arbeitet sie nacheinander ab: lokale Dateien direkt,
 * Netzadressen in einem Hintergrund-Task (derselbe Mechanismus wie Bilder/Seiten, also hoechstens EIN Netz-Task). Das Ergebnis
 * geht ueber jsd_netz_fertig() an das Skript zurueck. Regeln (ehrlich): gleiche Herkunft = Cookies werden mitgeschickt;
 * andere Herkunft = ohne Cookies, nur "einfache" Anfragen (GET/POST, nur Accept/Accept-Language/Content-Language/Content-Type
 * mit Formular- oder Text-Typ), und die Antwort muss Access-Control-Allow-Origin passend setzen - eine Vorabanfrage (OPTIONS)
 * gibt es nicht. Antworten bis 2 MB, Anfragekoerper bis 32 MB. Mit Seitenwechsel werden offene Anfragen verworfen. */
#define NZ_MAX 12
#define NZ_ANTWORT_MAX (2u * 1024u * 1024u)
#define NZ_BODY_MAX (32u << 20)
extern const char* dn_url(void);
struct nz_slot { int belegt, gestartet, id, flags, cross, sw; char methode[8]; char url[BROWSER_URL_MAX]; char zus[1400]; char ct[100]; char herkunft[100]; char fehler[200]; char* body; int body_len; };
static struct nz_slot NZ[NZ_MAX];
#define NZ_FRAMENAV 0x100                 /* Navigation eines Frames (kein Skript-Abruf): Cookies wie bei einem Seitenaufruf, keine CORS-Pruefung */
static const char* nz_seite_vorgabe = 0;  /* gesetzt: diese Adresse gilt als anfragende Seite (Frame) statt dn_url() */
static void browser_frame_antwort(int id, int status, const char* url, const char* body, int len, const char* fehler);
static int nz_gen = 0, nz_gen_auftrag = 0, nz_lauf = -1, nz_lauf_id = 0, nz_pause = 0;
static volatile int browser_netz_fertig = 0;
static char* nz_aus_body = 0; static volatile int nz_aus_len = 0, nz_aus_status = 0;
static char nz_aus_fehler[200], nz_aus_url[BROWSER_URL_MAX], nz_aus_kopf[16384];

static char nz_kl(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int nz_gleich_ci(const char* a, const char* b) { while (*a && *b) { if (nz_kl(*a) != nz_kl(*b)) return 0; a++; b++; } return *a == *b; }
static int nz_vor_ci(const char* a, const char* pre) { while (*pre) { if (nz_kl(*a) != *pre) return 0; a++; pre++; } return 1; }
static void nz_text(char* d, int max, const char* a, const char* b) { int n = 0; while (a && *a && n < max - 1) d[n++] = *a++; while (b && *b && n < max - 1) d[n++] = *b++; d[n] = 0; }
/* "schema://host[:port]" in Kleinschrift, Standardports weg; leer, wenn keine Netzadresse */
static void nz_herkunft(const char* url, char* out, int max) {
    out[0] = 0; int https = 0, n = 0;
    if (nz_vor_ci(url, "https://")) { https = 1; url += 8; } else if (nz_vor_ci(url, "http://")) url += 7; else return;
    const char* pre = https ? "https://" : "http://"; while (*pre && n < max - 1) out[n++] = *pre++;
    while (*url && *url != '/' && *url != '?' && *url != '#' && n < max - 1) out[n++] = nz_kl(*url++);
    out[n] = 0;
    const char* sfx = https ? ":443" : ":80";
    int sl = https ? 4 : 3; if (n > sl) { int ok = 1; for (int i = 0; i < sl; i++) if (out[n - sl + i] != sfx[i]) ok = 0; if (ok) out[n - sl] = 0; }
}
/* Anfrage-Kopfzeilen aus dem Skript ("Name: Wert" je Zeile) pruefen und bereinigen. 0 = Fehler (Text in fehler). */
static int nz_kopf_pruefen(const char* kopf, int cross, char* zus, int zmax, char* ct, int ctmax, char* fehler, int fmax) {
    static const char* const verboten[] = { "host", "content-length", "connection", "cookie", "cookie2", "transfer-encoding", "upgrade", "user-agent", "origin", "referer", "accept-encoding", "te", "keep-alive", "date", "expect", "via", "trailer", "dnt", 0 };
    int zn = 0; zus[0] = 0; ct[0] = 0;
    const char* p = kopf;
    while (*p) {
        const char* e = p; while (*e && *e != '\n') e++;
        const char* dp = p; while (dp < e && *dp != ':') dp++;
        if (dp < e && dp > p) {
            char name[48]; int nl = (int)(dp - p); int gut = nl < 47;
            for (int i = 0; gut && i < nl; i++) { char c = p[i]; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) gut = 0; }
            const char* v = dp + 1; while (v < e && (*v == ' ' || *v == '\t')) v++;
            const char* ve = e; while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t' || ve[-1] == '\r')) ve--;
            for (const char* q = v; gut && q < ve; q++) if (((unsigned char)*q < 0x20 && *q != '\t') || (unsigned char)*q > 0x7e) gut = 0;
            if (gut) {
                for (int i = 0; i < nl; i++) name[i] = nz_kl(p[i]); name[nl] = 0;
                int weg = nz_vor_ci(name, "proxy-") || nz_vor_ci(name, "sec-");
                for (int i = 0; !weg && verboten[i]; i++) if (!strcmp(name, verboten[i])) weg = 1;
                if (!weg) {
                    if (!strcmp(name, "content-type")) {
                        int vl = (int)(ve - v); if (vl > ctmax - 1) vl = ctmax - 1; memcpy(ct, v, (size_t)vl); ct[vl] = 0;
                        if (cross && !(nz_vor_ci(ct, "application/x-www-form-urlencoded") || nz_vor_ci(ct, "multipart/form-data") || nz_vor_ci(ct, "text/plain"))) {
                            nz_text(fehler, fmax, "Seitenuebergreifende Anfrage mit diesem Content-Type braucht eine Vorabanfrage (OPTIONS); die gibt es hier nicht.", 0); return 0; }
                    } else {
                        if (cross && strcmp(name, "accept") && strcmp(name, "accept-language") && strcmp(name, "content-language")) {
                            char t[160]; nz_text(t, sizeof t, "Seitenuebergreifende Anfrage mit der Kopfzeile \"", name); nz_text(fehler, fmax, t, "\" braucht eine Vorabanfrage (OPTIONS); die gibt es hier nicht."); return 0; }
                        int need = nl + (int)(ve - v) + 4;
                        if (zn + need < zmax) { memcpy(zus + zn, p, (size_t)nl); zn += nl; zus[zn++] = ':'; zus[zn++] = ' '; memcpy(zus + zn, v, (size_t)(ve - v)); zn += (int)(ve - v); zus[zn++] = '\r'; zus[zn++] = '\n'; zus[zn] = 0; }
                    }
                }
            }
        }
        p = *e ? e + 1 : e;
    }
    return 1;
}
static void nz_slot_frei(struct nz_slot* s) { if (s->body) kfree(s->body); memset(s, 0, sizeof *s); }
static void browser_netz_verwerfen(void) {
    nz_gen++;
    for (int i = 0; i < NZ_MAX; i++) if (i != nz_lauf && !NZ[i].sw) nz_slot_frei(&NZ[i]);
    if (nz_lauf >= 0 && !NZ[nz_lauf].sw && NZ[nz_lauf].body) { kfree(NZ[nz_lauf].body); NZ[nz_lauf].body = 0; }
}
static int nz_start_intern(int id, int sw, const char* org, const char* methode, const char* url, const char* kopf, const void* body, int body_len, int flags) {
    if (!sw && !browser_dokument) return 0;
    int fr = -1; for (int i = 0; i < NZ_MAX; i++) if (!NZ[i].belegt) { fr = i; break; }
    if (fr < 0) return 0;
    struct nz_slot* s = &NZ[fr]; memset(s, 0, sizeof *s);
    s->belegt = 1; s->id = id; s->flags = flags; s->sw = sw;
    nz_text(s->methode, sizeof s->methode, methode, 0);
    for (char* c = s->methode; *c; c++) *c = (char)((*c >= 'a' && *c <= 'z') ? *c - 32 : *c);
    const char* seite = sw ? org : (nz_seite_vorgabe ? nz_seite_vorgabe : dn_url()); char po[100], uo[100];
    nz_herkunft(seite, po, sizeof po);
    if (browser_ist_absolutes_ziel(url)) nz_text(s->url, sizeof s->url, url, 0); else browser_url_aufloesen(seite, url, s->url, sizeof s->url);
    nz_herkunft(s->url, uo, sizeof uo);
    int netz = uo[0] != 0;
    int get = !strcmp(s->methode, "GET"), post = !strcmp(s->methode, "POST");
    if (!get && !post && strcmp(s->methode, "PUT") && strcmp(s->methode, "PATCH") && strcmp(s->methode, "DELETE")) { nz_text(s->fehler, sizeof s->fehler, "Methode wird nicht unterstuetzt: ", s->methode); return 1; }
    if (!netz && sw) { nz_text(s->fehler, sizeof s->fehler, "Ein Service Worker darf nur Netzadressen (http, https) abrufen.", 0); return 1; }
    if (!netz) {
        if (!browser_ist_url_schema(s->url) && !(((s->url[0] >= 'A' && s->url[0] <= 'Z') || (s->url[0] >= 'a' && s->url[0] <= 'z')) && s->url[1] == ':')) { nz_text(s->fehler, sizeof s->fehler, "Adresse nicht unterstuetzt (nur http, https und lokale Dateien)", 0); return 1; }
        if (po[0]) { nz_text(s->fehler, sizeof s->fehler, "Eine Netzwerkseite darf keine lokalen Dateien lesen.", 0); return 1; }
        if (!get) { nz_text(s->fehler, sizeof s->fehler, "Lokale Dateien lassen sich nur lesen (GET).", 0); return 1; }
        return 1;
    }
    s->cross = strcmp(po, uo) != 0;
    nz_text(s->herkunft, sizeof s->herkunft, po[0] ? po : "null", 0);
    if (s->cross && !get && !post) { nz_text(s->fehler, sizeof s->fehler, "Seitenuebergreifende Anfrage mit dieser Methode braucht eine Vorabanfrage (OPTIONS); die gibt es hier nicht.", 0); return 1; }
    if (body_len > NZ_BODY_MAX) { nz_text(s->fehler, sizeof s->fehler, "Anfragekoerper groesser als 32 MB wird nicht unterstuetzt.", 0); return 1; }
    if (get && body_len > 0) body_len = 0;
    char zus[1400]; if (!nz_kopf_pruefen(kopf, s->cross, zus, sizeof zus, s->ct, sizeof s->ct, s->fehler, sizeof s->fehler)) return 1;
    nz_text(s->zus, sizeof s->zus, zus, 0);
    if (s->cross || !get) { int l = (int)strlen(s->zus); const char* o = "Origin: "; const char* h = s->herkunft; int n = l; while (*o && n < (int)sizeof s->zus - 4) s->zus[n++] = *o++; while (*h && n < (int)sizeof s->zus - 4) s->zus[n++] = *h++; s->zus[n++] = '\r'; s->zus[n++] = '\n'; s->zus[n] = 0; }
    if (body_len > 0) { s->body = (char*)kmalloc((size_t)body_len); if (!s->body) { nz_text(s->fehler, sizeof s->fehler, "Zu wenig Arbeitsspeicher.", 0); return 1; } memcpy(s->body, body, (size_t)body_len); s->body_len = body_len; }
    return 1;
}
static int browser_netz_start(int id, const char* methode, const char* url, const char* kopf, const void* body, int body_len, int flags) { return nz_start_intern(id, 0, 0, methode, url, kopf, body, body_len, flags); }
static int browser_sw_netz_start(int id, const char* org, const char* methode, const char* url, const char* kopf, const void* body, int body_len, int flags) { return nz_start_intern(id, 1, org, methode, url, kopf, body, body_len, flags); }
/* Langlebige Verbindungen (WebSocket / EventSource / fortlaufendes fetch) fuer Skripte: Adresse aufloesen, Regeln pruefen, ns_oeffnen. */
static int browser_strom_oeffnen(int art, const char* methode, const char* url, const char* kopf, const void* body, int body_len, const char* protokolle, int flags, char* fehler, int fmax) {
    fehler[0] = 0;
    if (!browser_dokument) { nz_text(fehler, fmax, "Keine Seite", 0); return 0; }
    const char* seite = dn_url(); char po[100], uo[100], url2[BROWSER_URL_MAX], aufg[BROWSER_URL_MAX];
    nz_herkunft(seite, po, sizeof po);
    if (browser_ist_absolutes_ziel(url)) nz_text(aufg, sizeof aufg, url, 0); else browser_url_aufloesen(seite, url, aufg, sizeof aufg);
    nz_text(url2, sizeof url2, aufg, 0);
    int ws = 0;
    if (nz_vor_ci(url2, "wss://")) { ws = 1; char t[BROWSER_URL_MAX]; nz_text(t, sizeof t, "https://", url2 + 6); nz_text(url2, sizeof url2, t, 0); }
    else if (nz_vor_ci(url2, "ws://")) { ws = 1; char t[BROWSER_URL_MAX]; nz_text(t, sizeof t, "http://", url2 + 5); nz_text(url2, sizeof url2, t, 0); }
    nz_herkunft(url2, uo, sizeof uo);
    if (!uo[0]) { nz_text(fehler, fmax, "Adresse nicht unterstuetzt (nur http, https, ws, wss)", 0); return 0; }
    if (po[0] == 0) { nz_text(fehler, fmax, "Eine lokale Seite darf keine Netzverbindungen dieser Art oeffnen.", 0); return 0; }
    if ((art == NS_WS) != ws) { if (art == NS_WS) { /* WebSocket mit http(s)-Adresse ist erlaubt */ } else { nz_text(fehler, fmax, "Adresse passt nicht zur Verbindungsart", 0); return 0; } }
    char meth[8]; nz_text(meth, sizeof meth, methode, 0);
    for (char* c = meth; *c; c++) *c = (char)((*c >= 'a' && *c <= 'z') ? *c - 32 : *c);
    int cross = strcmp(po, uo) != 0; int get = !strcmp(meth, "GET"), post = !strcmp(meth, "POST");
    if (art == NS_HTTP && !get && !post && strcmp(meth, "PUT") && strcmp(meth, "PATCH") && strcmp(meth, "DELETE")) { nz_text(fehler, fmax, "Methode wird nicht unterstuetzt: ", meth); return 0; }
    if (art == NS_HTTP && cross && !get && !post) { nz_text(fehler, fmax, "Seitenuebergreifende Anfrage mit dieser Methode braucht eine Vorabanfrage (OPTIONS); die gibt es hier nicht.", 0); return 0; }
    if (body_len > NZ_BODY_MAX) { nz_text(fehler, fmax, "Anfragekoerper groesser als 32 MB wird nicht unterstuetzt.", 0); return 0; }
    if (get) body_len = 0;
    char zus[1400], ct[100]; zus[0] = 0; ct[0] = 0;
    if (art == NS_HTTP && !nz_kopf_pruefen(kopf, cross, zus, sizeof zus, ct, sizeof ct, fehler, fmax)) return 0;
    if (art == NS_HTTP && ct[0] && body_len > 0) {   /* Content-Type steht im Zusatz-Kopf (nz_kopf_pruefen trennt ihn ab) */
        int l = (int)strlen(zus); const char* c0 = "Content-Type: "; int n = l; const char* q = c0; while (*q && n < (int)sizeof zus - 4) zus[n++] = *q++; q = ct; while (*q && n < (int)sizeof zus - 4) zus[n++] = *q++;
        zus[n++] = '\r'; zus[n++] = '\n'; zus[n] = 0;
    }
    char herk[100]; nz_text(herk, sizeof herk, po, 0);
    if (art == NS_HTTP && !cross && get) herk[0] = 0;    /* Origin nur bei seitenuebergreifend oder nicht-GET */
    int id = ns_oeffnen(art, url2, meth, zus, body, body_len, protokolle, herk, art == NS_WS ? 1 : ((flags & 1) || (cross && !(flags & 2)) ? 0 : 1));
    if (!id) { nz_text(fehler, fmax, "Keine freie Verbindung (hoechstens 8 gleichzeitig) oder zu wenig Arbeitsspeicher.", 0); return 0; }
    return id;
}
static void browser_strom_tick(void) {
    if (browser_win_id < 0 || !browser_dokument || !jsd_aktiv()) return;
    for (int n = 0; n < 8; n++) {
        int id = ns_ereignis_holen(); if (!id) break;
        jsd_strom_ereignis(id); browser_js_nachlauf();
    }
}
/* Fuehrt eine Netzanfrage aus; Ergebnis in nz_aus_* (der Aufrufer liefert es aus). Laeuft im Hintergrund-Task oder (Service-Worker-Anfragen)
 * eingeschoben in einem wartenden Lade-Task. */
static void nz_ausfuehren(struct nz_slot* s) {
    struct netdev* dev = netdev_default();
    nz_aus_fehler[0] = 0; nz_aus_status = 0; nz_aus_len = 0; nz_aus_kopf[0] = 0; nz_aus_url[0] = 0;
    uint32_t nz_cap = NZ_ANTWORT_MAX;   /* Puffer notfalls kleiner anlegen (viele kleine Antworten brauchen keine 2 MB am Stueck) */
    nz_aus_body = dev ? (char*)kmalloc((size_t)nz_cap + 1) : 0;
    while (dev && !nz_aus_body && nz_cap > 128u * 1024u) { nz_cap /= 2; nz_aus_body = (char*)kmalloc((size_t)nz_cap + 1); }
    if (!dev) nz_text(nz_aus_fehler, sizeof nz_aus_fehler, "Keine Netzwerkverbindung (keine Netzwerkkarte bereit).", 0);
    else if (!nz_aus_body) {
        nz_text(nz_aus_fehler, sizeof nz_aus_fehler, "Zu wenig Arbeitsspeicher fuer die Antwort (Heap frei KB: ", 0);
        { char z[40]; int n = 0; unsigned long long v = heap_free_bytes() >> 10; char d[24]; int dn = 0; do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v); while (dn) z[n++] = d[--dn]; z[n] = 0; nz_text(nz_aus_fehler + strlen(nz_aus_fehler), (int)(sizeof nz_aus_fehler - strlen(nz_aus_fehler)), z, 0); }
        { char z[48]; int n = 0; const char* m = ", groesster Block KB: "; while (*m) z[n++] = *m++; unsigned long long v = heap_groesster_frei() >> 10; char d[24]; int dn = 0; do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v); while (dn) z[n++] = d[--dn]; z[n++] = ')'; z[n] = 0; nz_text(nz_aus_fehler + strlen(nz_aus_fehler), (int)(sizeof nz_aus_fehler - strlen(nz_aus_fehler)), z, 0); }
    }
    else if (wb_blockiert(s->url)) {
        wb_zaehlen();
        nz_text(nz_aus_fehler, sizeof nz_aus_fehler, "Vom Werbeblocker blockiert.", 0);
    } else {
        struct http_antwort ant; int r;
        cookies_senden_aus = (s->flags & NZ_FRAMENAV) ? 0 : ((s->flags & 1) || (s->cross && !(s->flags & 2)));
        http_zusatz_setzen(s->zus);
        if (!strcmp(s->methode, "GET")) r = http_get(dev, s->url, (uint8_t*)nz_aus_body, nz_cap, &ant);
        else { http_methode_setzen(s->methode); r = http_post(dev, s->url, s->ct[0] ? s->ct : "text/plain;charset=UTF-8", s->body, (uint32_t)s->body_len, (uint8_t*)nz_aus_body, nz_cap, &ant); }
        cookies_senden_aus = 0;
        if (netdev_bg_abbruch()) nz_text(nz_aus_fehler, sizeof nz_aus_fehler, "Abgebrochen", 0);
        else if (!r) http_fehler_text(nz_aus_fehler, sizeof nz_aus_fehler);
        else if (ant.body_abgeschnitten) nz_text(nz_aus_fehler, sizeof nz_aus_fehler, "Antwort groesser als 2 MB wird nicht unterstuetzt.", 0);
        else {
            nz_aus_status = ant.status_code; nz_aus_len = (int)ant.body_len;
            nz_text(nz_aus_url, sizeof nz_aus_url, http_letzte_url(), 0);
            wb_antwort_filtern(nz_aus_url, nz_aus_body, (unsigned)nz_aus_len);   /* Werbefelder der Player-Antwort */
            http_antwort_kopf(nz_aus_kopf, sizeof nz_aus_kopf);
            if (s->cross && !(s->flags & NZ_FRAMENAV)) {   /* Access-Control-Allow-Origin muss passen */
                int ok = 0;
                for (const char* p = nz_aus_kopf; *p; ) {
                    const char* e = p; while (*e && *e != '\n') e++;
                    if (nz_vor_ci(p, "access-control-allow-origin:")) {
                        const char* v = p + 28; while (v < e && *v == ' ') v++; const char* ve = e; while (ve > v && (ve[-1] == '\r' || ve[-1] == ' ')) ve--;
                        char w[100]; int wl = (int)(ve - v); if (wl > 99) wl = 99; memcpy(w, v, (size_t)wl); w[wl] = 0;
                        if ((s->flags & 2) ? nz_gleich_ci(w, s->herkunft) : (!strcmp(w, "*") || nz_gleich_ci(w, s->herkunft))) ok = 1;
                    }
                    p = *e ? e + 1 : e;
                }
                if (ok && (s->flags & 2)) {   /* mit Cookies: zusaetzlich Access-Control-Allow-Credentials: true */
                    int cr = 0;
                    for (const char* p = nz_aus_kopf; *p; ) {
                        const char* e = p; while (*e && *e != '\n') e++;
                        if (nz_vor_ci(p, "access-control-allow-credentials:")) { const char* v = p + 33; while (v < e && *v == ' ') v++; if (nz_vor_ci(v, "true")) cr = 1; }
                        p = *e ? e + 1 : e;
                    }
                    ok = cr;
                }
                if (!ok) { nz_aus_status = 0; nz_aus_len = 0; nz_text(nz_aus_fehler, sizeof nz_aus_fehler, "Blockiert: Die Antwort erlaubt diese Herkunft nicht (Access-Control-Allow-Origin fehlt oder passt nicht).", 0); }
            }
        }
    }
}
/* Aus einem wartenden Lade-Task: die naechste Netzanfrage eines Service Workers selbst ausfuehren. 1 = es wurde eine bearbeitet. */
static int nz_sw_inline(void) {
    for (int i = 0; i < NZ_MAX; i++) {
        struct nz_slot* s = &NZ[i]; if (!s->belegt || s->gestartet || !s->sw || s->fehler[0]) continue;
        char uo[100]; nz_herkunft(s->url, uo, sizeof uo); if (!uo[0]) continue;
        s->gestartet = 1; int id = s->id;
        nz_ausfuehren(s);
        char* b = nz_aus_body; nz_aus_body = 0; int len = nz_aus_len; static char hdr[16400]; nz_text(hdr, sizeof hdr, nz_aus_kopf, 0);
        nz_slot_frei(s);
        if (browser_win_id >= 0) jsd_sw_netz_fertig(id, nz_aus_status, nz_aus_url, hdr, b, len, nz_aus_fehler);
        if (b) kfree(b);
        return 1;
    }
    return 0;
}
static void browser_netz_task_entry(void) {
    kernel_lock();
    nz_ausfuehren(&NZ[nz_lauf]);
    netdev_bg_task_setzen(-1);
    browser_netz_fertig = 1;
    kernel_unlock();
    task_exit();
}
static const char* nz_mime(const char* p) {
    const char* pt = 0; for (const char* q = p; *q; q++) if (*q == '.') pt = q + 1;
    if (!pt) return "application/octet-stream";
    if (nz_gleich_ci(pt, "json")) return "application/json"; if (nz_gleich_ci(pt, "js")) return "text/javascript"; if (nz_gleich_ci(pt, "css")) return "text/css";
    if (nz_gleich_ci(pt, "htm") || nz_gleich_ci(pt, "html")) return "text/html"; if (nz_gleich_ci(pt, "txt") || nz_gleich_ci(pt, "md")) return "text/plain";
    if (nz_gleich_ci(pt, "xml")) return "text/xml"; if (nz_gleich_ci(pt, "svg")) return "image/svg+xml";
    return "application/octet-stream";
}
/* Aus der Hauptschleife: Ergebnisse ausliefern, lokale/fehlerhafte Anfragen erledigen, ggf. den Netz-Task starten. */
static void browser_netz_tick(void) {
    if (browser_netz_fertig) {
        browser_netz_fertig = 0; browser_bg_laeuft = 0; nz_pause = 1;
        int id = nz_lauf_id; struct nz_slot* s = nz_lauf >= 0 ? &NZ[nz_lauf] : 0; int sw = s ? s->sw : 0; nz_lauf = -1;
        char* b = nz_aus_body; nz_aus_body = 0; int len = nz_aus_len;
        if (sw) {
            if (browser_win_id >= 0) { static char hdr[16400]; nz_text(hdr, sizeof hdr, nz_aus_kopf, 0); jsd_sw_netz_fertig(id, nz_aus_status, nz_aus_url, hdr, b, len, nz_aus_fehler); }
        } else if (nz_gen_auftrag == nz_gen && browser_dokument && browser_win_id >= 0 && (id & 0x40000000)) {
            browser_frame_antwort(id, nz_aus_status, nz_aus_url, b, len, nz_aus_fehler);
            if (jsd_aktiv()) browser_js_nachlauf();
        } else if (nz_gen_auftrag == nz_gen && browser_dokument && browser_win_id >= 0 && jsd_aktiv()) {
            static char hdr[16400]; nz_text(hdr, sizeof hdr, nz_aus_kopf, 0);
            jsd_netz_fertig(id, nz_aus_status, nz_aus_url, hdr, b, len, nz_aus_fehler);
            browser_js_nachlauf();
        }
        if (b) kfree(b);
        if (s) nz_slot_frei(s);
        wm_mark_dirty();
    }
    if (browser_win_id < 0) return;
    for (int i = 0; i < NZ_MAX; i++) {
        struct nz_slot* s = &NZ[i]; if (!s->belegt || s->gestartet) continue;
        if (!s->sw && !browser_dokument) continue;
        char uo[100]; nz_herkunft(s->url, uo, sizeof uo);
        if (!s->fehler[0] && uo[0]) continue;                 /* Netzadresse: spaeter per Task */
        int id = s->id; char fe[200]; fe[0] = 0; char* dat = 0; uint32_t dl = 0; char kopf[160]; kopf[0] = 0;
        if (s->fehler[0]) nz_text(fe, sizeof fe, s->fehler, 0);
        else {
            char vp[VFS_MAX_PATH]; const char* pfad = s->url;
            if (browser_ist_file(s->url)) { browser_file_url_zu_vfs_pfad(s->url, vp, sizeof vp); pfad = vp; }
            struct vfs_dirent info;
            if (vfs_stat(pfad, &info) != 0) nz_text(fe, sizeof fe, "Datei nicht gefunden", 0);
            else if (info.size > NZ_ANTWORT_MAX) nz_text(fe, sizeof fe, "Datei groesser als 2 MB wird nicht unterstuetzt.", 0);
            else {
                dat = (char*)kmalloc(info.size + 1);
                int fd = dat ? vfs_open(pfad) : -1;
                if (fd < 0) { nz_text(fe, sizeof fe, "Datei nicht lesbar", 0); }
                else { int g = vfs_read(fd, dat, info.size); vfs_close(fd); if (g < 0) nz_text(fe, sizeof fe, "Datei nicht lesbar", 0); else dl = (uint32_t)g; }
                nz_text(kopf, sizeof kopf, "Content-Type: ", nz_mime(pfad)); { int l = (int)strlen(kopf); kopf[l] = '\r'; kopf[l + 1] = '\n'; kopf[l + 2] = 0; }
            }
        }
        char url[BROWSER_URL_MAX]; nz_text(url, sizeof url, s->url, 0); int swq = s->sw;
        nz_slot_frei(s);
        if (swq) jsd_sw_netz_fertig(id, fe[0] ? 0 : 200, url, kopf, dat, (int)dl, fe);
        else if (id & 0x40000000) browser_frame_antwort(id, fe[0] ? 0 : 200, url, dat, (int)dl, fe);
        else if (jsd_aktiv()) { jsd_netz_fertig(id, fe[0] ? 0 : 200, url, kopf, dat, (int)dl, fe); browser_js_nachlauf(); }
        if (dat) kfree(dat);
    }
    if (browser_bg_laeuft || browser_seite_laeuft || browser_seite_wartet) return;
    if (nz_pause && (browser_bild_pos < browser_bild_anzahl || browser_hg_pos < browser_hg_anzahl)) { nz_pause = 0; return; }   /* nach jeder Netzanfrage ist ein Bild dran */
    for (int i = 0; i < NZ_MAX; i++) {
        struct nz_slot* s = &NZ[i]; if (!s->belegt || s->gestartet) continue;
        s->gestartet = 1; nz_lauf = i; nz_lauf_id = s->id; nz_gen_auftrag = nz_gen; browser_netz_fertig = 0;
        netdev_bg_abbrechen(0);
        int tid = task_create_kernel("browser_netz", browser_netz_task_entry);
        if (tid < 0) { nz_lauf = -1; int id = s->id; nz_slot_frei(s); if (id & 0x40000000) browser_frame_antwort(id, 0, "", 0, 0, "Netzwerk-Task nicht startbar"); else if (jsd_aktiv()) jsd_netz_fertig(id, 0, "", "", 0, 0, "Netzwerk-Task nicht startbar"); return; }
        netdev_bg_task_setzen(tid);
        browser_bg_laeuft = 1; wm_mark_dirty();
        return;
    }
}


/* ─── Videos (<video>) ───
 * Ein Klick auf den Kasten startet den Videoplayer mit der Quelle (src oder erstes passendes <source>). Lokale Dateien werden
 * direkt geoeffnet; Netzadressen laedt ein Hintergrund-Task (derselbe Mechanismus wie Bilder) komplett in
 * C:\WIN95OS\BROWSER.MP4 (bis 48 MB), danach oeffnet die Hauptschleife den Player. Das ist KEIN Streaming: der Start wartet auf den
 * ganzen Download. Unterstuetzt wird, was der Videoplayer kann (MP4 mit H.264 + AAC, auch fragmentiert). */
#define BROWSER_VIDEO_MAX (48u * 1024u * 1024u)
#define BROWSER_VIDEO_PFAD "C:\\WIN95OS\\SYSTEM\\BROWSER.MP4"
static char browser_video_url[BROWSER_URL_MAX];
static volatile int browser_video_fertig = 0, browser_video_ergebnis = 0, browser_video_laeuft = 0, browser_video_wartet = 0;
static int browser_video_gen_auftrag = 0;   /* <video>, das im Seitenfenster abgespielt wird (Zeiger gilt nur fuer die aktuelle Seite) */

static struct dom_node* browser_erstes_video(struct dom_node* n) {
    if (n->typ == DOM_ELEMENT && n->tag && browser_cmp_ohne_gross(n->tag, "video") == 0) return n;
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        struct dom_node* r = browser_erstes_video(k);
        if (r) return r;
    }
    return 0;
}
/* Bild fuer den Painter: das aktive <video>; laeuft eine MediaSource, ist es das erste <video> der Seite */
static int browser_video_ist_aktiv(struct dom_node* v) {
    if (!programm_videoplayer_seite_aktiv()) return 0;
    if (browser_video_aktiv) return v == browser_video_aktiv;
    if (programm_videoplayer_mse_laeuft() && browser_dokument) {
        browser_video_aktiv = browser_erstes_video(browser_dokument);
        return v == browser_video_aktiv;
    }
    return 0;
}
static const uint32_t* browser_video_bild(struct dom_node* v, int* w, int* h) {
    if (!browser_video_ist_aktiv(v)) return 0;
    return programm_videoplayer_bild(w, h);
}
static void browser_teil_neu(struct dom_node** liste, int n);
static void browser_video_neu_bild(void) {       /* neues Videobild: nur den Bereich des <video> neu zeichnen */
    struct dom_node* v = browser_video_aktiv;
    if (!v && programm_videoplayer_mse_laeuft() && browser_dokument) v = browser_erstes_video(browser_dokument);
    if (v && browser_dokument && !browser_aufbau_laeuft) browser_teil_neu(&v, 1); else wm_mark_dirty();
}
static int browser_video_status(struct dom_node* v, uint32_t* pos, uint32_t* dauer, int* zustand) {
    if (!browser_video_ist_aktiv(v)) return 0;
    int z = programm_videoplayer_zustand();
    *pos = programm_videoplayer_pos_ms(); *dauer = programm_videoplayer_dauer_ms();
    *zustand = z == 3 ? 1 : z == 4 ? 2 : 0;
    return 1;
}

static void browser_video_text(char* d, int max, const char* a) { int n = 0; while (a[n] && n < max - 1) { d[n] = a[n]; n++; } d[n] = 0; }

static const char* browser_video_quelle(struct dom_node* v) {
    const char* s = dom_attribut_holen(v, "src");
    if (s && s[0]) return s;
    const char* erste = 0;
    for (struct dom_node* k = v->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ != DOM_ELEMENT || browser_cmp_ohne_gross(k->tag, "source") != 0) continue;
        const char* q = dom_attribut_holen(k, "src");
        if (!q || !q[0]) continue;
        const char* t = dom_attribut_holen(k, "type");
        int mp4 = 0;
        if (t) { for (int i = 0; t[i]; i++) if ((t[i] == 'm' || t[i] == 'M') && (t[i + 1] == 'p' || t[i + 1] == 'P') && t[i + 2] == '4') mp4 = 1; }
        else { int l = 0; while (q[l] && q[l] != '?' && q[l] != '#') l++;
               if (l >= 4 && (q[l-4] == '.') && (q[l-3] == 'm' || q[l-3] == 'M') && (q[l-2] == 'p' || q[l-2] == 'P') && q[l-1] == '4') mp4 = 1; }
        if (mp4) return q;
        if (!erste) erste = q;
    }
    return erste;
}

static void browser_video_task_entry(void) {
    kernel_lock();
    int erg = 0;
    uint64_t seiten = 0;
    uint8_t* puf = (uint8_t*)browserbild_puffer(BROWSER_VIDEO_MAX, &seiten);
    if (!puf) erg = -1;
    else {
        struct netdev* dev = netdev_default();
        struct http_antwort ant;
        if (!dev) erg = -2;
        else if (!http_get(dev, browser_video_url, puf, BROWSER_VIDEO_MAX, &ant) || netdev_bg_abbruch()) erg = -3;
        else if (ant.status_code != 200) erg = -4;
        else if (ant.body_abgeschnitten) erg = -5;
        else if (ant.body_len == 0) erg = -3;
        else {
            vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
            vfs_delete(BROWSER_VIDEO_PFAD);
            int ok = 0;
            if (vfs_create(BROWSER_VIDEO_PFAD) == 0) {
                int fd = vfs_open(BROWSER_VIDEO_PFAD);
                if (fd >= 0) {
                    ok = 1;
                    for (uint32_t o = 0; ok && o < ant.body_len;) {
                        uint32_t n = ant.body_len - o; if (n > 65536) n = 65536;
                        if (vfs_write(fd, puf + o, n) != (int)n) ok = 0;
                        o += n;
                    }
                    vfs_close(fd);
                }
            }
            if (!ok) erg = -6;
        }
        browserbild_puffer_frei(puf, seiten);
    }
    browser_video_ergebnis = erg;
    netdev_bg_task_setzen(-1);
    browser_bg_bild = 0;
    browser_video_fertig = 1;
    browser_bg_fertig = 1;
    kernel_unlock();
    task_exit();
}

static int browser_video_starten(struct dom_node* v) {
    const char* q = browser_video_quelle(v);
    if (!q || !q[0]) { browser_video_text(browser_video_meldung, sizeof browser_video_meldung, "Dieses Video hat keine Quelle (src)."); wm_mark_dirty(); return 0; }
    if (q[0] == 'b' && q[1] == 'l' && q[2] == 'o' && q[3] == 'b' && q[4] == ':') {
        browser_video_text(browser_video_meldung, sizeof browser_video_meldung, "Dieses Video kommt aus einem Skript (blob:) und wird noch nicht unterstuetzt.");
        wm_mark_dirty(); return 0;
    }
    static char url[BROWSER_URL_MAX];
    static char url_lang[3072];                     /* Adressen grosser Videoserver sind laenger als BROWSER_URL_MAX */
    const char* nutz_url = url;
    if (q[0] == 'p' && q[1] == 'l' && q[2] == 'a' && q[3] == 'y' && q[4] == 'e' && q[5] == 'r' && q[6] == ':') {
        const char* sa = vq_strom_url();
        if (!sa[0]) { browser_video_text(browser_video_meldung, sizeof browser_video_meldung, "Keine Videoadresse vorhanden."); wm_mark_dirty(); return 0; }
        browser_video_text(url_lang, sizeof url_lang, sa);
        nutz_url = url_lang;
        browser_video_text(url, sizeof url, sa);
    } else browser_url_aufloesen(browser_pfad, q, url, sizeof url);
    if (browser_ist_netzwerk(nutz_url)) {
        if (browser_video_laeuft || browser_video_wartet || programm_videoplayer_seite_aktiv()) return 1;
        browser_video_text(browser_video_url, sizeof browser_video_url, url);
        browser_video_aktiv = v;
        /* zuerst als Strom (HTTP-Range): der Player laeuft nach dem ersten Megabyte los. Ohne Range-Unterstuetzung des Servers
         * meldet vs_zustand() VS_KEIN_RANGE, und browser_video_strom_tick() laedt die Datei wie frueher komplett. */
        if (vs_neu(nutz_url) && programm_videoplayer_seite_spielen_pfad("strom:")) {
            browser_video_text(browser_video_meldung, sizeof browser_video_meldung, "Verbinde mit dem Videoserver ...");
            browser_video_strom_meldung = 1;
        } else {
            vs_schliessen();
            browser_video_wartet = 1;
            browser_video_text(browser_video_meldung, sizeof browser_video_meldung, "Lade Video ...");
        }
        wm_mark_dirty();
        return 1;
    }
    char vp[VFS_MAX_PATH];
    const char* pfad = url;
    if (browser_ist_file(url)) { browser_file_url_zu_vfs_pfad(url, vp, sizeof vp); pfad = vp; }
    if (!programm_videoplayer_seite_spielen_pfad(pfad)) {
        browser_video_text(browser_video_meldung, sizeof browser_video_meldung, "Der Videoplayer ist gerade belegt.");
        wm_mark_dirty(); return 0;
    }
    browser_video_aktiv = v;
    return 1;
}

static void browser_vs_task_entry(void) {
    kernel_lock();
    vs_abrufen();
    netdev_bg_task_setzen(-1);
    browser_bg_bild = 0;
    browser_bg_fertig = 1;
    kernel_unlock();
    task_exit();
}

/* Aus programm_browser_tick(): Zustand des Videostroms in die Statuszeile, Rueckfall auf den Download */
static void browser_video_strom_tick(void) {
    int z = vs_zustand();
    if (z == VS_KEIN_RANGE) {
        vs_schliessen();
        if (!browser_video_laeuft && !browser_video_wartet) {
            browser_video_wartet = 1;
            browser_video_text(browser_video_meldung, sizeof browser_video_meldung, "Lade Video ...");
            browser_video_strom_meldung = 0;
            wm_mark_dirty();
        }
        return;
    }
    const char* neu = 0;
    if (z == VS_SONDIERT) neu = "Verbinde mit dem Videoserver ...";
    else if (z == VS_BEREIT && vs_wartet()) neu = "Puffere Video ...";
    if (neu) {
        if (!browser_video_strom_meldung || strcmp(browser_video_meldung, neu) != 0) {
            browser_video_text(browser_video_meldung, sizeof browser_video_meldung, neu); browser_video_strom_meldung = 1; wm_mark_dirty();
        }
    } else if (browser_video_strom_meldung) {
        browser_video_strom_meldung = 0; browser_video_meldung[0] = 0; wm_mark_dirty();
    }
}

/* Aus programm_browser_tick(): Download-Ergebnis abholen */

/* --- Etappe 6: Lautstaerke, Stumm, Schleife, Autoplay und Zustand fuer <video> --- */
static int br_vattr_zahl(struct dom_node* v, const char* n, int vor) { const char* a = dom_attribut_holen(v, n); if (!a || !a[0]) return vor; int z = 0; while (*a >= '0' && *a <= '9') z = z * 10 + (*a++ - '0'); return z; }
static int br_video_stumm(struct dom_node* v) { const char* m = dom_attribut_holen(v, "data-w95muted"); if (m) return m[0] == '1'; return dom_attribut_holen(v, "muted") != 0; }
static int br_video_schleife(struct dom_node* v) { const char* m = dom_attribut_holen(v, "data-w95loop"); if (m) return m[0] == '1'; return dom_attribut_holen(v, "loop") != 0; }
static int br_video_stat(struct dom_node* v, int* z, unsigned* pos, unsigned* dauer) {
    if (!browser_video_ist_aktiv(v)) return 0;
    *z = programm_videoplayer_zustand(); *pos = programm_videoplayer_pos_ms(); *dauer = programm_videoplayer_dauer_ms(); return 1;
}
static void br_video_steuern(struct dom_node* v, int op, int wert) {
    if (!browser_video_ist_aktiv(v)) return;
    if (op == 0) programm_videoplayer_pause_setzen(1);
    else if (op == 1) { if (programm_videoplayer_zustand() == 4) programm_videoplayer_seite_umschalten(); else programm_videoplayer_pause_setzen(0); }
    else if (op == 2) programm_videoplayer_springen((uint32_t)wert);
    else if (op == 3) programm_videoplayer_seite_stop();
    wm_mark_dirty();
}
static struct dom_node* br_video_mit_autoplay(struct dom_node* n, int rek) {
    if (!n || rek > 400) return 0;
    if (n->typ == DOM_ELEMENT && n->tag && browser_cmp_ohne_gross(n->tag, "video") == 0 && dom_attribut_holen(n, "autoplay")) {
        const char* g = dom_attribut_holen(n, "data-w95auto"); if (!g) return n;
    }
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) { struct dom_node* r = br_video_mit_autoplay(k, rek + 1); if (r) return r; }
    return 0;
}
static void browser_video_eigenschaften_tick(void) {
    if (!browser_dokument || browser_aufbau_laeuft) return;
    struct dom_node* v = browser_video_aktiv;
    if (v && programm_videoplayer_seite_aktiv()) {
        programm_videoplayer_lautstaerke_setzen(br_vattr_zahl(v, "data-w95vol", 100), br_video_stumm(v)); programm_videoplayer_schleife_setzen(br_video_schleife(v));
        if (programm_videoplayer_zustand() == 4 && br_video_schleife(v)) programm_videoplayer_seite_umschalten();   /* loop: von vorn */
        return;
    }
    if (browser_video_laeuft || browser_video_wartet) return;
    static int zaehler; if ((++zaehler & 15) != 0) return;
    struct dom_node* a = br_video_mit_autoplay(browser_dokument, 0);
    if (!a) return;
    dn_attr_set(a, "data-w95auto", "1");
    if (br_video_stumm(a)) browser_video_starten(a);
    else browser_video_text(browser_video_meldung, sizeof browser_video_meldung, "Autoplay mit Ton startet nicht von selbst (wie in Chromium); Klick startet es.");
}
static void browser_video_tick_fertig(void) {
    if (!browser_video_fertig) return;
    browser_video_fertig = 0; browser_video_laeuft = 0; browser_video_meldung[0] = 0;
    int e = browser_video_ergebnis;
    if (browser_video_gen_auftrag != browser_bg_gen) { wm_mark_dirty(); return; }   /* Seite gewechselt: Ergebnis verwerfen */
    if (e == 0) {
        if (!programm_videoplayer_seite_spielen_pfad(BROWSER_VIDEO_PFAD))
            browser_video_text(browser_video_meldung, sizeof browser_video_meldung, "Der Videoplayer ist gerade belegt.");
    }
    else {
        const char* t = e == -1 ? "Video: zu wenig Arbeitsspeicher." : e == -2 ? "Video: keine Netzwerkverbindung." :
                        e == -4 ? "Video: der Server hat die Datei nicht geliefert." : e == -5 ? "Video: groesser als 48 MB, wird nicht geladen." :
                        e == -6 ? "Video: konnte nicht auf C: gespeichert werden." : "Video: Download fehlgeschlagen.";
        browser_video_text(browser_video_meldung, sizeof browser_video_meldung, t);
    }
    wm_mark_dirty();
}

static void browser_oauth_pruefen(void);
void programm_browser_tick(void) {
    haenger_marke("browser: Anfang");
    { static unsigned dl_v; static uint64_t dl_t; unsigned v = dl_version(); uint64_t t = timer_get_ticks();
      if (browser_win_id >= 0 && (v != dl_v || (dl_aktiv() && t - dl_t >= 50))) { dl_v = v; dl_t = t; wm_mark_dirty(); } }
    browser_oauth_pruefen();
    if (browser_aufbau_laeuft && !browser_aufbau_fertig) {          /* Seitenaufbau in der Hintergrund-Task: Baum nicht anfassen, nur Anzeige auffrischen */
        static uint64_t letzte;
        uint64_t t = timer_get_ticks();
        if (browser_win_id >= 0 && t - letzte >= 25) { letzte = t; wm_mark_dirty(); }
        return;
    }
    if (browser_bg_fertig) {
        browser_bg_fertig = 0; browser_bg_laeuft = 0;
        struct browser_bild* b = browser_bg_bild; browser_bg_bild = 0;
        if (browser_bg_gen_auftrag == browser_bg_gen && browser_dokument && browser_win_id >= 0 && browser_bg_knoten)
            { if (browser_bg_hg == 2) browser_kursor_anwenden(browser_bg_knoten, b); else if (browser_bg_hg) browser_hg_anwenden(browser_bg_knoten, b); else browser_bild_anwenden(browser_bg_knoten, b); }
        else if (b) browserbild_freigeben(b);
        browser_bg_knoten = 0;
    }
    haenger_marke("browser: Bild anwenden (Layout)");
    browser_video_tick_fertig();
    browser_video_strom_tick();
    browser_video_eigenschaften_tick();
    mse_tick();
    haenger_marke("browser: Video/MSE");
    browser_seite_tick();                    /* Seiten-Task: Ergebnis aufbauen / naechsten starten */
    haenger_marke("browser: Seite aufbauen");
    browser_netz_tick();                     /* Skript-Anfragen (fetch/XHR) */
    browser_strom_tick();                    /* WebSocket / EventSource / fortlaufendes fetch */
    haenger_marke("browser: Netz-Tick");
    if (browser_win_id >= 0 && browser_dokument && jsd_aktiv()) { jsd_tick(timer_get_ticks() * 10ULL); browser_js_nachlauf(); }
    haenger_marke("browser: JS-Tick");
    if (browser_win_id >= 0 && browser_dokument && jsd_aktiv() && jsd_worker_aktiv()) { jsd_worker_tick(); browser_js_nachlauf(); }
    if (browser_win_id >= 0 && jsd_sw_aktiv()) { jsd_sw_tick(); if (browser_dokument && jsd_aktiv()) browser_js_nachlauf(); }
    browser_anim_tick();
    if (css_z_active && !mouse_button_held(MOUSE_LEFT)) css_zustand_setzen(css_z_hover, 0);   /* :active endet mit dem Loslassen */
    if (br_sb_n && !mouse_button_held(MOUSE_LEFT)) br_sb_n = 0;
    if (browser_dokument) {
        unsigned long long ms = timer_get_ticks() * 10ULL;
        int anim = render_scroll_tick(ms);
        if (br_vp_aktiv) {   /* Fenster: sanft zum Ziel */
            if (!br_vp_t0) br_vp_t0 = ms ? ms : 1;
            unsigned long long dt = ms - br_vp_t0;
            int t = dt >= 220 ? 1000 : (int)(dt * 1000 / 220);
            int e = 1000 - (1000 - t) * (1000 - t) / 1000;
            browser_bildlauf_x = br_vp_sx + (int)((long)(br_vp_tx - br_vp_sx) * e / 1000);
            browser_bildlauf_y = br_vp_sy + (int)((long)(br_vp_ty - br_vp_sy) * e / 1000);
            if (t >= 1000) br_vp_aktiv = 0; else anim = 1;
            (wm_mark_dirty)();
        }
        struct dom_node* sg = render_scroll_geaendert();
        if (sg) { br_se_n = sg; br_se_fenster = 0; br_se_ms = ms; if (jsd_aktiv()) { jsd_ereignis(sg, "scroll", 0); browser_js_nachlauf(); } }
        if (browser_bildlauf_x != br_vp_zuletzt_x || browser_bildlauf_y != br_vp_zuletzt_y) {
            br_vp_zuletzt_x = browser_bildlauf_x; br_vp_zuletzt_y = browser_bildlauf_y;
            br_se_fenster = 1; br_se_ms = ms;
            if (jsd_aktiv()) { jsd_ereignis(browser_dokument, "scroll", 0); browser_js_nachlauf(); }
        }
        if ((br_se_n || br_se_fenster) && !anim && ms - br_se_ms >= 120) {
            struct dom_node* z = br_se_fenster ? browser_dokument : br_se_n;
            br_se_n = 0; br_se_fenster = 0;
            if (jsd_aktiv()) { jsd_ereignis(z, "scrollend", 0); browser_js_nachlauf(); }
        }
        render_scroll_ende_holen();
    }
    br_blase_tick();
    if (browser_win_id >= 0 && browser_dokument) br_zustand_tick();
    browser_neu_layout_nachholen();
    haenger_marke("browser: Animationen");
    if (browser_win_id < 0 || !browser_dokument) return;
    if (browser_bg_laeuft || browser_seite_laeuft || browser_seite_wartet) return;

    if (browser_video_wartet) {
        browser_video_wartet = 0;
        browser_video_gen_auftrag = browser_bg_gen; browser_video_fertig = 0; browser_bg_fertig = 0;
        netdev_bg_abbrechen(0);
        int tid = task_create_kernel("browser_video", browser_video_task_entry);
        if (tid < 0) { browser_video_text(browser_video_meldung, sizeof browser_video_meldung, "Video: Task konnte nicht gestartet werden."); wm_mark_dirty(); return; }
        netdev_bg_task_setzen(tid);
        browser_bg_laeuft = 1; browser_video_laeuft = 1;
        wm_mark_dirty();
        return;
    }

    if (vs_abruf_noetig()) {              /* naechster Abschnitt des Videostroms (Bilder und Seiten haben Vorrang, siehe oben) */
        browser_bg_fertig = 0; browser_bg_knoten = 0; browser_bg_bild = 0;
        netdev_bg_abbrechen(0);
        int tid = task_create_kernel("browser_vs", browser_vs_task_entry);
        if (tid >= 0) { netdev_bg_task_setzen(tid); browser_bg_laeuft = 1; }
        return;
    }

    while (browser_bild_pos < browser_bild_anzahl) {
        struct dom_node* n = browser_bild_liste[browser_bild_pos++];
        static char url[BROWSER_URL_MAX + 16]; int aw, ah, max_w;
        {   /* data:-Adresse: direkt aus dem Attribut lesen (die Adresse passt oft nicht in den URL-Puffer) */
            const char* ds = dom_attribut_holen(n, "src");
            if (ds && browser_praefix_ci(ds, "data:")) {
                aw = browser_attr_zahl(n, "width"); ah = browser_attr_zahl(n, "height");
                int32_t cx, cy; uint32_t cw = 500, ch = 300; if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
                max_w = browser_inhalt_breite(cw) - 8;
                if (browser_bild_bytes >= BROWSER_BILD_SPEICHER_MAX) { n->bild_status = 2; continue; }
                browser_bild_anwenden(n, browser_bild_aus_data(ds, 0, aw, ah, max_w));
                continue;
            }
        }
        if (!browser_bild_vorbereiten(n, url, sizeof(url), &aw, &ah, &max_w)) continue;
        if (!browser_ist_netzwerk(url)) {          /* lokale Datei: schnell, direkt hier */
            browser_bild_anwenden(n, browser_bild_holen_und_dekodieren(url, aw, ah, max_w));
            continue;
        }
        int p = 0;
        const char* t1 = "Lade Bild ";
        while (t1[p]) { browser_bild_info[p] = t1[p]; p++; }
        browser_info_zahl(browser_bild_info, &p, browser_bild_pos);
        browser_bild_info[p++] = '/';
        browser_info_zahl(browser_bild_info, &p, browser_bild_anzahl);
        const char* t2 = " ...";
        for (int i = 0; t2[i]; i++) browser_bild_info[p++] = t2[i];
        browser_bild_info[p] = 0;
        int ui = 0; while (url[ui] && ui < (int)sizeof(browser_bg_url) - 1) { browser_bg_url[ui] = url[ui]; ui++; }
        browser_bg_url[ui] = 0;
        browser_bg_aw = aw; browser_bg_ah = ah; browser_bg_max_w = max_w;
        browser_bg_knoten = n; browser_bg_hg = 0; browser_bg_gen_auftrag = browser_bg_gen; browser_bg_fertig = 0;
        netdev_bg_abbrechen(0);
        int tid = task_create_kernel("browser_bild", browser_bild_task_entry);
        if (tid < 0) { n->bild_status = 2; browser_bg_knoten = 0; continue; }
        netdev_bg_task_setzen(tid);
        browser_bg_laeuft = 1;
        wm_mark_dirty();
        return;
    }
    while (browser_hg_pos < browser_hg_anzahl) {         /* danach die Hintergrundbilder aus dem Stylesheet */
        int art = browser_hg_art[browser_hg_pos];
        struct dom_node* n = browser_hg_liste[browser_hg_pos++];
        static char url[BROWSER_URL_MAX + 16];
        const char* quelle = art ? n->stil.cursor_url : n->stil.bg_image;
        int hr = quelle ? browser_hg_url(quelle, url, sizeof url) : 0;
        if (art) {          /* Mauszeiger-Bild: klein, gleiche Wege wie Hintergrundbilder */
            if (!hr) { n->curbild_status = 2; continue; }
            if (hr == 2) { const char* de = 0; const char* ds = browser_hg_data(quelle, &de); browser_kursor_modus = 1; browser_kursor_anwenden(n, ds ? browser_bild_aus_data(ds, de, 0, 0, 64) : 0); browser_kursor_modus = 0; continue; }
            if (!browser_ist_netzwerk(url)) { browser_kursor_modus = 1; browser_kursor_anwenden(n, browser_bild_holen_und_dekodieren(url, 0, 0, 64)); browser_kursor_modus = 0; continue; }
            int ui = 0; while (url[ui] && ui < (int)sizeof(browser_bg_url) - 1) { browser_bg_url[ui] = url[ui]; ui++; }
            browser_bg_url[ui] = 0;
            browser_bg_aw = 0; browser_bg_ah = 0; browser_bg_max_w = 64;
            browser_bg_knoten = n; browser_bg_hg = 2; browser_bg_gen_auftrag = browser_bg_gen; browser_bg_fertig = 0;
            netdev_bg_abbrechen(0);
            int tid = task_create_kernel("browser_bild", browser_bild_task_entry);
            if (tid < 0) { n->curbild_status = 2; browser_bg_knoten = 0; browser_bg_hg = 0; continue; }
            netdev_bg_task_setzen(tid);
            browser_bg_laeuft = 1;
            wm_mark_dirty();
            return;
        }
        if (!hr || browser_bild_bytes >= BROWSER_BILD_SPEICHER_MAX) { n->bgbild_status = 2; continue; }
        if (hr == 2) { const char* de = 0; const char* ds = browser_hg_data(n->stil.bg_image, &de); browser_hg_anwenden(n, ds ? browser_bild_aus_data(ds, de, 0, 0, 1600) : 0); continue; }
        if (!browser_ist_netzwerk(url)) { browser_hg_anwenden(n, browser_bild_holen_und_dekodieren(url, 0, 0, 1600)); continue; }
        int ui = 0; while (url[ui] && ui < (int)sizeof(browser_bg_url) - 1) { browser_bg_url[ui] = url[ui]; ui++; }
        browser_bg_url[ui] = 0;
        browser_bg_aw = 0; browser_bg_ah = 0; browser_bg_max_w = 1600;
        browser_bg_knoten = n; browser_bg_hg = 1; browser_bg_gen_auftrag = browser_bg_gen; browser_bg_fertig = 0;
        netdev_bg_abbrechen(0);
        int tid = task_create_kernel("browser_bild", browser_bild_task_entry);
        if (tid < 0) { n->bgbild_status = 2; browser_bg_knoten = 0; browser_bg_hg = 0; continue; }
        netdev_bg_task_setzen(tid);
        browser_bg_laeuft = 1;
        wm_mark_dirty();
        return;
    }
    if (browser_bild_info[0]) { browser_bild_info[0] = 0; wm_mark_dirty(); }
}

/* 512 KB Hoechstgroesse fuer eine per HTTP geladene Seite — reicht
 * fuer die allermeisten Textseiten locker (unser Renderer stellt
 * ohnehin weder Bilder noch Skripte dar, es geht nur um den
 * HTML-Text selbst). Groessere Antworten werden von http_get() ganz
 * regulaer als "abgeschnitten" markiert (siehe http.h) — hier bewusst
 * als klarer Fehlschlag behandelt statt eine unvollstaendige Seite
 * anzuzeigen. */
static uint32_t browser_puffer_max = 1536u * 1024u;   /* HTML-Puffer je Seite: mit grossem Heap 8 MB (YouTube liefert ueber 1,5 MB HTML), sonst 1,5 MB */
#define BROWSER_HTTP_PUFFER_MAX browser_puffer_max

/* ─── Seiten (http/https) im Hintergrund laden ───
 * Ein Kernel-Task macht DNS, Verbindung, TLS und Download in einen Puffer (kooperativ, siehe
 * netdev.h). Parsen, Style und Layout passieren danach in der Hauptschleife (browser_seite_tick()),
 * weil sie das DOM und den Browser-Zustand anfassen. Bis dahin bleibt die alte Seite stehen; Verlauf und
 * Adressleiste aendern sich erst bei Erfolg. Eine neue Navigation (oder Schliessen) bricht den Task ab;
 * sein spaetes Ergebnis wird per Generationszaehler verworfen. Es laeuft hoechstens EIN Hintergrund-Task
 * (Bild- oder Seiten-Task): ein Seitenwunsch wartet, bis der Bild-Task (abgebrochen) beendet ist. */
enum browser_nav_art { BROWSER_NAV_NEU, BROWSER_NAV_ZURUECK, BROWSER_NAV_VORWAERTS, BROWSER_NAV_NEULADEN };

static int browser_seite_laeuft = 0;          /* Task laeuft */
static int browser_seite_wartet = 0;          /* Wunsch steht, Task noch nicht gestartet */
static int browser_seite_gen = 0;
static int browser_seite_gen_auftrag = 0;
static char browser_seite_url[BROWSER_URL_MAX];
static char browser_seite_final[BROWSER_URL_MAX];     /* endgueltige Adresse nach Weiterleitungen */
static volatile int browser_seite_status = 0;          /* HTTP-Status der geladenen Seite */
static volatile int browser_seite_gekuerzt = 0;        /* Seite war groesser als der Puffer */
static char browser_seite_fehler[200];                 /* Satz zum Fehlschlag (leer = keiner) */
static enum browser_nav_art browser_seite_art = BROWSER_NAV_NEU;
static char* volatile browser_seite_puffer = 0;
static volatile int browser_seite_ergebnis = 0;
static volatile int browser_seite_fertig = 0;
static char browser_lade_info[BROWSER_URL_MAX + 16];

static void browser_seite_abbrechen(void) {
    browser_seite_gen++;
    browser_seite_wartet = 0;
    browser_lade_info[0] = 0;
    if (browser_seite_laeuft) netdev_bg_abbrechen(1);
}

#define BROWSER_POST_MAX 3072
static int  browser_post_aktiv = 0;                 /* naechste Anforderung ist ein POST (Formular) */
static char browser_post_body[BROWSER_POST_MAX];
static int  browser_post_len = 0;
static char browser_post_referer[BROWSER_URL_MAX];  /* Adresse der Seite, von der das Formular kam (fuer Origin/Referer wie bei jedem Browser) */

/* ─── Externe Skripte (<script src>) ───
 * Netzwerkseiten: der Seiten-Task sucht im geladenen HTML nach <script src=...> und holt die Dateien (hoechstens
 * BROWSER_SKRIPT_MAX, je BROWSER_SKRIPT_GROESSE, zusammen BROWSER_SKRIPT_GESAMT) vor dem Aufbau der Seite; die
 * Hauptschleife blockiert dadurch nie. Lokale Seiten lesen ihre Skripte erst beim Ausfuehren aus dem Dateisystem.
 * Skripte, die danach per createElement("script") entstehen, werden nicht geladen. */
#define BROWSER_SKRIPT_MAX     1024  /* Skripte und Module (je Modul eine Zeile) */
/* Grenzen wachsen mit dem Heap (grosse Seiten wie YouTube: Skript ~11 MB, Stylesheet ~4 MB) */
static int browser_heap_gross(void) { return heap_total_bytes() >= (128ull << 20); }
#define BROWSER_SKRIPT_GROESSE (browser_heap_gross() ? 16u * 1024u * 1024u : 640u * 1024u)
#define BROWSER_SKRIPT_GESAMT  (browser_heap_gross() ? 24u * 1024u * 1024u : 2560u * 1024u)
/* Puffer nach dem Laden auf die echte Groesse verkleinern (der Puffer war fuer die Hoechstgroesse angelegt) */
static char* browser_puffer_kuerzen(char* t, uint32_t len, uint32_t cap) {
    if (cap < 64u * 1024u || len + 1 > cap / 2) return t;
    char* n = (char*)kmalloc((size_t)len + 1); if (!n) return t;
    memcpy(n, t, (size_t)len + 1); kfree(t); return n;
}
static struct { char src[256]; char* text; int modul; } browser_skripte[BROWSER_SKRIPT_MAX];
static int browser_skripte_n = 0;
static uint32_t browser_skripte_bytes = 0;
static const char* browser_skript_basis = 0;      /* Adresse der Seite, gegen die src aufgeloest wird */

static int browser_skript_fehler_n = 0;
static void browser_skripte_freigeben(void) {
    for (int i = 0; i < browser_skripte_n; i++) if (browser_skripte[i].text) kfree(browser_skripte[i].text);
    browser_skripte_n = 0; browser_skripte_bytes = 0; browser_skript_fehler_n = 0;
}
/* Nach dem Start der Seite nur die klassischen Skripte freigeben; Module bleiben, damit spaeteres import() sie noch findet (bis zur naechsten Seite). */
static void browser_skripte_klassische_freigeben(void) {
    int n = 0;
    for (int i = 0; i < browser_skripte_n; i++) {
        if (browser_skripte[i].modul) { if (n != i) browser_skripte[n] = browser_skripte[i]; n++; }
        else if (browser_skripte[i].text) kfree(browser_skripte[i].text);
    }
    browser_skripte_n = n;
}
static int skript_leer(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static char skript_klein(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
/* Wert des Attributs "name" im Tag [p, e) nach out (0 = nicht gefunden) */
static int skript_attr(const char* p, const char* e, const char* name, char* out, int max) {
    int nl = 0; while (name[nl]) nl++;
    for (const char* i = p; i + nl < e; i++) {
        if (i > p && !skript_leer(i[-1])) continue;
        int j = 0; while (j < nl && skript_klein(i[j]) == name[j]) j++;
        if (j != nl) continue;
        const char* q = i + nl; while (q < e && skript_leer(*q)) q++;
        if (q >= e || *q != '=') continue;
        q++; while (q < e && skript_leer(*q)) q++;
        char quote = (q < e && (*q == '"' || *q == '\'')) ? *q++ : 0;
        int n = 0;
        while (q < e && n < max - 1 && (quote ? *q != quote : (!skript_leer(*q)))) out[n++] = *q++;
        out[n] = 0; return 1;
    }
    return 0;
}
/* Warum ein Skript nicht geladen werden konnte (fuer die Meldung unter "Details"): Schluessel = src-Text bzw. Modul-Adresse */
static struct { char src[96]; char grund[96]; } browser_skript_fehler[48];
static void sf_zahl(char* d, int max, long v) { char t[16]; int n = 0; if (v <= 0) t[n++] = '0'; while (v > 0 && n < 15) { t[n++] = (char)('0' + v % 10); v /= 10; } int l = 0; while (d[l]) l++; while (n && l < max - 1) d[l++] = t[--n]; d[l] = 0; }
static void sf_text(char* d, int max, const char* s) { int l = 0; while (d[l]) l++; for (int i = 0; s[i] && l < max - 1; i++) d[l++] = s[i]; d[l] = 0; }
static void browser_skript_fehler_merken(const char* key, const char* g1, long zahl, const char* g2) {
    if (browser_skript_fehler_n >= 48) return;
    int i = browser_skript_fehler_n++;
    int n = 0; while (key[n] && n < 95) { browser_skript_fehler[i].src[n] = key[n]; n++; } browser_skript_fehler[i].src[n] = 0;
    browser_skript_fehler[i].grund[0] = 0;
    sf_text(browser_skript_fehler[i].grund, 96, g1); if (zahl >= 0) sf_zahl(browser_skript_fehler[i].grund, 96, zahl); if (g2) sf_text(browser_skript_fehler[i].grund, 96, g2);
}
static const char* browser_skript_grund(const char* src) {
    for (int k = 0; k < browser_skript_fehler_n; k++) { int j = 0; while (browser_skript_fehler[k].src[j] && browser_skript_fehler[k].src[j] == src[j]) j++; if (!browser_skript_fehler[k].src[j] && (!src[j] || j == 95)) return browser_skript_fehler[k].grund; }
    if (browser_skripte_n >= BROWSER_SKRIPT_MAX) return "Grenze fuer Skripte je Seite erreicht, nicht mehr vorab geholt";
    return "nicht vorab geholt: erst spaeter per Skript in die Seite eingefuegt (Netz-Skripte laden nur vorab)";
}
static int browser_skript_bekannt(const char* key) {
    for (int k = 0; k < browser_skripte_n; k++) { int j = 0; while (browser_skripte[k].src[j] && browser_skripte[k].src[j] == key[j]) j++; if (!browser_skripte[k].src[j] && !key[j]) return 1; }
    return 0;
}
/* Holt eine Skriptdatei (url) ins Register unter "key"; Rueckgabe: Text (gehoert dem Register) oder 0. */
static char* browser_skript_netz_holen(struct netdev* dev, const char* url, const char* key, int modul) {
    if (browser_skripte_n >= BROWSER_SKRIPT_MAX) { browser_skript_fehler_merken(key, "Grenze von ", BROWSER_SKRIPT_MAX, " Skripten je Seite erreicht"); return 0; }
    uint32_t rest = BROWSER_SKRIPT_GESAMT - browser_skripte_bytes; if (rest < 1024) { browser_skript_fehler_merken(key, "Gesamtgroesse aller Skripte erreicht (KB): ", (long)(BROWSER_SKRIPT_GESAMT >> 10), 0); return 0; }
    uint32_t cap = rest < BROWSER_SKRIPT_GROESSE ? rest : BROWSER_SKRIPT_GROESSE;
    char* t = (char*)kmalloc(cap + 1);
    if (!t) {   /* der Heap hat keinen zusammenhaengenden Block dieser Groesse: so gross anlegen wie moeglich (kleinere Skripte laden dann trotzdem) */
        uint64_t gr = heap_groesster_frei(); uint32_t cap0 = cap;
        if (gr > 64u * 1024u + 128u) { cap = (uint32_t)(gr - 96u < cap ? gr - 96u : cap); t = (char*)kmalloc(cap + 1); }
        if (!t) { netz_diag("Skript: kein Speicher fuer Puffer (KB), groesster freier Block (KB):", 0, (long)(cap0 >> 10), (long)(gr >> 10)); browser_skript_fehler_merken(key, "kein Speicher fuer den Puffer (KB): ", (long)(cap0 >> 10), " - groesster freier Block (KB): "); { char* g = browser_skript_fehler[browser_skript_fehler_n - 1].grund; sf_zahl(g, 96, (long)(gr >> 10)); } return 0; }
    }
    struct http_antwort ant;
    int r = browser_get_sw(dev, url, (uint8_t*)t, cap, &ant, 1);
    if (!r && !netdev_bg_abbruch()) r = browser_get_sw(dev, url, (uint8_t*)t, cap, &ant, 1);   /* voruebergehende Netzfehler: einmal wiederholen */
    { char z[200]; int zn = 0; const char* m = modul ? "[browser] Modul " : "[browser] Skript "; while (*m) z[zn++] = *m++;
      const char* u = url; for (int q = 0; u[q] && q < 80; q++) z[zn++] = u[q];
      const char* m2 = ": ";  while (*m2) z[zn++] = *m2++;
      z[zn++] = r ? 'o' : 'f'; z[zn++] = 'k'; z[zn++] = ' '; { unsigned v = (unsigned)ant.status_code; char d[12]; int dn = 0; do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v); while (dn) z[zn++] = d[--dn]; }
      z[zn++] = ' '; { unsigned v = (unsigned)ant.body_len; char d[12]; int dn = 0; do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v); while (dn) z[zn++] = d[--dn]; }
      const char* m3 = " B, Puffer "; while (*m3) z[zn++] = *m3++;
      { unsigned v = cap >> 10; char d[12]; int dn = 0; do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v); while (dn) z[zn++] = d[--dn]; }
      const char* m4 = " KB"; while (*m4) z[zn++] = *m4++;
      if (ant.body_abgeschnitten) { const char* m5 = ", abgeschnitten"; while (*m5) z[zn++] = *m5++; }
      z[zn++] = '\n'; z[zn] = 0; serial_debug_print(z); }
    if (netdev_bg_abbruch() || !r || ant.status_code != 200 || ant.body_abgeschnitten) {
        if (netdev_bg_abbruch()) browser_skript_fehler_merken(key, "Seitenaufbau abgebrochen", -1, 0);
        else if (!r) { char ft[60]; ft[0] = 0; if (!http_fehler_text(ft, sizeof ft)) sf_text(ft, sizeof ft, "Netzwerkfehler"); browser_skript_fehler_merken(key, ft, -1, 0); }
        else if (ant.status_code != 200) browser_skript_fehler_merken(key, "Server antwortet mit Status ", (long)ant.status_code, 0);
        else browser_skript_fehler_merken(key, "Datei groesser als die Grenze (KB): ", (long)(cap >> 10), 0);
        kfree(t); return 0;
    }
    t[ant.body_len] = 0; { char cs[40]; char kp[2048]; http_antwort_kopf(kp, sizeof kp); zs_aus_kopf(kp, cs, sizeof cs); int nl = (int)ant.body_len; t = zs_nach_utf8(t, nl, &nl, cs, 0); ant.body_len = (uint32_t)nl; }   /* Skripte bleiben UTF-8 */
    int i = browser_skripte_n++; int n = 0; while (key[n] && n < 255) { browser_skripte[i].src[n] = key[n]; n++; } browser_skripte[i].src[n] = 0;
    t = browser_puffer_kuerzen(t, (uint32_t)(ant.body_len), cap);
    browser_skripte[i].text = t; browser_skripte[i].modul = modul; browser_skripte_bytes += ant.body_len;
    return t;
}
static int modul_ident_zeichen(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$' || c == '.'; }
static void browser_modul_importe_holen(struct netdev* dev, const char* t, const char* modul_url, int tiefe);
/* Einen Modulverweis aufloesen und (falls noch nicht da) holen, dann dessen Importe verfolgen. */
static void browser_modul_verweis(struct netdev* dev, const char* modul_url, const char* spez, int tiefe) {
    if (!(spez[0] == '.' || spez[0] == '/' || (spez[0] == 'h' && spez[1] == 't' && spez[2] == 't' && spez[3] == 'p'))) return;   /* bloße Namen brauchen eine Importmap: nicht unterstuetzt */
    char url[BROWSER_URL_MAX];
    browser_url_aufloesen(modul_url, spez, url, sizeof url);
    if (!browser_ist_netzwerk(url) || browser_skript_bekannt(url) || netdev_bg_abbruch()) return;
    char* t = browser_skript_netz_holen(dev, url, url, 1);
    if (t) browser_modul_importe_holen(dev, t, url, tiefe + 1);
}
/* Sucht in einem Modultext nach  from "..."  /  import "..."  /  import("...")  und holt die Ziele (Tiefe <= 12). */
static void browser_modul_importe_holen(struct netdev* dev, const char* t, const char* modul_url, int tiefe) {
    if (tiefe > 12 || !t) return;
    for (const char* p = t; *p; p++) {
        int ist_from = 0, ist_import = 0;
        if (p[0] == 'f' && p[1] == 'r' && p[2] == 'o' && p[3] == 'm' && !modul_ident_zeichen(p[4]) && (p == t || !modul_ident_zeichen(p[-1]))) ist_from = 1;
        else if (p[0] == 'i' && p[1] == 'm' && p[2] == 'p' && p[3] == 'o' && p[4] == 'r' && p[5] == 't' && !modul_ident_zeichen(p[6]) && (p == t || !modul_ident_zeichen(p[-1]))) ist_import = 1;
        if (!ist_from && !ist_import) continue;
        const char* q = p + (ist_from ? 4 : 6);
        while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
        if (ist_import && *q == '(') { q++; while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++; }
        if (*q != '"' && *q != '\'' && *q != '`') continue;
        char quote = *q++; char spez[200]; int n = 0;
        while (*q && *q != quote && *q != '\n' && n < (int)sizeof spez - 1) spez[n++] = *q++;
        if (*q != quote) continue;
        spez[n] = 0; if (!n) continue;
        browser_modul_verweis(dev, modul_url, spez, tiefe);
        if (browser_skripte_n >= BROWSER_SKRIPT_MAX) return;
    }
}
/* Lader fuer Module (js_dom): Register (absolute Adresse als Schluessel); waehrend des Seitenstarts holt er Unbekanntes nach. */
static struct netdev* browser_modul_lazy_dev = 0;
static int browser_modul_lokal = 0;   /* 1 waehrend des Starts einer lokalen Seite: Module kommen aus dem Dateisystem */
static const char* browser_modul_holen(const char* name) {
    for (int k = 0; k < browser_skripte_n; k++) { int j = 0; while (browser_skripte[k].src[j] && browser_skripte[k].src[j] == name[j]) j++; if (!browser_skripte[k].src[j] && !name[j]) return browser_skripte[k].text; }
    if (browser_modul_lokal && !browser_ist_netzwerk(name)) {   /* lokale Seite: Modul aus dem Dateisystem (Name = aufgeloester Pfad) */
        if (browser_skripte_n >= BROWSER_SKRIPT_MAX) return 0;
        char vp[VFS_MAX_PATH]; browser_lokal_pfad(name, vp, sizeof vp);
        struct vfs_dirent info;
        if (vfs_stat(vp, &info) != 0 || info.size > BROWSER_SKRIPT_GROESSE) return 0;
        char* t = (char*)kmalloc((size_t)info.size + 1); if (!t) return 0;
        int fd = vfs_open(vp); if (fd < 0) { kfree(t); return 0; }
        int g = vfs_read(fd, t, info.size); vfs_close(fd);
        if (g < 0) { kfree(t); return 0; }
        t[g] = 0; t = zs_nach_utf8(t, g, &g, 0, 0);
        int i = browser_skripte_n++; int n = 0; while (name[n] && n < 255) { browser_skripte[i].src[n] = name[n]; n++; } browser_skripte[i].src[n] = 0;
        browser_skripte[i].text = t; browser_skripte[i].modul = 1;
        return t;
    }
    if (!browser_modul_lazy_dev || !browser_ist_netzwerk(name)) return 0;
    char* t = browser_skript_netz_holen(browser_modul_lazy_dev, name, name, 1);
    if (t) browser_modul_importe_holen(browser_modul_lazy_dev, t, name, 1);
    return t;
}
static void browser_modul_aufloesen(const char* basis, const char* name, char* out, int max) {   /* Hook fuer js_dom: Name relativ zu einem Modul/der Seite */
    browser_url_aufloesen(basis, name, out, max);
}
static void browser_skripte_vorab_holen_x(struct netdev* dev, const char* html, const char* basis, int frame) {
    if (!frame) browser_skripte_freigeben();   /* Frame: zusaetzlich zu den Skripten der Seite; Schluessel ist die absolute Adresse */
    if (!jsd_erlaubt || !dev) return;
    for (const char* p = html; *p && browser_skripte_n < BROWSER_SKRIPT_MAX; p++) {
        /* <meta ... content="/pfad/datei.js">: Seiten wie microsoft.com nennen ihre Ladeskripte in Meta-Angaben und fuegen sie spaeter per Skript ein
         * (document.createElement("script")). Netz-Skripte laden nur vorab -- also hier mit dem content-Text als Schluessel vorholen. */
        if (!frame && p[0] == '<' && skript_klein(p[1]) == 'm' && skript_klein(p[2]) == 'e' && skript_klein(p[3]) == 't' && skript_klein(p[4]) == 'a' && skript_leer(p[5])) {
            const char* me = p + 5; while (*me && *me != '>') me++;
            if (!*me) break;
            char cv[256], url2[BROWSER_URL_MAX];
            if (skript_attr(p + 5, me, "content", cv, sizeof cv) && (cv[0] == '/' || (cv[0] == 'h' && cv[1] == 't' && cv[2] == 't' && cv[3] == 'p'))) {
                int cl = 0; while (cv[cl]) cl++;
                int qpos = cl; for (int q = 0; q < cl; q++) if (cv[q] == '?' || cv[q] == '#') { qpos = q; break; }
                if (qpos >= 4 && cv[qpos - 3] == '.' && skript_klein(cv[qpos - 2]) == 'j' && skript_klein(cv[qpos - 1]) == 's' && cv[1] != '/') {
                    browser_url_aufloesen(basis, cv, url2, sizeof url2);
                    if (browser_ist_netzwerk(url2) && !netdev_bg_abbruch() && !browser_skript_bekannt(cv)) browser_skript_netz_holen(dev, url2, cv, 0);
                }
            }
            continue;
        }
        if (p[0] != '<' || skript_klein(p[1]) != 's' || skript_klein(p[2]) != 'c' || skript_klein(p[3]) != 'r' || skript_klein(p[4]) != 'i' ||
            skript_klein(p[5]) != 'p' || skript_klein(p[6]) != 't' || !skript_leer(p[7])) continue;
        const char* e = p + 7; while (*e && *e != '>') e++;
        if (!*e) break;
        char src[256], typ[64], url[BROWSER_URL_MAX];
        if (!skript_attr(p + 7, e, "src", src, sizeof src) || !src[0]) continue;
        int ist_modul = 0;
        if (skript_attr(p + 7, e, "type", typ, sizeof typ) && typ[0]) {
            const char* ok[] = { "text/javascript", "application/javascript", "text/ecmascript", "application/ecmascript", "module" }; int gut = 0;
            for (int k = 0; k < 5 && !gut; k++) { int j = 0; while (ok[k][j] && skript_klein(typ[j]) == ok[k][j]) j++; if (!ok[k][j] && !typ[j]) { gut = 1; if (k == 4) ist_modul = 1; } }
            if (!gut) continue;
        }
        { char nm[8]; if (skript_attr(p + 7, e, "nomodule", nm, sizeof nm)) continue; }   /* Rueckfall-Skripte fuer Browser ohne Module: wir verstehen Module */
        if (src[0] == 'd' && src[1] == 'a' && src[2] == 't' && src[3] == 'a' && src[4] == ':') continue;
        browser_url_aufloesen(basis, src, url, sizeof url);
        if (!browser_ist_netzwerk(url) || netdev_bg_abbruch()) continue;
        const char* key = (ist_modul || frame) ? url : src;   /* Module stehen unter ihrer absoluten Adresse im Register (Importe sind relativ dazu), klassische unter dem src-Text */
        if (browser_skript_bekannt(key)) continue;
        char* t = browser_skript_netz_holen(dev, url, key, ist_modul);
        if (!t) { if (netdev_bg_abbruch()) break; continue; }
        if (ist_modul) browser_modul_importe_holen(dev, t, url, 0);
    }
}
static void browser_skripte_vorab_holen(struct netdev* dev, const char* html, const char* basis) { browser_skripte_vorab_holen_x(dev, html, basis, 0); }
/* ─── Externe Stylesheets (<link rel="stylesheet" href=...>) ───
 * Der Seiten-Task laedt sie vorab in browser_css_neu; beim Aufbau der Seite (Hauptschleife) werden sie zu
 * browser_css_ext und bleiben, solange die Seite lebt (jedes neue Layout baut das Stylesheet daraus neu). */
#define BROWSER_CSS_GROESSE (browser_heap_gross() ? 8u * 1024u * 1024u : 384u * 1024u)
#define BROWSER_CSS_GESAMT (browser_heap_gross() ? 12u * 1024u * 1024u : 1280u * 1024u)
static char* browser_css_neu[BROWSER_CSS_MAX]; static int browser_css_neu_n = 0;
static void browser_css_neu_freigeben(void) {
    for (int i = 0; i < browser_css_neu_n; i++) kfree(browser_css_neu[i]);
    browser_css_neu_n = 0;
}
static void browser_css_ext_freigeben(void) {
    for (int i = 0; i < browser_css_ext_n; i++) kfree(browser_css_ext[i]);
    browser_css_ext_n = 0;
}
static void browser_css_uebernehmen(void) {
    browser_css_ext_freigeben();
    for (int i = 0; i < browser_css_neu_n; i++) browser_css_ext[i] = browser_css_neu[i];
    browser_css_ext_n = browser_css_neu_n; browser_css_neu_n = 0;
}
static int css_enthaelt(const char* s, const char* w) {
    for (; *s; s++) { int j = 0; while (w[j] && skript_klein(s[j]) == w[j]) j++; if (!w[j]) return 1; }
    return 0;
}

/* url(...) in einem Stylesheet gegen dessen Adresse (basis) aufloesen: ein Stylesheet unter /css/x.css meint mit "../img/a.png"
 * etwas anderes als die Seite. data:-Adressen und schon absolute bleiben. Rueckgabe: neuer Text (kmalloc), t wird freigegeben. */
static char* browser_css_urls_absolut(char* t, int len, const char* basis) {
    int cap = len * 2 + 4096;
    char* o = (char*)kmalloc((size_t)cap + 1);
    if (!o) return t;
    int n = 0, i = 0;
    while (i < len) {
        if ((t[i] | 32) == 'u' && i + 4 <= len && (t[i + 1] | 32) == 'r' && (t[i + 2] | 32) == 'l' && t[i + 3] == '(' && (i == 0 || !((t[i - 1] | 32) >= 'a' && (t[i - 1] | 32) <= 'z') )) {
            int j = i + 4;
            while (j < len && (t[j] == ' ' || t[j] == '\t' || t[j] == '\n' || t[j] == '\r')) j++;
            char q = (j < len && (t[j] == '"' || t[j] == '\'')) ? t[j++] : 0;
            int a = j;
            while (j < len && (q ? t[j] != q : (t[j] != ')' && t[j] != ' ' && t[j] != '\t' && t[j] != '\n' && t[j] != '\r'))) j++;
            int bl = j - a;
            int k = j; if (q && k < len) k++;
            while (k < len && (t[k] == ' ' || t[k] == '\t' || t[k] == '\n' || t[k] == '\r')) k++;
            if (k < len && t[k] == ')' && bl > 0 && bl < BROWSER_URL_MAX - 1) {
                char roh[BROWSER_URL_MAX], abs[BROWSER_URL_MAX]; memcpy(roh, t + a, (size_t)bl); roh[bl] = 0;
                int daten = roh[0] == 'd' && roh[1] == 'a' && roh[2] == 't' && roh[3] == 'a' && roh[4] == ':';
                if (!daten && roh[0] != '#') {
                    browser_url_aufloesen(basis, roh, abs, sizeof abs);
                    int al = (int)strlen(abs);
                    if (n + al + 8 < cap) {
                        memcpy(o + n, "url(\"", 5); n += 5; memcpy(o + n, abs, (size_t)al); n += al; o[n++] = '"'; o[n++] = ')';
                        i = k + 1; continue;
                    }
                }
            }
        }
        if (n >= cap) break;
        o[n++] = t[i++];
    }
    o[n] = 0;
    kfree(t);
    return o;
}


/* ─── Webschriften (@font-face) ───
 * Der Seiten-Task durchsucht jedes geholte Stylesheet (und die <style>-Bloecke der Seite) nach @font-face, holt die
 * Schriftdatei (Netz oder data:) und uebergibt sie wfont.c. Das geschieht VOR dem Aufbau der Seite, damit Layout und
 * Painter die Schrift gleich verwenden (kein Austausch spaeter). Unterstuetzt: TrueType, WOFF1 und WOFF2 (Brotli, eigener Decoder); CFF-Schriften werden
 * uebersprungen (dann gilt die naechste src-Angabe bzw. die eingebaute Schrift). Nur Schnitte normal/fett. */
#define BROWSER_FONT_DATEI (browser_heap_gross() ? 3u * 1024u * 1024u : 512u * 1024u)
#define BROWSER_FONT_GESAMT (browser_heap_gross() ? 10u * 1024u * 1024u : 1536u * 1024u)
static int ff_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
/* Wert der Eigenschaft name im Block [b,e): Anfang/Ende (ohne ';'), beachtet Klammern und Anfuehrungszeichen */
static int ff_eigenschaft(const char* b, const char* e, const char* name, const char** va, const char** ve) {
    int nl = (int)strlen(name);
    for (const char* p = b; p + nl < e; p++) {
        if (p != b && !(ff_ws(p[-1]) || p[-1] == ';' || p[-1] == '{')) continue;
        int j = 0; while (j < nl && skript_klein(p[j]) == name[j]) j++;
        if (j != nl) continue;
        const char* q = p + nl; while (q < e && ff_ws(*q)) q++;
        if (q >= e || *q != ':') continue;
        q++; while (q < e && ff_ws(*q)) q++;
        const char* z = q; int depth = 0; char qc = 0;
        while (z < e) {
            char c = *z;
            if (qc) { if (c == qc) qc = 0; }
            else if (c == '"' || c == '\'') qc = c;
            else if (c == '(') depth++;
            else if (c == ')') { if (depth) depth--; }
            else if (c == ';' && !depth) break;
            z++;
        }
        *va = q; *ve = z; return 1;
    }
    return 0;
}
static int ff_hex(char c) { if (c >= '0' && c <= '9') return c - '0'; if ((c | 32) >= 'a' && (c | 32) <= 'f') return (c | 32) - 'a' + 10; return -1; }
/* unicode-range: gibt es einen Bereich, der bei <= U+00FF beginnt? (ohne Angabe: ja) */
static int ff_latin_bereich(const char* a, const char* e) {
    if (!a) return 1;
    int gefunden = 0;
    for (const char* p = a; p + 2 < e; p++) {
        if ((p[0] | 32) != 'u' || p[1] != '+') continue;
        gefunden = 1;
        uint32_t v = 0; const char* q = p + 2;
        while (q < e && (ff_hex(*q) >= 0 || *q == '?')) { v = v * 16 + (uint32_t)(*q == '?' ? 0 : ff_hex(*q)); q++; }
        if (v <= 0xFF) return 1;
    }
    return !gefunden;
}
static int ff_url_laden(struct netdev* dev, const char* url, uint8_t** out, uint32_t* n_out) {
    uint32_t cap = BROWSER_FONT_DATEI;
    if (url[0] == 'd' && url[1] == 'a' && url[2] == 't' && url[3] == 'a' && url[4] == ':') {
        uint32_t l = (uint32_t)strlen(url);
        if (l > cap * 2) return -1;
        uint8_t* b = (uint8_t*)kmalloc(l + 16);
        if (!b) return -1;
        uint32_t n = 0;
        if (browser_data_dekodieren(url, 0, b, l + 16, &n) != 0) { kfree(b); return -1; }
        *out = b; *n_out = n; return 0;
    }
    if (!dev || !browser_ist_netzwerk(url) || netdev_bg_abbruch()) return -1;
    uint8_t* b = (uint8_t*)kmalloc(cap + 16);
    if (!b) return -1;
    struct http_antwort ant;
    int r = browser_get_sw(dev, url, b, cap, &ant, 2);
    if (netdev_bg_abbruch() || !r || ant.status_code != 200 || ant.body_abgeschnitten || ant.body_len < 64) { kfree(b); return -1; }
    *out = b; *n_out = ant.body_len; return 0;
}
static int ff_zahl(const char* a, const char* e) { int v = 0; while (a < e && *a >= '0' && *a <= '9') { v = v * 10 + (*a - '0'); a++; } return v; }
static void browser_fonts_aus_css(struct netdev* dev, const char* t, const char* basis) {
    if (!t) return;
    int geholt = 0;
    for (const char* p = t; *p; p++) {
        if (p[0] != '@' || skript_klein(p[1]) != 'f' || skript_klein(p[2]) != 'o' || skript_klein(p[3]) != 'n' || skript_klein(p[4]) != 't' || p[5] != '-' ||
            skript_klein(p[6]) != 'f' || skript_klein(p[7]) != 'a' || skript_klein(p[8]) != 'c' || skript_klein(p[9]) != 'e') continue;
        const char* b = p + 10; while (*b && *b != '{') b++;
        if (!*b) break;
        const char* e = b + 1; int depth = 0; char qc = 0;
        while (*e) { char c = *e; if (qc) { if (c == qc) qc = 0; } else if (c == '"' || c == '\'') qc = c; else if (c == '(') depth++; else if (c == ')') { if (depth) depth--; } else if (c == '}' && !depth) break; e++; }
        p = e;
        const char *fa, *fe, *sa, *se, *wa = 0, *we = 0, *stl = 0, *ste = 0, *ua = 0, *ue = 0;
        if (!ff_eigenschaft(b + 1, e, "font-family", &fa, &fe) || !ff_eigenschaft(b + 1, e, "src", &sa, &se)) continue;
        ff_eigenschaft(b + 1, e, "font-weight", &wa, &we);
        ff_eigenschaft(b + 1, e, "font-style", &stl, &ste);
        ff_eigenschaft(b + 1, e, "unicode-range", &ua, &ue);
        int kursiv = 0;
        if (stl) { for (const char* q = stl; q + 6 <= ste; q++) if (skript_klein(q[0]) == 'i' && skript_klein(q[1]) == 't' && skript_klein(q[2]) == 'a' && skript_klein(q[3]) == 'l') kursiv = 1; else if (skript_klein(q[0]) == 'o' && skript_klein(q[1]) == 'b' && skript_klein(q[2]) == 'l') kursiv = 1; }
        if (!ff_latin_bereich(ua, ue)) continue;
        int fett = 0, spanne = 0;
        if (wa) {
            int hoechst = 0, niedrigst = 100000;
            for (const char* q = wa; q < we; q++) {
                if (*q >= '0' && *q <= '9') { int v = ff_zahl(q, we); if (v > hoechst) hoechst = v; if (v < niedrigst) niedrigst = v; while (q < we && *q >= '0' && *q <= '9') q++; q--; }
                else if (skript_klein(q[0]) == 'b' && q + 4 <= we && skript_klein(q[1]) == 'o' && skript_klein(q[2]) == 'l' && skript_klein(q[3]) == 'd') { if (hoechst < 700) hoechst = 700; }
            }
            fett = hoechst >= 600;
            spanne = fett && niedrigst < 600;      /* Bereich (z. B. 400 700): variable Schrift deckt normal UND fett ab */
        }
        int stil = (fett ? 1 : 0) | (kursiv ? 2 : 0);
        if (wf_hat_schnitt(fa, (int)(fe - fa), stil)) continue;
        /* src: url(...) [format(...)], ... */
        for (const char* q = sa; q + 4 < se; q++) {
            if (skript_klein(q[0]) != 'u' || skript_klein(q[1]) != 'r' || skript_klein(q[2]) != 'l' || q[3] != '(') continue;
            const char* u = q + 4; while (u < se && ff_ws(*u)) u++;
            char uq = (u < se && (*u == '"' || *u == '\'')) ? *u++ : 0;
            const char* ue2 = u;
            while (ue2 < se && (uq ? *ue2 != uq : (*ue2 != ')' && !ff_ws(*ue2)))) ue2++;
            int ul = (int)(ue2 - u);
            const char* z = ue2; while (z < se && *z != ')') z++;       /* Ende von url(...) */
            if (z < se) z++;
            const char* nxt = z; int d2 = 0; char qc2 = 0;
            while (nxt < se) { char c = *nxt; if (qc2) { if (c == qc2) qc2 = 0; } else if (c == '"' || c == '\'') qc2 = c; else if (c == '(') d2++; else if (c == ')') { if (d2) d2--; } else if (c == ',' && !d2) break; nxt++; }
            int ok = 1, hat_format = 0;
            for (const char* f = z; f + 7 < nxt; f++) if (skript_klein(f[0]) == 'f' && skript_klein(f[1]) == 'o' && skript_klein(f[2]) == 'r' && skript_klein(f[3]) == 'm' && skript_klein(f[4]) == 'a' && skript_klein(f[5]) == 't' && f[6] == '(') {
                hat_format = 1;
                const char* g = f + 7; while (g < nxt && (ff_ws(*g) || *g == '"' || *g == '\'')) g++;
                int woff = skript_klein(g[0]) == 'w' && skript_klein(g[1]) == 'o' && skript_klein(g[2]) == 'f' && skript_klein(g[3]) == 'f';
                int ttf = skript_klein(g[0]) == 't' && skript_klein(g[1]) == 'r' && skript_klein(g[2]) == 'u' && skript_klein(g[3]) == 'e';
                int otf = skript_klein(g[0]) == 'o' && skript_klein(g[1]) == 'p' && skript_klein(g[2]) == 'e' && skript_klein(g[3]) == 'n';
                int ttf2 = skript_klein(g[0]) == 't' && skript_klein(g[1]) == 't' && skript_klein(g[2]) == 'f';
                ok = woff || ttf || otf || ttf2;
                break;
            }
            q = nxt - 1 < q ? q : nxt - 1;
            if (!ok) continue;
            if (ul <= 0 || ul >= BROWSER_URL_MAX - 1 || ul > 3 * 1024 * 1024) continue;
            int data = u[0] == 'd' && u[1] == 'a' && u[2] == 't' && u[3] == 'a' && u[4] == ':';
            if (!hat_format) {       /* Endung .eot / .svg ueberspringen */
                int pe = ul; for (int i = 0; i < ul; i++) if (u[i] == '?' || u[i] == '#') { pe = i; break; }
                if (!data && pe >= 4 && (skript_klein(u[pe - 3]) == 'e' && skript_klein(u[pe - 2]) == 'o' && skript_klein(u[pe - 1]) == 't')) continue;
                if (!data && pe >= 4 && (skript_klein(u[pe - 3]) == 's' && skript_klein(u[pe - 2]) == 'v' && skript_klein(u[pe - 1]) == 'g')) continue;
            }
            if (geholt >= 8 || wf_bytes() >= BROWSER_FONT_GESAMT) return;
            char* ab = (char*)kmalloc(BROWSER_URL_MAX + 8);
            if (!ab) return;
            if (data) { memcpy(ab, u, (size_t)ul); ab[ul] = 0; }
            else { char roh[BROWSER_URL_MAX]; memcpy(roh, u, (size_t)ul); roh[ul] = 0; browser_url_aufloesen(basis, roh, ab, BROWSER_URL_MAX); }
            uint8_t* dat = 0; uint32_t dn = 0;
            geholt++;
            int r = ff_url_laden(dev, ab, &dat, &dn);
            kfree(ab);
            if (r != 0) continue;
            if (spanne && !wf_hat_schnitt(fa, (int)(fe - fa), stil & 2)) {
                uint8_t* kopie = (uint8_t*)kmalloc(dn);
                if (kopie) { memcpy(kopie, dat, dn); wf_registrieren(fa, (int)(fe - fa), stil & 2, kopie, dn); }
            }
            if (wf_registrieren(fa, (int)(fe - fa), stil, dat, dn)) break;      /* Datei war lesbar -> fertig mit dieser Regel */
        }
    }
}

/* Stylesheet holen (mit @import, bis Tiefe 3) und in browser_css_neu ablegen; importierte Blaetter stehen vor dem importierenden */
static int browser_css_lokal_ok = 0;   /* 1: die Seite selbst ist lokal -> Stylesheets duerfen aus dem Dateisystem kommen (nie fuer Netzseiten) */
static void browser_css_blatt_holen(struct netdev* dev, const char* url, int tiefe, uint32_t* gesamt) {
    int lokal = !browser_ist_netzwerk(url);
    if (tiefe > 3 || browser_css_neu_n >= BROWSER_CSS_MAX || (lokal && !browser_css_lokal_ok) || netdev_bg_abbruch()) return;
    uint32_t rest = BROWSER_CSS_GESAMT - *gesamt; if (rest < 1024) return;
    uint32_t cap = rest < BROWSER_CSS_GROESSE ? rest : BROWSER_CSS_GROESSE;
    char* t = (char*)kmalloc(cap + 1); if (!t) return;
    struct http_antwort ant;
    int r;
    if (lokal) { uint32_t nl0 = 0; r = browser_bild_datei_holen(url, (uint8_t*)t, cap, &nl0) == 0; ant.status_code = 200; ant.body_len = nl0; }
    else r = browser_get_sw(dev, url, (uint8_t*)t, cap, &ant, 2);
    if (netdev_bg_abbruch() || !r || ant.status_code != 200) { kfree(t); return; }
    t[ant.body_len] = 0; int len = (int)ant.body_len;
    { char cs[40] = ""; if (!lokal) { char kp[2048]; http_antwort_kopf(kp, sizeof kp); zs_aus_kopf(kp, cs, sizeof cs); } t = zs_nach_utf8(t, len, &len, cs, 0); }
    *gesamt += ant.body_len;
    t = browser_puffer_kuerzen(t, (uint32_t)len, cap);
    /* @import url(x); / @import "x"; : zuerst die importierten Blaetter */
    for (int i = 0; i + 7 < len; i++) {
        if (t[i] != '@' || (t[i + 1] | 32) != 'i' || (t[i + 2] | 32) != 'm' || (t[i + 3] | 32) != 'p' || (t[i + 4] | 32) != 'o' || (t[i + 5] | 32) != 'r' || (t[i + 6] | 32) != 't') continue;
        int j = i + 7;
        while (j < len && (t[j] == ' ' || t[j] == '\t' || t[j] == '\n' || t[j] == '\r')) j++;
        if (j + 4 < len && (t[j] | 32) == 'u' && (t[j + 1] | 32) == 'r' && (t[j + 2] | 32) == 'l' && t[j + 3] == '(') j += 4;
        while (j < len && t[j] == ' ') j++;
        char q = (j < len && (t[j] == '"' || t[j] == '\'')) ? t[j++] : 0;
        int a = j;
        while (j < len && (q ? t[j] != q : (t[j] != ')' && t[j] != ' ' && t[j] != ';'))) j++;
        int bl = j - a;
        /* nur fuer Bildschirm: media-Angabe mit "print" ueberspringen */
        int e = j; while (e < len && t[e] != ';' && t[e] != '\n') e++;
        int druck = 0; for (int k = j; k + 5 <= e; k++) if ((t[k] | 32) == 'p' && (t[k + 1] | 32) == 'r' && (t[k + 2] | 32) == 'i' && (t[k + 3] | 32) == 'n' && (t[k + 4] | 32) == 't') druck = 1;
        if (bl > 0 && bl < BROWSER_URL_MAX / 2 && !druck) {
            char roh[BROWSER_URL_MAX / 2], abs[BROWSER_URL_MAX]; memcpy(roh, t + a, (size_t)bl); roh[bl] = 0;
            browser_url_aufloesen(url, roh, abs, sizeof abs);
            browser_css_blatt_holen(dev, abs, tiefe + 1, gesamt);
        }
        i = e;
    }
    if (browser_css_neu_n >= BROWSER_CSS_MAX) { kfree(t); return; }
    t = browser_css_urls_absolut(t, len, url);
    browser_fonts_aus_css(dev, t, url);
    browser_css_neu[browser_css_neu_n++] = t;
}

static void browser_css_vorab_holen(struct netdev* dev, const char* html, const char* basis) {
    browser_css_neu_freigeben();
    browser_css_lokal_ok = !browser_ist_netzwerk(basis);
    if (!dev && !browser_css_lokal_ok) return;
    if (!dev) dev = netdev_default();
    browser_fonts_aus_css(dev, html, basis);         /* @font-face in <style> der Seite */
    uint32_t gesamt = 0;
    for (const char* p = html; *p && browser_css_neu_n < BROWSER_CSS_MAX; p++) {      /* @import in <style> der Seite */
        if (p[0] != '@' || skript_klein(p[1]) != 'i' || skript_klein(p[2]) != 'm' || skript_klein(p[3]) != 'p' || skript_klein(p[4]) != 'o' || skript_klein(p[5]) != 'r' || skript_klein(p[6]) != 't') continue;
        const char* q = p + 7; while (*q == ' ') q++;
        if (skript_klein(q[0]) == 'u' && skript_klein(q[1]) == 'r' && skript_klein(q[2]) == 'l' && q[3] == '(') q += 4;
        while (*q == ' ') q++;
        char qc = (*q == '"' || *q == '\'') ? *q++ : 0;
        char roh[BROWSER_URL_MAX / 2], url[BROWSER_URL_MAX]; int n = 0;
        while (*q && n < (int)sizeof roh - 1 && (qc ? *q != qc : (*q != ')' && *q != ' ' && *q != ';'))) roh[n++] = *q++;
        roh[n] = 0;
        if (n && !(roh[0] == 'd' && roh[1] == 'a')) { browser_url_aufloesen(basis, roh, url, sizeof url); browser_css_blatt_holen(dev, url, 1, &gesamt); }
        p = q;
    }
    for (const char* p = html; *p && browser_css_neu_n < BROWSER_CSS_MAX; p++) {
        if (p[0] != '<' || skript_klein(p[1]) != 'l' || skript_klein(p[2]) != 'i' || skript_klein(p[3]) != 'n' || skript_klein(p[4]) != 'k' || !skript_leer(p[5])) continue;
        const char* e = p + 5; while (*e && *e != '>') e++;
        if (!*e) break;
        char rel[64], href[BROWSER_URL_MAX / 2], media[64], url[BROWSER_URL_MAX];
        if (!skript_attr(p + 5, e, "rel", rel, sizeof rel) || !css_enthaelt(rel, "stylesheet") || css_enthaelt(rel, "alternate")) continue;
        if (!skript_attr(p + 5, e, "href", href, sizeof href) || !href[0]) continue;
        if (skript_attr(p + 5, e, "media", media, sizeof media) && css_enthaelt(media, "print") && !css_enthaelt(media, "screen")) continue;
        if (href[0] == 'd' && href[1] == 'a' && href[2] == 't' && href[3] == 'a' && href[4] == ':') continue;
        browser_url_aufloesen(basis, href, url, sizeof url);
        if ((!browser_ist_netzwerk(url) && !browser_css_lokal_ok) || netdev_bg_abbruch()) continue;
        browser_css_blatt_holen(dev, url, 0, &gesamt);
    }
}
/* Lader fuer js_dom: Cache (Netz) oder Dateisystem (lokale Seiten). 0 = nicht verfuegbar. */
static const char* browser_skript_lokal_lesen(const char* url, const char* src);
static const char* browser_skript_holen(const char* src) {
    for (int k = 0; k < browser_skripte_n; k++) { int j = 0; while (browser_skripte[k].src[j] && browser_skripte[k].src[j] == src[j]) j++; if (!browser_skripte[k].src[j] && !src[j]) return browser_skripte[k].text; }
    if (!browser_skript_basis || browser_skripte_n >= BROWSER_SKRIPT_MAX || browser_ist_netzwerk(browser_skript_basis)) return 0;
    char url[BROWSER_URL_MAX];
    browser_url_aufloesen(browser_skript_basis, src, url, sizeof url);
    if (browser_ist_netzwerk(url)) return 0;
    return browser_skript_lokal_lesen(url, src);
}
/* Lokale Skriptdatei lesen und unter "src" ins Register legen */
static const char* browser_skript_lokal_lesen(const char* url, const char* src) {
    char vp[VFS_MAX_PATH];
    if (browser_skripte_n >= BROWSER_SKRIPT_MAX) return 0;
    browser_lokal_pfad(url, vp, sizeof vp);
    const char* pfad = vp;
    struct vfs_dirent info;
    if (vfs_stat(pfad, &info) != 0 || info.size > BROWSER_SKRIPT_GROESSE) return 0;
    char* t = (char*)kmalloc((size_t)info.size + 1); if (!t) return 0;
    int fd = vfs_open(pfad); if (fd < 0) { kfree(t); return 0; }
    int g = vfs_read(fd, t, info.size); vfs_close(fd);
    if (g < 0) { kfree(t); return 0; }
    t[g] = 0; t = zs_nach_utf8(t, g, &g, 0, 0);
    int i = browser_skripte_n++; int n = 0; while (src[n] && n < 255) { browser_skripte[i].src[n] = src[n]; n++; } browser_skripte[i].src[n] = 0;
    browser_skripte[i].text = t; browser_skripte[i].modul = 0;
    return t;
}


/* --- Skripte in eingebetteten Seiten (<iframe>) ---
 * Skript-Adressen im Frame werden gegen die Adresse des Frames aufgeloest; im Register stehen sie unter ihrer absoluten Adresse. */
static const char* browser_frame_skript_holen(const char* src) {
    char url[BROWSER_URL_MAX];
    if (!browser_skript_basis) return 0;
    browser_url_aufloesen(browser_skript_basis, src, url, sizeof url);
    for (int k = 0; k < browser_skripte_n; k++) { int j = 0; while (browser_skripte[k].src[j] && browser_skripte[k].src[j] == url[j]) j++; if (!browser_skripte[k].src[j] && !url[j]) return browser_skripte[k].text; }
    if (browser_ist_netzwerk(url)) return 0;
    if (browser_ist_netzwerk(browser_skript_basis)) return 0;
    return browser_skript_lokal_lesen(url, url);
}
static void browser_frame_umgebung(const char* url) {
    static const char* basis_alt; static const char* (*lader_alt)(const char*); static void (*aufl_alt)(const char*, const char*, char*, int);
    if (url) {
        basis_alt = browser_skript_basis; lader_alt = jsd_skript_lader; aufl_alt = jsd_url_aufloesen;
        browser_skript_basis = url; jsd_skript_lader = browser_frame_skript_holen; jsd_url_aufloesen = browser_ist_netzwerk(url) ? browser_modul_aufloesen : 0;
    } else {
        browser_skript_basis = basis_alt; jsd_skript_lader = lader_alt; jsd_url_aufloesen = aufl_alt;
    }
}
/* Vorab holen: Skripte eines Frames (nur Frames der obersten Ebene) */
static void browser_frame_skripte_vorab(const char* html, const char* basis) {
    if (!jsd_erlaubt || !jsd_frames_erlaubt || !html || !browser_ist_netzwerk(basis)) return;
    if (!strstr(html, "<script") && !strstr(html, "<SCRIPT")) return;
    struct netdev* dev = netdev_default(); if (!dev) return;
    browser_skripte_vorab_holen_x(dev, html, basis, 1);
}

/* ─── Vorlader ───
 * Sammelt die Adressen von Stylesheets, Skripten und Bildern im Quelltext einer Seite und gibt sie dem Vorlader (kernel/vorlader.c):
 * bis zu 8 Verbindungen laden gleichzeitig, waehrend der Seitentask die Seite wie gewohnt der Reihe nach verarbeitet und sich
 * die fertigen Antworten aus dem Zwischenspeicher holt. Mit aktivem Service Worker und fuer Werbe-Adressen wird nichts vorgeladen. */
static int vl_attr(const char* a, const char* e, const char* name, char* out, int max) {
    /* a..e = Inhalt der Marke nach dem Namen; liefert 1, wenn Attribut "name" gefunden */
    int nl = (int)strlen(name);
    const char* p = a;
    while (p < e) {
        while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '/')) p++;
        const char* ns = p;
        while (p < e && *p != '=' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '>' && *p != '/') p++;
        int len = (int)(p - ns);
        while (p < e && (*p == ' ' || *p == '\t')) p++;
        const char* vs = p; const char* ve = p;
        if (p < e && *p == '=') {
            p++; while (p < e && (*p == ' ' || *p == '\t')) p++;
            if (p < e && (*p == '"' || *p == '\'')) { char q = *p++; vs = p; while (p < e && *p != q) p++; ve = p; if (p < e) p++; }
            else { vs = p; while (p < e && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '>') p++; ve = p; }
        } else { vs = ve = p; }
        if (len == nl) {
            int ok = 1; for (int i = 0; i < nl; i++) { char c = ns[i]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); if (c != name[i]) { ok = 0; break; } }
            if (ok) { int l = (int)(ve - vs); if (l > max - 1) l = max - 1; memcpy(out, vs, (size_t)l); out[l] = 0; return 1; }
        }
        if (p == ns) p++;
    }
    return 0;
}
static int vl_hat_wort_ci(const char* t, const char* w) {
    int wl = (int)strlen(w);
    for (; *t; t++) { int i = 0; while (i < wl && t[i]) { char c = t[i]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); if (c != w[i]) break; i++; } if (i == wl) return 1; }
    return 0;
}
static void vl_adresse(const char* basis, const char* ref) {
    if (!ref[0] || browser_praefix_ci(ref, "data:") || browser_praefix_ci(ref, "javascript:") || browser_praefix_ci(ref, "blob:") || ref[0] == '#') return;
    char u[BROWSER_URL_MAX]; browser_url_aufloesen(basis, ref, u, sizeof u);
    if (!browser_ist_netzwerk(u) || wb_blockiert(u)) return;
    vorlader_hinzu(u);
}
static void browser_vorlader_html(const char* html, const char* basis) {
    if (jsd_sw_aktiv() || !html || !netdev_default()) return;
    int n = 0;
    for (const char* p = html; *p && n < 64; p++) {
        if (*p != '<') continue;
        if (p[1] == '!' && p[2] == '-' && p[3] == '-') { const char* c = strstr(p + 4, "-->"); if (!c) break; p = c + 2; continue; }
        char tag[8]; int tl = 0; const char* q = p + 1;
        while (*q && tl < 7 && ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z'))) { tag[tl++] = (char)(*q >= 'A' && *q <= 'Z' ? *q + 32 : *q); q++; }
        tag[tl] = 0;
        int istlink = !strcmp(tag, "link"), istscript = !strcmp(tag, "script"), istimg = !strcmp(tag, "img");
        if (!(istlink || istscript || istimg) || (*q != ' ' && *q != '\t' && *q != '\n' && *q != '\r' && *q != '/')) continue;
        const char* e = q; char qz = 0;
        while (*e && (qz || *e != '>')) { if (qz) { if (*e == qz) qz = 0; } else if (*e == '"' || *e == '\'') qz = *e; e++; }
        char wert[BROWSER_URL_MAX], rel[64];
        if (istlink) { if (vl_attr(q, e, "rel", rel, sizeof rel) && vl_hat_wort_ci(rel, "stylesheet") && vl_attr(q, e, "href", wert, sizeof wert)) { vl_adresse(basis, wert); n++; } }
        else if (vl_attr(q, e, "src", wert, sizeof wert)) { vl_adresse(basis, wert); n++; }
        if (istscript) { const char* c = strstr(e, "</script"); if (c) e = c; }
        p = *e ? e : e - 1;
    }
}
/* Bilder aus der gesammelten Liste (img und Hintergruende): gleichzeitig vorladen. Hauptschleife, nach browser_bilder_sammeln(). */
static void browser_bilder_vorladen(void) {
    if (jsd_sw_aktiv()) return;
    for (int i = browser_bild_pos; i < browser_bild_anzahl; i++) {
        struct dom_node* n = browser_bild_liste[i];
        char srcpuf[BROWSER_URL_MAX]; if (!browser_img_quelle(n, srcpuf, sizeof srcpuf)) continue;
        int aw = browser_attr_zahl(n, "width"), ah = browser_attr_zahl(n, "height");
        if (aw > 0 && aw <= 2 && ah > 0 && ah <= 2) continue;
        vl_adresse(browser_pfad, srcpuf);
    }
    for (int i = browser_hg_pos; i < browser_hg_anzahl; i++) {
        struct dom_node* n = browser_hg_liste[i]; char u[BROWSER_URL_MAX + 16];
        const char* qu = browser_hg_art[i] ? n->stil.cursor_url : n->stil.bg_image;
        if (qu && browser_hg_url(qu, u, sizeof u) == 1) vl_adresse(browser_pfad, u);
    }
}

static void browser_seite_task_entry(void) {
    kernel_lock();
    int ok = 0;
    char* puffer = 0;
    struct netdev* dev = netdev_default();
    browser_seite_fehler[0] = 0; browser_seite_status = 0; browser_seite_gekuerzt = 0; browser_seite_final[0] = 0;
    vorlader_abbrechen();   /* Vorgeladenes der vorigen Seite verwerfen */
    browser_puffer_max = heap_total_bytes() >= (128ull << 20) ? 8u * 1024u * 1024u : 1536u * 1024u;
    if (dev && !(puffer = (char*)kmalloc(BROWSER_HTTP_PUFFER_MAX)) && browser_puffer_max > 1536u * 1024u) { browser_puffer_max = 1536u * 1024u; puffer = (char*)kmalloc(BROWSER_HTTP_PUFFER_MAX); }   /* kein grosser zusammenhaengender Block: kleiner */
    if (dev && puffer != 0) {
        struct http_antwort antwort;
        int r;
        if (browser_ist_intern(browser_seite_url)) {
            unsigned l = bd_seite_erzeugen(browser_seite_url + 6, puffer, BROWSER_HTTP_PUFFER_MAX - 1);
            if (!l) { const char* t = "<html><body><h2>Diese interne Seite gibt es nicht.</h2><p><a href=\"about:einstellungen\">Zur Uebersicht</a></p></body></html>"; l = (unsigned)strlen(t); memcpy(puffer, t, l); puffer[l] = 0; }
            antwort.status_code = 200; antwort.body_len = l; antwort.body_abgeschnitten = 0;
            r = 1;
        } else if (browser_ist_player(browser_seite_url)) {
            /* Werbefreier Player: Adresse des Videos aufloesen, Seite mit <video> erzeugen (kein Seitenaufruf beim Anbieter) */
            unsigned l = vq_seite_erzeugen(dev, browser_seite_url + 7, puffer, BROWSER_HTTP_PUFFER_MAX - 1);
            antwort.status_code = 200; antwort.body_len = l; antwort.body_abgeschnitten = 0;
            r = 1;
        } else if (browser_post_aktiv) {
            {   /* Origin + Referer der absendenden Seite: Google & Co. lehnen Formular-POSTs ohne sie mit "400 Bad Request" ab */
                char po[100], zus[BROWSER_URL_MAX + 160]; int zl = 0;
                nz_herkunft(browser_post_referer, po, sizeof po); zus[0] = 0;
                if (po[0] && browser_post_referer[0]) {
                    const char* t1 = "Origin: "; const char* t2 = "\r\nReferer: ";
                    while (*t1) zus[zl++] = *t1++;
                    for (const char* q = po; *q && zl < (int)sizeof zus - 8; ) zus[zl++] = *q++;
                    while (*t2) zus[zl++] = *t2++;
                    for (const char* q = browser_post_referer; *q && *q != '#' && zl < (int)sizeof zus - 4; ) zus[zl++] = *q++;
                    zus[zl++] = '\r'; zus[zl++] = '\n'; zus[zl] = 0;
                    if (zl < 1400) http_zusatz_setzen(zus);
                }
            }
            r = http_post(dev, browser_seite_url, "application/x-www-form-urlencoded", browser_post_body, (uint32_t)browser_post_len,
                          (uint8_t*)puffer, BROWSER_HTTP_PUFFER_MAX - 1, &antwort);
        } else {
            http_pruefer_setzen(dl_ist_datei);        /* Datei statt Seite? (Anhang oder Inhaltstyp, den der Browser nicht darstellt) */
            if (browser_seite_art == BROWSER_NAV_NEULADEN) http_cache_modus_setzen(1);   /* Neu laden: Seite beim Server bestaetigen lassen (wie Chromium) */
            r = browser_get_sw(dev, browser_seite_url, (uint8_t*)puffer, BROWSER_HTTP_PUFFER_MAX - 1, &antwort, 0);
            http_pruefer_setzen(0);
        }
        if (netdev_bg_abbruch()) {
            kfree(puffer); puffer = 0;
        } else if (r && antwort.download == 1) {
            /* Datei: Name und Groesse merken, die Hauptschleife fragt nach dem Speicherort. Die Seite bleibt, wie sie war. */
            char kopf[4096]; http_antwort_kopf(kopf, sizeof kopf);
            const char* fu = http_letzte_url();
            nz_text(browser_dl_url, sizeof browser_dl_url, fu[0] ? fu : browser_seite_url, 0);
            dl_name_ermitteln(kopf, browser_dl_url, browser_dl_name, sizeof browser_dl_name);
            browser_dl_laenge = dl_laenge_aus_kopf(kopf);
            browser_dl_pdf = dl_ist_pdf();
            browser_dl_angebot = 1;
            kfree(puffer); puffer = 0;
        } else if (r) {
            /* Endgueltige Adresse (nach Weiterleitungen) merken: Adressleiste und Links beziehen sich darauf */
            const char* fu = (browser_ist_player(browser_seite_url) || browser_ist_intern(browser_seite_url)) ? browser_seite_url : http_letzte_url();
            int q = 0; while (fu[q] && q < BROWSER_URL_MAX - 1) { browser_seite_final[q] = fu[q]; q++; }
            browser_seite_final[q] = 0;
            browser_seite_status = antwort.status_code;
            browser_seite_gekuerzt = antwort.body_abgeschnitten;
            if (!richtlinie_webseite_erlaubt(browser_seite_final, 0)) {
                /* Weiterleitung auf eine nicht freigegebene Adresse */
                nz_text(browser_seite_fehler, sizeof browser_seite_fehler, "Diese Adresse ist durch eine Richtlinie nicht freigegeben: ", browser_seite_final);
                kfree(puffer); puffer = 0;
            } else if (antwort.body_len > 0 || antwort.status_code == 200) {
                puffer[antwort.body_len] = 0;
                wb_antwort_filtern(browser_seite_final[0] ? browser_seite_final : browser_seite_url, puffer, antwort.body_len);
                {   /* Zeichensatz -> UTF-8 (Kopf, BOM, <meta>; siehe zeichensatz.c) */
                    char cs[40]; char kp[2048]; http_antwort_kopf(kp, sizeof kp); zs_aus_kopf(kp, cs, sizeof cs);
                    int nl = (int)antwort.body_len; puffer = zs_nach_utf8(puffer, nl, &nl, cs, 1); antwort.body_len = (uint32_t)nl;
                }
                ok = 1;
                nz_text(browser_sw_client, sizeof browser_sw_client, browser_seite_final[0] ? browser_seite_final : browser_seite_url, 0);
                browser_vorlader_html(puffer, browser_seite_final[0] ? browser_seite_final : browser_seite_url);
                browser_skripte_vorab_holen(dev, puffer, browser_seite_final[0] ? browser_seite_final : browser_seite_url);
                browser_css_vorab_holen(dev, puffer, browser_seite_final[0] ? browser_seite_final : browser_seite_url);
            } else {
                /* Antwort ohne Inhalt (z.B. Weiterleitungsgrenze, 204, 304) */
                int p = 0; const char* t = "Der Server antwortet mit Status ";
                while (t[p]) { browser_seite_fehler[p] = t[p]; p++; }
                int st = antwort.status_code; char z[6]; int n = 0;
                if (!st) z[n++] = '0';
                while (st > 0 && n < 5) { z[n++] = (char)('0' + st % 10); st /= 10; }
                while (n > 0) browser_seite_fehler[p++] = z[--n];
                const char* e = " und liefert keinen Inhalt.";
                for (int k = 0; e[k]; k++) browser_seite_fehler[p++] = e[k];
                browser_seite_fehler[p] = 0;
                kfree(puffer); puffer = 0;
            }
        } else {
            http_fehler_text(browser_seite_fehler, sizeof(browser_seite_fehler));
            kfree(puffer); puffer = 0;
        }
    } else if (dev) {
        const char* t = "Zu wenig Arbeitsspeicher fuer die Seite.";
        int p = 0; while (t[p]) { browser_seite_fehler[p] = t[p]; p++; } browser_seite_fehler[p] = 0;
    } else {
        const char* t = "Keine Netzwerkverbindung (keine Netzwerkkarte bereit).";
        int p = 0; while (t[p]) { browser_seite_fehler[p] = t[p]; p++; } browser_seite_fehler[p] = 0;
    }
    browser_seite_puffer = puffer;
    browser_seite_ergebnis = ok;
    netdev_bg_task_setzen(-1);              /* loescht auch das Abbruch-Flag */
    browser_seite_fertig = 1;
    kernel_unlock();
    task_exit();
}

/* Wunsch fuer eine Netzwerkseite aufnehmen (ersetzt einen laufenden/wartenden). */
static void browser_seite_anfordern(const char* url, enum browser_nav_art art) {
    if (!browser_aufbau_laeuft) br_zoom_vorbereiten(url);
    if (oauth_fang_pruefen(url)) return;
    if (!richtlinie_webseite_erlaubt(url, 1)) return;   /* Richtlinie: Webseiten-Liste (Hinweis erscheint) */
    browser_post_aktiv = 0;
    wb_zaehler_null();
    browser_bilder_abbrechen();
    if (browser_seite_laeuft) netdev_bg_abbrechen(1);
    browser_seite_gen++;
    int i = 0;
    while (url[i] && i < BROWSER_URL_MAX - 1) { browser_seite_url[i] = url[i]; i++; }
    browser_seite_url[i] = 0;
    browser_seite_art = art;
    browser_seite_wartet = 1;
    browser_status_zeile[0] = 0;
    int p = 0;
    const char* t = "Lade ";
    while (t[p]) { browser_lade_info[p] = t[p]; p++; }
    for (int k = 0; browser_seite_url[k] && p < (int)sizeof(browser_lade_info) - 5; k++) browser_lade_info[p++] = browser_seite_url[k];
    browser_lade_info[p++] = ' '; browser_lade_info[p++] = '.'; browser_lade_info[p++] = '.'; browser_lade_info[p++] = '.'; browser_lade_info[p] = 0;
    if (browser_win_id >= 0) wm_mark_dirty();
}

static void browser_historie_vorher(enum browser_nav_art art) {
    if (art != BROWSER_NAV_NEULADEN && browser_pfad[0]) {
        char (*ziel_stapel)[BROWSER_URL_MAX] = (art == BROWSER_NAV_ZURUECK) ? browser_vorwaerts : browser_verlauf;
        int* ziel_anzahl = (art == BROWSER_NAV_ZURUECK) ? &browser_vorwaerts_anzahl : &browser_verlauf_anzahl;
        if (*ziel_anzahl < BROWSER_VERLAUF_MAX) {
            int p = 0;
            while (browser_pfad[p] && p < BROWSER_URL_MAX - 1) { ziel_stapel[*ziel_anzahl][p] = browser_pfad[p]; p++; }
            ziel_stapel[*ziel_anzahl][p] = 0;
            (*ziel_anzahl)++;
        }
    }
    if (art == BROWSER_NAV_NEU) browser_vorwaerts_anzahl = 0;   /* neue Navigation verwirft die alte Vorwaerts-Spur */
}

static void browser_fehler_anzeigen(const char* fehler, const char* pfad) {
    int p = 0;
    while (fehler[p] && p < (int)sizeof(browser_status_zeile) - 1) { browser_status_zeile[p] = fehler[p]; p++; }
    for (int q = 0; pfad[q] && p < (int)sizeof(browser_status_zeile) - 1; q++) browser_status_zeile[p++] = pfad[q];
    browser_status_zeile[p] = 0;
}

/* Hinweis in der Statuszeile neben einer angezeigten Seite (Fehlerstatus, gekuerzt) */
static char browser_hinweis[200];
/* Rueckmeldung unten in der Statuszeile; die angezeigte Seite bleibt stehen (browser_status_zeile ersetzt den Inhalt) */
static void br_status(const char* t) {
    int n = 0; while (t[n] && n < (int)sizeof browser_hinweis - 1) { browser_hinweis[n] = t[n]; n++; } browser_hinweis[n] = 0;
    wm_mark_dirty();
}
static void browser_hinweis_setzen(void) {
    int p = 0; browser_hinweis[0] = 0;
    if (browser_seite_status >= 400) {
        const char* t = "Der Server meldet Status ";
        while (t[p]) { browser_hinweis[p] = t[p]; p++; }
        int st = browser_seite_status; char z[6]; int n = 0;
        while (st > 0 && n < 5) { z[n++] = (char)('0' + st % 10); st /= 10; }
        while (n > 0) browser_hinweis[p++] = z[--n];
        browser_hinweis[p++] = '.'; browser_hinweis[p] = 0;
    }
    if (browser_seite_gekuerzt) {
        const char* t = p ? " Seite gekuerzt (Speichergrenze)." : "Seite gekuerzt (Speichergrenze).";
        for (int k = 0; t[k] && p < (int)sizeof(browser_hinweis) - 1; k++) browser_hinweis[p++] = t[k];
        browser_hinweis[p] = 0;
    }
}

/* Fehlerseite: Satz zum Fehlschlag und die Adresse (Umbruch beim Zeichnen) */
static char browser_fehler_adresse[BROWSER_URL_MAX];
static void browser_fehler_seite_setzen(const char* url) {
    int p = 0;
    const char* kopf = browser_seite_fehler[0] ? browser_seite_fehler : "Die Seite konnte nicht geladen werden.";
    while (kopf[p] && p < (int)sizeof(browser_status_zeile) - 1) { browser_status_zeile[p] = kopf[p]; p++; }
    browser_status_zeile[p] = 0;
    p = 0; while (url[p] && p < BROWSER_URL_MAX - 1) { browser_fehler_adresse[p] = url[p]; p++; }
    browser_fehler_adresse[p] = 0;
}

static void br_besucht_eintragen(const char* url);
static int br_besucht_fn(struct dom_node* a);
static void browser_seite_gesetzt(const char* pfad) {
    br_besucht_eintragen(pfad);
    br_such_anz = 0; br_such_nr = 0;
    browser_status_zeile[0] = 0;
    browser_fehler_adresse[0] = 0;
    browser_hinweis[0] = 0;
    browser_bildlauf_y = 0;
    browser_bildlauf_x = 0;
    int p = 0;
    while (pfad[p] && p < BROWSER_URL_MAX - 1) { browser_pfad[p] = pfad[p]; p++; }
    browser_pfad[p] = 0;
    wg_textfeld_init(&browser_adressleiste, browser_pfad);
    if (browser_win_id >= 0) wm_mark_dirty();
}


/* ─── JavaScript: Nachlauf nach Skripten/Ereignissen ─── */
static int browser_js_details = 0;       /* Meldungsfeld unten sichtbar */
static void browser_formular_absenden(struct dom_node* ausloeser);
static void browser_frame_navigieren(struct dom_node* host, const char* url, const char* post, int plen);
/* ─── Anker (#abschnitt): Sprung innerhalb der Seite, ohne Neuladen ─── */
static int br_hexw(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int br_anker_gleich(const char* wert, const char* id) { return wert && strcmp(wert, id) == 0; }
static struct dom_node* br_anker_suchen(struct dom_node* n, const char* id) {
    for (; n; n = n->naechstes_geschwister) {
        if (n->typ == DOM_ELEMENT) {
            if (br_anker_gleich(dom_attribut_holen(n, "id"), id)) return n;
            if (!strcmp(n->tag, "a") && br_anker_gleich(dom_attribut_holen(n, "name"), id)) return n;
        }
        struct dom_node* r = n->erstes_kind ? br_anker_suchen(n->erstes_kind, id) : 0;
        if (r) return r;
    }
    return 0;
}
/* frag = Text nach '#', noch prozentcodiert. "" und "top" (ohne passendes Element) = Seitenanfang. */
static void browser_zu_anker(const char* frag) {
    if (!browser_dokument) return;
    char id[200]; int n = 0;
    for (int i = 0; frag[i] && n < (int)sizeof id - 1; i++) {
        if (frag[i] == '%' && br_hexw(frag[i + 1]) >= 0 && br_hexw(frag[i + 2]) >= 0) { id[n++] = (char)(br_hexw(frag[i + 1]) * 16 + br_hexw(frag[i + 2])); i += 2; }
        else id[n++] = frag[i];
    }
    id[n] = 0;
    int y = 0;
    if (id[0]) {
        struct dom_node* el = br_anker_suchen(browser_dokument->erstes_kind, id);
        if (!el && strcmp(id, "top") != 0) return;     /* kein solches Element: Bildlauf bleibt */
        if (el) y = el->y;
    }
    browser_vp_scrollen(0, y, 0);
}
static const char* br_fragment(const char* url) { while (*url && *url != '#') url++; return *url == '#' ? url + 1 : 0; }
/* 1, wenn url dieselbe Seite wie die angezeigte ist und sich nur im Fragment unterscheidet (und ein '#' hat) */
static int browser_nur_fragment(const char* url) {
    if (!browser_dokument || !browser_pfad[0] || !br_fragment(url)) return 0;
    int i = 0;
    while (url[i] && url[i] != '#' && browser_pfad[i] == url[i]) i++;
    return url[i] == '#' && (browser_pfad[i] == 0 || browser_pfad[i] == '#');
}
static void browser_hash_springen(const char* url, enum browser_nav_art art, int vom_skript) {
    if (strcmp(url, browser_pfad) != 0) {
        browser_historie_vorher(art);
        int p = 0; while (url[p] && p < BROWSER_URL_MAX - 1) { browser_pfad[p] = url[p]; p++; }
        browser_pfad[p] = 0;
        wg_textfeld_init(&browser_adressleiste, browser_pfad);
        br_besucht_eintragen(browser_pfad);
        if (!vom_skript && jsd_aktiv()) jsd_hash_nav(url, art == BROWSER_NAV_ZURUECK || art == BROWSER_NAV_VORWAERTS);
    }
    const char* f = br_fragment(url);
    browser_zu_anker(f ? f : "");
    wm_mark_dirty();
}

static void browser_seite_oeffnen(const char* pfad, enum browser_nav_art art);
/* Neu-Layout. Von Skripten und Animationen ausgeloest (drosseln = 1) darf es hoechstens ein Viertel der Rechenzeit belegen:
 * Auf grossen Seiten (YouTube) dauert ein Layout 1-2 s; wurde es bei jeder Aenderung sofort wiederholt, kam die Hauptschleife nicht mehr zu
 * Maus, Tastatur und Zeichnen -- das System schien eingefroren. Die Aenderung wird dann gemerkt (g_layout_aus) und nachgeholt. */
static int g_layout_aus = 0;
static void browser_neu_layout_ex(int drosseln) {
    if (!browser_dokument) return;
    /* sehr grosse Seiten (ueber 1 s je Durchlauf): laengere Pause, damit Maus und Fenster dazwischen bedienbar bleiben */
    if (drosseln && g_layout_dauer > 3 && timer_get_ticks() < g_layout_ende + g_layout_dauer * (g_layout_dauer > 100 ? 10 : 3)) {
        g_layout_aus = 1;
        return;
    }
    g_layout_aus = 0;
    uint64_t t0 = timer_get_ticks();
    int32_t cx, cy; uint32_t cw = 500, ch = 300;
    if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
    {   /* Stylesheet nur neu bauen, wenn sich der CSS-Text geaendert hat (Parsen allein kostete auf grossen Seiten ~0,5 s je Durchlauf) */
        int n = 0; char* t = browser_css_text_bauen(browser_dokument, &n);
        int gleich = browser_stylesheet && t && browser_css_hash(t, n) == g_css_hash;
        if (t) kfree(t);
        if (!gleich) {
            if (browser_stylesheet) { css_stylesheet_freigeben(browser_stylesheet); browser_stylesheet = 0; }
            browser_stylesheet = browser_css_aus_dokument_sammeln(browser_dokument);
        }
    }
    browser_vh_setzen(ch);
    browser_dokument_hoehe = layout_ausfuehren(browser_dokument, 0, 0, browser_inhalt_breite(cw), browser_stylesheet);
    css_knoten_vergessen_fn = br_knoten_vergessen;
    br_zustand_merken();
    g_layout_ende = timer_get_ticks(); g_layout_dauer = g_layout_ende - t0;
    int32_t ih = (int32_t)ch - BROWSER_WERKZEUGLEISTE_HOEHE - BROWSER_STATUSZEILE_HOEHE; if (ih < 0) ih = 0;
    browser_bildlauf_klemmen(cw, ih);
    if (browser_win_id >= 0) wm_mark_dirty();
}
static void browser_neu_layout(void) { browser_neu_layout_ex(0); }                 /* vom Nutzer ausgeloest: sofort */
static void browser_neu_layout_nachholen(void) {                                    /* Hauptschleife: gemerkte Aenderung nachholen */
    if (g_layout_aus) browser_neu_layout_ex(1);
}
/* :hover/:active/:focus: nur die betroffenen Elemente anpassen. Aendert sich dabei die Anordnung im Textfluss, braucht es
 * die ganze Seite -- auf kleinen Seiten sofort, auf grossen erst, wenn die Maus kurz ruht. */
static void br_zustand_tick(void) {
    uint64_t jetzt = timer_get_ticks();
    if (css_zustand_geaendert_holen() && css_zustandsregeln_da()) {
        struct dom_node* neu[3] = { css_z_hover, css_z_active, form_fokus };
        if (neu[0] == br_z_alt[0] && neu[1] == br_z_alt[1] && neu[2] == br_z_alt[2]) {   /* nur :valid o. ae. */
            if (g_layout_dauer <= 50) browser_neu_layout_ex(1);
        } else if (g_layout_aus) {
            browser_neu_layout_ex(1);   /* ohnehin ein Layout faellig */
        } else {
            int r = layout_zustand(browser_dokument, browser_stylesheet, br_z_alt, neu, br_z_offen, &br_z_noffen, BR_Z_MAX);
            br_z_alt[0] = neu[0]; br_z_alt[1] = neu[1]; br_z_alt[2] = neu[2];
            br_z_ms = jetzt;
            if (r & 1) { render_ungueltig(); wm_mark_dirty(); }
            if ((r & 2) && g_layout_dauer <= 50) browser_neu_layout_ex(1);
        }
    }
    if (br_z_noffen && jetzt - br_z_ms >= 40) {
        if (layout_zustand_offen(browser_dokument, br_z_offen, br_z_noffen)) browser_neu_layout();
        br_z_noffen = 0;
    }
}
/* <details> auf-/zuklappen: Attribut "open" setzen bzw. entfernen, dann neu layouten */
static char* browser_dup(const char* s) { size_t n = strlen(s); char* p = (char*)kmalloc(n + 1); if (p) memcpy(p, s, n + 1); return p; }
static void browser_details_umschalten(struct dom_node* d) {
    struct dom_attribut** pp = &d->attribute;
    for (; *pp; pp = &(*pp)->naechstes) {
        if (!strcmp((*pp)->name, "open")) {
            struct dom_attribut* a = *pp; *pp = a->naechstes;
            if (a->name) kfree(a->name);
            if (a->wert) kfree(a->wert);
            kfree(a);
            browser_neu_layout();
            return;
        }
    }
    struct dom_attribut* a = (struct dom_attribut*)kmalloc(sizeof *a);
    if (!a) return;
    a->name = browser_dup("open"); a->wert = browser_dup(""); a->naechstes = 0;
    if (!a->name || !a->wert) { if (a->name) kfree(a->name); if (a->wert) kfree(a->wert); kfree(a); return; }
    *pp = a;
    browser_neu_layout();
}
/* Teilweises Neuzeichnen: Bildschirmposition des Dokuments (Seite 0/0 bei Bildlauf 0) und Groesse des Inhaltsbereichs, vom Zeichnen gesetzt */
static int br_inh_x, br_inh_y, br_inh_b, br_inh_h, br_inh_ok;
/* den in render.c angesammelten Schadensbereich (Seitenkoordinaten) dem Fensterverwalter melden */
static void browser_bereich_wm(void) {
    int x0, y0, x1, y1;
    if (!render_bereich_holen(&x0, &y0, &x1, &y1)) return;
    if (!br_inh_ok) { wm_mark_dirty(); return; }
    int sx0 = br_inh_x + x0 - browser_bildlauf_x, sy0 = br_inh_y + y0 - browser_bildlauf_y, sx1 = br_inh_x + x1 - browser_bildlauf_x, sy1 = br_inh_y + y1 - browser_bildlauf_y;
    if (sx0 < br_inh_x) sx0 = br_inh_x; if (sy0 < br_inh_y) sy0 = br_inh_y;
    if (sx1 > br_inh_x + br_inh_b) sx1 = br_inh_x + br_inh_b; if (sy1 > br_inh_y + br_inh_h) sy1 = br_inh_y + br_inh_h;
    if (sx1 > sx0 && sy1 > sy0) wm_mark_dirty_rect(sx0, sy0, sx1 - sx0, sy1 - sy0);
}
/* Aenderung nur in diesen Elementen: nur deren Bereich neu zeichnen (render.c) und dem Fensterverwalter melden; sonst ganzes Fenster */
static void browser_teil_neu(struct dom_node** liste, int n) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, da = 0;
    if (n > 0 && br_inh_ok && !browser_aufbau_laeuft) {
        for (int i = 0; i < n; i++) {
            int a0, b0, a1, b1;
            if (!render_knoten_bereich(liste[i], &a0, &b0, &a1, &b1)) { da = -1; break; }
            if (!da) { x0 = a0; y0 = b0; x1 = a1; y1 = b1; da = 1; }
            else { if (a0 < x0) x0 = a0; if (b0 < y0) y0 = b0; if (a1 > x1) x1 = a1; if (b1 > y1) y1 = b1; }
        }
    }
    if (da != 1) { wm_mark_dirty(); return; }
    render_ungueltig_bereich(x0, y0, x1, y1);
    browser_bereich_wm();
}
/* CSS-Uebergaenge und -Animationen (cssanim.c): Werte fortschreiben, bei Bedarf neu zeichnen bzw. neu legen, Ereignisse an das Skript */
/* animierte Bilder (WebP/GIF-Folgen): Bild nach der Bilddauer weiterschalten */
static int browser_bildfolge_tick_rek(struct dom_node* k, uint64_t ms) {
    int r = 0;
    if (k->bild && k->bild->nf > 1 && browserbild_weiter(k->bild, ms)) r = 1;
    if (k->bgbild && k->bgbild->nf > 1 && browserbild_weiter(k->bgbild, ms)) r = 1;
    for (struct dom_node* c = k->erstes_kind; c; c = c->naechstes_geschwister) r |= browser_bildfolge_tick_rek(c, ms);
    if ((k->sflag & SF_HOST) && k->shadow) r |= browser_bildfolge_tick_rek(k->shadow, ms);
    return r;
}
static void browser_bildfolge_tick(void) {
    static unsigned long long letzte = 0;
    if (browserbild_anim_zahl <= 0 || browser_win_id < 0 || !browser_dokument) return;
    unsigned long long ms = timer_get_ticks() * 10ULL;
    if (ms - letzte < 20) return;
    letzte = ms;
    if (browser_bildfolge_tick_rek(browser_dokument, ms)) wm_mark_dirty();
}
static void browser_anim_tick(void) {
    browser_bildfolge_tick();
    static unsigned long long letzte_ms = 0, letztes_layout = 0;
    if (browser_win_id < 0 || !browser_dokument) return;
    static unsigned long long letzte_svg = 0;
    int svg_an = svg_animiert();
    if (!anim_laeuft() && !anim_hat_ereignis() && !svg_an) return;
    unsigned long long ms = timer_get_ticks() * 10ULL;
    if (ms - letzte_ms < 16) return;
    letzte_ms = ms;
    int r = anim_tick(ms);
    int svg_neu = 0; struct dom_node* sl[8]; int sn = 0;
    if (svg_an && ms - letzte_svg >= 40) { letzte_svg = ms; svg_neu = 1; r |= 1; sn = svg_animierte(sl, 8); }       /* SMIL-Animation in einem sichtbaren <svg> */
    if (r & 2) { if (ms - letztes_layout >= 50) { letztes_layout = ms; browser_neu_layout_ex(1); } }
    else if (r & 1) {
        if ((r & 16) || (svg_neu && sn <= 0)) wm_mark_dirty();                       /* ganzes Bild */
        else {
            /* CSS-Animationen haben ihre Bereiche schon gemeldet (render_ungueltig_bereich); dazu die animierten <svg> */
            if (sn > 0) browser_teil_neu(sl, sn);
            else browser_bereich_wm();
        }
    }
    if (r & 4) {
        struct dom_node* n; char typ[32], name[48]; int el, anz = 0;
        while (anz++ < 16 && anim_ereignis_holen(&n, typ, sizeof typ, name, sizeof name, &el)) {
            if (n && jsd_aktiv()) jsd_anim_ereignis(n, typ, name, el);
        }
        if (jsd_aktiv()) browser_js_nachlauf();
    }
}

static void br_fdyn_suchen(struct dom_node* n, int rek);
static void br_fdyn_pumpen(void);
static void browser_js_nachlauf(void) {
    if (!jsd_aktiv() || !browser_dokument) return;
    /* Den ganzen Baum nur nach einer Aenderung (oder fuer ein neues Dokument) absuchen: auf grossen Seiten kostete das in
     * JEDEM Durchlauf der Hauptschleife ueber die halbe Rechenzeit, das System wirkte wie eingefroren. */
    int veraendert = jsd_veraendert();
    static struct dom_node* abgesucht;
    if (veraendert || abgesucht != browser_dokument) {
        abgesucht = browser_dokument;
        br_fdyn_suchen(browser_dokument, 0);   /* per Skript eingefuegte/umgeleitete <iframe> nachladen */
    }
    br_fdyn_pumpen();
    if (veraendert) browser_neu_layout_ex(1);
    else { struct dom_node* cl[8]; int cn = cv_neu_gemalt_liste(cl, 8);
           if (cn > 0) browser_teil_neu(cl, cn); else if (cn < 0) wm_mark_dirty(); }       /* nur auf eine <canvas> gemalt: nur deren Bereich, kein Layout */
    { const char* aid = 0; const char* au = jsd_anker(&aid);
      if (au && au[0]) { if (strcmp(au, browser_pfad) != 0 && browser_nur_fragment(au)) browser_hash_springen(au, BROWSER_NAV_NEU, 1);
                         else { char tmp[220]; int q = 0; while (aid && aid[q] && q < 200) { tmp[q] = aid[q]; q++; } tmp[q] = 0; browser_zu_anker(tmp); wm_mark_dirty(); } } }
    {   /* Anforderungen aus Frames: Navigation im Frame, Formular im Frame */
        struct dom_node* fh = 0; const char* fn = jsd_frame_navigation(&fh);
        if (fn && browser_praefix_ci(fn, "w95hist:") && fh) {
            int n = atoi_k(fn + 8);
            if (n < 0) { for (int i = 0; i < -n; i++) if (!br_fh_schritt(-1)) break; }
            else for (int i = 0; i < n; i++) if (!br_fh_schritt(1)) break;
        } else
        if (fn && fn[0] && fh && !browser_ist_javascript(fn)) {
            static char fz[BROWSER_URL_MAX]; const char* fb = dom_attribut_holen(fh, "data-w95frame");
            browser_url_aufloesen(fb && fb[0] ? fb : browser_pfad, fn, fz, sizeof fz);
            browser_frame_navigieren(fh, fz, 0, 0);
        }
        struct dom_node* fa = jsd_frame_absenden(&fh);
        if (fa) browser_formular_absenden(fa);
    }
    struct dom_node* ab = jsd_absenden();
    { const char* tu = jsd_neuer_tab();
      if (tu && tu[0] && !browser_ist_javascript(tu)) { static char tz[BROWSER_URL_MAX]; browser_url_aufloesen(browser_pfad, tu, tz, sizeof tz); browser_tab_mit_adresse(tz); return; } }
    const char* nav = jsd_navigation();
    static int tiefe = 0;                       /* Schutz vor Seiten, die sich selbst endlos neu laden */
    if (nav && nav[0] && !browser_ist_javascript(nav) && tiefe < 3) {
        static char ziel[BROWSER_URL_MAX];
        browser_url_aufloesen(browser_pfad, nav, ziel, sizeof ziel);
        tiefe++; browser_seite_oeffnen(ziel, BROWSER_NAV_NEU); tiefe--;
        return;
    }
    if (ab) browser_formular_absenden(ab);
}

/* Heruntergeladene Seite aufbauen. Der rechenintensive Teil (HTML parsen, CSS, Skripte, Layout) laeuft in einer eigenen
 * Hintergrund-Task (browser_aufbau_task_entry), die ueber bg_hoeflich() regelmaessig die Kernel-Sperre abgibt: Maus, Fenster und
 * Bildschirm bleiben bedienbar, auch wenn eine grosse Seite (YouTube) viele Sekunden braucht. Waehrenddessen zeigt der Browser
 * statt der Seite eine Fortschrittsanzeige und fasst den Baum nicht an (browser_aufbau_laeuft sperrt Zeichnen, Ereignisse, Tick).
 * Der Abschluss (Verlauf, Adressleiste, Skript-Nachlauf) passiert wieder in der Hauptschleife (browser_aufbau_abschliessen). */
static void browser_event_innen(int id, int type, int p1, int p2);
static char browser_aufbau_url[BROWSER_URL_MAX];
static enum browser_nav_art browser_aufbau_art;
static char* browser_aufbau_puffer;
static int browser_aufbau_ok, browser_aufbau_erfolg;
static volatile int browser_aufbau_nutzerabbruch;      /* Nutzer hat "Skripte abbrechen" gedrueckt */
static volatile int browser_aufbau_schliessen;         /* Fenster wurde waehrend des Aufbaus geschlossen */
static const char* volatile browser_aufbau_phase = "";
static uint64_t browser_aufbau_start;

/* Teil 1 (Task oder synchron): Baum aufbauen. Rueckgabe 1 = Seite steht, 0 = Fehlschlag (Puffer ist dann freigegeben). */

/* ─── Iframes ───
 * Der Inhalt eines <iframe src=... | srcdoc=...> wird beim Seitenaufbau geholt, als eigenes Dokument geparst und als Schattenbaum (Shadow DOM) in den
 * iframe gehaengt: so gilt dort nur das Stylesheet des Frames (<style> und <link rel=stylesheet>), und der iframe wird ein eigener Bildlaufbereich.
 * Adressen (src/href/poster ...) im Frame werden gegen die Frame-Adresse aufgeloest. Skripte im Frame laufen nicht; Formulare im Frame
 * sind nicht bedienbar; Links im Frame oeffnen die Adresse im ganzen Fenster. Hoechstens 8 Frames je Seite, 2 Ebenen tief, je Datei 1 MB. */
#define BR_FRAME_MAX 8
#define BR_FRAME_TEXTE 40
static char* br_frame_texte[BR_FRAME_TEXTE]; static int br_frame_tn, br_frame_anzahl;
static void br_fdyn_zuruecksetzen(void);
static void br_frame_texte_freigeben(void) { for (int i = 0; i < br_frame_tn; i++) kfree(br_frame_texte[i]); br_frame_tn = 0; br_frame_anzahl = 0; br_fdyn_zuruecksetzen(); }

/* Datei oder data:-Adresse als Text (UTF-8, NUL-beendet) */
static char* br_datei_text(const char* url, uint32_t cap) {
    uint8_t* b = (uint8_t*)kmalloc(cap + 16);
    if (!b) return 0;
    uint32_t n = 0;
    if (url[0] == 'd' && url[1] == 'a' && url[2] == 't' && url[3] == 'a' && url[4] == ':') {
        if (browser_data_dekodieren(url, 0, b, cap, &n) != 0) { kfree(b); return 0; }
    } else if (browser_bild_datei_holen(url, b, cap, &n) != 0 || netdev_bg_abbruch()) { kfree(b); return 0; }
    b[n] = 0;
    { int nl = (int)n; return zs_nach_utf8((char*)b, nl, &nl, 0, 1); }
}
static int br_frame_url_ok(const char* u) {
    return browser_ist_netzwerk(u) || browser_ist_file(u) || (u[0] == 'd' && u[1] == 'a' && u[2] == 't' && u[3] == 'a' && u[4] == ':');
}
/* Adressattribute im Frame-Baum absolut machen */
static void br_frame_adressen(struct dom_node* n, const char* basis, int tiefe) {
    if (tiefe > 300) return;
    for (; n; n = n->naechstes_geschwister) {
        if (n->typ == DOM_ELEMENT) {
            for (struct dom_attribut* a = n->attribute; a; a = a->naechstes) {
                int adr = !strcmp(a->name, "src") || !strcmp(a->name, "href") || !strcmp(a->name, "poster") || !strcmp(a->name, "data-src");
                if (!adr || !a->wert || !a->wert[0] || a->wert[0] == '#') continue;
                const char* v = a->wert;
                if (browser_praefix_ci(v, "javascript:") || browser_praefix_ci(v, "data:") || browser_praefix_ci(v, "mailto:")) continue;
                char abs[BROWSER_URL_MAX];
                browser_url_aufloesen(basis, v, abs, sizeof abs);
                if (strcmp(abs, v)) { char* nw = (char*)kmalloc(strlen(abs) + 1); if (nw) { memcpy(nw, abs, strlen(abs) + 1); kfree(a->wert); a->wert = nw; } }
            }
        }
        if (n->erstes_kind) br_frame_adressen(n->erstes_kind, basis, tiefe + 1);
    }
}
/* <link rel=stylesheet href> des Frames holen und zu einem Text zusammenfuegen */
static char* br_frame_css(struct dom_node* n, const char* basis, int* anzahl, char* acc, size_t* alen, int tiefe) {
    if (tiefe > 300) return acc;
    for (; n; n = n->naechstes_geschwister) {
        if (n->typ == DOM_ELEMENT && !strcmp(n->tag, "link") && *anzahl < 4) {
            const char* rel = dom_attribut_holen(n, "rel"); const char* href = dom_attribut_holen(n, "href");
            if (rel && href && href[0] && vl_hat_wort_ci(rel, "stylesheet") && !vl_hat_wort_ci(rel, "alternate")) {
                char abs[BROWSER_URL_MAX];
                browser_url_aufloesen(basis, href, abs, sizeof abs);
                if (br_frame_url_ok(abs) && !netdev_bg_abbruch()) {
                    (*anzahl)++;
                    char* t = br_datei_text(abs, 256u * 1024u);
                    if (t) {
                        int l = (int)strlen(t);
                        t = browser_css_urls_absolut(t, l, abs);
                        l = (int)strlen(t);
                        { struct netdev* dev = netdev_default(); browser_fonts_aus_css(dev, t, abs); }
                        char* nb = (char*)kmalloc(*alen + (size_t)l + 2);
                        if (nb) { if (acc) { memcpy(nb, acc, *alen); kfree(acc); } memcpy(nb + *alen, t, (size_t)l); *alen += (size_t)l; nb[(*alen)++] = '\n'; nb[*alen] = 0; acc = nb; }
                        kfree(t);
                    }
                }
            }
        }
        if (n->erstes_kind) acc = br_frame_css(n->erstes_kind, basis, anzahl, acc, alen, tiefe + 1);
    }
    return acc;
}
static void br_frames_suchen(struct dom_node* n, const char* basis, int tiefe, int rek);
static void br_frame_bauen(struct dom_node* host, const char* basis, int tiefe) {
    if (br_frame_anzahl >= BR_FRAME_MAX || br_frame_tn >= BR_FRAME_TEXTE - 1 || netdev_bg_abbruch()) return;
    const char* srcdoc = dom_attribut_holen(host, "srcdoc");
    char url[BROWSER_URL_MAX]; char* text = 0;
    if (srcdoc) {
        size_t l = strlen(srcdoc); text = (char*)kmalloc(l + 1); if (!text) return; memcpy(text, srcdoc, l + 1);
        { size_t k = 0; for (; basis[k] && k < sizeof url - 1; k++) url[k] = basis[k]; url[k] = 0; }
    } else {
        const char* src = dom_attribut_holen(host, "src");
        if (!src || !src[0] || browser_praefix_ci(src, "javascript:") || browser_praefix_ci(src, "about:")) return;
        dn_attr_set(host, "data-w95src", src);   /* schon versucht: das Nachladen (br_fdyn) laedt ihn nicht nochmal */
        browser_url_aufloesen(basis, src, url, sizeof url);
        if (!br_frame_url_ok(url)) return;
        br_frame_anzahl++;
        text = br_datei_text(url, 1024u * 1024u);
        if (!text) return;
    }
    if (srcdoc) br_frame_anzahl++;
    br_frame_texte[br_frame_tn++] = text;
    browser_frame_skripte_vorab(text, url);
    struct dom_node* d = html_dokument_parsen(text);
    if (!d) return;
    br_frame_adressen(d, url, 0);
    int ncss = 0; size_t clen = 0; char* css = br_frame_css(d, url, &ncss, 0, &clen, 0);
    struct dom_node* r = dn_schatten_neu(host);
    if (!r) { html_baum_freigeben(d); if (css) kfree(css); return; }
    for (struct dom_node* c = d->erstes_kind; c; ) { struct dom_node* nx = c->naechstes_geschwister; dn_anhaengen(r, c); c = nx; }
    html_baum_freigeben(d);
    if (css) { dn_schatten_adopt(r, css); kfree(css); }
    dn_attr_set(host, "data-w95frame", url);      /* Wert = Adresse des Frames (fuer contentDocument: gleiche Herkunft) */
    if (tiefe < 2) br_frames_suchen(r, url, tiefe + 1, 0);
}
static void br_frames_suchen(struct dom_node* n, const char* basis, int tiefe, int rek) {
    if (rek > 300 || !n) return;
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) {
        if (c->typ != DOM_ELEMENT) continue;
        if (!strcmp(c->tag, "iframe") && !(c->sflag & SF_HOST)) { br_frame_bauen(c, basis, tiefe); continue; }
        br_frames_suchen(c, basis, tiefe, rek + 1);
    }
}
/* --- Navigation innerhalb eines Frames (Link, Formular, location im Frame) ---
 * Der neue Inhalt wird ueber die Netz-Warteschlange der Skripte geholt (Hintergrund-Task, Fenster bleibt bedienbar) und ersetzt dann den Schattenbaum
 * des <iframe>. Die Laufzeit des alten Inhalts wird vorher beendet, die des neuen danach gestartet. Die Seite selbst bleibt, wie sie ist. */
static struct dom_node* br_fnav_host = 0; static int br_fnav_id = 0; static char br_fnav_url[BROWSER_URL_MAX];
static struct dom_node* br_fdyn_aktiv;   /* per Skript eingefuegtes <iframe>, das gerade laedt (siehe br_fdyn_suchen) */
static void br_fdyn_geladen_melden(struct dom_node* host);
static void br_fdyn_pumpen(void);
static int br_knoten_im_baum(struct dom_node* n, struct dom_node* ziel, int rek) {
    if (!n || rek > 600) return 0;
    if (n == ziel) return 1;
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) if (br_knoten_im_baum(c, ziel, rek + 1)) return 1;
    if ((n->sflag & SF_HOST) && n->shadow && br_knoten_im_baum(n->shadow, ziel, rek + 1)) return 1;
    return 0;
}
/* <iframe>, in dessen Inhalt der Knoten liegt (sonst 0) */
static struct dom_node* br_frame_host_von(struct dom_node* n) {
    struct dom_node* w = n ? dn_wurzel_von(n) : 0; struct dom_node* h = w ? dn_schatten_host(w) : 0;
    return (h && !strcmp(h->tag, "iframe")) ? h : 0;
}
/* --- Ziele (target=...) und gemeinsamer Frame-Verlauf (Etappe 5) --- */
static struct dom_node* br_iframe_nach_name(struct dom_node* n, const char* name, int rek) {
    if (!n || rek > 300) return 0;
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) {
        if (c->typ != DOM_ELEMENT) continue;
        if (!strcmp(c->tag, "iframe") && (c->sflag & SF_HOST)) {
            const char* nm = dom_attribut_holen(c, "name");
            if (nm && !strcmp(nm, name)) return c;
        }
        struct dom_node* h = br_iframe_nach_name(c, name, rek + 1); if (h) return h;
        if ((c->sflag & SF_HOST) && c->shadow) { h = br_iframe_nach_name(c->shadow, name, rek + 1); if (h) return h; }
    }
    return 0;
}
/* Ergebnis: 0 = in *host (0 = oberste Seite), 1 = neuer Tab, 2 = benannter Tab */
static int br_ziel_wahl(struct dom_node* aus, const char* tg, struct dom_node** host) {
    struct dom_node* fh = br_frame_host_von(aus);
    *host = fh;
    if (!tg || !tg[0] || !strcasecmp_k(tg, "_self")) return 0;
    if (!strcasecmp_k(tg, "_top")) { *host = 0; return 0; }
    if (!strcasecmp_k(tg, "_parent")) { *host = fh ? br_frame_host_von(fh) : 0; return 0; }
    if (!strcasecmp_k(tg, "_blank")) return 1;
    if (browser_dokument) { struct dom_node* h = br_iframe_nach_name(browser_dokument, tg, 0); if (h) { *host = h; return 0; } }
    return 2;
}
#define BR_FH_MAX 24
struct br_fh_eintrag { struct dom_node* host; char url[BROWSER_URL_MAX]; };
static struct br_fh_eintrag br_fh_zurueck[BR_FH_MAX], br_fh_vor[BR_FH_MAX]; static int br_fh_zn, br_fh_vn;
static int br_fh_stumm;      /* 1 = Navigation aus dem Verlauf selbst: nicht neu eintragen */
static void br_fh_zuruecksetzen(void) { br_fh_zn = br_fh_vn = 0; }
static void br_fh_schieben(struct br_fh_eintrag* st, int* n, struct dom_node* host, const char* url) {
    if (*n >= BR_FH_MAX) { for (int i = 1; i < BR_FH_MAX; i++) st[i - 1] = st[i]; (*n)--; }
    st[*n].host = host; nz_text(st[*n].url, sizeof st[*n].url, url, 0); (*n)++;
}
static void br_frame_hinweis(const char* a, const char* b) { nz_text(browser_hinweis, sizeof browser_hinweis, a, b); wm_mark_dirty(); }
static void br_frame_inhalt_setzen(struct dom_node* host, const char* url, char* text) {
    if (br_frame_tn >= BR_FRAME_TEXTE - 1) { kfree(text); br_frame_hinweis("Eingebettete Seite: zu viele Wechsel auf dieser Seite (Seite neu laden).", 0); return; }
    br_frame_texte[br_frame_tn++] = text;
    struct dom_node* r = host->shadow; if (!r) return;
    int oben = dn_wurzel_von(host) == 0;
    int ftiefe = 0; for (struct dom_node* h = br_frame_host_von(host); h && ftiefe < 8; h = br_frame_host_von(h)) ftiefe++;
    jsd_frame_beenden(host); browser_frame_skripte_vorab(text, url);
    struct dom_node* d = html_dokument_parsen(text);
    if (!d) return;
    br_frame_adressen(d, url, 0);
    int ncss = 0; size_t clen = 0; char* css = br_frame_css(d, url, &ncss, 0, &clen, 0);
    /* Zeiger des Browsers in den alten Inhalt loslassen (Zeiger-Element, Markierung, Fokus, Bildlaufbereiche) */
    br_js_hover = 0; br_form_zieh = 0; br_se_n = 0; br_sb_n = 0; br_sel_an = br_sel_fn = 0; br_sel_wurzel = 0; br_sel_zieht = 0;
    render_auswahl_setzen(browser_dokument, 0, 0, 0, 0); form_fokus_setzen(0); css_zustand_setzen(0, 0); render_scroll_geaendert(); render_scroll_anim_verwerfen();
    dn_kinder_leeren(r);
    for (struct dom_node* c = d->erstes_kind; c; ) { struct dom_node* nx = c->naechstes_geschwister; dn_anhaengen(r, c); c = nx; }
    html_baum_freigeben(d);
    dn_schatten_adopt(r, css ? css : ""); if (css) kfree(css);
    dn_attr_set(host, "data-w95frame", url);
    if (oben) br_frame_anzahl = 0;
    if (ftiefe < 2) br_frames_suchen(r, url, ftiefe + 1, 0);
    if (jsd_aktiv()) { jsd_frame_umgebung = browser_frame_umgebung; jsd_frame_neu_starten(host); browser_skripte_klassische_freigeben(); }
    browser_neu_layout();
    browser_bilder_sammeln(r);
    wm_mark_dirty();
}
static void browser_frame_antwort_innen(int id, int status, const char* url, const char* body, int len, const char* fehler);
static void browser_frame_antwort(int id, int status, const char* url, const char* body, int len, const char* fehler) {
    if (id != br_fnav_id || !br_fnav_host) return;
    struct dom_node* host = br_fnav_host;
    int dyn = host == br_fdyn_aktiv;
    browser_frame_antwort_innen(id, status, url, body, len, fehler);
    if (dyn) {
        br_fdyn_aktiv = 0;
        if (browser_dokument && br_knoten_im_baum(browser_dokument, host, 0)) { br_fdyn_geladen_melden(host); browser_js_nachlauf(); }
    }
    br_fdyn_pumpen();   /* naechstes wartendes <iframe> */
}
static void browser_frame_antwort_innen(int id, int status, const char* url, const char* body, int len, const char* fehler) {
    (void)status;
    if (id != br_fnav_id || !br_fnav_host) return;
    struct dom_node* host = br_fnav_host; br_fnav_host = 0; browser_hinweis[0] = 0;
    if (!browser_dokument || !br_knoten_im_baum(browser_dokument, host, 0) || !(host->sflag & SF_HOST)) return;   /* das <iframe> gibt es nicht mehr */
    if (fehler && fehler[0]) { br_frame_hinweis("Eingebettete Seite nicht geladen: ", fehler); return; }
    if (!body || len <= 0) { br_frame_hinweis("Eingebettete Seite nicht geladen: leere Antwort.", 0); return; }
    const char* fu = (url && url[0]) ? url : br_fnav_url;
    if (!richtlinie_webseite_erlaubt(fu, 0)) { br_frame_hinweis("Diese Adresse ist durch eine Richtlinie nicht freigegeben.", 0); return; }
    char* text = (char*)kmalloc((size_t)len + 16); if (!text) return;
    memcpy(text, body, (size_t)len); text[len] = 0;
    { int nl = len; text = zs_nach_utf8(text, len, &nl, 0, 1); }
    br_frame_inhalt_setzen(host, fu, text);
}
static void browser_frame_navigieren(struct dom_node* host, const char* url, const char* post, int plen) {
    if (!host || !browser_dokument || !(host->sflag & SF_HOST) || !br_frame_url_ok(url)) return;
    if (!richtlinie_webseite_erlaubt(url, 0)) { br_frame_hinweis("Diese Adresse ist durch eine Richtlinie nicht freigegeben.", 0); return; }
    const char* alt = dom_attribut_holen(host, "data-w95frame");
    if (alt && alt[0] && !br_fh_stumm && host != br_fdyn_aktiv) { br_fh_schieben(br_fh_zurueck, &br_fh_zn, host, alt); br_fh_vn = 0; }
    if (!browser_ist_netzwerk(url)) {                      /* lokale Datei / data: sofort */
        if (alt && browser_ist_netzwerk(alt)) return;      /* eine Netzseite laedt keine lokalen Dateien */
        char* text = br_datei_text(url, 1024u * 1024u);
        if (text) br_frame_inhalt_setzen(host, url, text);
        return;
    }
    static int zaehler = 0; int id = 0x40000000 | (++zaehler & 0xFFFFF);
    nz_seite_vorgabe = (alt && alt[0]) ? alt : browser_pfad;
    int ok = nz_start_intern(id, 0, 0, post ? "POST" : "GET", url, "", post, post ? plen : 0, 2 | NZ_FRAMENAV);
    nz_seite_vorgabe = 0;
    if (!ok) { br_frame_hinweis("Eingebettete Seite: keine freie Netzanfrage.", 0); return; }
    for (int i = 0; i < NZ_MAX; i++) if (NZ[i].belegt && NZ[i].id == id && !NZ[i].sw) {
        struct nz_slot* s = &NZ[i];
        if (post) nz_text(s->ct, sizeof s->ct, "application/x-www-form-urlencoded", 0);
        if (alt && browser_ist_netzwerk(alt)) {            /* Referer: Adresse des bisherigen Frame-Inhalts */
            int n = (int)strlen(s->zus); const char* t = "Referer: ";
            if (n + 12 + (int)strlen(alt) < (int)sizeof s->zus) { while (*t) s->zus[n++] = *t++; for (const char* q = alt; *q && *q != '#'; q++) s->zus[n++] = *q; s->zus[n++] = '\r'; s->zus[n++] = '\n'; s->zus[n] = 0; }
        }
    }
    br_fnav_host = host; br_fnav_id = id; nz_text(br_fnav_url, sizeof br_fnav_url, url, 0);
    br_frame_hinweis("Eingebettete Seite wird geladen ...", 0);
}

/* Zurueck/Vor im Frame: wenn ein Frame seit dem Laden der Seite gewechselt hat, geht die Schaltflaeche erst dort zurueck. */
static int br_fh_schritt(int richtung) {
    struct br_fh_eintrag* q = richtung < 0 ? br_fh_zurueck : br_fh_vor; int* qn = richtung < 0 ? &br_fh_zn : &br_fh_vn;
    struct br_fh_eintrag* g = richtung < 0 ? br_fh_vor : br_fh_zurueck; int* gn = richtung < 0 ? &br_fh_vn : &br_fh_zn;
    while (*qn > 0) {
        struct br_fh_eintrag e = q[--(*qn)];
        if (!browser_dokument || !br_knoten_im_baum(browser_dokument, e.host, 0) || !(e.host->sflag & SF_HOST)) continue;
        const char* jetzt = dom_attribut_holen(e.host, "data-w95frame");
        br_fh_schieben(g, gn, e.host, jetzt ? jetzt : "");
        br_fh_stumm = 1; browser_frame_navigieren(e.host, e.url, 0, 0); br_fh_stumm = 0;
        return 1;
    }
    return 0;
}
/* --- Per Skript eingefuegte oder umgeleitete <iframe> (Nov 2026) ---
 * Zahlungsanbieter (Kartenfelder) und Anmeldedienste bauen ihr <iframe> erst per Skript: createElement('iframe'), src setzen, einfuegen.
 * Nach jedem Skriptlauf (browser_js_nachlauf) sucht br_fdyn_suchen in der Seite nach <iframe> mit src, die noch nicht geladen sind
 * oder deren src sich geaendert hat (Attribut data-w95src = zuletzt geladene Angabe), und laedt sie nacheinander ueber
 * browser_frame_navigieren (Hintergrund, eine Anfrage zur Zeit). Danach bekommt der Frame wie jeder andere seine eigene Laufzeit,
 * und die Seite ein "load"-Ereignis am <iframe>. Nur Frames der Seite selbst (nicht Frames in Frames); hoechstens 16 je Seite. */
#define BR_FDYN_MAX 8
static struct dom_node* br_fdyn[BR_FDYN_MAX]; static int br_fdyn_n, br_fdyn_geladen;
static struct dom_node* br_fdyn_aktiv;
static void br_fdyn_zuruecksetzen(void) { br_fh_zuruecksetzen(); br_fdyn_n = 0; br_fdyn_geladen = 0; br_fdyn_aktiv = 0; }
static void br_fdyn_suchen(struct dom_node* n, int rek) {
    if (!n || rek > 300) return;
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) {
        if (c->typ != DOM_ELEMENT) continue;
        if (strcmp(c->tag, "iframe") != 0) { br_fdyn_suchen(c, rek + 1); continue; }
        const char* src = dom_attribut_holen(c, "src");
        if (!src || !src[0] || browser_praefix_ci(src, "javascript:") || browser_praefix_ci(src, "about:")) continue;
        const char* w = dom_attribut_holen(c, "data-w95src");
        if (w && !strcmp(w, src)) continue;                       /* schon geladen (oder versucht) */
        int schon = 0;
        for (int i = 0; i < br_fdyn_n; i++) if (br_fdyn[i] == c) schon = 1;
        if (schon || c == br_fdyn_aktiv || br_fdyn_n >= BR_FDYN_MAX || br_fdyn_geladen >= 16) continue;
        if (!(c->sflag & SF_HOST) && !dn_schatten_neu(c)) continue;
        dn_attr_set(c, "data-w95src", src);
        br_fdyn[br_fdyn_n++] = c;
    }
}
static void br_fdyn_geladen_melden(struct dom_node* host) {
    if (host && jsd_aktiv()) jsd_anim_ereignis(host, "frameload", "", 0);   /* "load" am <iframe> in der Seite */
}
static void br_fdyn_pumpen(void) {
    while (br_fdyn_n > 0 && !br_fnav_host && browser_dokument) {
        struct dom_node* h = br_fdyn[0];
        for (int i = 1; i < br_fdyn_n; i++) br_fdyn[i - 1] = br_fdyn[i];
        br_fdyn_n--;
        if (!br_knoten_im_baum(browser_dokument, h, 0) || !(h->sflag & SF_HOST)) continue;
        const char* src = dom_attribut_holen(h, "src"); if (!src) continue;
        static char url[BROWSER_URL_MAX];
        browser_url_aufloesen(browser_pfad, src, url, sizeof url);
        br_fdyn_geladen++;
        br_fdyn_aktiv = h;
        browser_frame_navigieren(h, url, 0, 0);
        if (br_fnav_host != h) {   /* sofort fertig (Datei, data:) oder gar nicht moeglich: "load" gleich melden */
            br_fdyn_aktiv = 0;
            br_fdyn_geladen_melden(h);
        }
    }
}

static void browser_frames_anhaengen(struct dom_node* wurzel, const char* basis) {
    br_frame_anzahl = 0;
    if (wurzel && basis) br_frames_suchen(wurzel, basis, 0, 0);
}

static int browser_seite_aufbauen_teil1(char* puffer, int ok) {
    css_besucht_fn = br_besucht_fn;
    browser_lade_info[0] = 0;
    const char* url = browser_aufbau_url;
    enum browser_nav_art art = browser_aufbau_art;
    int erfolg = 0;
    if (ok && puffer) {
        browser_historie_vorher(art);
        { /* browser_dokument_freigeben() bricht "die laufende Seite" ab - das waere hier der eigene Aufbau */
          int w = browser_seite_wartet, g = browser_seite_gen, na = browser_aufbau_nutzerabbruch;
          browser_dokument_freigeben();
          browser_seite_wartet = w; browser_seite_gen = g; browser_aufbau_nutzerabbruch = na;
          if (!na) netdev_bg_abbrechen(0); }
        browser_css_uebernehmen();
        browser_html_puffer = puffer;
        netzwerk_wegpunkt_setzen("browser: html_parsen");
        browser_aufbau_phase = "Seite lesen (HTML)";
        uint64_t t_p0 = timer_get_ticks();
        html_xml_modus = html_xml_url(url);
        browser_dokument = html_parsen(puffer);
        html_xml_modus = 0;
        uint64_t t_p1 = timer_get_ticks();
        if (!browser_dokument) {
            kfree(puffer);
            browser_html_puffer = 0;
        } else {
            browser_aufbau_phase = "Eingebettete Seiten (iframe)";
            browser_frames_anhaengen(browser_dokument, browser_seite_final[0] ? browser_seite_final : url);
            int32_t cx, cy; uint32_t cw = 500, ch = 300;
            if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
            netzwerk_wegpunkt_setzen("browser: css_aus_dokument_sammeln");
            browser_aufbau_phase = "Stylesheets";
            browser_stylesheet = browser_css_aus_dokument_sammeln(browser_dokument);
            browser_js_details = 0;
            browser_modul_lokal = 0;
            browser_skript_basis = browser_seite_final[0] ? browser_seite_final : url; jsd_skript_lader = browser_skript_holen; jsd_skript_grund = browser_skript_grund;
            jsd_viewport = browser_viewport; jsd_vp_scrollen = browser_vp_scrollen; jsd_modul_holen = browser_modul_holen; jsd_url_aufloesen = browser_ist_netzwerk(browser_skript_basis) ? browser_modul_aufloesen : 0;
            browser_aufbau_phase = "Skripte ausfuehren";
            jsd_start(browser_dokument, browser_skript_basis);
            jsd_frame_umgebung = browser_frame_umgebung; jsd_frames_starten(browser_dokument);
            jsd_skript_lader = 0; browser_skript_basis = 0; browser_skripte_klassische_freigeben();   /* Module bleiben fuer spaeteres import() bis zur naechsten Seite*/
            if (jsd_aktiv() && jsd_veraendert()) { css_stylesheet_freigeben(browser_stylesheet); browser_stylesheet = browser_css_aus_dokument_sammeln(browser_dokument); }
            netzwerk_wegpunkt_setzen("browser: layout_ausfuehren");
            browser_aufbau_phase = "Layout berechnen";
            uint64_t t_p2 = timer_get_ticks();
            browser_vh_setzen(ch);
            browser_dokument_hoehe = layout_ausfuehren(browser_dokument, 0, 0, browser_inhalt_breite(cw), browser_stylesheet);
            uint64_t t_p3 = timer_get_ticks();
            g_layout_ende = t_p3; g_layout_dauer = t_p3 - t_p2; g_layout_aus = 0;
            browser_bilder_sammeln(browser_dokument);
            browser_bilder_vorladen();
            netzwerk_wegpunkt_setzen("browser: fertig");
            { char zz[120]; extern int win95os_mbedtls_snprintf(char*, size_t, const char*, ...);
              win95os_mbedtls_snprintf(zz, sizeof zz, "[browser] Aufbau: parsen %u, css %u, layout %u Ticks, Hoehe %d\n", (unsigned)(t_p1 - t_p0), (unsigned)(t_p2 - t_p1), (unsigned)(t_p3 - t_p2), (int)browser_dokument_hoehe);
              serial_debug_print(zz); }
            erfolg = 1;
        }
    } else {
        browser_css_neu_freigeben();
        if (puffer) kfree(puffer);
    }
    return erfolg;
}

/* Teil 2 (immer Hauptschleife): Ergebnis uebernehmen. */
/* Titel der gerade aufgebauten Seite (<title>), fuer den Verlauf */
static void br_titel_suchen(struct dom_node* n, char* out, int max, int* p) {
    for (; n && !out[0]; n = n->naechstes_geschwister) {
        if (n->typ == DOM_ELEMENT && !strcmp(n->tag, "title")) {
            for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) if (k->typ == DOM_TEXT && k->text) {
                for (const char* t = k->text; *t && *p < max - 1; t++) { char c = *t; if (c == '\n' || c == '\r' || c == '\t') c = ' '; if (c == ' ' && (*p == 0 || out[*p - 1] == ' ')) continue; out[(*p)++] = c; }
            }
            out[*p] = 0; while (*p > 0 && out[*p - 1] == ' ') out[--(*p)] = 0; if (!out[0]) out[0] = 0;
            return;
        }
        if (n->erstes_kind) br_titel_suchen(n->erstes_kind, out, max, p);
    }
}
static void br_titel_holen(char* out, int max) {
    out[0] = 0; int p = 0; if (browser_dokument) br_titel_suchen(browser_dokument, out, max, &p);
}
static void browser_seite_aufbauen_teil2(int erfolg) {
    const char* url = browser_aufbau_url;
    enum browser_nav_art art = browser_aufbau_art;
    if (erfolg) {
        browser_seite_gesetzt(browser_seite_final[0] ? browser_seite_final : url);
        { char ti[100]; br_titel_holen(ti, sizeof ti); bd_verlauf_eintragen(browser_seite_final[0] ? browser_seite_final : url, ti); }
        if (browser_seite_final[0]) br_besucht_eintragen(url);       /* auch die angeklickte Adresse vor einer Weiterleitung */
        browser_hinweis_setzen();
        browser_js_nachlauf();
        return;
    }
    /* Fehlschlag: Zurueck/Vorwaerts-Ziel wieder zurueckstellen (der Aufrufer hatte es schon abgeraeumt) */
    if (art == BROWSER_NAV_ZURUECK && browser_verlauf_anzahl < BROWSER_VERLAUF_MAX) {
        memcpy(browser_verlauf[browser_verlauf_anzahl++], url, BROWSER_URL_MAX);
    } else if (art == BROWSER_NAV_VORWAERTS && browser_vorwaerts_anzahl < BROWSER_VERLAUF_MAX) {
        memcpy(browser_vorwaerts[browser_vorwaerts_anzahl++], url, BROWSER_URL_MAX);
    }
    browser_fehler_seite_setzen(url);
    if (browser_win_id >= 0) wm_mark_dirty();
}

static void browser_aufbau_url_merken(void) {
    int i = 0; while (browser_seite_url[i] && i < BROWSER_URL_MAX - 1) { browser_aufbau_url[i] = browser_seite_url[i]; i++; }
    browser_aufbau_url[i] = 0;
    browser_aufbau_art = browser_seite_art;
}

/* Rueckfall (keine Task moeglich) und lokale Dateien: alles in der Hauptschleife wie frueher. */
static void browser_seite_aufbauen(char* puffer, int ok) {
    browser_aufbau_url_merken();
    int erfolg = browser_seite_aufbauen_teil1(puffer, ok);
    browser_seite_aufbauen_teil2(erfolg);
}

/* Haken fuer bg_hoeflich(): hoechstens alle 30 ms einmal die Sperre abgeben (netdev_bg_schritt gibt ab und kommt zurueck). */
static void browser_aufbau_hoeflich(void) {
    static uint64_t letzte;
    uint64_t t = timer_get_ticks();
    if (t - letzte < 3 && !bg_lock_wartet()) return;
    if (!netdev_ist_bg_task()) netdev_bg_task_setzen(task_current_id());   /* der Ladetask raeumt beim Beenden sonst unsere Kennung weg */
    netdev_bg_schritt();
    letzte = timer_get_ticks();
}
static int browser_aufbau_abbruch_pruefen(void) { return browser_aufbau_nutzerabbruch || netdev_bg_abbruch(); }

static void browser_aufbau_task_entry(void) {
    kernel_lock();
    netdev_bg_task_setzen(task_current_id());
    bg_hoeflich_haken = browser_aufbau_hoeflich;
    bg_abbruch_haken = browser_aufbau_abbruch_pruefen;
    browser_aufbau_erfolg = browser_seite_aufbauen_teil1(browser_aufbau_puffer, browser_aufbau_ok);
    bg_hoeflich_haken = 0;
    bg_abbruch_haken = 0;
    browser_aufbau_puffer = 0;
    netdev_bg_task_setzen(-1);              /* loescht auch das Abbruch-Flag */
    browser_aufbau_fertig = 1;
    kernel_unlock();
    task_exit();
}

static void browser_aufbau_starten(char* puffer, int ok) {
    browser_aufbau_url_merken();
    browser_aufbau_puffer = puffer; browser_aufbau_ok = ok; browser_aufbau_erfolg = 0;
    browser_aufbau_nutzerabbruch = 0; browser_aufbau_schliessen = 0; browser_aufbau_fertig = 0;
    browser_aufbau_phase = "Seite lesen (HTML)"; browser_aufbau_start = timer_get_ticks();
    netdev_bg_abbrechen(0);
    int tid = task_create_kernel("browser_aufbau", browser_aufbau_task_entry);
    if (tid < 0) { browser_seite_aufbauen(puffer, ok); return; }   /* keine Task: wie frueher in der Hauptschleife */
    netdev_bg_task_setzen(tid);
    browser_seite_laeuft = 1; browser_aufbau_laeuft = 1;
    wm_mark_dirty();
}

/* Hauptschleife: Task fertig -> Ergebnis uebernehmen (oder verwerfen, wenn inzwischen etwas anderes gewuenscht ist). */
static void browser_aufbau_abschliessen(void) {
    browser_aufbau_fertig = 0; browser_aufbau_laeuft = 0; browser_seite_laeuft = 0;
    int stale = browser_seite_gen_auftrag != browser_seite_gen;
    if (browser_aufbau_schliessen || stale || browser_win_id < 0) {
        /* Seite wird nicht mehr gebraucht: Baum freigeben, ohne einen schon gemerkten neuen Seitenwunsch zu verlieren */
        int w = browser_seite_wartet, g = browser_seite_gen;
        static char info[BROWSER_URL_MAX + 16]; memcpy(info, browser_lade_info, sizeof info);
        browser_dokument_freigeben();
        browser_seite_wartet = w; browser_seite_gen = g; memcpy(browser_lade_info, info, sizeof info);
        if (browser_aufbau_schliessen && browser_win_id >= 0) browser_event_innen(browser_win_id, WM_EVENT_CLOSE, 0, 0);
        return;
    }
    browser_seite_aufbauen_teil2(browser_aufbau_erfolg);
}

/* ─── Datei-Download: Speichern unter ─── */
static void browser_dl_ziel_cb(int bestaetigt, const char* pfad) {
    if (!bestaetigt || !pfad || !pfad[0]) { browser_hinweis[0] = 0; dl_meldung_loeschen(); wm_mark_dirty(); return; }
    int r = dl_starten(browser_dl_url, pfad, browser_dl_laenge);
    if (r == -1) nz_text(browser_status_zeile, sizeof browser_status_zeile, "Es laeuft bereits ein Download. Der naechste kann starten, wenn er fertig ist oder abgebrochen wurde.", 0);
    else if (r < 0) nz_text(browser_status_zeile, sizeof browser_status_zeile, "Der Download konnte nicht gestartet werden (zu wenig Arbeitsspeicher).", 0);
    wm_mark_dirty();
}
/* PDF-Antwort: wie Chromium im eingebauten Betrachter oeffnen -- hier ueber C:\TEMP und PDF.ELF (derselbe Betrachter wie im Explorer) */
static void browser_pdf_laden(void) {
    temp_ordner_sicherstellen();
    char name[100]; int n = 0;
    for (int i = 0; browser_dl_name[i] && n < 90; i++) { char c = browser_dl_name[i]; if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_'; name[n++] = c; }
    name[n] = 0; if (!n) { const char* d = "Dokument.pdf"; while (*d) name[n++] = *d++; name[n] = 0; }
    if (!(n >= 4 && name[n-4] == '.' && (name[n-3] | 32) == 'p' && (name[n-2] | 32) == 'd' && (name[n-1] | 32) == 'f')) { const char* e = ".pdf"; while (*e) name[n++] = *e++; name[n] = 0; }
    static char pfad[160]; int p = 0; const char* t = "C:\\TEMP\\"; while (*t) pfad[p++] = *t++; for (int i = 0; name[i] && p < 150; i++) pfad[p++] = name[i]; pfad[p] = 0;
    dl_meldung_loeschen();
    int r = dl_starten_oeffnen(browser_dl_url, pfad, browser_dl_laenge);
    if (r == -1) nz_text(browser_status_zeile, sizeof browser_status_zeile, "Es laeuft bereits ein Download. Das PDF wird nicht geoeffnet.", 0);
    else if (r < 0) nz_text(browser_status_zeile, sizeof browser_status_zeile, "Das PDF konnte nicht geladen werden (zu wenig Arbeitsspeicher).", 0);
    wm_mark_dirty();
}
static void browser_dl_dialog(void) {
    dl_meldung_loeschen();
    dialog_datei_speichern(0, browser_dl_name, browser_dl_ziel_cb);
}

static void browser_seite_tick(void) {
    { char pf[260], nm[100]; if (dl_oeffnen_bereit(pf, sizeof pf, nm, sizeof nm)) explorer_datei_oeffnen(pf, nm); }
    if (browser_aufbau_laeuft && browser_aufbau_fertig) browser_aufbau_abschliessen();
    if (browser_seite_fertig) {
        browser_seite_fertig = 0; browser_seite_laeuft = 0;
        char* puffer = browser_seite_puffer; browser_seite_puffer = 0;
        int ok = browser_seite_ergebnis;
        if (browser_dl_angebot) {
            browser_dl_angebot = 0;
            browser_lade_info[0] = 0;
            if (puffer) kfree(puffer);
            if (browser_seite_gen_auftrag == browser_seite_gen && browser_win_id >= 0 && richtlinie_browser_erlaubt(RL_KEINE_DOWNLOADS)) { if (browser_dl_pdf) browser_pdf_laden(); else browser_dl_dialog(); }
            wm_mark_dirty();
        }
        else if (browser_seite_gen_auftrag == browser_seite_gen && browser_win_id >= 0) browser_aufbau_starten(puffer, ok);
        else { if (puffer) kfree(puffer); browser_skripte_freigeben(); browser_css_neu_freigeben(); }
    }
    if (browser_seite_wartet && !browser_seite_laeuft && !browser_bg_laeuft) {
        if (browser_win_id < 0) { browser_seite_wartet = 0; browser_lade_info[0] = 0; return; }
        browser_seite_wartet = 0;
        browser_seite_gen_auftrag = browser_seite_gen; browser_seite_fertig = 0;
        /* Die JavaScript-Engine der alten Seite gibt ihren Speicher JETZT frei, nicht erst nach dem Download der neuen:
         * eine grosse Seite (YouTube: bis zu halber Heap) liess sonst fuer Skripte/Stylesheets/Puffer der naechsten
         * Seite nichts uebrig ("Seite gekuerzt", Skripte fehlen). Der alte Baum bleibt bis zum Aufbau der neuen Seite stehen. */
        jsd_ende();
        { char z[120]; int zn = 0; const char* m = "[browser] Seitenstart, Heap frei/belegt (KB): ";
          while (*m) z[zn++] = *m++;
          unsigned v = (unsigned)(heap_free_bytes() >> 10); char d[12]; int dn = 0; do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v); while (dn) z[zn++] = d[--dn];
          z[zn++] = '/'; v = (unsigned)(heap_used_bytes() >> 10); dn = 0; do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v); while (dn) z[zn++] = d[--dn];
          z[zn++] = '\n'; z[zn] = 0; serial_debug_print(z); }
        netz_diag("Seitenstart, Heap frei/belegt KB:", 0, (long)(heap_free_bytes() >> 10), (long)(heap_used_bytes() >> 10));
        netdev_bg_abbrechen(0);
        int tid = task_create_kernel("browser_seite", browser_seite_task_entry);
        if (tid < 0) {
            browser_lade_info[0] = 0;
            browser_fehler_anzeigen("Konnte den Ladevorgang nicht starten: ", browser_seite_url);
            wm_mark_dirty();
            return;
        }
        netdev_bg_task_setzen(tid);
        browser_seite_laeuft = 1;
    }
}

/* Laedt und rendert eine lokale Datei — gibt 0 bei Erfolg, -1 bei
 * Fehler (Datei nicht gefunden/leer). Aktualisiert NICHT den
 * Verlauf/Bildlauf selbst, das macht browser_seite_oeffnen(). */
static int browser_datei_laden(const char* pfad_oder_url, uint32_t fenster_breite) {
    char vfs_pfad_puffer[VFS_MAX_PATH];
    const char* pfad = pfad_oder_url;
    if (browser_ist_file(pfad_oder_url)) {
        browser_file_url_zu_vfs_pfad(pfad_oder_url, vfs_pfad_puffer, sizeof(vfs_pfad_puffer));
        pfad = vfs_pfad_puffer;
    }

    struct vfs_dirent info;
    if (vfs_stat(pfad, &info) != 0) {
        return -1;
    }

    char* puffer = (char*)kmalloc((size_t)info.size + 1);
    if (!puffer) return -1;

    int fd = vfs_open(pfad);
    if (fd < 0) { kfree(puffer); return -1; }
    int gelesen = vfs_read(fd, puffer, info.size);
    vfs_close(fd);

    if (gelesen < 0) { kfree(puffer); return -1; }
    puffer[gelesen] = 0;

    puffer = zs_nach_utf8(puffer, gelesen, &gelesen, 0, 1);   /* Zeichensatz -> UTF-8 (BOM, <meta>; siehe zeichensatz.c) */
    browser_dokument_freigeben();
    browser_css_ext_freigeben();
    browser_css_vorab_holen(0, puffer, pfad_oder_url);   /* <link rel=stylesheet> aus dem Ordner der Seite */
    browser_css_uebernehmen();
    browser_css_lokal_ok = 0;
    browser_html_puffer = puffer;
    html_xml_modus = html_xml_url(pfad_oder_url);
    browser_dokument = html_parsen(puffer);
    html_xml_modus = 0;
    if (!browser_dokument) {
        kfree(puffer);
        browser_html_puffer = 0;
        return -1;
    }

    browser_frames_anhaengen(browser_dokument, pfad_oder_url);
    browser_stylesheet = browser_css_aus_dokument_sammeln(browser_dokument);
    browser_js_details = 0;
    browser_skript_basis = pfad_oder_url; jsd_skript_lader = browser_skript_holen; jsd_skript_grund = browser_skript_grund;
    jsd_modul_holen = browser_modul_holen; jsd_url_aufloesen = browser_modul_aufloesen; jsd_viewport = browser_viewport;
    browser_modul_lokal = 1;
    jsd_start(browser_dokument, pfad_oder_url);
    jsd_frame_umgebung = browser_frame_umgebung; jsd_frames_starten(browser_dokument);
    /* Modul-Lader und Aufloeser bleiben fuer die Lebensdauer der lokalen Seite (nachgeladene Skripte per createElement('script'), import()) */
    jsd_skript_lader = 0; browser_skript_basis = 0; browser_skripte_klassische_freigeben();
    if (jsd_aktiv() && jsd_veraendert()) { css_stylesheet_freigeben(browser_stylesheet); browser_stylesheet = browser_css_aus_dokument_sammeln(browser_dokument); }
    { int32_t cx0, cy0; uint32_t cw0 = 0, ch0 = 300; if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx0, &cy0, &cw0, &ch0); browser_vh_setzen(ch0); }
    browser_dokument_hoehe = layout_ausfuehren(browser_dokument, 0, 0,
                                              browser_inhalt_breite(fenster_breite),
                                              browser_stylesheet);
    browser_bilder_sammeln(browser_dokument);
    browser_bilder_vorladen();
    return 0;
}

/* Drei Navigationsarten — jede behandelt Rueck-/Vorwaerts-Stapel
 * anders, genau wie bei einem echten Browser:
 *   NEU:       aktuelle Seite auf den Rueck-Stapel, Vorwaerts-Stapel
 *              WIRD GELEERT (ein neuer Link nach "Zurueck" verwirft
 *              die alte Vorwaerts-Spur)
 *   ZURUECK:   aktuelle Seite auf den Vorwaerts-Stapel, Rueck-Stapel
 *              unveraendert (das Ziel kommt ja SCHON von dort)
 *   VORWAERTS: aktuelle Seite auf den Rueck-Stapel, Vorwaerts-Stapel
 *              unveraendert (das Ziel kommt SCHON von dort) */
/* Eingabe in der Adressleiste: ohne Schema und ohne Dateipfad-Merkmale wird "https://" vorangestellt
 * (bei einer reinen IP-Adresse "http://" - Geraete im Heimnetz sprechen meist kein TLS). */
static void browser_adresse_vervollstaendigen(const char* in, char* out, int max) {
    while (*in == ' ') in++;
    int n = 0; while (in[n] && n < max - 1) { out[n] = in[n]; n++; }
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = 0;
    if (!n || browser_ist_url_schema(out) || browser_ist_intern(out)) return;
    for (int i = 0; i < n; i++) if (out[i] == '\\') return;           /* Dateipfad */
    if (n >= 2 && out[1] == ':') return;                               /* Laufwerk */
    int nur_ip = 1, host_ende = 0;
    while (out[host_ende] && out[host_ende] != '/' && out[host_ende] != ':') {
        char c = out[host_ende];
        if (!((c >= '0' && c <= '9') || c == '.')) nur_ip = 0;
        host_ende++;
    }
    const char* schema = nur_ip ? "http://" : "https://";
    int sl = (int)strlen(schema);
    if (n + sl >= max) return;
    for (int i = n; i >= 0; i--) out[i + sl] = out[i];
    for (int i = 0; i < sl; i++) out[i] = schema[i];
}

static void browser_seite_oeffnen(const char* pfad, enum browser_nav_art art) {
    if (art != BROWSER_NAV_NEULADEN && !browser_aufbau_laeuft && browser_nur_fragment(pfad)) { browser_hash_springen(pfad, art, 0); return; }   /* nur das Fragment ist neu: im Dokument bleiben */
    if (!browser_aufbau_laeuft) br_zoom_vorbereiten(pfad);       /* Zoom der Website, bevor sie gesetzt wird */
    if (browser_aufbau_laeuft && !(browser_ist_netzwerk(pfad) || browser_ist_player(pfad) || browser_ist_intern(pfad))) { browser_aufbau_nutzerabbruch = 1; return; }   /* lokale Datei: erst wenn der Aufbau fertig ist */
    if (browser_ist_netzwerk(pfad) || browser_ist_player(pfad) || browser_ist_intern(pfad)) {       /* Netzwerk: im Hintergrund, Verlauf erst bei Erfolg */
        browser_seite_anfordern(pfad, art);
        return;
    }
    browser_seite_abbrechen();              /* lokale Datei: ein laufender Netzladevorgang wird verworfen */
    browser_historie_vorher(art);

    int32_t cx, cy; uint32_t cw, ch;
    if (browser_win_id >= 0) {
        wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
        ch -= BROWSER_WERKZEUGLEISTE_HOEHE + BROWSER_STATUSZEILE_HOEHE;
    } else {
        cw = 500;   /* Vorgabe, falls noch kein Fenster existiert (Aufruf vor dem ersten Oeffnen) */
    }

    if (browser_datei_laden(pfad, cw) != 0) {
        browser_fehler_anzeigen("Datei nicht gefunden oder leer: ", pfad);
        return;
    }
    browser_seite_gesetzt(pfad);
    browser_js_nachlauf();
}

/* ─── Registerkarten (Tabs) ───
 * Es gibt weiterhin nur EINE geladene Seite (Baum, Skripte, Netz sind im ganzen Browser einmalig). Jede Registerkarte merkt
 * sich ihre Adresse und ihren Verlauf (Zurueck/Vor); beim Wechsel wird die Seite der Karte neu geladen (Bildlaufstand,
 * Formulareingaben und Skriptzustand gehen dabei verloren). Waehrend eine Seite noch aufgebaut wird, ist kein Wechsel moeglich. */
#define BR_TAB_MAX 6
struct br_tab { char url[BROWSER_URL_MAX]; int verl_n, vorw_n; char* hist; char name[32]; };
static struct br_tab br_tabs[BR_TAB_MAX];
static int br_tab_n = 1, br_tab_akt = 0;
#define BR_HIST_BYTES (2u * BROWSER_VERLAUF_MAX * BROWSER_URL_MAX)

static void br_tab_status(const char* t) {
    int n = 0; while (t[n] && n < (int)sizeof browser_status_zeile - 1) { browser_status_zeile[n] = t[n]; n++; }
    browser_status_zeile[n] = 0; wm_mark_dirty();
}
static void br_tab_sichern(void) {
    struct br_tab* t = &br_tabs[br_tab_akt];
    int p = 0; while (browser_pfad[p] && p < BROWSER_URL_MAX - 1) { t->url[p] = browser_pfad[p]; p++; } t->url[p] = 0;
    t->verl_n = browser_verlauf_anzahl; t->vorw_n = browser_vorwaerts_anzahl;
    if (t->verl_n == 0 && t->vorw_n == 0) { if (t->hist) { kfree(t->hist); t->hist = 0; } return; }
    if (!t->hist) t->hist = (char*)kmalloc(BR_HIST_BYTES);
    if (!t->hist) { t->verl_n = t->vorw_n = 0; return; }       /* kein Speicher: Verlauf dieser Karte geht verloren */
    memcpy(t->hist, browser_verlauf, (size_t)BROWSER_VERLAUF_MAX * BROWSER_URL_MAX);
    memcpy(t->hist + (size_t)BROWSER_VERLAUF_MAX * BROWSER_URL_MAX, browser_vorwaerts, (size_t)BROWSER_VERLAUF_MAX * BROWSER_URL_MAX);
}
/* Karte i anzeigen (Zustand der bisherigen ist vorher gesichert worden) */
static void br_tab_laden(int i) {
    struct br_tab* t = &br_tabs[i];
    br_tab_akt = i;
    browser_dokument_freigeben();
    browser_pfad[0] = 0; browser_status_zeile[0] = 0; browser_fehler_adresse[0] = 0; browser_hinweis[0] = 0;
    browser_bildlauf_y = 0; browser_bildlauf_x = 0;
    browser_verlauf_anzahl = t->hist ? t->verl_n : 0; browser_vorwaerts_anzahl = t->hist ? t->vorw_n : 0;
    if (t->hist) {
        memcpy(browser_verlauf, t->hist, (size_t)BROWSER_VERLAUF_MAX * BROWSER_URL_MAX);
        memcpy(browser_vorwaerts, t->hist + (size_t)BROWSER_VERLAUF_MAX * BROWSER_URL_MAX, (size_t)BROWSER_VERLAUF_MAX * BROWSER_URL_MAX);
    }
    wg_textfeld_init(&browser_adressleiste, t->url);
    if (t->url[0]) { static char u[BROWSER_URL_MAX]; memcpy(u, t->url, sizeof u); browser_seite_oeffnen(u, BROWSER_NAV_NEULADEN); }
    wm_mark_dirty();
}
static int br_tab_gesperrt(void) {
    if (browser_aufbau_laeuft) { br_tab_status("Die Seite wird noch aufgebaut - Tab-Wechsel danach moeglich."); return 1; }
    return 0;
}
static void br_tab_wechseln(int i) {
    if (i < 0 || i >= br_tab_n || i == br_tab_akt || br_tab_gesperrt()) return;
    br_tab_sichern();
    br_tab_laden(i);
}
static void br_tab_neu(void) {
    if (br_tab_n >= BR_TAB_MAX) { br_tab_status("Es sind schon 6 Tabs offen (mehr gibt es nicht)."); return; }
    if (br_tab_gesperrt()) return;
    br_tab_sichern();
    struct br_tab* t = &br_tabs[br_tab_n];
    t->url[0] = 0; t->verl_n = t->vorw_n = 0; t->hist = 0; t->name[0] = 0;
    br_tab_n++;
    br_tab_laden(br_tab_n - 1);
}
/* window.open: Adresse in einem neuen Tab oeffnen (der bisherige Tab bleibt; die Seite dort wird beim Zurueckwechseln neu geladen) */
static void browser_tab_mit_adresse(const char* url) {
    if (br_tab_n >= BR_TAB_MAX) { br_tab_status("window.open: Es sind schon 6 Tabs offen - die Adresse wird in diesem Tab geoeffnet."); static char u0[BROWSER_URL_MAX]; { size_t u0i = 0; for (; u0i < sizeof u0 - 1 && url[u0i]; u0i++) u0[u0i] = url[u0i]; u0[u0i] = 0; } u0[sizeof u0 - 1] = 0; browser_seite_oeffnen(u0, BROWSER_NAV_NEU); return; }
    if (br_tab_gesperrt()) return;
    br_tab_sichern();
    struct br_tab* t = &br_tabs[br_tab_n];
    int p = 0; while (url[p] && p < BROWSER_URL_MAX - 1) { t->url[p] = url[p]; p++; } t->url[p] = 0;
    t->verl_n = t->vorw_n = 0; t->hist = 0; t->name[0] = 0;
    br_tab_n++;
    br_tab_laden(br_tab_n - 1);
}
/* target=Name: ein Tab mit diesem Namen wird wiederverwendet (Anzeige wechselt dorthin, Adresse wird geladen), sonst entsteht einer */
static void browser_tab_benannt(const char* name, const char* url) {
    static char u[BROWSER_URL_MAX]; nz_text(u, sizeof u, url, 0);
    int i = -1; for (int k = 0; k < br_tab_n; k++) if (br_tabs[k].name[0] && !strcmp(br_tabs[k].name, name)) { i = k; break; }
    if (i == br_tab_akt && i >= 0) { browser_seite_oeffnen(u, BROWSER_NAV_NEU); return; }
    if (i >= 0) {
        if (br_tab_gesperrt()) return;
        br_tab_sichern();
        struct br_tab* t = &br_tabs[i]; if (t->hist) { kfree(t->hist); t->hist = 0; }
        t->verl_n = t->vorw_n = 0; nz_text(t->url, sizeof t->url, u, 0);
        br_tab_laden(i); return;
    }
    int vorher = br_tab_n; browser_tab_mit_adresse(u);
    if (br_tab_n > vorher) { size_t l = strlen(name); if (l > 31) l = 31; memcpy(br_tabs[br_tab_n - 1].name, name, l); br_tabs[br_tab_n - 1].name[l] = 0; }
}
static void br_tab_schliessen(int i) {
    if (i < 0 || i >= br_tab_n || br_tab_gesperrt()) return;
    if (br_tab_n == 1) {                                   /* letzte Karte: leeren statt Fenster schliessen */
        struct br_tab* t = &br_tabs[0]; if (t->hist) { kfree(t->hist); t->hist = 0; }
        t->url[0] = 0; t->verl_n = t->vorw_n = 0; br_tab_laden(0); return;
    }
    br_tab_sichern();
    if (br_tabs[i].hist) { kfree(br_tabs[i].hist); br_tabs[i].hist = 0; }
    for (int k = i; k + 1 < br_tab_n; k++) br_tabs[k] = br_tabs[k + 1];
    br_tabs[br_tab_n - 1].hist = 0; br_tabs[br_tab_n - 1].url[0] = 0; br_tabs[br_tab_n - 1].name[0] = 0;
    br_tab_n--;
    if (i == br_tab_akt) { int neu = i < br_tab_n ? i : br_tab_n - 1; br_tab_laden(neu); }
    else if (i < br_tab_akt) br_tab_akt--;
    wm_mark_dirty();
}
static void br_tab_alle_freigeben(void) {
    for (int k = 0; k < BR_TAB_MAX; k++) { if (br_tabs[k].hist) { kfree(br_tabs[k].hist); br_tabs[k].hist = 0; } br_tabs[k].url[0] = 0; br_tabs[k].verl_n = br_tabs[k].vorw_n = 0; }
    br_tab_n = 1; br_tab_akt = 0;
}
/* Kurzname einer Karte: Host ohne "www." bzw. Dateiname; leer = "New tab" */
static void br_tab_name(const char* url, char* out, int max) {
    int n = 0; out[0] = 0;
    if (!url[0]) { const char* d = "Neuer Tab"; while (*d && n < max - 1) out[n++] = *d++; out[n] = 0; return; }
    const char* h = url;
    for (const char* q = url; q[0] && q[1]; q++) if (q[0] == ':' && q[1] == '/') { h = q; while (*h == ':' || *h == '/') h++; break; }
    if (h == url) { int st = 0; for (int i = 0; url[i]; i++) if (url[i] == '\\' || url[i] == '/') st = i + 1; h = url + st; }
    if (h[0] == 'w' && h[1] == 'w' && h[2] == 'w' && h[3] == '.') h += 4;
    while (*h && *h != '/' && *h != '?' && *h != '#' && n < max - 1) out[n++] = *h++;
    out[n] = 0;
    if (n >= max - 1 && max > 3) { out[max - 2] = '.'; }
}
/* Zeichnen: Zeile unter der Werkzeugleiste */
static void br_tab_zeichnen(int32_t x, int32_t y, int32_t w) {
    if (br_tabs[br_tab_akt].url[0] == 0 && browser_pfad[0] == 0) { /* leer */ }
    int32_t plus_w = 24, platz = w - plus_w - 12;
    int32_t tw = platz / br_tab_n; if (tw > 150) tw = 150; if (tw < 40) tw = 40;
    int32_t tx = x + 4, ty = y + 1, th = BROWSER_TAB_HOEHE - 2;
    for (int i = 0; i < br_tab_n; i++) {
        const char* u = (i == br_tab_akt) ? browser_pfad : br_tabs[i].url;
        char nm[24]; br_tab_name(u, nm, (int)((tw - 18) / FONT_WIDTH) + 1 < 22 ? (int)((tw - 18) / FONT_WIDTH) + 1 : 22);
        char nm2[26]; int l = 0; while (nm[l] && l < 22) { nm2[l] = nm[l]; l++; } nm2[l++] = ' '; nm2[l] = 0;   /* Leerzeichen: Adressen nicht uebersetzen */
        wg_knopf(tx, ty, tw - 16, th, nm2, i == br_tab_akt, 1);
        wg_knopf(tx + tw - 16, ty, 16, th, "x", i == br_tab_akt, 1);
        tx += tw + 1;
    }
    wg_knopf(tx + 2, ty, plus_w, th, "+", 0, br_tab_n < BR_TAB_MAX);
}
/* Klick in der Tab-Zeile; rx in Client-Koordinaten. 1 = behandelt */
static int br_tab_klick(int32_t rx, int32_t w) {
    int32_t plus_w = 24, platz = w - plus_w - 12;
    int32_t tw = platz / br_tab_n; if (tw > 150) tw = 150; if (tw < 40) tw = 40;
    int32_t tx = 4;
    for (int i = 0; i < br_tab_n; i++) {
        if (rx >= tx && rx < tx + tw - 16) { br_tab_wechseln(i); return 1; }
        if (rx >= tx + tw - 16 && rx < tx + tw) { br_tab_schliessen(i); return 1; }
        tx += tw + 1;
    }
    if (rx >= tx + 2 && rx < tx + 2 + plus_w) { br_tab_neu(); return 1; }
    return 1;
}

static void browser_zurueck(void) {
    if (br_fh_schritt(-1)) return;
    if (browser_verlauf_anzahl == 0) return;
    browser_verlauf_anzahl--;
    static char ziel[BROWSER_URL_MAX];
    memcpy(ziel, browser_verlauf[browser_verlauf_anzahl], sizeof(ziel));
    browser_seite_oeffnen(ziel, BROWSER_NAV_ZURUECK);
}

static void browser_nav_vorwaerts(void) {
    if (br_fh_schritt(1)) return;
    if (browser_vorwaerts_anzahl == 0) return;
    browser_vorwaerts_anzahl--;
    static char ziel[BROWSER_URL_MAX];
    memcpy(ziel, browser_vorwaerts[browser_vorwaerts_anzahl], sizeof(ziel));
    browser_seite_oeffnen(ziel, BROWSER_NAV_VORWAERTS);
}

/* ─── Favoriten ───
 * Einfaches Format: ein int (Anzahl) gefolgt von genau so vielen
 * VFS_MAX_PATH-grossen Eintraegen — dasselbe Muster wie bei anderen
 * kleinen .DAT-Dateien in diesem Projekt (z.B. usbcfg.c). */
static void browser_favoriten_laden(void) {
    if (browser_favoriten_geladen) return;
    browser_favoriten_geladen = 1;
    browser_favoriten_anzahl = 0;

    int fd = vfs_open(BROWSER_FAVORITEN_PFAD);
    if (fd < 0) return;   /* noch keine Favoriten gespeichert — kein Fehler */

    int n = 0;
    if (vfs_read(fd, &n, sizeof(n)) == (int)sizeof(n) && n > 0 && n <= BROWSER_FAVORITEN_MAX) {
        int gelesen = vfs_read(fd, browser_favoriten, (size_t)n * VFS_MAX_PATH);
        if (gelesen == n * VFS_MAX_PATH) browser_favoriten_anzahl = n;
    }
    vfs_close(fd);
}

/* Datei > Quelltext speichern: HTML der aktuellen Seite plus die geladenen externen Stylesheets an einen frei gewaehlten Ort und Namen
 * (Dateidialog; Vorschlag: Name der Seite, z.B. "google.htm"). */
static void browser_quelle_speichern(const char* pfad) {
    if (!browser_html_puffer) { br_status("Kein Quelltext vorhanden."); return; }
    vfs_delete(pfad);
    if (vfs_create(pfad) != 0) { br_status("Quelltext nicht speicherbar."); return; }
    int fd = vfs_open(pfad); if (fd < 0) return;
    vfs_write(fd, browser_html_puffer, strlen(browser_html_puffer));
    for (int i = 0; i < browser_css_ext_n; i++) {
        const char* k = "\n<!-- Externes Stylesheet -->\n<style>\n"; vfs_write(fd, k, strlen(k));
        vfs_write(fd, browser_css_ext[i], strlen(browser_css_ext[i]));
        k = "\n</style>\n"; vfs_write(fd, k, strlen(k));
    }
    vfs_close(fd);
    { char t_[200]; int n_ = 0; const char* q_ = tr("Quelltext gespeichert: "); while (q_[n_] && n_ < 60) { t_[n_] = q_[n_]; n_++; } for (int i_ = 0; pfad[i_] && n_ < (int)sizeof t_ - 1; i_++) t_[n_++] = pfad[i_]; t_[n_] = 0; br_status(t_); }
}

static void browser_quelle_cb(int bestaetigt, const char* pfad) { if (bestaetigt && pfad && pfad[0]) browser_quelle_speichern(pfad); }
static void browser_name_vorschlag(char* vorschlag, const char* endung) {   /* vorschlag: mindestens 48 Zeichen */
    /* Name der Seite: Adresse ohne Schema/"www.", davon das zweite Label von rechts (mail.google.com -> google); lokale Datei: ihr Name */
    const char* a = browser_pfad; int n = 0; vorschlag[0] = 0;
    if (a[0] && a[1] != ':') {
        const char* h = a; for (const char* q = a; q[0] && q[1]; q++) if (q[0] == ':' && q[1] == '/') { h = q; while (*h == ':' || *h == '/') h++; break; }
        char host[80]; int hn = 0; while (h[hn] && h[hn] != '/' && h[hn] != ':' && h[hn] != '?' && hn < 79) { host[hn] = h[hn]; hn++; } host[hn] = 0;
        int e = hn, l2 = -1, l1 = -1;      /* Grenzen der letzten beiden Labels */
        for (int i = hn - 1; i >= 0; i--) if (host[i] == '.') { if (l1 < 0) l1 = i; else if (l2 < 0) { l2 = i; break; } }
        const char* b = host; int bl = hn;
        if (l1 >= 0) { int von = l2 >= 0 ? l2 + 1 : 0; b = host + von; bl = l1 - von; }
        (void)e;
        int nur_ziffern = hn > 0; for (int i = 0; i < hn; i++) if (!((host[i] >= '0' && host[i] <= '9') || host[i] == '.')) nur_ziffern = 0;
        if (nur_ziffern) bl = 0;          /* IP-Adresse (10.0.2.2): kein Namensteil, sondern "seite" */
        for (int i = 0; i < bl && n < 30; i++) vorschlag[n++] = b[i];
    } else if (a[0]) {
        int st = 0; for (int i = 0; a[i]; i++) if (a[i] == '\\' || a[i] == '/') st = i + 1;
        for (int i = st; a[i] && a[i] != '.' && n < 30; i++) vorschlag[n++] = a[i];
    }
    if (!n) { const char* d = "seite"; while (*d) vorschlag[n++] = *d++; }
    { const char* d = endung; while (*d) vorschlag[n++] = *d++; } vorschlag[n] = 0;
}
static void browser_quelle_dialog(void) {
    static char vorschlag[48];
    browser_name_vorschlag(vorschlag, ".htm");
    dialog_datei_speichern(0, vorschlag, browser_quelle_cb);
}

/* ─── Besuchte Adressen (:visited) ───
 * Je besuchter Seite (ohne #Fragment) ein 32-Bit-Hashwert (FNV-1a) in einer Tabelle mit offener Adressierung; gespeichert in C:\WIN95OS\BESUCHT.DAT.
 * Kein privater Modus, keine Beschraenkung der :visited-Eigenschaften auf Farben (anders als in Chromium). Zwei Adressen mit gleichem Hashwert
 * (Wahrscheinlichkeit ~1:4 Mrd.) gelten als gleich. Ist die Tabelle zu drei Vierteln voll, wird sie geleert. */
#define BROWSER_BESUCHT_PFAD "C:\\WIN95OS\\SYSTEM\\BESUCHT.DAT"
#define BR_BESUCHT_N 4096
static uint32_t br_besucht[BR_BESUCHT_N]; static int br_besucht_n, br_besucht_geladen;
static uint32_t br_url_hash(const char* u) {
    uint32_t h = 2166136261u;
    for (; *u && *u != '#'; u++) { h ^= (uint8_t)*u; h *= 16777619u; }
    return h ? h : 1;
}
static void br_besucht_laden(void) {
    if (br_besucht_geladen) return;
    br_besucht_geladen = 1; br_besucht_n = 0;
    int fd = vfs_open(BROWSER_BESUCHT_PFAD); if (fd < 0) return;
    if (vfs_read(fd, br_besucht, sizeof br_besucht) == (int)sizeof br_besucht) { for (int i = 0; i < BR_BESUCHT_N; i++) if (br_besucht[i]) br_besucht_n++; }
    else memset(br_besucht, 0, sizeof br_besucht);
    vfs_close(fd);
}
static int br_besucht_da(uint32_t h) {
    for (uint32_t i = h & (BR_BESUCHT_N - 1), k = 0; k < BR_BESUCHT_N; i = (i + 1) & (BR_BESUCHT_N - 1), k++) { if (!br_besucht[i]) return 0; if (br_besucht[i] == h) return 1; }
    return 0;
}
static void br_besucht_eintragen(const char* url) {
    if (!url || !url[0] || browser_praefix_ci(url, "data:") || browser_praefix_ci(url, "about:") || browser_praefix_ci(url, "javascript:")) return;
    br_besucht_laden();
    uint32_t h = br_url_hash(url);
    if (br_besucht_da(h)) return;
    if (br_besucht_n >= BR_BESUCHT_N * 3 / 4) { memset(br_besucht, 0, sizeof br_besucht); br_besucht_n = 0; }
    uint32_t i = h & (BR_BESUCHT_N - 1); while (br_besucht[i]) i = (i + 1) & (BR_BESUCHT_N - 1);
    br_besucht[i] = h; br_besucht_n++;
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM"); vfs_delete(BROWSER_BESUCHT_PFAD);
    if (vfs_create(BROWSER_BESUCHT_PFAD) != 0) return;
    int fd = vfs_open(BROWSER_BESUCHT_PFAD); if (fd < 0) return;
    vfs_write(fd, br_besucht, sizeof br_besucht); vfs_close(fd);
}
static void br_besucht_loeschen(void) {
    br_besucht_geladen = 1; br_besucht_n = 0; memset(br_besucht, 0, sizeof br_besucht);
    vfs_delete(BROWSER_BESUCHT_PFAD);
}
static int br_besucht_fn(struct dom_node* a) {
    const char* href = dom_attribut_holen(a, "href");
    if (!href || !href[0]) return 0;
    br_besucht_laden();
    if (!br_besucht_n) return 0;
    if (browser_praefix_ci(href, "javascript:") || browser_praefix_ci(href, "mailto:")) return 0;
    char abs[BROWSER_URL_MAX];
    browser_url_aufloesen(browser_aufbau_url[0] ? browser_aufbau_url : browser_pfad, href, abs, sizeof abs);
    return br_besucht_da(br_url_hash(abs));
}

static void browser_favoriten_speichern(void) {
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
    vfs_delete(BROWSER_FAVORITEN_PFAD);
    if (vfs_create(BROWSER_FAVORITEN_PFAD) != 0) return;

    int fd = vfs_open(BROWSER_FAVORITEN_PFAD);
    if (fd < 0) return;
    vfs_write(fd, &browser_favoriten_anzahl, sizeof(browser_favoriten_anzahl));
    vfs_write(fd, browser_favoriten, (size_t)browser_favoriten_anzahl * VFS_MAX_PATH);
    vfs_close(fd);
}


/* Nov 2026: Rueckmeldung in der Statuszeile (vorher geschah sichtbar nichts -- der Knopf "Favorit" wirkte kaputt, und
 * das Favoriten-Menue wurde nach dem Knopf nicht aufgefrischt, der neue Eintrag fehlte darin). */
static void browser_favorit_hinzufuegen(void) {
    browser_favoriten_laden();
    if (!browser_pfad[0]) return;
    /* Nicht doppelt eintragen, falls die Seite schon gemerkt ist. */
    for (int i = 0; i < browser_favoriten_anzahl; i++) {
        if (strcmp(browser_favoriten[i], browser_pfad) == 0) { br_status("Diese Seite ist schon in den Favoriten."); return; }
    }
    if (browser_favoriten_anzahl >= BROWSER_FAVORITEN_MAX) { br_status("Die Favoriten sind voll (32 Eintraege). Ueber Favoriten > Aktuelle Seite entfernen wird Platz frei."); return; }

    int p = 0;
    while (browser_pfad[p] && p < VFS_MAX_PATH - 1) {
        browser_favoriten[browser_favoriten_anzahl][p] = browser_pfad[p];
        p++;
    }
    browser_favoriten[browser_favoriten_anzahl][p] = 0;
    browser_favoriten_anzahl++;
    browser_favoriten_speichern();
    br_status("Zu den Favoriten hinzugefuegt.");
}

static void browser_favorit_entfernen(void) {
    browser_favoriten_laden();
    for (int i = 0; i < browser_favoriten_anzahl; i++) {
        if (strcmp(browser_favoriten[i], browser_pfad) != 0) continue;
        for (int k = i; k + 1 < browser_favoriten_anzahl; k++) memcpy(browser_favoriten[k], browser_favoriten[k + 1], VFS_MAX_PATH);
        browser_favoriten_anzahl--;
        browser_favoriten_speichern();
        br_status("Aus den Favoriten entfernt.");
        return;
    }
    br_status("Diese Seite ist nicht in den Favoriten.");
}

/* Zugriff fuer die interne Favoriten-Seite (browserdaten.c): 0 Anzahl, 1 Adresse, 2 loeschen, 3 bewegen (arg -1/1) */
int browser_fav_extern(int op, int idx, int arg, char* out, int max) {
    browser_favoriten_laden();
    if (op == 0) return browser_favoriten_anzahl;
    if (idx < 0 || idx >= browser_favoriten_anzahl) return 0;
    if (op == 1) { int i = 0; while (browser_favoriten[idx][i] && i < max - 1) { out[i] = browser_favoriten[idx][i]; i++; } out[i] = 0; return 1; }
    if (op == 2) { for (int k = idx; k + 1 < browser_favoriten_anzahl; k++) memcpy(browser_favoriten[k], browser_favoriten[k + 1], VFS_MAX_PATH); browser_favoriten_anzahl--; browser_favoriten_speichern(); return 1; }
    if (op == 3) {
        int z = idx + (arg < 0 ? -1 : 1); if (z < 0 || z >= browser_favoriten_anzahl) return 0;
        char t[VFS_MAX_PATH]; memcpy(t, browser_favoriten[idx], VFS_MAX_PATH); memcpy(browser_favoriten[idx], browser_favoriten[z], VFS_MAX_PATH); memcpy(browser_favoriten[z], t, VFS_MAX_PATH);
        browser_favoriten_speichern(); return 1;
    }
    return 0;
}

/* ─── Fenster ─── */

/* Waehrend der Seitenaufbau in der Hintergrund-Task laeuft, darf nichts den Baum anfassen: statt der Seite eine Fortschrittsanzeige. */
#define BROWSER_AUFBAU_KNOPF_Y 100
static void browser_aufbau_zahl(char* z, int max, unsigned v) {
    char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    int p = (int)strlen(z); while (n && p < max - 1) z[p++] = t[--n]; z[p] = 0;
}
static void browser_aufbau_text(char* z, int max, const char* s) { int p = (int)strlen(z); while (*s && p < max - 1) z[p++] = *s++; z[p] = 0; }
static void browser_aufbau_zeichnen(int32_t x, int32_t iy, int32_t w, int32_t ih, int32_t unten) {
    (void)ih;
    wg_text(x + 12, iy + 12, "Seite wird aufgebaut ...", 0);
    char z[200]; z[0] = 0;
    browser_aufbau_text(z, sizeof z, tr(browser_aufbau_phase)); browser_aufbau_text(z, sizeof z, " - ");
    browser_aufbau_zahl(z, sizeof z, (unsigned)((timer_get_ticks() - browser_aufbau_start) / 100)); browser_aufbau_text(z, sizeof z, " s");
    wg_text(x + 12, iy + 34, z, 0);
    const char* sn = jsd_skript_name();
    if (sn && sn[0] && !strcmp(browser_aufbau_phase, "Skripte ausfuehren")) {
        z[0] = 0; browser_aufbau_text(z, sizeof z, tr("Skript: "));
        int p = (int)strlen(z); for (int i = 0; sn[i] && i < 70 && p < (int)sizeof z - 2; i++) z[p++] = sn[i]; z[p] = 0;
        wg_text(x + 12, iy + 54, z, 1);
    }
    if (sn && sn[0] && jsd_skript_probe()[0] && !strcmp(browser_aufbau_phase, "Skripte ausfuehren")) {
        z[0] = 0; browser_aufbau_text(z, sizeof z, "@ "); browser_aufbau_text(z, sizeof z, jsd_skript_probe());
        wg_text(x + 12, iy + 64, z, 1);
    }
    wg_text(x + 12, iy + 74, "Maus und Fenster bleiben waehrenddessen bedienbar.", 1);
    int skripte = !strcmp(browser_aufbau_phase, "Skripte ausfuehren") && !browser_aufbau_nutzerabbruch;
    wg_knopf(x + 12, iy + BROWSER_AUFBAU_KNOPF_Y, 170, WG_KNOPF_H, "Skripte abbrechen", 0, skripte);
    fb_fill_rect((uint32_t)x, (uint32_t)(unten - BROWSER_STATUSZEILE_HOEHE), (uint32_t)w, BROWSER_STATUSZEILE_HOEHE, WG_HINTERGRUND);
}
static void browser_aufbau_ereignis(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { browser_aufbau_schliessen = 1; browser_aufbau_nutzerabbruch = 1; return; }   /* schliesst nach dem Ende der Task */
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    if (wg_knopf_getroffen(12, BROWSER_WERKZEUGLEISTE_HOEHE + BROWSER_AUFBAU_KNOPF_Y, 170, WG_KNOPF_H, p1 - ox, p2 - oy) && !strcmp(browser_aufbau_phase, "Skripte ausfuehren")) {
        browser_aufbau_nutzerabbruch = 1; wm_mark_dirty();
    }
}

/* ════════════════ Zoom, Suchen, Drucken (Nov 2026) ════════════════ */

/* ─── Zoom (Strg+Plus / Strg+Minus / Strg+0, Strg+Mausrad, Menue Ansicht, Anzeige "125 %" in der Statuszeile) ───
 * Wie in Chromium: je Website (Hostname) gemerkt, Stufen wie dort. Umgesetzt ueber die Groesse des CSS-Pixels (cssval.c),
 * daher scharfe Schrift. Gespeichert in C:\WIN95OS\ZOOM.DAT (Hostname-Hashwert + Prozent). */
#define BR_ZOOM_PFAD "C:\\WIN95OS\\SYSTEM\\ZOOM.DAT"
#define BR_ZOOM_MAX 256
static const int br_zoom_stufen[] = { 25, 33, 50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300, 400, 500 };
#define BR_ZOOM_STUFEN ((int)(sizeof br_zoom_stufen / sizeof br_zoom_stufen[0]))
static struct { uint32_t h; uint32_t z; } br_zoom_tab[BR_ZOOM_MAX];
static int br_zoom_n = -1;   /* -1 = noch nicht geladen */
static uint32_t br_zoom_host_hash(const char* url) {
    const char* h = url; for (const char* q = url; q[0] && q[1] && q[2]; q++) if (q[0] == ':' && q[1] == '/' && q[2] == '/') { h = q + 3; break; }
    if (h == url) return 0;                                            /* lokale Datei: kein Host, Zoom gilt fuer alle lokalen Seiten */
    uint32_t x = 2166136261u;
    for (; *h && *h != '/' && *h != '?' && *h != '#' && *h != ':'; h++) { char c = *h; if (c >= 'A' && c <= 'Z') c += 32; x = (x ^ (uint8_t)c) * 16777619u; }
    return x ? x : 1;
}
static void br_zoom_laden(void) {
    if (br_zoom_n >= 0) return;
    br_zoom_n = 0;
    int fd = vfs_open(BR_ZOOM_PFAD); if (fd < 0) return;
    int n = vfs_read(fd, br_zoom_tab, sizeof br_zoom_tab); vfs_close(fd);
    if (n > 0) br_zoom_n = n / (int)sizeof br_zoom_tab[0];
}
static void br_zoom_sichern(void) {
    vfs_delete(BR_ZOOM_PFAD);
    if (br_zoom_n <= 0) return;
    if (vfs_create(BR_ZOOM_PFAD) != 0) return;
    int fd = vfs_open(BR_ZOOM_PFAD); if (fd < 0) return;
    vfs_write(fd, br_zoom_tab, (size_t)br_zoom_n * sizeof br_zoom_tab[0]); vfs_close(fd);
}
static int br_zoom_fuer(const char* url) {
    br_zoom_laden(); uint32_t h = br_zoom_host_hash(url);
    for (int i = 0; i < br_zoom_n; i++) if (br_zoom_tab[i].h == h) return (int)br_zoom_tab[i].z;
    return 100;
}
static void br_zoom_merken(const char* url, int z) {
    br_zoom_laden(); uint32_t h = br_zoom_host_hash(url);
    int i = 0; while (i < br_zoom_n && br_zoom_tab[i].h != h) i++;
    if (z == 100) { if (i < br_zoom_n) { br_zoom_tab[i] = br_zoom_tab[br_zoom_n - 1]; br_zoom_n--; } }
    else if (i < br_zoom_n) br_zoom_tab[i].z = (uint32_t)z;
    else { if (br_zoom_n >= BR_ZOOM_MAX) { for (int k = 1; k < br_zoom_n; k++) br_zoom_tab[k - 1] = br_zoom_tab[k]; br_zoom_n--; } br_zoom_tab[br_zoom_n].h = h; br_zoom_tab[br_zoom_n].z = (uint32_t)z; br_zoom_n++; }
    br_zoom_sichern();
}
/* vor dem Layout einer Seite: Zoom der Website einstellen (kein neues Layout) */
static void br_zoom_vorbereiten(const char* url) { css_zoom_setzen(br_zoom_fuer(url ? url : "")); }
static void br_zoom_setzen(int z) {
    if (z < 25) z = 25; if (z > 500) z = 500;
    if (browser_aufbau_laeuft) { br_status("Der Zoom laesst sich aendern, sobald die Seite fertig aufgebaut ist."); return; }
    int alt = css_zoom_prozent();
    br_zoom_merken(browser_pfad, z);
    css_zoom_setzen(z);
    if (browser_dokument && !browser_aufbau_laeuft && alt != z) {
        int32_t alt_y = browser_bildlauf_y;
        browser_neu_layout();
        browser_bildlauf_y = (int32_t)((int64_t)alt_y * z / alt);         /* ungefaehr an derselben Stelle bleiben */
        browser_bildlauf_x = 0;
        { int32_t cx, cy; uint32_t cw = 500, ch = 300; if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
          browser_bildlauf_klemmen(cw, (int32_t)ch - BROWSER_WERKZEUGLEISTE_HOEHE - BROWSER_STATUSZEILE_HOEHE); }
    }
    char t[48]; int n = 0; const char* a = tr("Zoom: "); while (*a && n < 30) t[n++] = *a++;
    { char d[6]; int dn = 0, v = z; do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v); while (dn) t[n++] = d[--dn]; }
    t[n++] = ' '; t[n++] = '%'; t[n] = 0;
    br_status(t);
}
static void br_zoom_schritt(int richtung) {
    int z = css_zoom_prozent(), i;
    if (richtung > 0) { for (i = 0; i < BR_ZOOM_STUFEN && br_zoom_stufen[i] <= z; i++); if (i >= BR_ZOOM_STUFEN) i = BR_ZOOM_STUFEN - 1; }
    else { for (i = BR_ZOOM_STUFEN - 1; i >= 0 && br_zoom_stufen[i] >= z; i--); if (i < 0) i = 0; }
    br_zoom_setzen(br_zoom_stufen[i]);
}

/* ─── Suchen auf der Seite (Strg+F, Menue Ansicht > Suchen...) ───
 * Leiste oben rechts im Inhalt: Eingabe, "<" (vorheriger), ">" (naechster Treffer), "x" (schliessen), "3 von 17".
 * Der Treffer wird markiert (wie eine Textauswahl, Strg+C kopiert ihn) und ins Bild gescrollt. Jeder Schritt sucht neu,
 * es bleiben keine Zeiger auf Knoten liegen, die ein Skript inzwischen entfernt haben koennte. */
#define BR_SUCH_W 380
#define BR_SUCH_H 28
static struct wg_textfeld br_such_feld;
static char br_such_alt[128];
static void br_such_ort(int32_t cw, int32_t* x, int32_t* y) {
    int32_t ib = browser_inhalt_breite((uint32_t)cw);
    *x = ib - BR_SUCH_W - 4; if (*x < 2) *x = 2; *y = BROWSER_WERKZEUGLEISTE_HOEHE + 2;
}
static void br_such_ausfuehren(int springen) {
    br_such_anz = 0;
    if (browser_aufbau_laeuft) { wm_mark_dirty(); return; }      /* Baum wird im Hintergrund gebaut: nicht hineingreifen */
    if (!browser_dokument || !br_such_feld.text[0]) { br_sel_loeschen(); wm_mark_dirty(); return; }
    struct dom_node* kn = 0; int von = 0, bis = 0;
    char q8[400]; zs_latin1_nach_utf8(br_such_feld.text, q8, sizeof q8);   /* Eingabefeld: Latin-1, Seite: UTF-8 */
    br_such_anz = render_suchen(browser_dokument, q8, -1, 0, 0, 0);
    if (br_such_anz <= 0) { br_sel_loeschen(); wm_mark_dirty(); return; }
    if (br_such_nr >= br_such_anz) br_such_nr = 0;
    if (br_such_nr < 0) br_such_nr = br_such_anz - 1;
    render_suchen(browser_dokument, q8, br_such_nr, &kn, &von, &bis);
    if (!kn) { wm_mark_dirty(); return; }
    br_sel_an = kn; br_sel_ai = von; br_sel_fn = kn; br_sel_fi = bis; br_sel_wurzel = browser_dokument; br_sel_zieht = 0;
    render_auswahl_setzen(browser_dokument, kn, von, kn, bis);
    int32_t tx, ty, th;
    if (springen && render_text_ort(kn, von, &tx, &ty, &th)) {
        int32_t cx, cy; uint32_t cw = 500, ch = 300; if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
        int32_t ih = (int32_t)ch - BROWSER_WERKZEUGLEISTE_HOEHE - BROWSER_STATUSZEILE_HOEHE; if (ih < 40) ih = 40;
        int32_t ib = browser_inhalt_breite(cw);
        if (ty < browser_bildlauf_y + BR_SUCH_H + 4 || ty + th > browser_bildlauf_y + ih) browser_bildlauf_y = ty - ih / 3;
        if (tx < browser_bildlauf_x || tx + 40 > browser_bildlauf_x + ib) browser_bildlauf_x = tx - ib / 3;
        if (browser_bildlauf_x < 0) browser_bildlauf_x = 0;
        browser_bildlauf_klemmen(cw, ih);
    }
    wm_mark_dirty();
}
static void br_such_oeffnen(void) {
    if (!br_such_offen) { wg_textfeld_init(&br_such_feld, br_such_alt); br_such_offen = 1; br_such_nr = 0; }
    br_such_feld.aktiv = 1; browser_adressleiste.aktiv = 0;
    wg_textfeld_alles(&br_such_feld);
    br_such_ausfuehren(1);
}
static void br_such_schliessen(void) {
    int i = 0; while (br_such_feld.text[i] && i < (int)sizeof br_such_alt - 1) { br_such_alt[i] = br_such_feld.text[i]; i++; } br_such_alt[i] = 0;
    br_such_offen = 0; br_such_feld.aktiv = 0; br_such_anz = 0;
    br_sel_loeschen(); wm_mark_dirty();
}
static void br_such_zeichnen(int32_t x, int32_t y, uint32_t w) {
    if (!br_such_offen) return;
    int32_t sx, sy; br_such_ort((int32_t)w, &sx, &sy); sx += x; sy += y;
    fb_fill_rect(sx, sy, BR_SUCH_W, BR_SUCH_H, WG_HINTERGRUND);
    fb_draw_hline(sx, sy, BR_SUCH_W, 0x00FFFFFF); fb_draw_hline(sx, sy + BR_SUCH_H - 1, BR_SUCH_W, 0x00404040);
    fb_fill_rect(sx, sy, 1, BR_SUCH_H, 0x00FFFFFF); fb_fill_rect(sx + BR_SUCH_W - 1, sy, 1, BR_SUCH_H, 0x00404040);
    wg_textfeld_zeichnen(&br_such_feld, sx + 4, sy + 3, 200);
    char z[40]; int n = 0;
    if (br_such_feld.text[0]) {
        int a = br_such_anz ? br_such_nr + 1 : 0, b = br_such_anz;
        char d[8]; int dn;
        dn = 0; do { d[dn++] = (char)('0' + a % 10); a /= 10; } while (a); while (dn) z[n++] = d[--dn];
        const char* v = tr(" von "); while (*v && n < 20) z[n++] = *v++;
        dn = 0; do { d[dn++] = (char)('0' + b % 10); b /= 10; } while (b); while (dn) z[n++] = d[--dn];
    }
    z[n] = 0;
    wg_text(sx + 210, sy + 6, z, br_such_anz == 0);
    wg_knopf(sx + BR_SUCH_W - 82, sy + 3, 24, BR_SUCH_H - 6, "<", 0, br_such_anz > 0);
    wg_knopf(sx + BR_SUCH_W - 56, sy + 3, 24, BR_SUCH_H - 6, ">", 0, br_such_anz > 0);
    wg_knopf(sx + BR_SUCH_W - 28, sy + 3, 24, BR_SUCH_H - 6, "x", 0, 1);
}
/* 1 = Klick gehoerte der Suchleiste */
static int br_such_klick(int32_t rx, int32_t ry, int32_t cw) {
    if (!br_such_offen) return 0;
    int32_t sx, sy; br_such_ort(cw, &sx, &sy);
    if (rx < sx || rx >= sx + BR_SUCH_W || ry < sy || ry >= sy + BR_SUCH_H) { br_such_feld.aktiv = 0; return 0; }
    if (wg_knopf_getroffen(sx + BR_SUCH_W - 82, sy + 3, 24, BR_SUCH_H - 6, rx, ry)) { if (br_such_anz) { br_such_nr--; br_such_ausfuehren(1); } }
    else if (wg_knopf_getroffen(sx + BR_SUCH_W - 56, sy + 3, 24, BR_SUCH_H - 6, rx, ry)) { if (br_such_anz) { br_such_nr++; br_such_ausfuehren(1); } }
    else if (wg_knopf_getroffen(sx + BR_SUCH_W - 28, sy + 3, 24, BR_SUCH_H - 6, rx, ry)) br_such_schliessen();
    else { br_such_feld.aktiv = 1; browser_adressleiste.aktiv = 0; }
    wm_mark_dirty();
    return 1;
}
/* 1 = Taste verarbeitet */
static int br_such_taste(int p1) {
    if (!br_such_offen || !br_such_feld.aktiv) return 0;
    if (p1 == 0x1B) { br_such_schliessen(); return 1; }
    int r = wg_textfeld_taste(&br_such_feld, (char)p1);
    if (r == 2) { if (br_such_anz) { br_such_nr += keyboard_shift_gehalten() ? -1 : 1; br_such_ausfuehren(1); } return 1; }
    if (r == 1) { br_such_nr = 0; br_such_ausfuehren(1); }
    wm_mark_dirty();
    return 1;
}

/* ─── Unicode-Zeichen eingeben (Strg+Umschalt+U, Menue Ansicht) ───
 * Hex-Codepunkt (z. B. 20AC, 1F600) -> Zeichen im ausgewaehlten Eingabefeld. Die Seite bekommt dabei die Ereignisse
 * einer Eingabemethode: compositionstart/-update, beforeinput, input (isComposing), compositionend. */
#define BR_UNI_W 300
#define BR_UNI_H 28
static int br_uni_offen;
static struct wg_textfeld br_uni_feld;
static char br_uni_alt[16];
static void br_uni_ort(int32_t cw, int32_t* x, int32_t* y) {
    int32_t ib = browser_inhalt_breite((uint32_t)cw);
    *x = ib - BR_UNI_W - 4; if (*x < 2) *x = 2; *y = BROWSER_WERKZEUGLEISTE_HOEHE + 2 + (br_such_offen ? BR_SUCH_H + 2 : 0);
}
static void br_uni_oeffnen(void) {
    if (!br_uni_offen) { wg_textfeld_init(&br_uni_feld, br_uni_alt); br_uni_offen = 1; }
    br_uni_feld.aktiv = 1; browser_adressleiste.aktiv = 0; br_such_feld.aktiv = 0;
    wg_textfeld_alles(&br_uni_feld); wm_mark_dirty();
}
static void br_uni_schliessen(void) { br_uni_offen = 0; br_uni_feld.aktiv = 0; wm_mark_dirty(); }
static void br_edit_neu(void);
static void br_uni_einfuegen(void) {
    uint32_t cp = 0; int n = 0;
    for (const char* s = br_uni_feld.text; *s; s++) {
        int v = (*s >= '0' && *s <= '9') ? *s - '0' : (*s >= 'a' && *s <= 'f') ? *s - 'a' + 10 : (*s >= 'A' && *s <= 'F') ? *s - 'A' + 10 : -1;
        if (v < 0) { if (*s == 'U' || *s == 'u' || *s == '+') continue; n = 0; break; }
        cp = cp * 16 + (uint32_t)v; n++; if (n > 6) break;
    }
    if (n == 0 || n > 6 || cp < 0x20 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) || (cp >= 0x7F && cp < 0xA0)) { br_status("Ungueltiger Codepunkt (Hex, z. B. 20AC)."); return; }
    struct dom_node* fk = form_fokus;
    if (jsd_edit_host && jsd_aktiv() && !fk) {        /* bearbeitbarer Bereich (contenteditable) */
        char u2[8]; int l2 = utf8_schreiben(cp, u2); u2[l2] = 0;
        jsd_edit_text(u2, 1); br_edit_neu();
        int i = 0; while (br_uni_feld.text[i] && i < (int)sizeof br_uni_alt - 1) { br_uni_alt[i] = br_uni_feld.text[i]; i++; } br_uni_alt[i] = 0;
        br_uni_schliessen(); return;
    }
    if (!fk || !form_ist_textfeld(fk)) { br_status("Kein Eingabefeld ausgewaehlt."); return; }
    char u[8]; int l = utf8_schreiben(cp, u); u[l] = 0;
    int js = jsd_aktiv();
    if (js) {
        jsd_ereignis_text(fk, "compositionstart", "", 1);
        jsd_ereignis_text(fk, "compositionupdate", u, 1);
        if (jsd_ereignis_text(fk, "beforeinput", u, 1)) { jsd_ereignis_text(fk, "compositionend", "", 1); wm_mark_dirty(); return; }
    }
    if (form_text_einfuegen(fk, u) && js) { jsd_ereignis_text(fk, "input", u, 1); }
    if (js) jsd_ereignis_text(fk, "compositionend", u, 0);
    int i = 0; while (br_uni_feld.text[i] && i < (int)sizeof br_uni_alt - 1) { br_uni_alt[i] = br_uni_feld.text[i]; i++; } br_uni_alt[i] = 0;
    br_uni_schliessen();
}
static void br_uni_zeichnen(int32_t x, int32_t y, uint32_t w) {
    if (!br_uni_offen) return;
    int32_t sx, sy; br_uni_ort((int32_t)w, &sx, &sy); sx += x; sy += y;
    fb_fill_rect(sx, sy, BR_UNI_W, BR_UNI_H, WG_HINTERGRUND);
    fb_draw_hline(sx, sy, BR_UNI_W, 0x00FFFFFF); fb_draw_hline(sx, sy + BR_UNI_H - 1, BR_UNI_W, 0x00404040);
    fb_fill_rect(sx, sy, 1, BR_UNI_H, 0x00FFFFFF); fb_fill_rect(sx + BR_UNI_W - 1, sy, 1, BR_UNI_H, 0x00404040);
    wg_text(sx + 6, sy + 6, "U+", 0);
    wg_textfeld_zeichnen(&br_uni_feld, sx + 28, sy + 3, 120);
    wg_knopf(sx + BR_UNI_W - 138, sy + 3, 104, BR_UNI_H - 6, "Einfuegen", 0, 1);
    wg_knopf(sx + BR_UNI_W - 28, sy + 3, 24, BR_UNI_H - 6, "x", 0, 1);
}
static int br_uni_klick(int32_t rx, int32_t ry, int32_t cw) {
    if (!br_uni_offen) return 0;
    int32_t sx, sy; br_uni_ort(cw, &sx, &sy);
    if (rx < sx || rx >= sx + BR_UNI_W || ry < sy || ry >= sy + BR_UNI_H) { br_uni_feld.aktiv = 0; return 0; }
    if (wg_knopf_getroffen(sx + BR_UNI_W - 138, sy + 3, 104, BR_UNI_H - 6, rx, ry)) br_uni_einfuegen();
    else if (wg_knopf_getroffen(sx + BR_UNI_W - 28, sy + 3, 24, BR_UNI_H - 6, rx, ry)) br_uni_schliessen();
    else { br_uni_feld.aktiv = 1; browser_adressleiste.aktiv = 0; }
    wm_mark_dirty();
    return 1;
}
static int br_uni_taste(int p1) {
    if (!br_uni_offen || !br_uni_feld.aktiv) return 0;
    if (p1 == 0x1B) { br_uni_schliessen(); return 1; }
    if (p1 == '\n' || p1 == '\r') { br_uni_einfuegen(); return 1; }
    int ok = (p1 >= '0' && p1 <= '9') || (p1 >= 'a' && p1 <= 'f') || (p1 >= 'A' && p1 <= 'F') || p1 == 8 || p1 == 127 || (p1 >= 0x01 && p1 <= 0x1F) || p1 == 'u' || p1 == 'U' || p1 == '+';
    if (ok) wg_textfeld_taste(&br_uni_feld, (char)p1);
    wm_mark_dirty();
    return 1;
}

/* ─── Formularvalidierung beim Absenden (Nov 2026) ───
 * Vor dem Absenden prueft validierung.c alle Felder des Formulars (ausser novalidate / formnovalidate). Jedes ungueltige Feld bekommt
 * ein "invalid"-Ereignis; das erste, dessen Ereignis nicht abgebrochen wurde, wird fokussiert und zeigt eine Hinweisblase mit der Meldung.
 * Die Blase verschwindet bei Taste, Klick oder nach 6 Sekunden. Abgesendet wird nur, wenn alles gueltig ist. */
static struct dom_node* br_blase_n;
static char br_blase_text[400];
static unsigned long long br_blase_bis;
static void br_blase_tick(void) {
    if (br_blase_n && timer_get_ticks() * 10ULL > br_blase_bis) { br_blase_n = 0; wm_mark_dirty(); }
}
/* ─── Bearbeiten (contenteditable / designMode, Nov 2026): die Bearbeitung selbst laeuft in JavaScript (qjs_prelude.js) ─── */
static struct dom_node* br_edit_zieht; static struct dom_node* br_edit_zn; static int br_edit_zi = -1;
static uint64_t br_edit_t; static int br_edit_scroll;
static struct dom_node* br_edit_host_von(struct dom_node* n) {
    struct dom_node *h = 0, *start = n;
    if (n && n->typ != DOM_ELEMENT) n = n->eltern;
    for (; n; n = n->eltern) {
        if (n->typ != DOM_ELEMENT) continue;
        const char* v = dom_attribut_holen(n, "contenteditable");
        if (v && strcasecmp_k(v, "inherit")) {
            if (!strcasecmp_k(v, "false")) { if (!h) return 0; break; }
            h = n;
        }
    }
    if (!h && jsd_edit_host) for (struct dom_node* q = start; q; q = q->eltern) if (q == jsd_edit_host) { h = q; break; }
    return h;
}
static void br_edit_neu(void) { br_edit_t = timer_get_ticks(); br_edit_scroll = 1; }
#define BROWSER_MENU_E_UNDO 20
#define BROWSER_MENU_E_REDO 21
#define BROWSER_MENU_E_CUT 22
#define BROWSER_MENU_E_COPY 23
#define BROWSER_MENU_E_PASTE 24
#define BROWSER_MENU_E_ALL 25
#define BROWSER_MENU_E_BOLD 26
#define BROWSER_MENU_E_ITALIC 27
#define BROWSER_MENU_E_UNDERLINE 28
static void br_bearbeiten(int id) {
    static const char* const N[] = { "undo", "redo", "cut", "copy", "paste", "selectAll", "bold", "italic", "underline" };
    if (jsd_edit_host && jsd_aktiv()) { jsd_edit_befehl(N[id - BROWSER_MENU_E_UNDO]); br_edit_neu(); }
    else if (form_fokus) {
        int k = id == BROWSER_MENU_E_CUT ? 'x' : id == BROWSER_MENU_E_COPY ? 'c' : id == BROWSER_MENU_E_PASTE ? 'v' : id == BROWSER_MENU_E_ALL ? 'a' : 0;
        if (k) { int r = form_befehl(form_fokus, k); if (r) css_zustand_melden(); if (r == 1 && jsd_aktiv()) jsd_feld_geaendert(form_fokus); }
    } else if (browser_dokument) {
        if (id == BROWSER_MENU_E_ALL) {
            if (render_auswahl_alles(browser_dokument, &br_sel_an, &br_sel_ai, &br_sel_fn, &br_sel_fi)) {
                br_sel_wurzel = browser_dokument; br_sel_zieht = 0; render_auswahl_setzen(browser_dokument, br_sel_an, br_sel_ai, br_sel_fn, br_sel_fi);
            }
        } else if (id == BROWSER_MENU_E_COPY && br_sel_wurzel == browser_dokument) {
            static char kopie[65536]; if (render_auswahl_text(browser_dokument, kopie, (int)sizeof kopie) > 0) clipboard_text_setzen_utf8(kopie);
        }
    }
    wm_mark_dirty();
}
static void br_blase_zeichnen(int32_t x, int32_t inhalt_y) {
    if (!br_blase_n) return;
    int32_t bx = x + br_blase_n->x - browser_bildlauf_x, by = inhalt_y + br_blase_n->y + br_blase_n->h - browser_bildlauf_y + 6;
    const int cpl = 36, bw = cpl * 8 + 24;
    char zl[6][48]; int nz = 0; const char* p = br_blase_text;
    while (*p && nz < 6) {
        int k = 0, ls = -1; const char* q = p;
        while (*q && k < cpl) { if (*q == ' ') ls = k; zl[nz][k++] = *q++; }
        if (*q && ls > 0) { k = ls; q = p + ls + 1; }
        zl[nz][k] = 0; nz++; p = q; while (*p == ' ') p++;
    }
    int bh = nz * 16 + 12;
    fb_fill_rect(bx, by, bw, bh, 0x00FFFFE1);
    fb_draw_hline(bx, by, bw, 0x00000000); fb_draw_hline(bx, by + bh - 1, bw, 0x00000000);
    fb_fill_rect(bx, by, 1, bh, 0x00000000); fb_fill_rect(bx + bw - 1, by, 1, bh, 0x00000000);
    fb_fill_rect(bx + 1, by + 1, 5, bh - 2, 0x00C00000);
    for (int i = 0; i < nz; i++) wg_text(bx + 12, by + 6 + i * 16, zl[i], 0);
}
/* 1 = alles gueltig (absenden), 0 = ungueltig (Blase gezeigt oder durch ein Skript abgebrochen) */
static int br_validieren(struct dom_node* form, struct dom_node* ausl) {
    struct dom_node* liste[64];
    int n = val_formular(form, ausl, liste, 64);
    if (n <= 0) return 1;
    if (n > 64) n = 64;
    struct dom_node* erst = 0;
    for (int i = 0; i < n; i++) {
        int abgebrochen = jsd_aktiv() ? jsd_ereignis(liste[i], "invalid", 0) : 0;
        if (!abgebrochen && !erst) erst = liste[i];
    }
    if (!erst) { wm_mark_dirty(); return 0; }
    if (form_ist_steuerelement(erst)) form_fokus_setzen(erst);
    char m[300]; val_flags(erst, m, sizeof m);
    char l1[400]; zs_utf8_nach_latin1(m, l1, sizeof l1);
    int i = 0; while (l1[i] && i < (int)sizeof br_blase_text - 1) { br_blase_text[i] = l1[i]; i++; } br_blase_text[i] = 0;
    br_blase_n = erst; br_blase_bis = timer_get_ticks() * 10ULL + 6000;
    {   /* ins Bild scrollen */
        int32_t cx, cy; uint32_t cw = 500, ch = 300; if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
        int32_t ih = (int32_t)ch - BROWSER_WERKZEUGLEISTE_HOEHE - BROWSER_STATUSZEILE_HOEHE; if (ih < 40) ih = 40;
        if (erst->y < browser_bildlauf_y) browser_bildlauf_y = erst->y - 20;
        else if (erst->y + erst->h + 100 > browser_bildlauf_y + ih) browser_bildlauf_y = erst->y + erst->h + 100 - ih;
        if (browser_bildlauf_y < 0) browser_bildlauf_y = 0;
        browser_bildlauf_klemmen(cw, ih);
    }
    wm_mark_dirty();
    return 0;
}
/* Absenden-Wunsch des Nutzers (Eingabetaste im Feld oder Klick auf einen Absenden-Knopf): pruefen, "submit" melden, senden */
static void br_absenden_pruefen(struct dom_node* ausl) {
    struct dom_node* fo = form_formular_von(ausl);
    if (!fo) return;
    if (!br_validieren(fo, form_ist_absenden(ausl) ? ausl : 0)) return;
    if (!jsd_aktiv() || !jsd_ereignis(fo, "submit", 0)) browser_formular_absenden(ausl);
}

/* ─── Kalender und Zeitwahl fuer Datums-/Zeitfelder (Nov 2026) ───
 * Der Knopf rechts im Feld (type=date/month/week/time/datetime-local) oeffnet die Auswahl unter dem Feld. Der Wert wird als ISO-Text ins
 * Feld geschrieben (so wie ihn auch JavaScript und das Absenden sehen); "input" und "change" gehen an die Seite. */
#define BR_KAL_B 196
static struct dom_node* br_kal_n;
static struct dom_node* br_kal_zu_n;   /* Feld, dessen Auswahl dieser Klick gerade geschlossen hat (Knopf schaltet um) */
static char br_kal_typ[20];
static int br_kal_j, br_kal_m, br_kal_h, br_kal_min;   /* angezeigter Monat, Uhrzeit */
static int br_kal_sj, br_kal_sm, br_kal_sd;            /* gewaehlter Tag (0 = keiner) */
static int br_kal_datum(void) { return strcmp(br_kal_typ, "time") != 0; }
static int br_kal_tage(void) { return strcmp(br_kal_typ, "month") != 0 && br_kal_datum(); }
static int br_kal_zeit(void) { return !strcmp(br_kal_typ, "time") || !strcmp(br_kal_typ, "datetime-local"); }
static void br_kal_schliessen(void) { if (br_kal_n) { br_kal_n = 0; wm_mark_dirty(); } }
static void br_kal_oeffnen(struct dom_node* n) {
    const char* t = dom_attribut_holen(n, "type"); if (!t) return;
    int i = 0; while (t[i] && i < (int)sizeof br_kal_typ - 1) { br_kal_typ[i] = (t[i] >= 'A' && t[i] <= 'Z') ? (char)(t[i] + 32) : t[i]; i++; } br_kal_typ[i] = 0;
    char jetzt[40]; int y = 2026, m = 1, d = 1, hh = 12, mi = 0;
    if (val_jetzt(br_kal_typ, jetzt, sizeof jetzt) || val_jetzt("datetime-local", jetzt, sizeof jetzt)) val_zerlegen(strcmp(br_kal_typ, "time") && strcmp(br_kal_typ, "datetime-local") ? br_kal_typ : "datetime-local", jetzt, &y, &m, &d, &hh, &mi);
    br_kal_sj = br_kal_sm = br_kal_sd = 0;
    int y2 = y, m2 = m, d2 = d, h2 = hh, n2 = mi;
    if (val_zerlegen(br_kal_typ, form_wert_lesen(n), &y2, &m2, &d2, &h2, &n2)) { y = y2; m = m2; d = d2; hh = h2; mi = n2; if (br_kal_datum()) { br_kal_sj = y; br_kal_sm = m; br_kal_sd = !strcmp(br_kal_typ, "month") ? 0 : d; } }
    br_kal_j = y; br_kal_m = m; br_kal_h = hh; br_kal_min = mi; br_kal_n = n;
    form_fokus_setzen(n); wm_mark_dirty();
}
static void br_kal_wert(int y, int m, int d) {
    char v[40]; val_format(br_kal_typ, y, m, d, br_kal_h, br_kal_min, v);
    if (form_wert_schreiben(br_kal_n, v)) { if (jsd_aktiv()) { jsd_ereignis(br_kal_n, "input", 0); jsd_ereignis(br_kal_n, "change", 0); } css_zustand_melden(); }
    wm_mark_dirty();
}
/* Ort und Hoehe der Teile (Abstand von der Popup-Ecke) */
static void br_kal_geo(int* zeit_y, int* fuss_y, int* hoehe) {
    int y = br_kal_tage() ? 46 + 6 * 22 + 4 : (br_kal_datum() ? 30 + 4 * 28 + 4 : 4);
    *zeit_y = y; if (br_kal_zeit()) y += 28;
    *fuss_y = y; *hoehe = y + 28;
}
static void br_kal_ecke(int32_t cw, int32_t* px, int32_t* py) {   /* Fensterkoordinaten */
    (void)cw; *px = br_kal_n->x - browser_bildlauf_x; *py = BROWSER_WERKZEUGLEISTE_HOEHE + br_kal_n->y + br_kal_n->h - browser_bildlauf_y + 2;
}
static void br_kal_zeichnen(int32_t x, int32_t y, uint32_t w) {
    if (!br_kal_n) return;
    int32_t px, py; br_kal_ecke((int32_t)w, &px, &py); px += x; py += y;
    int zy, fy, hh; br_kal_geo(&zy, &fy, &hh);
    fb_fill_rect(px, py, BR_KAL_B, hh, WG_HINTERGRUND);
    fb_draw_hline(px, py, BR_KAL_B, 0x00FFFFFF); fb_draw_hline(px, py + hh - 1, BR_KAL_B, 0x00404040);
    fb_fill_rect(px, py, 1, hh, 0x00FFFFFF); fb_fill_rect(px + BR_KAL_B - 1, py, 1, hh, 0x00404040);
    if (br_kal_datum()) {
        wg_knopf(px + 4, py + 4, 24, 22, "<", 0, 1); wg_knopf(px + BR_KAL_B - 28, py + 4, 24, 22, ">", 0, 1);
        char kopf[48]; int n = 0;
        if (br_kal_tage() || 1) { static const char* const MN[12] = { "Januar", "Februar", "Maerz", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November", "Dezember" };
            if (strcmp(br_kal_typ, "month")) { const char* mn = tr(MN[(br_kal_m - 1 + 12) % 12]); while (*mn && n < 30) kopf[n++] = *mn++; kopf[n++] = ' '; } }
        { char d[8]; int dn = 0, j = br_kal_j; do { d[dn++] = (char)('0' + j % 10); j /= 10; } while (j); while (dn) kopf[n++] = d[--dn]; } kopf[n] = 0;
        wg_text(px + (BR_KAL_B - n * 8) / 2, py + 9, kopf, 0);
    }
    if (br_kal_tage()) {
        static const char* const WT[7] = { "Mo", "Di", "Mi", "Do", "Fr", "Sa", "So" };
        for (int i = 0; i < 7; i++) wg_text(px + 8 + i * 26 + 4, py + 30, tr(WT[i]), 1);
        int ew, tg; val_monat_info(br_kal_j, br_kal_m, &ew, &tg);
        for (int d = 1; d <= tg; d++) {
            int idx = ew + d - 1, cx = px + 6 + (idx % 7) * 26, cy = py + 46 + (idx / 7) * 22;
            int gew = (br_kal_sd == d && br_kal_sm == br_kal_m && br_kal_sj == br_kal_j);
            if (gew) fb_fill_rect(cx, cy, 25, 21, 0x0090B0E0);
            char t[4]; int tn = 0; if (d >= 10) t[tn++] = (char)('0' + d / 10); t[tn++] = (char)('0' + d % 10); t[tn] = 0;
            wg_text(cx + (25 - tn * 8) / 2, cy + 3, t, 0);
        }
    } else if (br_kal_datum()) {      /* Monate in 4 x 3 Feldern */
        static const char* const MN[12] = { "Januar", "Februar", "Maerz", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November", "Dezember" };
        for (int i = 0; i < 12; i++) {
            int cx = px + 4 + (i % 3) * 63, cy = py + 30 + (i / 3) * 28;
            wg_knopf(cx, cy, 61, 26, tr(MN[i]), br_kal_sj == br_kal_j && br_kal_sm == i + 1, 1);
        }
    }
    if (br_kal_zeit()) {
        char hs[4] = { (char)('0' + br_kal_h / 10), (char)('0' + br_kal_h % 10), 0 }, ms[4] = { (char)('0' + br_kal_min / 10), (char)('0' + br_kal_min % 10), 0 };
        wg_knopf(px + 16, py + zy + 2, 22, 22, "-", 0, 1); wg_text(px + 44, py + zy + 7, hs, 0); wg_knopf(px + 64, py + zy + 2, 22, 22, "+", 0, 1);
        wg_text(px + 94, py + zy + 7, ":", 0);
        wg_knopf(px + 106, py + zy + 2, 22, 22, "-", 0, 1); wg_text(px + 134, py + zy + 7, ms, 0); wg_knopf(px + 154, py + zy + 2, 22, 22, "+", 0, 1);
    }
    wg_knopf(px + 4, py + fy + 2, 56, 22, br_kal_datum() ? "Heute" : "Jetzt", 0, 1);
    wg_knopf(px + 64, py + fy + 2, 70, 22, "Loeschen", 0, 1);
    wg_knopf(px + 138, py + fy + 2, 54, 22, "Fertig", 0, 1);
}
/* 1 = Klick gehoerte zum Popup (oder schloss es) */
static int br_kal_klick(int32_t rx, int32_t ry, int32_t cw) {
    if (!br_kal_n) { br_kal_zu_n = 0; return 0; }
    int32_t px, py; br_kal_ecke(cw, &px, &py);
    int zy, fy, hh; br_kal_geo(&zy, &fy, &hh);
    if (rx < px || rx >= px + BR_KAL_B || ry < py || ry >= py + hh) {
        /* Klick auf den Auswahlknopf des Felds selbst schaltet um: das erledigt der Aufrufer (Feldklick), hier nur schliessen */
        br_kal_zu_n = br_kal_n; br_kal_schliessen(); return 0;
    }
    int lx = rx - px, ly = ry - py;
    if (br_kal_datum() && ly >= 4 && ly < 26) {
        int dm = 0;
        if (lx < 30) dm = -1; else if (lx >= BR_KAL_B - 30) dm = 1;
        if (dm) {
            if (!strcmp(br_kal_typ, "month")) br_kal_j += dm;
            else { br_kal_m += dm; if (br_kal_m < 1) { br_kal_m = 12; br_kal_j--; } if (br_kal_m > 12) { br_kal_m = 1; br_kal_j++; } }
            if (br_kal_j < 1) br_kal_j = 1;
        }
    } else if (br_kal_tage() && ly >= 46 && ly < 46 + 6 * 22 && lx >= 6 && lx < 6 + 7 * 26) {
        int ew, tg; val_monat_info(br_kal_j, br_kal_m, &ew, &tg);
        int col = (lx - 6) / 26, row = (ly - 46) / 22, d = row * 7 + col - ew + 1;
        if (d >= 1 && d <= tg) { br_kal_sj = br_kal_j; br_kal_sm = br_kal_m; br_kal_sd = d; br_kal_wert(br_kal_j, br_kal_m, d); if (!br_kal_zeit()) br_kal_schliessen(); }
    } else if (br_kal_datum() && !br_kal_tage() && ly >= 30 && ly < 30 + 4 * 28) {
        int col = (lx - 4) / 63, row = (ly - 30) / 28, i = row * 3 + col;
        if (col >= 0 && col < 3 && i >= 0 && i < 12) { br_kal_sj = br_kal_j; br_kal_sm = i + 1; br_kal_wert(br_kal_j, i + 1, 1); br_kal_schliessen(); }
    } else if (br_kal_zeit() && ly >= zy && ly < zy + 28) {
        int ch = 0;
        if (lx >= 16 && lx < 38) { br_kal_h = (br_kal_h + 23) % 24; ch = 1; } else if (lx >= 64 && lx < 86) { br_kal_h = (br_kal_h + 1) % 24; ch = 1; }
        else if (lx >= 106 && lx < 128) { br_kal_min = (br_kal_min + 59) % 60; ch = 1; } else if (lx >= 154 && lx < 176) { br_kal_min = (br_kal_min + 1) % 60; ch = 1; }
        if (ch) { if (!strcmp(br_kal_typ, "time")) br_kal_wert(1970, 1, 1); else if (br_kal_sd) br_kal_wert(br_kal_sj, br_kal_sm, br_kal_sd); }
    } else if (ly >= fy + 2 && ly < fy + 24) {
        if (lx >= 4 && lx < 60) {              /* Heute / Jetzt */
            char j[40]; int y = br_kal_j, m = br_kal_m, d = 1, hh = br_kal_h, mi = br_kal_min;
            if (val_jetzt("datetime-local", j, sizeof j) && val_zerlegen("datetime-local", j, &y, &m, &d, &hh, &mi)) {
                br_kal_j = y; br_kal_m = m; if (br_kal_zeit()) { br_kal_h = hh; br_kal_min = mi; }
                br_kal_sj = y; br_kal_sm = m; br_kal_sd = d; br_kal_wert(y, m, d);
            }
        } else if (lx >= 64 && lx < 134) { if (form_wert_schreiben(br_kal_n, "")) { br_kal_sd = br_kal_sj = br_kal_sm = 0; if (jsd_aktiv()) { jsd_ereignis(br_kal_n, "input", 0); jsd_ereignis(br_kal_n, "change", 0); } css_zustand_melden(); } }
        else if (lx >= 138) br_kal_schliessen();
    }
    wm_mark_dirty();
    return 1;
}

/* ─── Drucken / Als PDF speichern (Menue Datei, Strg+P) ───
 * Die Seite wird so gedruckt, wie sie im Fenster steht (Breite des Fensters, aktueller Zoom), in A4-hohe Stuecke geteilt.
 * Nicht wie in Chromium: kein eigenes Layout fuer Papier (@media print, Seitenraender per @page, Umbruch-Regeln
 * break-before/after) und keine Druckvorschau; Text kann mitten in einer Zeile auf die naechste Seite umbrechen. */
struct br_druck { struct dom_node* d; int32_t gesamt; };
static int br_druck_seite(void* c, int nr, uint32_t* px, int w, int h) {
    struct br_druck* d = (struct br_druck*)c;
    int32_t y0 = (int32_t)nr * h;
    if (y0 >= d->gesamt) return 0;
    render_in_puffer(d->d, px, 0, y0, w, h);
    render_ungueltig();
    int32_t rest = d->gesamt - y0;
    return rest < h ? (int)rest : h;
}
static int br_druck_vorbereiten(struct br_druck* d, int* w, int* h, int* seiten) {
    if (!browser_dokument || browser_aufbau_laeuft) { br_status("Es ist keine fertig geladene Seite da, die gedruckt werden koennte."); return 0; }
    int32_t cx, cy; uint32_t cw = 500, ch = 300; if (browser_win_id >= 0) wm_get_client_rect(browser_win_id, &cx, &cy, &cw, &ch);
    *w = browser_inhalt_breite(cw); if (*w < 100) *w = 100;
    *h = (int)((int64_t)*w * 786 / 539);                              /* A4 ohne Rand (539 x 786 pt) */
    d->d = browser_dokument; d->gesamt = browser_dokument_hoehe > 0 ? browser_dokument_hoehe : *h;
    *seiten = (int)((d->gesamt + *h - 1) / *h);
    if (*seiten > PDF_BILD_MAX_SEITEN) { *seiten = PDF_BILD_MAX_SEITEN; d->gesamt = (int32_t)*seiten * *h; }
    return 1;
}
/* Der Druckdialog laeuft ohne Warten: das Dokument kann sich in der Zwischenzeit aendern, daher prueft er vor jedem Zugriff gueltig() */
static int br_job_gueltig(void* c) { struct br_druck* d = (struct br_druck*)c; return browser_dokument && browser_dokument == d->d && !browser_aufbau_laeuft; }
static void br_job_frei(void* c) { if (c) kfree(c); render_ungueltig(); }
static void br_drucken(void) {
    struct br_druck d; int w, h, seiten;
    if (!br_druck_vorbereiten(&d, &w, &h, &seiten)) return;
    struct br_druck* p = (struct br_druck*)kmalloc(sizeof *p);
    if (!p) { br_status("Zu wenig Arbeitsspeicher fuer den Druckauftrag."); return; }
    *p = d;
    struct druck_job j; memset(&j, 0, sizeof j);
    memcpy(j.titel, "Webseite", 9);
    j.seiten = seiten; j.w = w; j.h = h; j.fn = br_druck_seite; j.ctx = p; j.gueltig = br_job_gueltig; j.frei = br_job_frei;
    druckdialog_oeffnen(&j);
}
static void br_pdf_cb(int bestaetigt, const char* pfad) {
    if (!bestaetigt || !pfad || !pfad[0]) return;
    struct br_druck d; int w, h, seiten;
    if (!br_druck_vorbereiten(&d, &w, &h, &seiten)) return;
    uint8_t* pdf; uint32_t n;
    int r = druck_pdf_erzeugen(seiten, w, h, br_druck_seite, &d, &pdf, &n);
    render_ungueltig();
    if (r != 0) { br_status("Zu wenig Arbeitsspeicher fuer die PDF-Datei."); return; }
    vfs_delete(pfad);
    int fd = (vfs_create(pfad) == 0) ? vfs_open(pfad) : -1;
    if (fd < 0) { kfree(pdf); br_status("Die PDF-Datei konnte nicht angelegt werden."); return; }
    int ok = vfs_write(fd, pdf, n) == (int)n; vfs_close(fd); kfree(pdf);
    if (!ok) { br_status("Die PDF-Datei konnte nicht vollstaendig geschrieben werden (Datentraeger voll?)."); return; }
    char t[200]; int k = 0; const char* a = tr("Als PDF gespeichert: "); while (*a && k < 60) t[k++] = *a++;
    for (int i = 0; pfad[i] && k < (int)sizeof t - 1; i++) t[k++] = pfad[i]; t[k] = 0;
    br_status(t);
}
static void br_pdf_dialog(void) {
    if (!browser_dokument) { br_status("Es ist keine fertig geladene Seite da, die gedruckt werden koennte."); return; }
    static char vorschlag[48];
    browser_name_vorschlag(vorschlag, ".pdf");
    dialog_datei_speichern(0, vorschlag, br_pdf_cb);
}

static int32_t br_zoom_anzeige_x(int32_t cw) {   /* -1 = keine Anzeige (100 %) */
    if (css_zoom_prozent() == 100) return -1;
    int32_t rechts = cw - 4;
    if (browser_details_text()[0]) rechts = cw - 100;
    if (dl_aktiv()) rechts = cw - 200;
    return rechts - 52;
}
/* Breite der Knoepfe "Neu laden"/"Favorit": reicht auch fuer die englischen Texte ("Reload", "Favorite") */
#define BR_B_NEULADEN 80
#define BR_B_FAVORIT  72

static void browser_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    if (browser_seite_laeuft || browser_bg_laeuft || browser_seite_wartet || dl_aktiv() || browser_aufbau_laeuft)
        wg_zeiger_bereich((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, CURSOR_ARBEIT);   /* Laden: Pfeil mit Sanduhr; Textfelder der Leiste melden sich danach */

    /* ─── Werkzeugleiste ─── */
    fb_fill_rect(x, y, w, BROWSER_WERKZEUGLEISTE_HOEHE, WG_HINTERGRUND);
    int32_t bx = (int32_t)x + 4;
    int32_t by = (int32_t)y + 3;
    int32_t knopf_h = BROWSER_LEISTE_H - 6;

    wg_knopf(bx, by, 24, knopf_h, "<", 0, browser_verlauf_anzahl > 0);
    bx += 24 + 2;
    wg_knopf(bx, by, 24, knopf_h, ">", 0, browser_vorwaerts_anzahl > 0);
    bx += 24 + 2;
    wg_knopf(bx, by, BR_B_NEULADEN, knopf_h, "Neu laden", 0, browser_pfad[0] != 0);
    bx += BR_B_NEULADEN + 2;
    wg_knopf(bx, by, BR_B_FAVORIT, knopf_h, "Favorit", 0, browser_pfad[0] != 0);
    bx += BR_B_FAVORIT + 6;

    int32_t los_x = (int32_t)x + (int32_t)w - BROWSER_LOS_BREITE - 4;
    int32_t adresse_breite = los_x - 2 - bx;
    if (adresse_breite < 40) adresse_breite = 40;
    wg_textfeld_zeichnen(&browser_adressleiste, bx, by, (uint32_t)adresse_breite);
    wg_knopf(los_x, by, BROWSER_LOS_BREITE, knopf_h, "Los", 0, 1);
    br_tab_zeichnen((int32_t)x, (int32_t)y + BROWSER_LEISTE_H, (int32_t)w);

    /* ─── Inhalt ─── */
    int32_t inhalt_y = (int32_t)y + BROWSER_WERKZEUGLEISTE_HOEHE;
    int32_t inhalt_hoehe = (int32_t)h - BROWSER_WERKZEUGLEISTE_HOEHE - BROWSER_STATUSZEILE_HOEHE;
    if (inhalt_hoehe < 0) inhalt_hoehe = 0;
    fb_fill_rect(x, inhalt_y, w, inhalt_hoehe, 0x00FFFFFF);   /* Weisser Seiteninhalt-Hintergrund, siehe style.c */
    if (browser_aufbau_laeuft) { browser_aufbau_zeichnen((int32_t)x, inhalt_y, (int32_t)w, inhalt_hoehe, (int32_t)(y + h)); return; }

    int32_t inhalt_breite = browser_inhalt_breite(w);
    int32_t hl = browser_dokument ? browser_hleiste(inhalt_breite) : 0;
    inhalt_hoehe -= hl; if (inhalt_hoehe < 0) inhalt_hoehe = 0;
    { int32_t mx = browser_max_bildlauf_x(inhalt_breite); if (browser_bildlauf_x > mx) browser_bildlauf_x = mx; }

    if (browser_status_zeile[0]) {
        /* Satz auf Fensterbreite umbrechen, darunter die Adresse */
        int32_t spalten = (inhalt_breite - 16) / FONT_WIDTH; if (spalten < 8) spalten = 8;
        int32_t zy = inhalt_y + 8;
        const char* t = tr(browser_status_zeile);   /* ganzer Satz vor dem Umbruch uebersetzt */
        while (*t) {
            int n = 0, letzte = -1;
            while (t[n] && n < spalten) { if (t[n] == ' ') letzte = n; n++; }
            if (t[n] && letzte > 0) n = letzte;
            char zeile[200]; int k = 0;
            for (; k < n && k < (int)sizeof(zeile) - 1; k++) zeile[k] = t[k];
            zeile[k] = 0;
            wg_text(x + 8, zy, zeile, 1); zy += 16;
            t += n; while (*t == ' ') t++;
        }
        if (browser_fehler_adresse[0]) {
            zy += 8;
            const char* a = browser_fehler_adresse; int la = (int)strlen(a);
            while (la > 0) {
                int n = la < spalten ? la : spalten;
                char zeile[200]; int k = 0;
                for (; k < n && k < (int)sizeof(zeile) - 1; k++) zeile[k] = a[k];
                zeile[k] = 0;
                wg_text(x + 8, zy, zeile, 1); zy += 16;
                a += n; la -= n;
                if (zy > inhalt_y + inhalt_hoehe - 16) break;
            }
        }
    } else if (browser_dokument) {
        br_inh_x = (int)x; br_inh_y = inhalt_y; br_inh_b = inhalt_breite; br_inh_h = inhalt_hoehe; br_inh_ok = 1;
        render_baum(browser_dokument, (int32_t)x, inhalt_y, browser_bildlauf_x, browser_bildlauf_y,
                   inhalt_breite, inhalt_hoehe);
    } else {
        wg_text(x + 8, inhalt_y + 8, "Datei > Oeffnen..., um eine Seite zu laden (Datei, http:// oder https://).", 1);
    }

    /* Schreibmarke im bearbeitbaren Bereich (blinkt; bleibt sichtbar, solange getippt wird) */
    if (jsd_edit_host && jsd_edit_knoten && browser_dokument) {
        int32_t cx, cy, ch;
        if (render_caret_ort(jsd_edit_knoten, jsd_edit_byte, &cx, &cy, &ch)) {
            if (br_edit_scroll) {
                br_edit_scroll = 0;
                int32_t ny = browser_bildlauf_y;
                if (cy < ny) ny = cy - 8; else if (cy + ch > ny + inhalt_hoehe) ny = cy + ch - inhalt_hoehe + 8;
                int32_t mb = browser_max_bildlauf(inhalt_hoehe); if (ny > mb) ny = mb; if (ny < 0) ny = 0;
                if (ny != browser_bildlauf_y) { browser_bildlauf_y = ny; wm_mark_dirty(); }
            }
            int an = ((timer_get_ticks() - br_edit_t) * 10 / 530) % 2 == 0;
            int32_t sx = (int32_t)x + cx - browser_bildlauf_x, sy = inhalt_y + cy - browser_bildlauf_y;
            if (an && !jsd_edit_sel && sx >= (int32_t)x && sx < (int32_t)x + inhalt_breite && sy >= inhalt_y && sy + ch <= inhalt_y + inhalt_hoehe) fb_fill_rect(sx, sy, 2, ch, 0x00000000);
        }
    }

    /* Bildlauf-Leiste rechts */
    int32_t leiste_x = (int32_t)x + inhalt_breite;
    fb_fill_rect(leiste_x, inhalt_y, BROWSER_SCROLLLEISTE_BREITE, inhalt_hoehe, WG_HINTERGRUND);
    wg_knopf(leiste_x, inhalt_y, BROWSER_SCROLLLEISTE_BREITE, BROWSER_PFEIL_HOEHE, "^", 0, 1);
    wg_knopf(leiste_x, inhalt_y + inhalt_hoehe - BROWSER_PFEIL_HOEHE,
             BROWSER_SCROLLLEISTE_BREITE, BROWSER_PFEIL_HOEHE, "v", 0, 1);

    /* Einfacher Anzeiger, wo im Dokument man sich befindet (kein
     * ziehbarer Schieberegler in dieser Fassung). */
    int32_t max_bildlauf = browser_max_bildlauf(inhalt_hoehe);
    if (max_bildlauf > 0) {
        int32_t leiste_frei = inhalt_hoehe - 2 * BROWSER_PFEIL_HOEHE;
        if (leiste_frei > 4) {
            int32_t pos = inhalt_y + BROWSER_PFEIL_HOEHE +
                         (browser_bildlauf_y * (leiste_frei - 4)) / max_bildlauf;
            fb_fill_rect(leiste_x + 2, pos, BROWSER_SCROLLLEISTE_BREITE - 4, 4, 0x00808080);
        }
    }

    /* Waagerechte Leiste unten */
    if (hl) {
        int32_t ly = inhalt_y + inhalt_hoehe;
        fb_fill_rect((int32_t)x, ly, (uint32_t)inhalt_breite, hl, WG_HINTERGRUND);
        wg_knopf((int32_t)x, ly, BROWSER_PFEIL_HOEHE, hl, "<", 0, 1);
        wg_knopf((int32_t)x + inhalt_breite - BROWSER_PFEIL_HOEHE, ly, BROWSER_PFEIL_HOEHE, hl, ">", 0, 1);
        fb_fill_rect(leiste_x, ly, BROWSER_SCROLLLEISTE_BREITE, hl, WG_HINTERGRUND);
        int32_t mx = browser_max_bildlauf_x(inhalt_breite);
        int32_t frei = inhalt_breite - 2 * BROWSER_PFEIL_HOEHE;
        if (mx > 0 && frei > 8) {
            int32_t gesamt = layout_breite();
            int32_t dw = (int32_t)((int64_t)frei * inhalt_breite / gesamt); if (dw < 8) dw = 8;
            int32_t dx = (int32_t)x + BROWSER_PFEIL_HOEHE + (int32_t)((int64_t)(frei - dw) * browser_bildlauf_x / mx);
            fb_fill_rect(dx, ly + 3, (uint32_t)dw, hl - 6, 0x00808080);
        }
    }

    /* ─── Statuszeile ─── */
    int32_t status_y = (int32_t)y + (int32_t)h - BROWSER_STATUSZEILE_HOEHE;
    /* Skriptmeldungen (console.log, Fehler): nur auf Wunsch sichtbar ("Details >>"), Fehler zeigt die Statuszeile an */
    if (browser_js_details && browser_details_text()[0]) {
        const char* m = browser_details_text(); int zeilen = 0;
        int cpl = ((int)w - 8) / FONT_WIDTH; if (cpl < 20) cpl = 20; if (cpl > 190) cpl = 190;
        /* Zeilen umbrechen (lange Adressen), damit nichts abgeschnitten wird */
        for (const char* q = m; *q; ) { int k = 0; while (*q && *q != '\n' && k < cpl) { q++; k++; } if (*q == '\n') q++; zeilen++; }
        int zeig = 14; if (zeig > zeilen) zeig = zeilen;
        int32_t ph = zeig * 16 + 8; int32_t py = status_y - ph;
        fb_fill_rect(x, py, w, ph, 0x00FFFFFF); fb_draw_hline(x, py, w, 0x00808080);
        int skip = zeilen - zeig; const char* p = m;
        while (skip > 0 && *p) { int k = 0; while (*p && *p != '\n' && k < cpl) { p++; k++; } if (*p == '\n') p++; skip--; }
        int32_t ty = py + 4;
        for (int z = 0; z < zeig && *p; z++) {
            char zl[192]; int k = 0; while (*p && *p != '\n' && k < cpl) zl[k++] = *p++; zl[k] = 0; if (*p == '\n') p++;
            wg_text(x + 4, ty, zl, 1); ty += 16;
        }
    }
    br_such_zeichnen((int32_t)x, (int32_t)y, w);
    br_uni_zeichnen((int32_t)x, (int32_t)y, w);
    br_blase_zeichnen((int32_t)x, inhalt_y);
    br_kal_zeichnen((int32_t)x, (int32_t)y, w);
    fb_fill_rect(x, status_y, w, BROWSER_STATUSZEILE_HOEHE, WG_HINTERGRUND);
    fb_draw_hline(x, status_y, w, 0x00808080);
    if (browser_details_text()[0]) wg_knopf(x + (int32_t)w - 98, status_y, 96, BROWSER_STATUSZEILE_HOEHE, browser_js_details ? "<< Details" : "Details >>", 0, 1);
    if (dl_aktiv()) wg_text(x + (int32_t)w - 196, status_y + 2, "Abbrechen", 1);
    {   /* Zoom ungleich 100 %: Anzeige; Klick stellt 100 % ein */
        int32_t zx = br_zoom_anzeige_x((int32_t)w);
        if (zx >= 0) {
            char zt[8]; int n = 0, v = css_zoom_prozent(); char d[4]; int dn = 0; do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v);
            while (dn) zt[n++] = d[--dn]; zt[n++] = ' '; zt[n++] = '%'; zt[n] = 0;
            fb_fill_rect(x + zx - 4, status_y + 1, 56, BROWSER_STATUSZEILE_HOEHE - 1, WG_HINTERGRUND);
            wg_text(x + zx, status_y + 2, zt, 0);
        }
    }
    if (browser_hover_url[0]) {
        wg_text(x + 4, status_y + 2, browser_hover_url, 1);
    } else if (dl_text()[0]) {
        char dz[200]; const char* dt = dl_text(); int32_t frei = (int32_t)w - 8 - (dl_aktiv() ? 200 : 100); int mx = frei / FONT_WIDTH; if (mx < 8) mx = 8; if (mx > (int)sizeof dz - 1) mx = (int)sizeof dz - 1;
        int dn = 0; while (dt[dn] && dn < mx) { dz[dn] = dt[dn]; dn++; }
        if (dt[dn] && dn >= 3) { dz[dn - 1] = '.'; dz[dn - 2] = '.'; dz[dn - 3] = '.'; }
        dz[dn] = 0;
        wg_text(x + 4, status_y + 2, dz, 1);
    } else if (browser_video_meldung[0]) {
        wg_text(x + 4, status_y + 2, browser_video_meldung, 1);
    } else if (browser_lade_info[0]) {
        wg_text(x + 4, status_y + 2, browser_lade_info, 1);
    } else if (browser_status_zeile[0]) {
        wg_text(x + 4, status_y + 2, "Seite nicht geladen", 1);
    } else if (browser_hinweis[0]) {
        wg_text(x + 4, status_y + 2, browser_hinweis, 1);
    } else if (browser_bild_info[0]) {
        wg_text(x + 4, status_y + 2, browser_bild_info, 1);
    } else {
        if (browser_dokument && jsd_aktiv() && jsd_fehler_anzahl() > 0) wg_text(x + 4, status_y + 2, "Fertig (Skriptfehler auf dieser Seite)", 1);
        else if (browser_dokument && wb_aktiv() && wb_anzahl() > 0) {
            static char wbz[80]; unsigned v = wb_anzahl(); char d[12]; int dn = 0, k = 0;
            const char* t1 = "Fertig - Werbeblocker: "; while (*t1) wbz[k++] = *t1++;
            do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v);
            while (dn) wbz[k++] = d[--dn];
            const char* t2 = " blockiert"; while (*t2) wbz[k++] = *t2++;
            wbz[k] = 0; wg_text(x + 4, status_y + 2, wbz, 1);
        }
        else wg_text(x + 4, status_y + 2, browser_dokument ? "Fertig" : "Bereit", 1);
    }
}

/* Formular absenden: GET haengt die Daten an die Adresse, POST schickt sie als Anfragekoerper. */
static void browser_formular_absenden(struct dom_node* ausloeser) {
    struct dom_node* f = form_formular_von(ausloeser);
    if (!f) return;
    static char daten[BROWSER_POST_MAX];
    int dl = form_daten_sammeln(f, form_ist_absenden(ausloeser) ? ausloeser : 0, daten, sizeof daten);
    const char* act = dom_attribut_holen(f, "action");
    const char* meth = dom_attribut_holen(f, "method");
    static char ziel[BROWSER_URL_MAX];
    /* Formular im Inhalt eines <iframe>: Adressen gelten relativ zum Frame, das Ergebnis erscheint im Frame (ausser target=_top/_parent) */
    struct dom_node* fhost = br_frame_host_von(f); const char* fbasis = fhost ? dom_attribut_holen(fhost, "data-w95frame") : 0;
    const char* ftg = dom_attribut_holen(f, "target"); int fziel = br_ziel_wahl(f, ftg, &fhost);
    if (fziel == 0 && fhost) { const char* b2 = dom_attribut_holen(fhost, "data-w95frame"); (void)b2; }
    const char* basis = (fbasis && fbasis[0]) ? fbasis : browser_pfad;
    if (act && act[0] && act[0] != '#') browser_url_aufloesen(basis, act, ziel, sizeof ziel);
    else { int i = 0; while (basis[i] && i < BROWSER_URL_MAX - 1) { ziel[i] = basis[i]; i++; } ziel[i] = 0; }
    if (!browser_ist_netzwerk(ziel)) {
        int i = 0; const char* t = "Formulare werden nur an http:// und https:// gesendet.";
        while (t[i] && i < (int)sizeof(browser_hinweis) - 1) { browser_hinweis[i] = t[i]; i++; } browser_hinweis[i] = 0;
        return;
    }
    if (fziel) {   /* Formular in neuen/benannten Tab: nur GET (POST braucht eine Seite mit eigenem Zustand) */
        if (meth && browser_cmp_ohne_gross(meth, "post") == 0) fziel = 0;
        else { int zl = 0; while (ziel[zl] && ziel[zl] != '#' && ziel[zl] != '?') zl++;
               if (zl + 1 + dl < BROWSER_URL_MAX) { ziel[zl] = 0; if (dl > 0) { ziel[zl++] = '?'; memcpy(ziel + zl, daten, (size_t)dl + 1); } }
               if (fziel == 1) browser_tab_mit_adresse(ziel); else browser_tab_benannt(ftg, ziel);
               return; }
    }
    if (meth && browser_cmp_ohne_gross(meth, "post") == 0) {
        if (fhost) { browser_frame_navigieren(fhost, ziel, daten, dl); return; }
        nz_text(browser_post_referer, sizeof browser_post_referer, basis, 0);
        browser_seite_anfordern(ziel, BROWSER_NAV_NEU);
        memcpy(browser_post_body, daten, (size_t)dl + 1);
        browser_post_len = dl;
        browser_post_aktiv = 1;
        return;
    }
    int zl = 0;
    while (ziel[zl] && ziel[zl] != '#' && ziel[zl] != '?') zl++;
    if (zl + 1 + dl >= BROWSER_URL_MAX) return;
    ziel[zl] = 0;
    if (dl > 0) { ziel[zl++] = '?'; memcpy(ziel + zl, daten, (size_t)dl + 1); }
    if (fhost) { browser_frame_navigieren(fhost, ziel, 0, 0); return; }
    browser_seite_oeffnen(ziel, BROWSER_NAV_NEU);
}

static void browser_pfad_eingegeben(const char* text) {
    if (!text || !text[0]) return;
    browser_seite_oeffnen(text, BROWSER_NAV_NEU);
}
static void browser_player_eingegeben(const char* text) {
    if (!text || !text[0]) return;
    static char ziel[BROWSER_URL_MAX]; int n = 0; const char* pre = "player:";
    if (browser_ist_player(text)) pre = "";
    while (*pre) ziel[n++] = *pre++;
    for (int i = 0; text[i] && n < BROWSER_URL_MAX - 1; i++) ziel[n++] = text[i];
    ziel[n] = 0;
    browser_seite_oeffnen(ziel, BROWSER_NAV_NEU);
}

static int br_ist_vorfahr(struct dom_node* a, struct dom_node* n) { for (; n; n = n->eltern) if (n == a) return 1; return 0; }
static void browser_js_maus(struct dom_node* neu) {
    struct dom_node* alt = br_js_hover;
    if (neu == alt) return;
    br_js_hover = neu;
    if (alt) jsd_ereignis(alt, "mouseout", 0);
    if (neu) jsd_ereignis(neu, "mouseover", 0);
    for (struct dom_node* a = alt; a && !br_ist_vorfahr(a, neu); a = a->eltern)
        if (a->typ == DOM_ELEMENT) jsd_ereignis(a, "mouseleave", 0);
    struct dom_node* kette[32]; int n = 0;
    for (struct dom_node* a = neu; a && !br_ist_vorfahr(a, alt) && n < 32; a = a->eltern) if (a->typ == DOM_ELEMENT) kette[n++] = a;
    for (int i = n - 1; i >= 0; i--) jsd_ereignis(kette[i], "mouseenter", 0);
}

int browser_ist_fenster(int id) { return id >= 0 && id == browser_win_id; }

/* SMIL-Ereignisse (begin="id.click", "mouseover" ...): das <svg> unter dem Dokumentpunkt suchen und das Ereignis in dessen Koordinaten melden.
 * Verschachtelte Bildlaufbereiche werden nicht umgerechnet. 1 = eine Animation wurde ausgeloest (neu zeichnen). */
static int browser_svg_ereignis(const char* ev, int dx, int dy, int innen) {
    if (!browser_dokument || !svg_ereignisse_da()) return 0;
    struct dom_node* sv = innen ? jsd_element_an(browser_dokument, dx, dy) : 0;
    while (sv && !(sv->typ == DOM_ELEMENT && !strcmp(sv->tag, "svg"))) sv = sv->eltern;
    int r = 0;
    if (!ev) return svg_zeiger(sv, sv ? dx - (sv->x + sv->cox) : 0, sv ? dy - (sv->y + sv->coy) : 0);
    if (sv) {
        int px = dx - (sv->x + sv->cox), py = dy - (sv->y + sv->coy);
        r |= svg_ereignis(sv, "mousedown", px, py);
        r |= svg_ereignis(sv, "mouseup", px, py);
        r |= svg_ereignis(sv, ev, px, py);
    }
    return r;
}

static void browser_event_innen(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        browser_dokument_freigeben();
        br_tab_alle_freigeben();
        wm_destroy_window(id);
        browser_win_id = -1;
        return;
    }

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox;
    int32_t ry = p2 - oy;

    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    int32_t bx = 4;
    int32_t by = 3;
    int32_t knopf_h = BROWSER_LEISTE_H - 6;
    int32_t los_x = (int32_t)cw - BROWSER_LOS_BREITE - 4;
    int32_t adresse_x = 4 + 24 + 2 + 24 + 2 + BR_B_NEULADEN + 2 + BR_B_FAVORIT + 6;
    int32_t adresse_breite = los_x - 2 - adresse_x;
    if (adresse_breite < 40) adresse_breite = 40;

    int32_t inhalt_y = BROWSER_WERKZEUGLEISTE_HOEHE;
    int32_t inhalt_hoehe = (int32_t)ch - BROWSER_WERKZEUGLEISTE_HOEHE - BROWSER_STATUSZEILE_HOEHE;
    if (inhalt_hoehe < 0) inhalt_hoehe = 0;
    int32_t inhalt_hoehe_voll = inhalt_hoehe;
    int32_t ib0 = browser_inhalt_breite(cw);
    int32_t hl = browser_dokument ? browser_hleiste(ib0) : 0;
    inhalt_hoehe -= hl; if (inhalt_hoehe < 0) inhalt_hoehe = 0;

    if (type == WM_EVENT_SEITE) {                 /* Maus-Seitentasten: Zurueck / Vor */
        if (p1 < 0) browser_zurueck(); else browser_nav_vorwaerts();
        wm_mark_dirty();
        return;
    }

    if (type == WM_EVENT_SCROLL && keyboard_ctrl_gehalten()) {   /* Strg+Mausrad: Zoom wie in Chromium */
        br_zoom_schritt(p1 < 0 ? 1 : -1);
        return;
    }
    if (type == WM_EVENT_SCROLL) {
        /* Eigener Bildlaufbereich unter dem Zeiger? Er bekommt das Rad zuerst, solange er in der Richtung scrollen kann. */
        if (browser_dokument) {
            int32_t msx, msy; mouse_position_lesen(&msx, &msy);
            int32_t wx = msx - ox, wy = msy - oy;
            if (wx >= 0 && wx < ib0 && wy >= inhalt_y && wy < inhalt_y + inhalt_hoehe) {
                int d = p1 * 3 * BROWSER_SCROLL_SCHRITT;
                int px = wx + browser_bildlauf_x, py = (wy - inhalt_y) + browser_bildlauf_y;
                int waag = keyboard_shift_gehalten();
                if (render_scroll_rad(browser_dokument, px, py, waag ? d : 0, waag ? 0 : d)) { wm_mark_dirty(); return; }
            }
        }
        /* Mausrad: eine Raste = 3 Pfeilklicks. Mit Umschalttaste (oder wenn nur waagerecht gescrollt werden kann) seitwaerts. */
        int32_t max_b = browser_max_bildlauf(inhalt_hoehe);
        int32_t max_x = browser_max_bildlauf_x(ib0);
        if ((keyboard_shift_gehalten() || max_b == 0) && max_x > 0) {
            browser_bildlauf_x += p1 * 3 * BROWSER_SCROLL_SCHRITT;
            if (browser_bildlauf_x < 0) browser_bildlauf_x = 0;
            if (browser_bildlauf_x > max_x) browser_bildlauf_x = max_x;
            return;
        }
        browser_bildlauf_y += p1 * 3 * BROWSER_SCROLL_SCHRITT;
        if (browser_bildlauf_y < 0) browser_bildlauf_y = 0;
        if (browser_bildlauf_y > max_b) browser_bildlauf_y = max_b;
        return;
    }

    if (type == WM_EVENT_KEY) jsd_mod = (keyboard_ctrl_gehalten() ? 1 : 0) | (keyboard_shift_gehalten() ? 2 : 0);
    if ((type == WM_EVENT_KEY || type == WM_EVENT_CLICK) && br_blase_n) { br_blase_n = 0; wm_mark_dirty(); }
    if (type == WM_EVENT_KEY && keyboard_ctrl_gehalten()) {   /* Strg+F Suchen, Strg+P Drucken, Strg+Plus/Minus/0 Zoom (alle auch im Menue) */
        if ((p1 == 'u' || p1 == 'U' || p1 == 0x15) && keyboard_shift_gehalten()) { br_uni_oeffnen(); return; }
        if (p1 == 'f' || p1 == 'F' || p1 == 0x06) { br_such_oeffnen(); return; }
        if (p1 == 'p' || p1 == 'P' || p1 == 0x10) { br_drucken(); return; }
        if (p1 == '+' || p1 == '=') { br_zoom_schritt(1); return; }
        if (p1 == '-' || p1 == '_') { br_zoom_schritt(-1); return; }
        if (p1 == '0') { br_zoom_setzen(100); return; }
    }
    if (type == WM_EVENT_KEY && br_such_taste(p1)) return;
    if (type == WM_EVENT_KEY && br_uni_taste(p1)) return;
    if (type == WM_EVENT_KEY && br_kal_n && p1 == 0x1B) { br_kal_schliessen(); return; }

    if (type == WM_EVENT_KEY && ((p1 >= 0x1C && p1 <= 0x1F) || ((p1 == 0x01 || p1 == 0x02) && !keyboard_ctrl_gehalten())) && !browser_adressleiste.aktiv && !form_fokus && !jsd_edit_host) {
        /* Pfeiltasten, Pos1, Ende: scrollen den Bildlaufbereich unter dem Zeiger, sonst die Seite (in Eingabefeldern gehen sie an das Feld) */
        if (!browser_dokument) return;
        int dx = 0, dy = 0;
        if (p1 == 0x1C) dy = -40; else if (p1 == 0x1D) dy = 40; else if (p1 == 0x1E) dx = -40; else if (p1 == 0x1F) dx = 40;
        else if (p1 == 0x01) dy = -1000000; else dy = 1000000;
        int32_t msx, msy; mouse_position_lesen(&msx, &msy);
        int32_t wx = msx - ox, wy = msy - oy;
        if (wx >= 0 && wx < ib0 && wy >= inhalt_y && wy < inhalt_y + inhalt_hoehe &&
            render_scroll_rad(browser_dokument, wx + browser_bildlauf_x, (wy - inhalt_y) + browser_bildlauf_y, dx, dy)) { wm_mark_dirty(); return; }
        int32_t mb = browser_max_bildlauf(inhalt_hoehe), mxx = browser_max_bildlauf_x(ib0);
        browser_bildlauf_y += dy; browser_bildlauf_x += dx;
        if (browser_bildlauf_y < 0) browser_bildlauf_y = 0; if (browser_bildlauf_y > mb) browser_bildlauf_y = mb;
        if (browser_bildlauf_x < 0) browser_bildlauf_x = 0; if (browser_bildlauf_x > mxx) browser_bildlauf_x = mxx;
        wm_mark_dirty();
        return;
    }

    if (type == WM_EVENT_KEY) {
        if (keyboard_ctrl_gehalten()) {            /* Strg+T neuer Tab, Strg+W Tab schliessen, Strg+Tab naechster Tab (jeweils auch als Knopf) */
            if (p1 == 't' || p1 == 'T' || p1 == 0x14) { br_tab_neu(); return; }
            if (p1 == 'w' || p1 == 'W' || p1 == 0x17) { br_tab_schliessen(br_tab_akt); return; }
            if (p1 == '\t') { br_tab_wechseln((br_tab_akt + 1) % br_tab_n); return; }
        }
        if (keyboard_ctrl_gehalten() && !browser_adressleiste.aktiv && browser_dokument && !form_fokus && !jsd_edit_host) {
            if (p1 == 'a' || p1 == 'A') {      /* Strg+A: gesamten Seitentext markieren */
                if (render_auswahl_alles(browser_dokument, &br_sel_an, &br_sel_ai, &br_sel_fn, &br_sel_fi)) {
                    br_sel_wurzel = browser_dokument; br_sel_zieht = 0;
                    render_auswahl_setzen(browser_dokument, br_sel_an, br_sel_ai, br_sel_fn, br_sel_fi);
                    wm_mark_dirty();
                }
                return;
            }
            if ((p1 == 'c' || p1 == 'C' || p1 == 3) && br_sel_wurzel == browser_dokument) {   /* Strg+C: markierten Seitentext kopieren */
                static char kopie[65536];
                if (render_auswahl_text(browser_dokument, kopie, (int)sizeof kopie) > 0) clipboard_text_setzen_utf8(kopie);
                return;
            }
        }
        if (!browser_adressleiste.aktiv && browser_dokument && jsd_edit_host && jsd_aktiv() && p1 != 0x1B && p1 != '\t') {
            struct dom_node* eh = jsd_edit_host;
            if (jsd_ereignis(eh, "keydown", p1)) { wm_mark_dirty(); return; }
            if (jsd_edit_host == eh && jsd_edit_taste(p1, keyboard_ctrl_gehalten(), keyboard_shift_gehalten(), 0)) {
                jsd_ereignis(eh, "keyup", p1); br_edit_neu(); css_zustand_melden(); wm_mark_dirty(); return;
            }
            if (jsd_edit_host == eh) return;
        }
        if (!browser_adressleiste.aktiv && browser_dokument && form_fokus) {
            if (p1 == '\t') {
                struct dom_node* nx = form_naechstes(browser_dokument, form_fokus, 0);
                form_fokus_setzen(nx);
                if (nx) {   /* ins Bild scrollen */
                    if (nx->y < browser_bildlauf_y) browser_bildlauf_y = nx->y;
                    else if (nx->y + nx->h > browser_bildlauf_y + inhalt_hoehe) browser_bildlauf_y = nx->y + nx->h - inhalt_hoehe + 4;
                    int32_t mb = browser_max_bildlauf(inhalt_hoehe);
                    if (browser_bildlauf_y > mb) browser_bildlauf_y = mb;
                    if (browser_bildlauf_y < 0) browser_bildlauf_y = 0;
                }
                wm_mark_dirty();
                return;
            }
            struct dom_node* fk = form_fokus;
            if (jsd_aktiv() && jsd_ereignis(fk, "keydown", p1)) { wm_mark_dirty(); return; }
            int r = form_taste(fk, p1);
            if (r) css_zustand_melden();   /* :valid/:invalid */
            if (r == 2) br_absenden_pruefen(fk);
            else if (r == 1 && jsd_aktiv()) { jsd_ereignis(fk, "input", 0); jsd_ereignis(fk, "keyup", p1); }
            if (r) wm_mark_dirty();
            if (r) return;
        }
        if (browser_adressleiste.aktiv) {
            int r = wg_textfeld_taste(&browser_adressleiste, (char)p1);
            if (r == 2) {
                { static char eingabe[BROWSER_URL_MAX]; browser_adresse_vervollstaendigen(browser_adressleiste.text, eingabe, sizeof eingabe); browser_seite_oeffnen(eingabe, BROWSER_NAV_NEU); }
            } else if (r == 1) {
                wm_mark_dirty();
            }
        }
        return;
    }

    if (type == WM_EVENT_MOVE) {
        if (br_edit_zieht) {                     /* Auswahl im bearbeitbaren Bereich ziehen */
            if (mouse_button_held(MOUSE_LEFT) && jsd_edit_host == br_edit_zieht && browser_dokument) {
                struct dom_node* tn; int ti;
                if (render_text_stelle(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y, &tn, &ti) && br_edit_host_von(tn) == br_edit_zieht && (tn != br_edit_zn || ti != br_edit_zi)) {
                    br_edit_zn = tn; br_edit_zi = ti; jsd_edit_klick(tn, ti, br_edit_zieht, 0, 1); br_edit_neu(); wm_mark_dirty();
                }
                return;
            }
            br_edit_zieht = 0;
        }
        if (br_form_zieh) {                      /* Markierung in einem Eingabefeld mit der Maus ziehen */
            if (mouse_button_held(MOUSE_LEFT) && form_fokus == br_form_zieh) {
                if (form_ziehen(br_form_zieh, rx + browser_bildlauf_x - br_form_zieh->x, (ry - inhalt_y) + browser_bildlauf_y - br_form_zieh->y)) wm_mark_dirty();
                return;
            }
            br_form_zieh = 0;
        }
        if (br_sel_zieht) {                      /* Seitentext mit der Maus markieren */
            if (mouse_button_held(MOUSE_LEFT) && br_sel_wurzel == browser_dokument) {
                struct dom_node* tn; int ti;
                if (render_text_stelle(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y, &tn, &ti) && (tn != br_sel_fn || ti != br_sel_fi)) {
                    br_sel_fn = tn; br_sel_fi = ti;
                    render_auswahl_setzen(browser_dokument, br_sel_an, br_sel_ai, br_sel_fn, br_sel_fi);
                    wm_mark_dirty();
                }
                return;
            }
            br_sel_zieht = 0;
        }
        if (br_sb_n) {
            if (mouse_button_held(MOUSE_LEFT)) {
                if (render_scroll_ziehen(br_sb_n, br_sb_achse, br_sb_start, (br_sb_achse ? rx : ry) - br_sb_m0)) wm_mark_dirty();
                return;
            }
            br_sb_n = 0;
        }
        const char* neuer_hover = "";
        if (browser_dokument && svg_ereignisse_da()) {
            int in = rx < browser_inhalt_breite(cw) && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe;
            if (browser_svg_ereignis(0, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y, in)) wm_mark_dirty();
        }
        /* :hover -- nur wenn die Seite solche Regeln hat (die Trefferpruefung geht durch den ganzen Baum) */
        if (browser_dokument && (css_zustandsregeln_da() || jsd_aktiv())) {
            struct dom_node* el = 0;
            if (rx < browser_inhalt_breite(cw) && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe)
                el = jsd_element_an(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y);
            if (css_zustandsregeln_da()) css_zustand_setzen(el, css_z_active);
            if (jsd_aktiv()) {
                unsigned long long jetzt = timer_get_ticks() * 10ULL;
                if (el != br_js_hover || jetzt - br_js_maus_ms >= 50) {
                    br_js_maus_ms = jetzt;
                    jsd_maus_pos[0] = rx; jsd_maus_pos[1] = ry - inhalt_y; jsd_maus_pos[2] = rx + browser_bildlauf_x; jsd_maus_pos[3] = (ry - inhalt_y) + browser_bildlauf_y;
                    browser_js_maus(el);
                    if (el) jsd_ereignis(el, "mousemove", 0);
                    wm_mark_dirty();
                }
            }
        }
        if (browser_dokument && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe) {
            struct dom_node* link = render_treffer_finden(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y);
            if (link) {
                const char* href = dom_attribut_holen(link, "href");
                if (href) neuer_hover = href;
            }
        }
        {   /* Zeigerform wie Chromium: CSS cursor, sonst Verweis = Hand, Eingabefeld/Text = I-Balken, beim Laden Pfeil mit Sanduhr */
            int zf = -1;
            if (browser_dokument && rx < browser_inhalt_breite(cw) && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe) {
                int dx = rx + browser_bildlauf_x, dy = (ry - inhalt_y) + browser_bildlauf_y;
                struct dom_node* el = jsd_element_an(browser_dokument, dx, dy);
                const struct style* es = (el && el->typ == DOM_ELEMENT) ? dom_stil(el) : 0;
                if (es && es->cursor_url && es->cursor != 15) {   /* eigenes Zeigerbild: Knoten suchen, der es geladen hat; sonst gilt das Schluesselwort danach */
                    for (struct dom_node* pk = el; pk; pk = pk->eltern)
                        if (pk->curbild && pk->typ == DOM_ELEMENT && pk->stil.cursor_url == es->cursor_url) {
                            cursor_eigen_setzen(pk->curbild->px, pk->curbild->w, pk->curbild->h, es->cursor_hx, es->cursor_hy);
                            zf = CURSOR_EIGEN; break;
                        }
                }
                if (zf < 0 && es && es->cursor) zf = (es->cursor == 15) ? CURSOR_PFEIL : (int)es->cursor - 1;
                if (zf < 0 && neuer_hover[0]) zf = CURSOR_HAND;
                if (zf < 0) {
                    struct dom_node* st = form_treffer(browser_dokument, dx, dy);
                    if (st && form_ist_texteingabe(st)) zf = CURSOR_TEXT;
                    else if (!st && el && el->typ == DOM_ELEMENT) {
                        for (struct dom_node* k = el->erstes_kind; k; k = k->naechstes_geschwister) {
                            if (k->typ != DOM_TEXT || !k->text) continue;
                            const char* t = k->text; while (*t == ' ' || *t == '\n' || *t == '\t' || *t == '\r') t++;
                            if (*t) { zf = CURSOR_TEXT; break; }
                        }
                    }
                }
            } else if (neuer_hover[0]) zf = CURSOR_HAND;
            if (zf < 0 && (browser_seite_laeuft || browser_bg_laeuft || browser_seite_wartet || dl_aktiv())) zf = CURSOR_ARBEIT;
            if (zf >= 0) cursor_form_setzen((enum cursor_form)zf);
        }
        if (strcmp(neuer_hover, browser_hover_url) != 0) {
            int i = 0;
            while (neuer_hover[i] && i < (int)sizeof(browser_hover_url) - 1) {
                browser_hover_url[i] = neuer_hover[i]; i++;
            }
            browser_hover_url[i] = 0;
            wm_mark_dirty();
        }
        return;
    }

    if (type != WM_EVENT_CLICK) return;

    if (br_such_klick(rx, ry, (int32_t)cw)) return;
    if (br_uni_klick(rx, ry, (int32_t)cw)) return;
    if (br_kal_klick(rx, ry, (int32_t)cw)) return;                     /* Suchleiste */
    {   /* Statuszeile: Zoomanzeige -> 100 % */
        int32_t zx = br_zoom_anzeige_x((int32_t)cw);
        if (zx >= 0 && ry >= inhalt_y + inhalt_hoehe_voll && rx >= zx - 4 && rx < zx + 52) { br_zoom_setzen(100); return; }
    }

    /* Statuszeile: Download abbrechen */
    if (ry >= inhalt_y + inhalt_hoehe_voll && dl_aktiv() && rx >= (int32_t)cw - 200 && rx < (int32_t)cw - 100) { dl_abbrechen(); wm_mark_dirty(); return; }
    /* Statuszeile: "Details >>" der Skriptmeldungen */
    if (ry >= inhalt_y + inhalt_hoehe_voll && browser_details_text()[0] && rx >= (int32_t)cw - 100) { browser_js_details = !browser_js_details; wm_mark_dirty(); return; }

    /* Werkzeugleiste */
    if (ry < BROWSER_WERKZEUGLEISTE_HOEHE) {
        browser_adressleiste.aktiv = 0;
        if (ry >= BROWSER_LEISTE_H) { br_tab_klick(rx, (int32_t)cw); wm_mark_dirty(); return; }

        if (wg_knopf_getroffen(bx, by, 24, knopf_h, rx, ry)) {
            browser_zurueck();
        }
        bx += 24 + 2;
        if (wg_knopf_getroffen(bx, by, 24, knopf_h, rx, ry)) {
            browser_nav_vorwaerts();
        }
        bx += 24 + 2;
        if (wg_knopf_getroffen(bx, by, BR_B_NEULADEN, knopf_h, rx, ry)) {
            if (browser_pfad[0]) browser_seite_oeffnen(browser_pfad, BROWSER_NAV_NEULADEN);
        }
        bx += BR_B_NEULADEN + 2;
        if (wg_knopf_getroffen(bx, by, BR_B_FAVORIT, knopf_h, rx, ry)) {
            browser_favorit_hinzufuegen();
            browser_favoriten_menu_aktualisieren();
        }

        if (wg_textfeld_getroffen(adresse_x, by, (uint32_t)adresse_breite, rx, ry)) {
            browser_adressleiste.aktiv = 1;
        } else if (wg_knopf_getroffen(los_x, by, BROWSER_LOS_BREITE, knopf_h, rx, ry)) {
            { static char eingabe[BROWSER_URL_MAX]; browser_adresse_vervollstaendigen(browser_adressleiste.text, eingabe, sizeof eingabe); browser_seite_oeffnen(eingabe, BROWSER_NAV_NEU); }
        }
        wm_mark_dirty();
        return;
    }

    browser_adressleiste.aktiv = 0;

    int32_t inhalt_breite = browser_inhalt_breite(cw);
    int32_t max_bildlauf = browser_max_bildlauf(inhalt_hoehe);

    /* Rollbalken eines eigenen Bildlaufbereichs? */
    if (browser_dokument && rx < inhalt_breite && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe) {
        struct dom_node* sn; int sa, st;
        if (render_scroll_leiste(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y, &sn, &sa, &st)) {
            if (st == 1) render_scroll_schritt(sn, sa, -BROWSER_SCROLL_SCHRITT);
            else if (st == 5) render_scroll_schritt(sn, sa, BROWSER_SCROLL_SCHRITT);
            else if (st == 2) render_scroll_seite(sn, sa, -1);
            else if (st == 4) render_scroll_seite(sn, sa, 1);
            else if (st == 3) { br_sb_n = sn; br_sb_achse = sa; br_sb_start = render_scroll_stand_achse(sn, sa); br_sb_m0 = sa ? rx : ry; }
            wm_mark_dirty();
            return;
        }
    }

    /* eine Markierung auf der Seite endet mit dem naechsten Klick in den Inhalt */
    if (br_sel_wurzel && browser_dokument && rx < inhalt_breite && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe) {
        int umsch = keyboard_shift_gehalten() && br_sel_an;
        if (!umsch) { br_sel_loeschen(); wm_mark_dirty(); }
    }

    /* SVG-Animationen mit Klick-Ereignis */
    if (browser_dokument && svg_ereignisse_da() && rx < inhalt_breite && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe)
        if (browser_svg_ereignis("click", rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y, 1)) wm_mark_dirty();

    /* :active: solange die Maustaste gehalten wird (siehe Hauptschleife) */
    if (browser_dokument && css_zustandsregeln_da() && rx < inhalt_breite && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe) {
        struct dom_node* el = jsd_element_an(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y);
        css_zustand_setzen(el, el);
    }

    /* Klick auf ein Formularelement? */
    if (browser_dokument && rx < inhalt_breite && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe) {
        int32_t dx = rx + browser_bildlauf_x, dy = (ry - inhalt_y) + browser_bildlauf_y;
        struct dom_node* st = form_treffer(browser_dokument, dx, dy);
        if (jsd_aktiv()) {   /* Skripte zuerst: ein Klick-Handler kann die Standardaktion verhindern */
            struct dom_node* hit = st ? st : jsd_element_an(browser_dokument, dx, dy);
            jsd_maus_pos[0] = rx; jsd_maus_pos[1] = ry - inhalt_y; jsd_maus_pos[2] = dx; jsd_maus_pos[3] = dy;
            if (hit) { jsd_ereignis(hit, "mousedown", 0); jsd_ereignis(hit, "mouseup", 0); }
            if (hit && jsd_ereignis(hit, "click", 0)) { wm_mark_dirty(); return; }
        }
        if (st) {
            form_fokus_setzen(st);
            struct dom_node* zu_alt = br_kal_zu_n; br_kal_zu_n = 0;
            int r = form_klick(st, dx - st->x, dy - st->y);
            br_form_zieh = form_ist_texteingabe(st) ? st : 0;
            if (r == 2) br_absenden_pruefen(st);
            else if (r == 4) { if (zu_alt != st) br_kal_oeffnen(st); }
            else if (r == 1 && jsd_aktiv()) jsd_feld_geaendert(st);
            if (r) css_zustand_melden();
            wm_mark_dirty();
            return;
        }
        if (jsd_aktiv()) {            /* contenteditable / designMode: Schreibmarke setzen */
            struct dom_node* eh = br_edit_host_von(jsd_element_an(browser_dokument, dx, dy));
            if (eh) {
                struct dom_node* tn; int ti = 0;
                if (form_fokus) form_fokus_setzen(0);
                if (!render_text_stelle(browser_dokument, dx, dy, &tn, &ti) || br_edit_host_von(tn) != eh) { tn = eh; ti = 1000000; }
                br_edit_zn = tn; br_edit_zi = ti;
                jsd_edit_klick(tn, ti, eh, keyboard_shift_gehalten(), 0);
                br_edit_zieht = jsd_edit_host == eh ? eh : 0;
                br_edit_neu(); wm_mark_dirty(); return;
            }
            if (jsd_edit_host) { jsd_edit_ende(); wm_mark_dirty(); }
        }
        if (form_fokus) { form_fokus_setzen(0); wm_mark_dirty(); }
    }

    /* Klick auf die Zusammenfassung eines <details>? */
    if (browser_dokument && rx < inhalt_breite && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe) {
        struct dom_node* sm = render_zusammenfassung_finden(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y);
        if (sm && !render_treffer_finden(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y)) { browser_details_umschalten(sm->eltern); return; }
    }

    /* Klick in der waagerechten Leiste? */
    if (hl && rx < inhalt_breite && ry >= inhalt_y + inhalt_hoehe && ry < inhalt_y + inhalt_hoehe_voll) {
        int32_t mx = browser_max_bildlauf_x(inhalt_breite);
        if (rx < BROWSER_PFEIL_HOEHE) browser_bildlauf_x -= BROWSER_SCROLL_SCHRITT;
        else if (rx >= inhalt_breite - BROWSER_PFEIL_HOEHE) browser_bildlauf_x += BROWSER_SCROLL_SCHRITT;
        else if (rx < inhalt_breite / 2) browser_bildlauf_x -= inhalt_breite;
        else browser_bildlauf_x += inhalt_breite;
        if (browser_bildlauf_x < 0) browser_bildlauf_x = 0;
        if (browser_bildlauf_x > mx) browser_bildlauf_x = mx;
        wm_mark_dirty();
        return;
    }

    /* Klick in der Bildlauf-Leiste? */
    if (rx >= inhalt_breite && ry < inhalt_y + inhalt_hoehe) {
        int32_t leiste_ry = ry - inhalt_y;
        if (wg_knopf_getroffen(inhalt_breite, inhalt_y, BROWSER_SCROLLLEISTE_BREITE, BROWSER_PFEIL_HOEHE, rx, ry)) {
            browser_bildlauf_y -= BROWSER_SCROLL_SCHRITT;
        } else if (wg_knopf_getroffen(inhalt_breite, inhalt_y + inhalt_hoehe - BROWSER_PFEIL_HOEHE,
                                      BROWSER_SCROLLLEISTE_BREITE, BROWSER_PFEIL_HOEHE, rx, ry)) {
            browser_bildlauf_y += BROWSER_SCROLL_SCHRITT;
        } else if (leiste_ry < inhalt_hoehe / 2) {
            browser_bildlauf_y -= inhalt_hoehe;   /* Seitenweise nach oben */
        } else {
            browser_bildlauf_y += inhalt_hoehe;   /* Seitenweise nach unten */
        }

        if (browser_bildlauf_y < 0) browser_bildlauf_y = 0;
        if (browser_bildlauf_y > max_bildlauf) browser_bildlauf_y = max_bildlauf;
        wm_mark_dirty();
        return;
    }

    /* Klick im Inhalt — auf einen Link getroffen? */
    if (browser_dokument && ry >= inhalt_y && ry < inhalt_y + inhalt_hoehe) {
        struct dom_node* vid = render_video_finden(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y);
        if (vid) {
            if (browser_video_ist_aktiv(vid) && programm_videoplayer_seite_umschalten()) wm_mark_dirty();
            else browser_video_starten(vid);
            return;
        }
        struct dom_node* link = render_treffer_finden(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y);
        if (!link && rx < inhalt_breite) {   /* Text unter dem Zeiger: Markierung beginnen (oder mit Umschalt erweitern) */
            struct dom_node* tn; int ti;
            if (render_text_stelle(browser_dokument, rx + browser_bildlauf_x, (ry - inhalt_y) + browser_bildlauf_y, &tn, &ti)) {
                if (!(keyboard_shift_gehalten() && br_sel_an && br_sel_wurzel == browser_dokument)) { br_sel_an = tn; br_sel_ai = ti; }
                br_sel_fn = tn; br_sel_fi = ti; br_sel_wurzel = browser_dokument; br_sel_zieht = 1;
                br_sel_mehrfach(tn, ti, rx, ry);
                render_auswahl_setzen(browser_dokument, br_sel_an, br_sel_ai, br_sel_fn, br_sel_fi);
                wm_mark_dirty();
            }
        }
        if (link) {
            const char* href = dom_attribut_holen(link, "href");
            if (href && href[0] && !browser_ist_javascript(href)) {
                static char ziel[BROWSER_URL_MAX];
                struct dom_node* fhost = br_frame_host_von(link); const char* fb = fhost ? dom_attribut_holen(fhost, "data-w95frame") : 0;
                browser_url_aufloesen((fb && fb[0]) ? fb : browser_pfad, href, ziel, sizeof(ziel));
                const char* tg = dom_attribut_holen(link, "target");
                struct dom_node* zh = 0; int zw = br_ziel_wahl(link, tg, &zh);
                if (zw == 1) browser_tab_mit_adresse(ziel);                       /* target=_blank: neuer Tab */
                else if (zw == 2) browser_tab_benannt(tg, ziel);                  /* target=Name ohne solchen Frame: benannter Tab */
                else if (zh) browser_frame_navigieren(zh, ziel, 0, 0);            /* Frame (eigener, benannter oder uebergeordneter) */
                else browser_seite_oeffnen(ziel, BROWSER_NAV_NEU);
            }
        }
    }
}


static void browser_event(int id, int type, int p1, int p2) {
    if (browser_aufbau_laeuft) { browser_aufbau_ereignis(id, type, p1, p2); return; }
    /* reiner Bildlauf (Mausrad, Pfeiltasten/Pos1/Ende ausserhalb von Eingabefeldern) aendert den Inhalt nicht */
    if (!(type == WM_EVENT_SCROLL || (type == WM_EVENT_KEY && ((p1 >= 0x1C && p1 <= 0x1F) || p1 == 0x01 || p1 == 0x02) && !browser_adressleiste.aktiv && !form_fokus)))
        render_ungueltig();
    browser_event_innen(id, type, p1, p2);
    if (type == WM_EVENT_CLOSE || browser_win_id < 0) return;
    if (jsd_aktiv()) { jsd_fokus_pruefen(form_fokus); browser_js_nachlauf(); }
}

#define BROWSER_MENU_QUELLE   40
#define BROWSER_MENU_OEFFNEN  1
#define BROWSER_MENU_SCHLIESSEN 2
#define BROWSER_MENU_ZURUECK  3
#define BROWSER_MENU_VORWAERTS 4
#define BROWSER_MENU_HINZUFUEGEN 5
#define BROWSER_MENU_JS 6
#define BROWSER_MENU_DATEN 9
#define BROWSER_MENU_FRAMEJS 10
#define BROWSER_MENU_WERBEBLOCKER 7
#define BROWSER_MENU_PLAYER 8
#define BROWSER_MENU_ENTFERNEN 11
#define BROWSER_MENU_DRUCKEN 12
#define BROWSER_MENU_PDF 13
#define BROWSER_MENU_SUCHEN 14
#define BROWSER_MENU_ZOOM_PLUS 15
#define BROWSER_MENU_ZOOM_MINUS 16
#define BROWSER_MENU_ZOOM_100 17
#define BROWSER_MENU_BITMAP 18
#define BROWSER_MENU_UNICODE 19
#define BR_BITMAP_PFAD "C:\\WIN95OS\\SYSTEM\\BITMAPSCHRIFT.DAT"   /* vorhanden = Ansicht > eingebaute Bitmap-Schrift */
#define BROWSER_MENU_ABOUT_BASIS 50   /* + 0 Verlauf, 1 Downloads, 2 Favoriten, 3 Berechtigungen, 4 Passkeys, 5 Speicher, 6 Einstellungen */
#define BROWSER_MENU_DEVTOOLS 58
#define BROWSER_MENU_FAVORIT_BASIS 100   /* + Index in browser_favoriten[] */

static struct wm_menubar browser_menu;   /* Definition weiter unten — Vorwaertsdeklaration fuer die Aktualisierungsfunktion */
static void br_bitmap_menue(void) {   /* Ansicht: Eintrag 12 zeigt, was ein Klick bewirkt */
    browser_menu.menus[2].items[12].label = txt_bitmap_erzwungen() ? "TrueType-Schriften verwenden" : "Eingebaute Bitmap-Schrift verwenden";
}

/* Baut das "Favoriten"-Menue aus dem aktuellen browser_favoriten[]
 * neu auf — item.label zeigt DIREKT auf den jeweiligen Eintrag
 * (stabiler, statischer Speicher, siehe browser_favoriten oben),
 * keine eigene Kopie noetig. Nur die ersten
 * WM_MENU_MAX_ITEMS-1 Favoriten passen ins Menue (Platz 0 ist
 * "Hinzufuegen") — mehr koennen gespeichert sein, aber nicht alle
 * gleichzeitig angezeigt werden. */
/* Menuetexte der Favoriten: lange Adressen gekuerzt (sonst wird das Menue so breit wie die Adresse) */
static char browser_fav_label[BROWSER_FAVORITEN_MAX][64];
static void browser_favoriten_menu_aktualisieren(void) {
    struct wm_menu* m = &browser_menu.menus[3];
    m->title = "Favoriten";
    m->items[0].label = "Zu Favoriten hinzufuegen";
    m->items[0].id = BROWSER_MENU_HINZUFUEGEN;
    m->items[0].enabled = 1;
    m->items[0].sub_count = 0;
    m->items[1].label = "Aktuelle Seite entfernen";
    m->items[1].id = BROWSER_MENU_ENTFERNEN;
    m->items[1].enabled = 1;
    m->items[1].sub_count = 0;
    int basis = 2;
    if (browser_favoriten_anzahl > 0) { m->items[2].label = "-"; m->items[2].id = 0; m->items[2].enabled = 0; m->items[2].sub_count = 0; basis = 3; }

    int anzahl = browser_favoriten_anzahl;
    if (anzahl > WM_MENU_MAX_ITEMS - basis) anzahl = WM_MENU_MAX_ITEMS - basis;
    for (int i = 0; i < anzahl; i++) {
        const char* u = browser_favoriten[i];
        if (browser_praefix_ci(u, "https://")) u += 8; else if (browser_praefix_ci(u, "http://")) u += 7;
        int n = 0; while (u[n] && n < 60) { browser_fav_label[i][n] = u[n]; n++; }
        if (u[n]) { browser_fav_label[i][57] = '.'; browser_fav_label[i][58] = '.'; browser_fav_label[i][59] = '.'; n = 60; }
        browser_fav_label[i][n] = 0;
        m->items[basis + i].label = browser_fav_label[i];
        m->items[basis + i].id = BROWSER_MENU_FAVORIT_BASIS + i;
        m->items[basis + i].enabled = 1;
        m->items[basis + i].sub_count = 0;
    }
    m->item_count = basis + anzahl;
}

static void browser_menu_click(int win_id, int item_id) {
    (void)win_id;
    if (browser_aufbau_laeuft) return;          /* Seite wird gerade im Hintergrund aufgebaut: Baum nicht anfassen */
    if (item_id == BROWSER_MENU_QUELLE) { if (!browser_html_puffer) br_status("Kein Quelltext vorhanden."); else browser_quelle_dialog(); return; }
    if (item_id == BROWSER_MENU_OEFFNEN) {
        programm_eingabe_open("Browser - Datei oeffnen",
            "Pfad oder URL (z.B. C:\\WWW\\SEITE.HTM oder http://...):", browser_pfad,
            browser_pfad_eingegeben, 0);
    } else if (item_id == BROWSER_MENU_SCHLIESSEN) {
        browser_dokument_freigeben();
        wm_destroy_window(browser_win_id);
        browser_win_id = -1;
    } else if (item_id == BROWSER_MENU_ZURUECK) {
        browser_zurueck();
    } else if (item_id == BROWSER_MENU_VORWAERTS) {
        browser_nav_vorwaerts();
    } else if (item_id == BROWSER_MENU_JS) {
        jsd_erlaubt = !jsd_erlaubt;
        browser_menu.menus[2].items[2].label = jsd_erlaubt ? "JavaScript ausschalten" : "JavaScript einschalten";
        if (browser_pfad[0]) { static char ziel[BROWSER_URL_MAX]; memcpy(ziel, browser_pfad, sizeof ziel); browser_seite_oeffnen(ziel, BROWSER_NAV_NEULADEN); }
    } else if (item_id == BROWSER_MENU_FRAMEJS) {
        jsd_frames_erlaubt = !jsd_frames_erlaubt;
        browser_menu.menus[2].items[6].label = jsd_frames_erlaubt ? "Skripte in eingebetteten Seiten ausschalten" : "Skripte in eingebetteten Seiten einschalten";
        if (browser_pfad[0]) { static char ziel[BROWSER_URL_MAX]; memcpy(ziel, browser_pfad, sizeof ziel); browser_seite_oeffnen(ziel, BROWSER_NAV_NEULADEN); }
    } else if (item_id == BROWSER_MENU_WERBEBLOCKER) {
        wb_setzen(!wb_aktiv());
        browser_menu.menus[2].items[3].label = wb_aktiv() ? "Werbeblocker ausschalten" : "Werbeblocker einschalten";
        if (browser_pfad[0]) { static char ziel[BROWSER_URL_MAX]; memcpy(ziel, browser_pfad, sizeof ziel); browser_seite_oeffnen(ziel, BROWSER_NAV_NEULADEN); }
    } else if (item_id == BROWSER_MENU_PLAYER) {
        if (browser_pfad[0] && !browser_ist_player(browser_pfad)) {
            static char ziel[BROWSER_URL_MAX]; int n = 0; const char* pre = "player:";
            while (*pre) ziel[n++] = *pre++;
            for (int i = 0; browser_pfad[i] && n < BROWSER_URL_MAX - 1; i++) ziel[n++] = browser_pfad[i];
            ziel[n] = 0;
            browser_seite_oeffnen(ziel, BROWSER_NAV_NEU);
        } else {
            programm_eingabe_open("Werbefreier Player", "Adresse des Videos (YouTube oder eine Seite/Datei mit Video):", browser_pfad, browser_player_eingegeben, 0);
        }
    } else if (item_id == BROWSER_MENU_DATEN) {
        cookies_alle_loeschen(); ws_alle_loeschen(); bd_aufruf(153, 3, 0, 0, 0, 0, 0); br_besucht_loeschen(); hc_leeren();
        br_status("Cookies, Seitendaten, zwischengespeicherte Dateien und besuchte Links wurden geloescht.");
        wm_mark_dirty();
    } else if (item_id >= BROWSER_MENU_ABOUT_BASIS && item_id <= BROWSER_MENU_ABOUT_BASIS + 6) {
        static const char* const ab[] = { "about:verlauf", "about:downloads", "about:favoriten", "about:berechtigungen", "about:passkeys", "about:speicher", "about:einstellungen" };
        static char ziel[BROWSER_URL_MAX]; strcpy(ziel, ab[item_id - BROWSER_MENU_ABOUT_BASIS]);
        browser_seite_oeffnen(ziel, BROWSER_NAV_NEU);
    } else if (item_id == BROWSER_MENU_DEVTOOLS) {
        if (jsd_aktiv() && browser_dokument) { jsd_ereignis(browser_dokument, "w95devtools", 0); browser_js_nachlauf(); wm_mark_dirty(); }
        else br_status("Die Entwicklerwerkzeuge brauchen eine Seite mit eingeschaltetem JavaScript.");
    } else if (item_id == BROWSER_MENU_DRUCKEN) { br_drucken();
    } else if (item_id == BROWSER_MENU_PDF) { br_pdf_dialog();
    } else if (item_id == BROWSER_MENU_SUCHEN) { br_such_oeffnen();
    } else if (item_id >= BROWSER_MENU_E_UNDO && item_id <= BROWSER_MENU_E_UNDERLINE) { br_bearbeiten(item_id);
    } else if (item_id == BROWSER_MENU_UNICODE) { br_uni_oeffnen();
    } else if (item_id == BROWSER_MENU_ZOOM_PLUS) { br_zoom_schritt(1);
    } else if (item_id == BROWSER_MENU_ZOOM_MINUS) { br_zoom_schritt(-1);
    } else if (item_id == BROWSER_MENU_ZOOM_100) { br_zoom_setzen(100);
    } else if (item_id == BROWSER_MENU_BITMAP) {
        int an = !txt_bitmap_erzwungen();
        txt_bitmap_erzwingen(an);
        vfs_delete(BR_BITMAP_PFAD); if (an) vfs_create(BR_BITMAP_PFAD);
        br_bitmap_menue();
        if (browser_dokument && !browser_aufbau_laeuft) browser_neu_layout();
        br_status(an ? "Seiten werden mit der eingebauten Bitmap-Schrift gezeigt (nur Latin-1-Zeichen)." : "Seiten werden mit den TrueType-Schriften gezeigt.");
    } else if (item_id == BROWSER_MENU_HINZUFUEGEN) {
        browser_favorit_hinzufuegen();
        browser_favoriten_menu_aktualisieren();
    } else if (item_id == BROWSER_MENU_ENTFERNEN) {
        browser_favorit_entfernen();
        browser_favoriten_menu_aktualisieren();
    } else if (item_id >= BROWSER_MENU_FAVORIT_BASIS) {
        int index = item_id - BROWSER_MENU_FAVORIT_BASIS;
        if (index >= 0 && index < browser_favoriten_anzahl) {
            char ziel[VFS_MAX_PATH];
            memcpy(ziel, browser_favoriten[index], sizeof(ziel));
            browser_seite_oeffnen(ziel, BROWSER_NAV_NEU);
        }
    }
}

static struct wm_menubar browser_menu = {
    .menu_count = 5,
    .menus = {
        { .title = "Datei", .item_count = 6, .items = {
            { "Oeffnen...", BROWSER_MENU_OEFFNEN, 1, 0 },
            { "Quelltext speichern...", BROWSER_MENU_QUELLE, 1, 0 },
            { "Drucken (Strg+P)", BROWSER_MENU_DRUCKEN, 1, 0 },
            { "Als PDF speichern...", BROWSER_MENU_PDF, 1, 0 },
            { "-", 0, 0, 0 },
            { "Schliessen", BROWSER_MENU_SCHLIESSEN, 1, 0 },
        }},
        { .title = "Bearbeiten", .item_count = 11, .items = {
            { "Rueckgaengig (Strg+Z)", BROWSER_MENU_E_UNDO, 1, 0 },
            { "Wiederholen (Strg+Y)", BROWSER_MENU_E_REDO, 1, 0 },
            { "-", 0, 0, 0 },
            { "Ausschneiden (Strg+X)", BROWSER_MENU_E_CUT, 1, 0 },
            { "Kopieren (Strg+C)", BROWSER_MENU_E_COPY, 1, 0 },
            { "Einfuegen (Strg+V)", BROWSER_MENU_E_PASTE, 1, 0 },
            { "Alles auswaehlen (Strg+A)", BROWSER_MENU_E_ALL, 1, 0 },
            { "-", 0, 0, 0 },
            { "Fett (Strg+B)", BROWSER_MENU_E_BOLD, 1, 0 },
            { "Kursiv (Strg+I)", BROWSER_MENU_E_ITALIC, 1, 0 },
            { "Unterstrichen (Strg+U)", BROWSER_MENU_E_UNDERLINE, 1, 0 },
        }},
        { .title = "Ansicht", .item_count = 14, .items = {
            { "Zurueck", BROWSER_MENU_ZURUECK, 1, 0 },
            { "Vorwaerts", BROWSER_MENU_VORWAERTS, 1, 0 },
            { "JavaScript ausschalten", BROWSER_MENU_JS, 1, 0 },
            { "Werbeblocker ausschalten", BROWSER_MENU_WERBEBLOCKER, 1, 0 },
            { "Video werbefrei oeffnen...", BROWSER_MENU_PLAYER, 1, 0 },
            { "Cookies, Speicher und besuchte Links loeschen", BROWSER_MENU_DATEN, 1, 0 },
            { "Skripte in eingebetteten Seiten ausschalten", BROWSER_MENU_FRAMEJS, 1, 0 },
            { "-", 0, 0, 0 },
            { "Suchen... (Strg+F)", BROWSER_MENU_SUCHEN, 1, 0 },
            { "Vergroessern (Strg+Plus)", BROWSER_MENU_ZOOM_PLUS, 1, 0 },
            { "Verkleinern (Strg+Minus)", BROWSER_MENU_ZOOM_MINUS, 1, 0 },
            { "Originalgroesse (Strg+0)", BROWSER_MENU_ZOOM_100, 1, 0 },
            { "Eingebaute Bitmap-Schrift verwenden", BROWSER_MENU_BITMAP, 1, 0 },
            { "Unicode-Zeichen eingeben... (Strg+Umschalt+U)", BROWSER_MENU_UNICODE, 1, 0 },
        }},
        { .title = "Favoriten", .item_count = 1, .items = {
            { "Zu Favoriten hinzufuegen", BROWSER_MENU_HINZUFUEGEN, 1, 0 },
        }},
        { .title = "Verwalten", .item_count = 8, .items = {
            { "Verlauf", BROWSER_MENU_ABOUT_BASIS + 0, 1, 0 },
            { "Downloads", BROWSER_MENU_ABOUT_BASIS + 1, 1, 0 },
            { "Favoriten verwalten", BROWSER_MENU_ABOUT_BASIS + 2, 1, 0 },
            { "Website-Berechtigungen", BROWSER_MENU_ABOUT_BASIS + 3, 1, 0 },
            { "Passkeys", BROWSER_MENU_ABOUT_BASIS + 4, 1, 0 },
            { "Gespeicherte Daten", BROWSER_MENU_ABOUT_BASIS + 5, 1, 0 },
            { "Einstellungen", BROWSER_MENU_ABOUT_BASIS + 6, 1, 0 },
            { "Entwicklerwerkzeuge (F12)", BROWSER_MENU_DEVTOOLS, 1, 0 },
        }}
    }
};

void programm_browser_open(void) {
    if (!richtlinie_erlaubt(RL_KEIN_BROWSER)) return;
    cookies_init(); jsd_netz_start = browser_netz_start; jsd_sw_netz_start = browser_sw_netz_start; jsd_strom_oeffnen = browser_strom_oeffnen; jsd_video_start = browser_video_starten; jsd_video_stat = br_video_stat; jsd_video_steuern = br_video_steuern; videoplayer_seite_neu_fn = browser_video_neu_bild; render_video_quelle = browser_video_bild; render_video_status = browser_video_status;
    if (browser_win_id >= 0) {                  /* schon offen: ein weiterer Aufruf legt eine neue Registerkarte an */
        wm_focus_window(browser_win_id);
        br_tab_neu();
        return;
    }

    br_tab_alle_freigeben();
    txt_systemschriften_laden();              /* TrueType-Schriften (Nov 2026), einmal */
    { struct vfs_dirent i_; txt_bitmap_erzwingen(vfs_stat(BR_BITMAP_PFAD, &i_) == 0); br_bitmap_menue(); }
    browser_pfad[0] = 0;
    browser_status_zeile[0] = 0;
    browser_hover_url[0] = 0;
    browser_verlauf_anzahl = 0;
    browser_vorwaerts_anzahl = 0;
    wg_textfeld_init(&browser_adressleiste, "");
    browser_favoriten_laden();
    browser_favoriten_menu_aktualisieren();

    browser_win_id = wm_create_window("Browser", 120, 20, 500, 420, 0);
    if (browser_win_id >= 0) {
        wm_set_menubar(browser_win_id, &browser_menu, browser_menu_click);
        wm_set_paint_callback(browser_win_id, browser_paint);
        wm_set_event_callback(browser_win_id, browser_event);
    }
}

static void browser_oauth_pruefen(void) {   /* Anmelde-Abfang (OAuth2 fuer Email.elf) */
    static char of_u[2300];
    if (oauth_fang_auftrag(of_u, sizeof of_u)) { programm_browser_open(); if (browser_win_id >= 0) browser_seite_oeffnen(of_u, BROWSER_NAV_NEU); }
    if (oauth_fang_schliessen_noetig() && browser_win_id >= 0) browser_event_innen(browser_win_id, WM_EVENT_CLOSE, 0, 0);
}

void programm_browser_open_pfad(const char* pfad) {
    programm_browser_open();
    if (browser_win_id >= 0) {
        browser_seite_oeffnen(pfad, BROWSER_NAV_NEU);
    }
}
