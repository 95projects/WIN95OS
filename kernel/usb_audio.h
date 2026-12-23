/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_AUDIO_H
#define USB_AUDIO_H

#include "usb.h"

/*
 * USB-Audio (Audio Class 1.0, nur Wiedergabe) als Backend der Audio-Schicht (audio.h).
 *
 * Unterstuetzt: Geraete mit AudioStreaming-Schnittstelle, PCM 16 Bit, 1 oder 2 Kanaele, Isochron-OUT-Endpunkt,
 * an Controllern mit Isochron-Unterstuetzung (xHCI, OHCI). Abtastraten, die das Geraet nicht kann, werden
 * auf die naechste unterstuetzte Rate umgerechnet (einfach, ohne Filter). Lautstaerke wird in Software angewendet.
 * NICHT unterstuetzt: Audio Class 2.0 (UAC2), Aufnahme, 24/32 Bit, EHCI/UHCI.
 */
int  usb_audio_geraet_pruefen(struct usb_geraet* g);   /* 1 = uebernommen */
void usb_audio_geraet_entfernt(struct usb_geraet* g);
void usb_audio_tick(void);                             /* aus der Hauptschleife: Puffer nachfuellen */

#endif
