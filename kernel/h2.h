/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef H2_H
#define H2_H

#include <stdint.h>
#include "netdev.h"
#include "tls.h"

/*
 * HTTP/2 (RFC 9113) ueber TLS (ALPN "h2"), mit HPACK (RFC 7541).
 *
 * Anbindung an http.c: http.c baut den Anfragekopf wie bisher als HTTP/1.1-Text; h2_strom_anfrage() wandelt ihn in einen
 * HEADERS-Rahmen (Namen klein, Host -> :authority, Connection/Keep-Alive/Transfer-Encoding entfallen). Die Antwort liefert
 * h2_lesen() als HTTP/1.1-artigen Strom ("HTTP/1.1 200 \r\n", Kopfzeilen, Leerzeile, dann der Koerper, ohne Chunk-Rahmen);
 * das Ende des Stroms (END_STREAM) meldet es wie tls_lesen() mit -2. So bleibt der gesamte Antwortteil von http.c (Weiterleitungen,
 * Content-Encoding, Cookies, Download-Pruefer, Zwischenspeicher) unveraendert.
 *
 * Eine Verbindung traegt mehrere Strome gleichzeitig (Multiplex, bis H2_STROEME_JE_VERB): Anfragen verschiedener Tasks laufen
 * auf derselben TLS-Verbindung. Alle E/A auf einer Verbindung geschehen unter einer Sperre (mbedTLS ist je Sitzung nicht
 * nebenlaeufig); wer lesen will und die Sperre nicht bekommt, meldet "noch nichts" (0), der Halter verteilt die Rahmen.
 *
 * Flusskontrolle: eigene Fenster 128 KB je Strom (wird beim Lesen durch den Aufrufer nachgefuellt, also echter Gegendruck),
 * Verbindungsfenster 1 MB; gesendet wird innerhalb der Fenster des Servers (grosse POST-Koerper).
 * Nicht umgesetzt: Server-Push (abgeschaltet: SETTINGS_ENABLE_PUSH=0), Prioritaeten, Erweitertes CONNECT, h2c.
 */

#define H2_STROEME_JE_VERB 8

int  h2_verbindung_finden(struct netdev* dev, const char* host, uint16_t port);                  /* offene, brauchbare Verbindung mit Platz fuer einen Strom, sonst -1 */
int  h2_verbindung_neu(struct netdev* dev, tls_handle th, const char* host, uint16_t port);      /* nach ALPN "h2": Vorspann + SETTINGS senden; -1 = kein Platz/Fehler (th wird dann geschlossen) */
int  h2_strom_anfrage(int v, const char* anfrage_text, int len, const void* body, uint32_t body_len);   /* >= 0 Strom; -1 Fehler */
int  h2_lesen(int s, void* puf, uint16_t max);   /* >0 Bytes, 0 nichts da, -2 Ende, -1 Fehler/zurueckgesetzt */
void h2_strom_fertig(int s);                     /* Strom freigeben; war er nicht zu Ende gelesen, folgt RST_STREAM (CANCEL) */
void h2_alle_schliessen(void);                   /* alle Verbindungen (GOAWAY, TLS zu) */
void h2_aufraeumen(void);                        /* lange unbenutzte Verbindungen schliessen */
int  h2_statistik(int* verbindungen, int* stroeme, int* gesamt_stroeme);

#endif
