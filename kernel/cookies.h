/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef COOKIES_H
#define COOKIES_H
/*
 * Cookie-Speicher des Browsers (Skripte und Seitenabrufe teilen ihn). Vereinfachungen (ehrlich): kein SameSite, kein Public-Suffix-Abgleich
 * (nur: Domain braucht einen Punkt und muss ein Ende des Hosts sein), Pfad-Abgleich als Praefix, hoechstens 400 Cookies, Name + Wert bis 4096 Zeichen
 * (RFC 6265), Cookie-Kopfzeile bis ca. 8 KB. Cookies mit Ablaufdatum liegen in C:\WIN95OS\COOKIES.DAT und ueberleben den Neustart; Sitzungscookies nur bis zum Abschalten.
 * "Secure" wird nur ueber https mitgeschickt, "HttpOnly" ist fuer Skripte unsichtbar.
 */
extern int cookies_senden_aus;   /* 1 = Anfrage ohne Cookies (weder senden noch speichern), z.B. seitenuebergreifende Skriptanfrage */
void cookies_init(void);   /* haengt sich in http.c ein */
/* Skriptzugriff (document.cookie) fuer die Seite mit dieser Adresse */
int  cookies_js_lesen(const char* url, char* out, int max);
void cookies_js_setzen(const char* url, const char* zeile);
void cookies_alle_loeschen(void);
int  cookies_anzahl(void);
#endif
