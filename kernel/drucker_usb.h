/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DRUCKER_USB_H
#define DRUCKER_USB_H

#include <stdint.h>

struct usb_geraet;   /* siehe usb.h — Vorwaertsdeklaration, gleiches
                       * Muster wie usb_hub.h/usb_msc.h */

/*
 * USB-Druckertreiber (Phase 9.5, Drucker-Abschnitt, zweiter/
 * ergaenzender Weg neben dem Netzwerk-Treiber in drucker_ipp.h)
 *
 * Erkennt USB-Drucker-Klassengeraete (Interface-Klasse 0x07
 * "Printer", Subklasse 0x01 "Printer", Protokoll 0x01
 * "Unidirectional" oder 0x02 "Bidirectional") und sendet Auftraege
 * roh ueber den Bulk-OUT-Endpunkt — genau das Bulk-Transfer-Muster
 * aus usb_msc.c, nur ohne SCSI-Befehlssatz darueber (ein Druckauftrag
 * ist einfach ein Strom roher Bytes zum Drucker, kein
 * Kommando/Antwort-Protokoll wie bei Mass Storage).
 *
 * WICHTIGE, EHRLICHE EINSCHRAENKUNG: das funktioniert nur bei
 * Druckern, die PCL oder PostScript verstehen — praktisch nur
 * (meist aeltere/Business-) Laserdrucker. Die allermeisten
 * Tintenstrahldrucker der letzten ~15 Jahre sprechen NUR proprietaere,
 * unveroeffentlichte Rasterprotokolle und wuerden mit diesem Treiber
 * nichts Sinnvolles drucken (siehe drucker_ipp.h — der Netzwerk-Weg
 * ueber IPP/AirPrint funktioniert auf MEHR echten Druckern). Dieser
 * Treiber ist eine ehrliche, funktionierende Ergaenzung fuer den
 * Teil der Druckerlandschaft, der ihn sinnvoll nutzen kann — keine
 * Behauptung, dass er mit jedem USB-Drucker funktioniert.
 *
 * Es wird kein eigenes PCL/PostScript erzeugt — reiner Text wird nur
 * mit CRLF-Zeilenenden (die die meisten PCL/PS-Drucker fuer rohen
 * Text erwarten) und einem abschliessenden Seitenvorschub (Form
 * Feed) versehen. Kein Seitenlayout, keine Schriftgroesse/-art,
 * keine Formatierung — bewusst minimal (ein "raw text job", wie ihn
 * z.B. `lpr -o raw` an einen PCL-Drucker schickt).
 *
 * Nur EIN Drucker gleichzeitig unterstuetzt (wie die meisten anderen
 * Geraete-Zustaende in diesem Projekt — Akkustand, Deckelschalter
 * etc.) — ein zweiter angeschlossener USB-Drucker wuerde den ersten
 * schlicht ersetzen.
 */

/* Von usb.c aufgerufen, sobald ein enumeriertes Geraet die passende
 * Interface-Klasse/-Subklasse/-Protokoll meldet — kein manueller
 * Aufruf noetig. */
void usb_drucker_geraet_gefunden(struct usb_geraet* g);
void usb_drucker_geraet_entfernt(struct usb_geraet* g);   /* Hot-Plug: abgezogen */

/* 1 = ein USB-Drucker ist aktuell angeschlossen/erkannt. */
int usb_drucker_verfuegbar(void);

/* Sendet 'text' als rohen Druckauftrag (CRLF-Umwandlung + Form Feed
 * am Ende, siehe oben) ueber den Bulk-OUT-Endpunkt. Rueckgabe: 0 =
 * gesendet, -1 = Fehler — fehler_out bekommt in jedem Fall eine
 * kurze, verstaendliche Meldung (Design-Regel 5). */
int usb_drucker_senden(const char* text, int text_len,
                       char* fehler_out, int fehler_max);

/* Fertige Druckdaten unveraendert senden (Rueckgabe wie oben). */
int usb_drucker_roh_senden(const uint8_t* daten, int n, char* fehler_out, int fehler_max);

#endif /* DRUCKER_USB_H */
