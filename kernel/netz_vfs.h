/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef NETZ_VFS_H
#define NETZ_VFS_H

#include <stdint.h>
#include "netdev.h"
#include "vfs.h"

/*
 * Netzwerkordner — VFS-Anbindung, Client-Seite (Netzwerkordner-Plan,
 * Schritt C).
 *
 * Reine Backend-Funktionen fuer vfs.c s "ist das ein Netzlaufwerk?"-
 * Abzweig (siehe dort) — kennt selbst nichts von Laufwerksbuchstaben
 * oder FAT32, nur "Server-IP/Port + VFS-Pfad". Baut auf http_get()/
 * http_post() auf (kein eigener Netzwerkcode), spricht also exakt
 * das Protokoll aus netzwerkordner.c.
 *
 * Vereinfachungen (bewusst, siehe jeweils an der Stelle in netz_vfs.c):
 *   - Eine Datei wird bei netz_vfs_open() KOMPLETT heruntergeladen
 *     (kein Byte-Range-Streaming — unser Protokoll aus Schritt B
 *     kennt keine Teilanfragen). netz_vfs_read() liest danach nur
 *     noch aus dem Speicher. Groesse dadurch auf
 *     NETZ_VFS_PUFFER_GROESSE begrenzt (siehe .c) — dieselbe
 *     Groessenordnungs-Einschraenkung wie schon serverseitig in
 *     netzwerkordner.c dokumentiert.
 *   - Schreiben sammelt sich im Speicher und geht erst bei
 *     netz_vfs_close() als EIN POST /schreiben raus (unser Protokoll
 *     kennt kein Anhaengen/Teilschreiben) — mehrere vfs_write()-
 *     Aufrufe auf dieselbe Datei funktionieren trotzdem korrekt,
 *     weil sie erst beim Schliessen zusammengefasst werden.
 *   - Nur wenige gleichzeitig offene Netzwerk-Dateien/-Verzeichnisse
 *     (NETZ_VFS_MAX_DATEIEN/NETZ_VFS_MAX_VERZEICHNISSE in .c) — passt
 *     zur selben bewussten "eine Verbindung gleichzeitig"-Haltung
 *     wie schon bei tcp_listen()/tcp_annehmen() (Schritt A).
 *   - Kein eigener /stat-Endpunkt im Protokoll: netz_vfs_exists()/
 *     netz_vfs_stat() fragen stattdessen /liste des Elternordners ab
 *     und suchen den Namen darin — ein zusaetzlicher Netzwerk-
 *     Umlauf, aber kein neuer Server-Endpunkt noetig.
 *   - Datum/Uhrzeit werden vom Protokoll aktuell nicht uebertragen
 *     (Schritt B liefert nur name/groesse/attribute) — vfs_dirent.date/
 *     .time sind bei Netzwerkeintraegen immer 0.
 *
 * fd/dh sind IMMER die von vfs.c bereits vergebenen Deskriptoren
 * (open_files[]/open_dirs[]-Index) — dieses Modul fuehrt intern eine
 * EIGENE, kleine Kontext-Tabelle, verknuepft per fd/dh, kennt sonst
 * nichts von vfs.c s internen Strukturen.
 */

/* Nov 2026: Gegenstellen ab Stufe 3 verstehen Bereiche ("groesse", "lesen?ab=&n=", "schreibenab?ab=", "liste?ab=").
 * Dann wird nichts mehr ganz in den Speicher geladen: Dateien beliebiger Groesse (auch ueber 4 GB), Ordner beliebig
 * vieler Eintraege, Datum/Uhrzeit in der Liste. Aeltere Gegenstellen erkennt netz_vfs_open() daran, dass sie "groesse"
 * nicht kennen - fuer sie gilt das alte Verfahren unten (ganze Datei, hoechstens 64 KB). */
void netz_vfs_init(void);

/* Datei komplett laden (GET /lesen/...). groesse_out = tatsaechliche
 * Dateigroesse (kann > NETZ_VFS_PUFFER_GROESSE sein — dann wird
 * abgeschnitten geladen, siehe .c). 0 = Erfolg, -1 = Fehler (nicht
 * gefunden/Netzwerkfehler/keine freien Kontexte). */
int  netz_vfs_open(int fd, struct netdev* dev, const uint8_t ip[4], uint16_t port,
                   const char* pfad, uint64_t* groesse_out);

/* Liest aus dem bei netz_vfs_open() geladenen Speicherpuffer — KEIN
 * weiterer Netzwerkzugriff. Rueckgabe wie vfs_read(). */
int  netz_vfs_read(int fd, uint64_t position, void* buf, uint32_t count);

/* Schreibt in den Speicherpuffer (waechst bis NETZ_VFS_PUFFER_GROESSE,
 * siehe .c), markiert den Kontext als veraendert. Geht erst bei
 * netz_vfs_close() tatsaechlich uebers Netz raus. */
int  netz_vfs_write(int fd, uint64_t position, const void* buf, uint32_t count);

/* Bei Aenderung: kompletter Pufferinhalt per POST /schreiben, dann
 * den Kontext freigeben — unabhaengig vom Ergebnis (siehe .c). */
void netz_vfs_close(int fd, struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad);

/* Verzeichnisauflistung laden (GET /liste/...). 0 = Erfolg, -1 = Fehler. */
int  netz_vfs_opendir(int dh, struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad);
int  netz_vfs_readdir(int dh, struct vfs_dirent* out);   /* 0 = Eintrag, -1 = Ende */
void netz_vfs_closedir(int dh);

/* Einzeloperationen — jede genau EIN POST, kein offener Kontext. */
int  netz_vfs_create(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad);
int  netz_vfs_delete(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad);   /* -2 = Ordner nicht leer, wie vfs_delete() */
int  netz_vfs_rename(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* alt_pfad, const char* neuer_name);
int  netz_vfs_mkdir(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad);
int  netz_vfs_exists(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad);
int  netz_vfs_stat(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad, struct vfs_dirent* out);

#endif /* NETZ_VFS_H */
