/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_MIKRO_H
#define USB_MIKRO_H

#include "usb.h"
#include <stdint.h>

/*
 * USB-Mikrofon (Audio Class 1.0, Isochron-IN) - in erster Linie das Mikrofon einer USB-Webcam.
 *
 * Unterstuetzt: AudioStreaming-Schnittstelle mit Isochron-IN-Endpunkt, PCM 16 Bit, 1 oder 2 Kanaele, xHCI.
 * Abtastrate und Kanalzahl werden in Software auf die gewuenschten Werte umgerechnet (Nearest-Sample, ohne Filter).
 * NICHT unterstuetzt: Audio Class 2.0, 24/32 Bit, Lautstaerke-/Stumm-Steuerung des Geraets (keine Regler),
 * EHCI/OHCI/UHCI. Ist keine andere Aufnahmequelle (HDA/AC'97) da, dient das Mikrofon auch dem Rekorder.
 */
int  usb_mikro_pruefen(struct usb_geraet* g);      /* 1 = Mikrofon gefunden (noch nicht geoeffnet) */
void usb_mikro_entfernt(struct usb_geraet* g);
void usb_mikro_tick(void);                         /* Hauptschleife: Pakete abholen */
int  usb_mikro_verfuegbar(void);
const char* usb_mikro_quelle(void);                /* "USB-Kamera-Mikrofon" */
int  usb_mikro_oeffnen(uint32_t rate, uint8_t kanaele);   /* 0 ok, -1 nicht moeglich, -2 belegt */
int  usb_mikro_oeffnen_adresse(uint8_t adresse, uint32_t rate, uint8_t kanaele);   /* das Mikrofon dieses USB-Geraets */
int  usb_mikro_hat(uint8_t adresse);
int  usb_mikro_lesen(void* ziel, uint32_t max);    /* Bytes (16 Bit), 0 = noch nichts */
void usb_mikro_schliessen(void);
int  usb_mikro_offen(void);

#endif
