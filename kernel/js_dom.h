/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef JS_DOM_H
#define JS_DOM_H

#include "html.h"

/*
 * JavaScript im Browser: bindet die Engine (js.c) an den DOM-Baum (html.h) und die Formularfelder (formular.h).
 * Siehe BROWSER_STATUS.md fuer Umfang und Grenzen. Kurz: Inline-<script> und on...-Attribute laufen, externe Skripte
 * (<script src>) werden geladen, fetch/XMLHttpRequest laufen ueber den Netzdienst des Browsers, alert/confirm/prompt zeigen kein Fenster.
 */

extern int jsd_erlaubt;                              /* 1 = JavaScript an (Vorgabe), 0 = aus */

/* Holt den Text eines externen Skripts (<script src>): 0 = nicht verfuegbar. Der Zeiger gilt, bis jsd_start zurueckkehrt. */
extern const char* (*jsd_skript_lader)(const char* src);
extern const char* (*jsd_skript_grund)(const char* src);   /* Grund, warum ein Skript fehlt (Text) */
const char* jsd_skript_probe(void);  /* Stichprobe "Funktion@Zeile:Spalte" des laufenden Skripts (alle 5 s) */
const char* jsd_skript_name(void);   /* Skript, das gerade laeuft (leer = keines), fuer die Fortschrittsanzeige */
/* Module: Text zu einer ABSOLUTEN Modul-Adresse (Netzseiten; Register der vorab geholten Module), 0 = nicht verfuegbar */
extern const char* (*jsd_modul_holen)(const char* name);
/* Loest einen Modulnamen relativ zur Adresse des importierenden Moduls auf (Netzseiten); 0 = Standardverfahren fuer lokale Dateien */
/* Sichtbarer Bereich der Seite: Breite, Hoehe, Bildlauf x, y (Browserfenster); 0 = Vorgabewerte */
extern void (*jsd_viewport)(int* w, int* h, int* sx, int* sy);
extern void (*jsd_vp_scrollen)(int x, int y, int sanft);   /* Fenster-Bildlauf per Skript (window.scrollTo, documentElement.scrollTop) */
extern int jsd_maus_pos[4];                                   /* clientX, clientY, pageX, pageY des letzten Mausereignisses */
extern void (*jsd_url_aufloesen)(const char* basis, const char* name, char* out, int max);
/* Netzdienst fuer fetch/XMLHttpRequest (stellt der Browser bereit): Anfrage entgegennehmen (1 = angenommen, 0 = abgelehnt); das Ergebnis
 * kommt spaeter ueber jsd_netz_fertig (status 0 + fehler = Netzwerkfehler). flags: 1 = ohne Cookies. */
/* <video>/<audio>.play(): Quelle im Videoplayer starten. 1 = gestartet/angestossen, 0 = nicht moeglich */
extern int (*jsd_video_start)(struct dom_node* v);
extern int (*jsd_video_stat)(struct dom_node* v, int* z, unsigned* pos, unsigned* dauer);
extern void (*jsd_video_steuern)(struct dom_node* v, int op, int wert);   /* 0 Pause, 1 weiter, 2 springen (ms), 3 stop */
extern int (*jsd_netz_start)(int id, const char* methode, const char* url, const char* kopf, const void* body, int body_len, int flags);
/* Langlebige Verbindungen (WebSocket, EventSource, fortlaufendes fetch): Browser prueft/bereinigt Adresse und Kopfzeilen und ruft ns_oeffnen auf.
 * Rueckgabe Verbindungsnummer > 0, sonst 0 und Fehlertext in fehler. flags: 1 = ohne Cookies. Neue Daten/neuer Zustand melden sich ueber jsd_strom_ereignis. */
extern int (*jsd_strom_oeffnen)(int art, const char* methode, const char* url, const char* kopf, const void* body, int body_len, const char* protokolle, int flags, char* fehler, int fmax);
void jsd_strom_ereignis(int id);
/* CSS-Uebergangs-/Animationsereignis (transitionend, animationstart ...) an ein Element */
void jsd_anim_ereignis(struct dom_node* el, const char* typ, const char* name, int ms);
/* Web Worker: Takt aus der Hauptschleife (bedient alle Worker, meldet Nachrichten an die Seite) */
void jsd_worker_tick(void);
void jsd_sw_tick(void);              /* Service Worker bedienen (Hauptschleife) */
int  jsd_sw_aktiv(void);
extern int (*jsd_sw_netz_start)(int id, const char* origin, const char* methode, const char* url, const char* kopf, const void* body, int body_len, int flags);
int  jsd_sw_lader_start(const char* url, int art, const char* client_url);   /* art: 0 Seitenaufruf, 1 Skript, 2 Stylesheet, 3 Bild; 0 = kein Service Worker zustaendig */
int  jsd_sw_lader_fertig(int tid);
void jsd_sw_lader_abbruch(int tid);
int  jsd_sw_lader_ergebnis(int tid, uint8_t* out, uint32_t cap, int* status, uint32_t* len, int* abgeschnitten, char* url_out, int url_max, char* kopf_out, int kopf_max);
void jsd_sw_netz_fertig(int gid, int status, const char* url, const char* kopf, const void* body, int len, const char* fehler);
int  jsd_worker_aktiv(void);
void jsd_netz_fertig(int id, int status, const char* url, const char* kopf, const void* body, int body_len, const char* fehler);
void jsd_start(struct dom_node* dokument, const char* url);   /* nach dem Parsen, vor dem Layout: Skripte ausfuehren */
void jsd_ende(void);                                          /* vor dem Freigeben des Baums */
int  jsd_aktiv(void);

