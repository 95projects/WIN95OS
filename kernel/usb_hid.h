/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_HID_H
#define USB_HID_H

#include <stdint.h>

/*
 * USB-HID (Phase 8a, letzter Baustein) — siehe usb_hid.c.
 *
 * Nicht interrupt-getrieben (kein IRQ-Handler fuer USB, siehe
 * uhci.h/xhci.h-Kommentar zu Polling statt echtem Interrupt) —
 * stattdessen regelmaessig aus der Hauptschleife aufgerufen, genau
 * wie die Tastatur-Pufferentnahme dort auch schon passiert.
 */

/* Alle aktiven HID-Geraete auf neue Berichte pruefen und gefundene
 * Maus-/Tastatur-Ereignisse einspeisen (mouse_inject()/
 * keyboard_inject_char()). Sollte oft genug aufgerufen werden, um
 * sich fluessig anzufuehlen — in kernel.c direkt neben der PS/2-
 * Tastaturabfrage passend. */
void usb_hid_poll(void);

/* Geraet an diesem Listenplatz wurde abgezogen: Merker (Touchpad-Pruefung, Tastenzustand) vergessen. */
void usb_hid_slot_freigeben(int geraete_index);

/* Bluetooth-HID: Tastaturbericht im Boot-Format (8 Byte) einspeisen; slot 0..3. */
void usb_hid_boot_tastatur(int slot, const uint8_t* bericht8);
void usb_hid_boot_tastatur_vergessen(int slot);

int usb_hid_tastatur_anzahl(void);   /* angeschlossene USB-Tastaturen (fuer keyboard_physisch_da()) */
#endif /* USB_HID_H */
