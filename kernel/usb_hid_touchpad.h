/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_HID_TOUCHPAD_H
#define USB_HID_TOUCHPAD_H

#include <stdint.h>

struct usb_geraet;

/*
 * USB/HID-Touchpad (moderne "Precision Touchpads", z.B. auf neueren
 * Laptops statt eines PS/2-Synaptics-Touchpads wie in touchpad.c) —
 * Ergaenzung zu Phase 9.5, Abschnitt 3.1 (Ruecksprache mit dem
 * Nutzer: eigenes Laptop hat kein PS/2-Touchpad).
 *
 * GRUNDSAETZLICHER UNTERSCHIED zu touchpad.c: ein PS/2-Synaptics-
 * Touchpad benutzt IMMER dasselbe, fest dokumentierte Bit-Layout
 * (siehe touchpad.h) — ein Byte-Offset-Hardcoding wie dort ist
 * moeglich, WEIL alle Synaptics-PS/2-Geraete dasselbe Protokoll
 * sprechen. Ein USB/HID-Touchpad beschreibt sein Berichtsformat
 * dagegen SELBST, geraeteabhaengig, ueber einen HID-Report-
 * Deskriptor (das ist genau der Grund, warum Windows/Linux dafuer
 * einen generischen HID-Parser brauchen, keine feste Tabelle) —
 * Byte-Offsets fest hinzuschreiben waere hier schlicht falsch, sie
 * unterscheiden sich von Hersteller zu Hersteller. Deshalb: ein
 * MINIMALER HID-Report-Deskriptor-Parser (siehe usb_hid_touchpad.c),
 * der genau die Felder sucht, die ein "Windows Precision Touchpad"
 * laut Microsofts eigener Spezifikation hat:
 *   - Usage Page Digitizer (0x0D), Usage Tip Switch (0x42) — Finger
 *     aufgelegt?
 *   - Usage Page Generic Desktop (0x01), Usage X (0x30) / Y (0x31) —
 *     Fingerposition (absolut, wir werten wie beim PS/2-Touchpad nur
 *     DELTAS zwischen aufeinanderfolgenden Berichten aus)
 *   - Usage Page Button (0x09), Usage 1 — physischer Klick
 *     ("Clickpad", die ganze Flaeche ist der Knopf, bei praktisch
 *     allen modernen Touchpads so)
 *
 * NICHT unterstuetzt in dieser ersten Fassung (siehe .c fuer Details
 * je Einschraenkung):
 *   - Echtes Mehrfinger-Scrollen/Zoomen — nur der ERSTE Kontakt wird
 *     ausgewertet, genau wie beim PS/2-Touchpad
 *   - Array-Felder mit Usage-Minimum/Maximum ueber mehrere Bits
 *     hinweg, Push/Pop, Delimiter — im Parser bewusst ausgelassen,
 *     deckt aber den in der Microsoft-PTP-Spezifikation ueblichen
 *     einfachen Fall ab (ein Report-Count-1-Feld pro Usage)
 *   - I2C-HID (manche neuere Laptops binden das Touchpad ueber I2C
 *     statt USB an) — nur USB, siehe Ruecksprache. Falls das
 *     tatsaechliche Geraet I2C-HID ist, wird es hierueber gar nicht
 *     erst sichtbar (kein USB-Geraet), siehe HID_TOUCHPAD_STATUS.md
 *
 * KOMPLETT UNGETESTET — kein Zugriff auf echte HID-Touchpad-Hardware
 * oder deren Report-Deskriptor in dieser Sitzung moeglich. Siehe
 * HID_TOUCHPAD_STATUS.md fuer alles, was beim ersten echten Test zu
 * pruefen ist.
 */

/* Beim Enumerieren eines HID-Geraets (Klasse 0x03) OHNE Boot-Protocol
 * versucht: HID-Report-Deskriptor abholen (GET_DESCRIPTOR), minimal
 * parsen, nach X/Y/TipSwitch suchen. device_index = Index in der
 * USB-Geraeteliste (siehe usb.h:usb_geraet_get()) — die Zuordnung
 * bleibt darueber bestehen, unabhaengig von USB-Adresse/Handle. */
void usb_hid_touchpad_pruefen(int device_index, struct usb_geraet* g);

/* 1 = fuer dieses Geraet wurde erfolgreich ein Touchpad erkannt
 * (X, Y und TipSwitch alle im Report-Deskriptor gefunden). */
int usb_hid_touchpad_erkannt(int device_index);
int usb_hid_touchscreen_erkannt(int device_index);   /* Teilmenge davon: Touchscreen statt Touchpad */

/* Geraet abgezogen: Touchpad-Zustand an diesem Listenplatz verwerfen. */
void usb_hid_touchpad_vergessen(int device_index);

/* Einen frisch abgeholten Interrupt-Bericht verarbeiten — dieselbe
 * Aufrufstelle wie fuer Boot-Protocol-Maus/Tastatur, siehe
 * usb_hid_poll() in usb_hid.c. */
void usb_hid_touchpad_bericht_verarbeiten(int device_index, const uint8_t* bericht, int laenge);

/* Periodisch aus der Hauptschleife aufrufen (wie touchpad_tick()) —
 * macht die Tippen-als-Klick-Erkennung fuer den Fenstermanager
 * sichtbar (siehe .c fuer die Begruendung, identisch zu
 * touchpad.c/touchpad_tick()). Wirkungslos ohne erkanntes Geraet. */
void usb_hid_touchpad_tick(void);

/* Nov 2026: Berichtsmodus. Ein HID-Geraet, dessen Report-Deskriptor ein Touchpad/einen Touchscreen oder eine Maus
 * enthaelt (auch zusammen mit einer Tastatur in derselben Schnittstelle, wie beim Surface Type Cover), wird statt im
 * Boot-Protokoll im Berichtsmodus betrieben (SET_PROTOCOL Report, Eingabemodus gesetzt). Dann liefert diese Funktion
 * die geparsten Felder, sonst 0. */
struct hid_touch_felder;
const struct hid_touch_felder* usb_hid_berichtsmodus(int device_index);
/* Diagnosezeile fuer den Hardwarebericht (0 = nichts zu melden) */
int usb_hid_diagnose(int device_index, char* puffer, int max);

#endif /* USB_HID_TOUCHPAD_H */
