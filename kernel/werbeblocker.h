/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WERBEBLOCKER_H
#define WERBEBLOCKER_H

/*
 * Win95OS - Werbeblocker des Browsers (Ansicht -> Werbeblocker ausschalten/einschalten).
 *
 * Drei Dinge, alle bewusst einfach und sichtbar:
 *  1. Anfragefilter: Skripte, Stylesheets, Bilder und fetch()/XHR an bekannte Werbe-Hosts (und URL-Muster) werden nicht gesendet.
 *     Die Adresse der Seite selbst wird NIE blockiert - wer eine Werbe-Adresse oeffnen will, kann das.
 *  2. Ausblenden: CSS-Regeln fuer leere Werbe-Rahmen (nur wenn der Blocker an ist).
 *  3. Player-Antwort (YouTube u.ae.): die Werbefelder der JSON-Antwort ("adPlacements", "playerAds", "adSlots", ...) werden laengengleich
 *     unkenntlich gemacht, bevor der Player sie liest. Das ist KEINE Garantie: YouTube aendert das Format, und eingebettete Werbung im
 *     Videostrom selbst kann kein Filter erkennen.
 *
 * Eigene Eintraege: C:\WIN95OS\WERBEBLOCKER.TXT, eine Zeile je Eintrag: "host.de" (Host und alle Unterhosts) oder "/pfadteil" (Teil der Adresse);
 * Zeilen mit # sind Kommentar. Die Datei wird beim Einschalten und beim Start gelesen.
 */

int  wb_aktiv(void);
void wb_setzen(int an);
int  wb_blockiert(const char* url);               /* 1 = die Anfrage soll nicht gesendet werden (ohne Zaehlen) */
void wb_zaehlen(void);
unsigned wb_anzahl(void);                         /* seit dem letzten wb_zaehler_null() */
void wb_zaehler_null(void);
const char* wb_css(void);                         /* Regeln zum Ausblenden (immer "" bei ausgeschaltetem Blocker) */
/* Antwort von url (buf, n Bytes, in-place) von Werbefeldern befreien, wenn url zu einem Player-Pfad gehoert. Rueckgabe: Anzahl unkenntlich gemachter Felder. */
int  wb_antwort_filtern(const char* url, char* buf, unsigned n);
void wb_liste_laden(void);

#endif
