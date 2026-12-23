/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CLIPBOARD_H
#define CLIPBOARD_H

#include <stdint.h>

/*
 * Zwischenablage — eigener kleiner Baustein, wie im Phase-7-Plan
 * (PHASE7_PLAN-1.md, Abschnitt 8) als offener Punkt vorgesehen:
 * "Paint-Auswahl und Notepad koennten sich eine teilen."
 *
 * Genau EIN Inhalt gleichzeitig — entweder Text ODER Bild, nicht
 * beides. Ein neuer Inhalt ersetzt den alten vollstaendig (wie beim
 * echten Windows-Clipboard). Aktuell nur von Paint genutzt (Schritt
 * 6, Auswahl-Werkzeug); Notepad-Anbindung waere derselbe Aufruf,
 * aber bewusst nicht Teil dieser Aenderung — nicht angefragt.
 */

void clipboard_leeren(void);

/* Text */
void clipboard_text_setzen(const char* text);
const char* clipboard_text_lesen(void);   /* NULL, wenn kein Text drin ist */
int  clipboard_ist_text(void);
/* Nov 2026: Text als UTF-8 (Browser). Andere Programme lesen weiterhin Latin-1 ueber clipboard_text_lesen. */
void clipboard_text_setzen_utf8(const char* text);
const char* clipboard_text_lesen_utf8(void);

/* Bild — quelle wird als 2D-Array mit "stride" Elementen pro Zeile
 * gelesen (i.d.R. die Breite der Original-Leinwand, NICHT der
 * Ausschnitt-Breite); (x0,y0) ist die obere linke Ecke des
 * Ausschnitts. Die Zwischenablage kopiert sich den Ausschnitt in
 * einen eigenen, kompakten Puffer — der Aufrufer braucht dafuer
 * selbst keinen Zwischenpuffer anzulegen. */
void clipboard_bild_setzen(const uint32_t* quelle, int32_t stride,
                           int32_t x0, int32_t y0,
                           int32_t breite, int32_t hoehe);
const uint32_t* clipboard_bild_lesen(int32_t* breite, int32_t* hoehe);
                           /* NULL, wenn kein Bild drin ist */
int  clipboard_ist_bild(void);

/* Datei/Ordner — fuer Explorer Kopieren/Ausschneiden/Einfuegen,
 * inklusive Mehrfachauswahl. Es werden nur QUELLPFADE gemerkt (kein
 * Kopierpuffer wie bei Text/Bild) — das eigentliche Kopieren
 * passiert erst beim Einfuegen, direkt auf dem Dateisystem
 * (vfs_kopieren_baum()).
 *
 * clipboard_dateien_start() beginnt eine neue Auswahl (ersetzt eine
 * evtl. vorhandene Datei-Auswahl UND jeden Text/Bild-Inhalt — pro
 * Zwischenablage gilt weiter "genau EIN Inhalt gleichzeitig", wie
 * am Dateianfang beschrieben). Danach ruft man
 * clipboard_datei_hinzufuegen() einmal pro ausgewaehltem Eintrag.
 * ausschneiden=1: Einfuegen soll die Quellen danach entfernen
 * (verschieben statt kopieren).
 */
#define CLIPBOARD_DATEI_MAX 32

void clipboard_dateien_start(int ausschneiden);
int  clipboard_datei_hinzufuegen(const char* voller_pfad, const char* name,
                                 int ist_ordner);
                           /* 0 = ok, -1 = Liste voll oder kein
                            * vorheriges clipboard_dateien_start() */
int  clipboard_datei_anzahl(void);      /* 0, wenn keine Datei-Auswahl in der Ablage */
const char* clipboard_datei_pfad(int index);   /* NULL bei ungueltigem Index */
const char* clipboard_datei_name(int index);
int  clipboard_datei_ist_ordner(int index);
int  clipboard_datei_ist_ausschneiden(void);
int  clipboard_ist_datei(void);         /* 1, wenn mind. ein Eintrag drin ist */

#endif /* CLIPBOARD_H */
