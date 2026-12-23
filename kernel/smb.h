/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SMB_H
#define SMB_H

#include <stdint.h>
#include "netdev.h"
#include "vfs.h"

/*
 * SMB-Client: bindet Windows-Freigaben, Samba und NAS-Geraete als Netzlaufwerk ein (\\Server\Freigabe).
 *
 * Was es kann: SMB 2.0.2 / 2.1 ueber TCP (Port 445), Anmeldung mit NTLMv2 (Benutzer + Kennwort, oder ohne Benutzer als
 * Gast), Nachrichtensignatur (HMAC-SHA256), Lesen, Schreiben, Auflisten, Anlegen, Loeschen, Umbenennen, Ordner anlegen.
 *
 * Bewusste Grenzen (ehrlich, nichts davon geschieht still):
 *   - Kein SMB 1 (von Windows seit Jahren abgeschaltet) und kein SMB 3 (Verschluesselung/AES-CMAC fehlen). Ein Server, der
 *     SMB 2.0.2/2.1 verweigert, wird mit einer klaren Meldung abgelehnt. Windows, Samba und gaengige NAS antworten auf 2.x.
 *   - Kein Kerberos, keine Domaenenanmeldung ueber Domaenencontroller-Tickets: nur NTLMv2.
 *   - Namen loesen nur per DNS (oder IP). NetBIOS-Namen ("MEINPC") ohne DNS-Eintrag finden wir nicht.
 *   - Signaturen der Antworten werden nicht geprueft (eigene Anfragen werden signiert, wenn der Server es anbietet).
 *   - Der TCP-Stapel schickt Stop-and-Wait mit 536-Byte-Haeppchen: Dateien gehen, aber langsam (siehe tcp.h).
 *   - Eine Sitzung (eigene TCP-Verbindung) je Laufwerk, hoechstens SMB_MAX_SITZUNGEN gleichzeitig.
 *   - Dateipositionen und -groessen sind 32 Bit (wie im ganzen VFS).
 *
 * Einbindung ins VFS: vfs_netzlaufwerk_mounten() bekommt statt eines Ports den "Pseudo-Port" SMB_PORT_BASIS + Sitzungsplatz.
 * netz_vfs.c erkennt ihn mit smb_ist_port() und reicht die Aufrufe hierher weiter (Win95OS-Ordnerfreigabe nutzt echte Ports).
 */

#define SMB_PORT_STANDARD 445
#define SMB_PORT_BASIS    0xE000
#define SMB_MAX_SITZUNGEN 4

static inline int smb_ist_port(uint16_t port) { return port >= SMB_PORT_BASIS && port < SMB_PORT_BASIS + SMB_MAX_SITZUNGEN; }

/*
 * Verbindung herstellen. host nur zur Anzeige und fuer den UNC-Pfad (IP-Text genuegt). benutzer == "" = Gast/anonym.
 * Bei Erfolg 0 und *pseudo_port gesetzt; sonst -1 und fehler enthaelt einen lesbaren Satz.
 */
int  smb_verbinden(struct netdev* dev, const uint8_t ip[4], uint16_t tcp_port, const char* host, const char* freigabe,
                   const char* benutzer, const char* kennwort, uint16_t* pseudo_port, char* fehler, int fehler_max);
void smb_trennen(uint16_t pseudo_port);

/* "\\host\freigabe" fuer die Anzeige; 0 wenn die Sitzung nicht (mehr) existiert */
int  smb_beschreibung(uint16_t pseudo_port, char* aus, int max);

/* Dieselbe Schnittstelle wie die netz_vfs_*-Funktionen; netz_vfs.c verteilt hierher. Pfade sind VFS-Pfade ("Z:\ordner\datei"). */
int  smb_besitzt_fd(int fd);
int  smb_besitzt_dh(int dh);
int  smb_open(int fd, uint16_t port, const char* pfad, uint64_t* groesse_out);
int  smb_read(int fd, uint64_t position, void* buf, uint32_t count);
int  smb_write(int fd, uint64_t position, const void* buf, uint32_t count);
void smb_close(int fd);
int  smb_opendir(int dh, uint16_t port, const char* pfad);
int  smb_readdir(int dh, struct vfs_dirent* out);   /* 0 = Eintrag, -1 = Ende */
void smb_closedir(int dh);
int  smb_create(uint16_t port, const char* pfad);
int  smb_delete(uint16_t port, const char* pfad);   /* -2 = Ordner nicht leer */
int  smb_rename(uint16_t port, const char* alt_pfad, const char* neuer_name);
int  smb_mkdir(uint16_t port, const char* pfad);
int  smb_exists(uint16_t port, const char* pfad);
int  smb_stat(uint16_t port, const char* pfad, struct vfs_dirent* out);

#endif
