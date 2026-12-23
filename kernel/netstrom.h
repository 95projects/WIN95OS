/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef NETSTROM_H
#define NETSTROM_H
#include <stdint.h>
/*
 * Langlebige Netzverbindungen fuer die Seiten-Skripte: WebSocket (RFC 6455), Server-Sent-Events und fortlaufende (nicht zwischengespeicherte) HTTP-
 * Antworten fuer fetch(). Jede Verbindung hat eine eigene Kernel-Task (kooperativ, siehe netdev_koop_anmelden), die verbindet, die Anfrage schickt,
 * Antwortkopf und -koerper bzw. WebSocket-Rahmen liest und die Daten als Nachrichten in eine Warteschlange stellt. Das Skript holt sie ab
 * (D.sstatus/D.sholen) und wird ueber ns_ereignis_holen() aus der Hauptschleife benachrichtigt.
 *
 * Zustaende: 0 verbindet, 1 offen (Antwortkopf da / WebSocket offen), 2 geschlossen (sauber oder Ende des Koerpers), 3 Fehler.
 * Nachrichtenarten (typ): 1 Text (WebSocket), 2 Binaer (WebSocket) bzw. Koerperstueck (HTTP).
 */
#define NS_HTTP 1
#define NS_WS   2

/* art, url (http/https/ws/wss), methode (HTTP), zusatz = bereinigte Kopfzeilen mit \r\n (oder 0), body, protokolle (WebSocket, Komma-Liste), herkunft (fuer
 * "Origin"), mit_cookies (1 = Cookie-Kopf aus dem Cookie-Speicher). Rueckgabe: Verbindungsnummer > 0 oder 0 (kein Platz/Fehler). */
int  ns_oeffnen(int art, const char* url, const char* methode, const char* zusatz, const void* body, int body_len, const char* protokolle, const char* herkunft, int mit_cookies);
int  ns_info(int id, int* zustand, int* status, int* close_code, int* wartend);   /* 0 = ungueltige Nummer */
const char* ns_kopf(int id);       /* Antwortkopf (ohne Statuszeile), Zeilen mit \r\n */
const char* ns_fehler(int id);
const char* ns_protokoll(int id);  /* ausgehandeltes Unterprotokoll (WebSocket) */
const char* ns_url(int id);
/* Naechste Nachricht; Rueckgabe 1 = da (Puffer gehoert dem Aufrufer: kfree), 0 = keine */
int  ns_holen(int id, int* typ, uint8_t** daten, uint32_t* len);
int  ns_senden(int id, const void* daten, uint32_t len, int text);   /* WebSocket; 1 = angenommen */
void ns_schliessen(int id, int code, const char* grund);
void ns_freigeben(int id);        /* nach dem Lesen des Endes: Nachrichten verwerfen, Platz freigeben (bricht noch laufende ab) */
void ns_alle_beenden(void);       /* Seitenwechsel */
int  ns_ereignis_holen(void);     /* Hauptschleife: Nummer einer Verbindung mit neuen Daten/neuem Zustand (Marke wird geloescht), sonst 0 */
#endif
