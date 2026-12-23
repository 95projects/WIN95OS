/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef NETZWERKORDNER_H
#define NETZWERKORDNER_H

#include <stdint.h>
#include "netdev.h"

/*
 * Netzwerkordner — Server-Seite (Netzwerkordner-Plan, Schritt B+D).
 *
 * Kein SMB (bewusst verworfen, siehe Plan) — ein eigenes, einfaches
 * Dateifreigabe-Protokoll AUF BASIS von GET/POST, dem, was unser
 * bestehender HTTP-Client (http.c) schon kann. Deshalb bewusst KEINE
 * eigenen HTTP-Methoden wie PUT/DELETE: Schritt C (VFS-Netzlaufwerk-
 * Client) kann spaeter http_get()/http_post() direkt wiederverwenden,
 * statt einen zweiten Anfrage-Mechanismus zu brauchen.
 *
 * URL-Schema: "/<aktion>/<laufwerk>:/<rest-des-pfads>" — der Pfad-
 * Teil nach dem Laufwerksbuchstaben verwendet '/' statt '\' (URL-
 * Konvention), wird beim Verarbeiten 1:1 zurueckgewandelt. %XX wird
 * dekodiert (Browser, Leerzeichen). Abfrage-Teil (Nov 2026): nur
 * "ab=", "n=", "neu=" (siehe unten); alles andere wird uebergangen.
 *
 *   GET  /liste/C:/ORDNER          — Verzeichnis auflisten
 *   GET  /liste/C:/ORDNER?ab=N     — (Nov 2026) Seite ab Eintrag N, Schlusszeile
 *                                    "*WEITER*\t<naechstes N>" oder "*ENDE*"
 *   GET  /lesen/C:/ORDNER/DATEI    — Datei lesen (Body = Rohinhalt, in Stuecken gesendet, jede Groesse)
 *   GET  /lesen/...?ab=X&n=Y       — (Nov 2026) nur Y Byte ab Position X (64 Bit)
 *   GET  /groesse/C:/ORDNER/DATEI  — (Nov 2026) Dateigroesse als Dezimalzahl; daran erkennen Clients
 *                                    einen Server mit Bereichen (aeltere antworten 404)
 *   POST /schreiben/C:/ORDNER/DATEI — Datei schreiben (Body = neuer
 *                                      Inhalt, ERSETZT die Datei
 *                                      komplett, kein Anhaengen; hoechstens 64 KB)
 *   POST /schreibenab/...?ab=X[&neu=1] — (Nov 2026) Body an Position X schreiben (neu=1: vorher leeren);
 *                                      so werden grosse Dateien in Stuecken zu je 60000 Byte uebertragen
 *   POST /loeschen/C:/ORDNER/DATEI — Datei ODER leeren Ordner loeschen
 *   POST /umbenennen/C:/ORDNER/ALT — Body = neuer Name (nur der Name,
 *                                      kein Pfad — vfs_rename()-Vertrag,
 *                                      funktioniert deshalb nur
 *                                      innerhalb desselben Ordners)
 *   POST /mkdir/C:/ORDNER/NEU      — Ordner anlegen
 *
 * Antwortformat "/liste": reiner Text, eine Zeile pro Eintrag,
 * "name\tgroesse\tattribute\tdatum\tzeit\n" (groesse dezimal 64 Bit,
 * attribute = 1 Hex-Byte, siehe VFS_ATTR_*, datum/zeit im FAT-Format;
 * die beiden letzten Spalten seit Nov 2026 - aeltere Clients lesen sie
 * nicht). Bewusst kein JSON/XML.
 *
 * Verträglichkeit: Ein aelterer Client (ohne Abfrage-Teil) bekommt das alte Verhalten. Ein neuer Client an einem
 * aelteren Server erkennt ihn am 404 auf "/groesse" und arbeitet wie frueher (ganze Datei im 64-KB-Puffer).
 *
 * Bedienmodell: EIN Request pro angenommener Verbindung (kein
 * Keep-Alive, "Connection: close" in jeder Antwort — passt zu
 * http.c/tcp_annehmen()s Ein-Verbindung-gleichzeitig-Beschraenkung,
 * siehe tcp.h). netzwerkordner_server_bedienen() macht blockierend
 * per Polling GENAU EINEN Annehmen-Verarbeiten-Antworten-Zyklus,
 * muss deshalb wiederholt aus einer Schleife aufgerufen werden
 * (Aufrufer entscheidet ueber Lebensdauer/Abbruch — z.B. ein
 * Shell-Testbefehl fuer diesen Schritt, spaeter ein Hintergrund-Task).
 */

#define NETZWERKORDNER_PORT 8095   /* frei gewaehlt, kein Standard-Port belegt */

void netzwerkordner_server_starten(struct netdev* dev, uint16_t port);
void netzwerkordner_server_stoppen(void);

/* Freigabe auf einen Ordner beschraenken (Systemsteuerung > Dateifreigabe). wurzel == "" oder 0: keine Beschraenkung (altes
 * Verhalten des Shell-Befehls "netzfreigabe"). nur_lesen: schreibende Aktionen werden mit 403 abgelehnt. Setzt den Zaehler zurueck. */
void netzwerkordner_wurzel_setzen(const char* wurzel, int nur_lesen);
uint32_t netzwerkordner_anfragen(void);   /* bearbeitete Anfragen seit wurzel_setzen() */
int netzwerkordner_laeuft(void);

/* Wartet bis zu timeout_ticks auf eine eingehende Verbindung
 * (tcp_annehmen()) und bearbeitet bei Erfolg GENAU EINE Anfrage
 * darauf (parsen, VFS-Operation ausfuehren, Antwort senden,
 * schliessen). Rueckgabe: 1 = eine Verbindung wurde bearbeitet
 * (auch bei einer Fehlerantwort wie 404 — "bearbeitet" heisst nicht
 * zwingend Erfolg), 0 = Timeout, keine eingehende Verbindung. */
int netzwerkordner_server_bedienen(uint64_t timeout_ticks);

/* Als Hintergrund-Task (Systemsteuerung > Dateifreigabe), wahlweise verschluesselt (HTTPS mit der eigenen TLS-Identitaet,
 * tls.c). 0 = gestartet, -1 = Task nicht moeglich, -2 = HTTPS gewuenscht, aber keine eigene Identitaet. Beenden mit
 * netzwerkordner_server_stoppen(). Browser: https://IP:Port/ zeigt den Ordner als Seite (nur lesen), Dateien jeder Groesse
 * werden in Stuecken gesendet. */
int netzwerkordner_dienst_starten(struct netdev* dev, uint16_t port, int tls);
int netzwerkordner_dienst_aktiv(void);
int netzwerkordner_verschluesselt(void);

#endif /* NETZWERKORDNER_H */
