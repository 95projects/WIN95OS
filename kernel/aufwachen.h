/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AUFWACHEN_H
#define AUFWACHEN_H

/*
 * Aufwachen aus dem Standby durch das Mobilfunkmodul (Anruf, auf Wunsch auch SMS). Dez 2026.
 *
 * Nur wenn der Nutzer es unter Systemsteuerung > Mobilfunk eingeschaltet hat. Ablauf (aus s3_geraete.c):
 *   vor dem Abziehen der USB-Geraete: Modem-Anschluss finden (direkt am Root-Port), Remote-Wakeup am Modem einschalten,
 *     ohne SMS-Wunsch dem Modem sagen, SMS nicht zu melden (AT+CNMI);
 *   nach dem Abziehen: Root-Port in den Suspend (xhci_port_suspendieren), PME des Controllers freigeben,
 *     das GPE aus dem _PRW des Controllers in der DSDT freigeben (prw_kern.h);
 *   beim Aufwachen: alles wieder sperren, merken, ob das Modem geweckt hat.
 * Das Modem wird nach dem Aufwachen wie ein neu eingestecktes erkannt und eingerichtet (inklusive SMS-Meldungen).
 *
 * UNGETESTET AUF ECHTER HARDWARE. QEMU weckt nicht per USB-Geraet. Siehe RUHEZUSTAND_STATUS.md.
 */

void aufwachen_vor_usb_ruhen(void);       /* vor usb_s3_ruhen() */
void aufwachen_nach_usb_ruhen(void);      /* nach pci_s3_sichern(), unmittelbar vor dem Einschlafen */
void aufwachen_nach_wecken(void);         /* als Erstes beim Aufwachen (und wenn das Einschlafen scheiterte) */
const char* aufwachen_status_text(void);  /* fuer "Details >>": warum es geht oder nicht, und wer zuletzt geweckt hat */

#endif