/* Ereignis an ein Element (Klick, Eingabe, Taste ...). 1 = Standardaktion wurde vom Skript verhindert. */
int  jsd_ereignis(struct dom_node* el, const char* typ, int taste);
extern struct dom_node* jsd_edit_host;                       /* Bearbeitungshost (contenteditable) mit Fokus, sonst 0 */
extern struct dom_node* jsd_edit_knoten; extern int jsd_edit_byte; extern int jsd_edit_sel;
extern int jsd_mod;   /* gehaltene Umschalttasten beim Tastenereignis: 1 Strg, 2 Umschalt */   /* Schreibmarke: Knoten + Byteposition (zum Zeichnen) */
int  jsd_edit_taste(int taste, int strg, int umsch, int alt);   /* Taste an die Bearbeitung; 1 = verarbeitet */
int  jsd_edit_befehl(const char* name);                      /* Befehl aus dem Menue (undo, redo, bold ...) */
void jsd_edit_klick(struct dom_node* tn, int byte, struct dom_node* host, int umsch, int ziehen);   /* Mausklick/-ziehen im bearbeitbaren Bereich */
int  jsd_edit_text(const char* text, int komposition);   /* Text einfuegen (Unicode-Leiste, IME) */
void jsd_edit_ende(void);                                    /* Fokus verlassen */
int  jsd_ereignis_text(struct dom_node* el, const char* typ, const char* daten, int composing);   /* IME: composition*, beforeinput, input mit data */
/* Element unter dem Punkt (Layout-Koordinaten) fuer Klick-Ereignisse, sonst Dokument/0 */
struct dom_node* jsd_element_an(struct dom_node* wurzel, int x, int y);
/* Klick hat ein Feld veraendert (Haken, Auswahlpunkt, Liste): input/change ausloesen */
void jsd_feld_geaendert(struct dom_node* feld);
/* Fokus hat gewechselt? Loest blur/focus/change aus. Nach jedem Ereignis des Browsers aufrufen. */
void jsd_fokus_pruefen(struct dom_node* fokus);

int  jsd_tick(unsigned long long ms);                         /* Zeitgeber; 1 = es lief etwas */
int  jsd_veraendert(void);                                    /* DOM seit dem letzten Aufruf geaendert (setzt zurueck) */
const char* jsd_anker(const char** id);                      /* vom Skript gewuenschter Sprung zu einem Anker in der Seite (einmalig): Adresse, *id = Anker (leer = Anfang) */
int  jsd_hash_nav(const char* url, int ersetzen);             /* Klick auf Anker-Verweis/Zurueck: Skript-Verlauf nachziehen; 1 = Skript hat uebernommen */
const char* jsd_neuer_tab(void);                              /* window.open: gewuenschte Adresse fuer einen neuen Tab oder 0 (einmalig) */
const char* jsd_navigation(void);                             /* vom Skript gewuenschte Adresse oder 0 (einmalig) */
struct dom_node* jsd_absenden(void);                          /* vom Skript ausgeloestes Absenden: Formular/Knopf oder 0 (einmalig) */

/* <iframe> mit eigenen Skripten: eigene Laufzeit (Ansicht > Skripte in eingebetteten Seiten) */
extern int jsd_frames_erlaubt;
extern void (*jsd_frame_umgebung)(const char* url);          /* Browser: Skript-Lader auf die Adresse des Frames einstellen / (0) zuruecksetzen */
void jsd_frames_starten(struct dom_node* haupt);              /* nach jsd_start: Frames mit Skripten starten */
void jsd_schatten_frei(struct dom_node* wurzel);              /* Hook fuer html_baum_freigeben */
const char* jsd_frame_navigation(struct dom_node** host);     /* Skript im Frame will den Frame zu einer Adresse navigieren (einmalig) */
struct dom_node* jsd_frame_absenden(struct dom_node** host);  /* Skript im Frame hat ein Formular abgesendet (einmalig) */
int  jsd_frame_aktiv(struct dom_node* host);
void jsd_frame_beenden(struct dom_node* host);                /* vor dem Ersetzen des Frame-Inhalts */
void jsd_frame_neu_starten(struct dom_node* host);            /* nach dem Ersetzen: Skripte des neuen Inhalts starten */                  /* Frame hat eine eigene Laufzeit */

int  jsd_fehler_anzahl(void);
const char* jsd_meldungen(void);                              /* console.log und Fehler, Zeilen mit \n */

#endif
