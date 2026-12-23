/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VNCSERVER_H
#define VNCSERVER_H

#include <stdint.h>

/*
 * Bildschirmfreigabe: ein VNC-Server (RFB 3.3/3.7/3.8), der den Bildschirm von Win95OS fuer einen
 * Betrachter im Netzwerk freigibt. Es ist immer nur EIN Betrachter gleichzeitig verbunden.
 *
 * Bewusste Grenzen (siehe FREIGABE_STATUS.md): keine Verschluesselung (nur das VNC-Kennwort-
 * Verfahren, das nur die ersten 8 Zeichen auswertet), nur die Kodierungen Raw und Hextile,
 * und der TCP-Stapel ist schlicht (ein Segment nach dem anderen) - das Bild kommt also
 * eher ruhig als flott an. Der eine TCP-Lauscher des Systems wird mit dem Netzwerkordner-Server
 * geteilt: wer zuletzt startet, gewinnt.
 */

#define VNC_PORT_STANDARD 5900

int  vnc_server_starten(uint16_t port, const char* kennwort, int nur_ansicht);   /* 0 = Task gestartet */
void vnc_server_stoppen(void);
void vnc_server_trennen(void);              /* nur den aktuellen Betrachter trennen */
int  vnc_server_laeuft(void);               /* Lauscher-Task aktiv? */
int  vnc_server_verbunden(void);            /* Betrachter verbunden? */
const char* vnc_server_status(void);        /* deutscher Kurztext (mit tr() uebersetzen) */
uint32_t vnc_server_version(void);          /* aendert sich bei jeder Zustandsaenderung */
uint32_t vnc_server_bytes(void);            /* gesendete Bytes der aktuellen/letzten Sitzung (in KiB) */
int  vnc_server_strgaltentf_abholen(void);  /* 1 = Betrachter hat Strg+Alt+Entf gedrueckt (einmalig) */

#endif
