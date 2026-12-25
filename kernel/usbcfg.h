/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USBCFG_H
#define USBCFG_H

/*
 * Win95OS — xHCI-BIOS-Handoff vs. BIOS-PS/2-Emulation
 *
 * Manche BIOS/UEFI-Firmware (Ruecksprache mit dem Nutzer: ein Intel-
 * Board mit eingeschalteter "PS/2 Emulation"-Option) uebersetzt USB-
 * Tastatur/Maus per SMM-Firmware-Code in PS/2-Signale, DAMIT ein
 * Betriebssystem ganz ohne eigenen USB-Treiber trotzdem Eingaben
 * bekommt. Das funktioniert nur, solange die Firmware die Kontrolle
 * ueber den xHCI-Controller behaelt.
 *
 * xhci_init() macht aber unbedingt einen "BIOS-Handoff" (siehe
 * bios_handoff() in xhci.c) — entzieht der Firmware genau diese
 * Kontrolle, um selbst sicher auf den Controller zugreifen zu
 * koennen. Das ist Standardverhalten (jeder echte USB-Treiber macht
 * das so), zerstoert dabei aber unweigerlich die BIOS-PS/2-Emulation
 * — auf Systemen, deren EIGENER USB-HID-Treiber (usb_hid.c) das
 * Geraet danach nicht zuverlaessig genauso gut uebernimmt, verliert
 * der Nutzer damit faktisch Tastatur/Maus.
 *
 * Der Mittelweg (Ruecksprache mit dem Nutzer): xHCI/UHCI standardmaessig
 * NUR dann initialisieren, wenn die PS/2-Maus beim Init NICHT mit
 * einem echten ACK geantwortet hat (siehe mouse_ps2_bestaetigt(),
 * mouse.h) — d.h. wenn es offenbar KEINE funktionierende PS/2-
 * Eingabe gibt, für die es sich lohnen würde, sie zu riskieren.
 * Funktioniert die PS/2-Maus bereits, wird USB uebersprungen, es sei
 * denn, dieser Schalter hier ist explizit gesetzt — dann ist es eine
 * bewusste, vom Nutzer getroffene Entscheidung (z.B. weil er einen
 * USB-Stick fuer Massenspeicher braucht), keine automatische, die
 * ihm ungefragt die Eingabegeraete kaputt macht. "Der Nutzer hat das
 * letzte Wort, immer."
 *
 * NUR die Tastatur wird NICHT mit einbezogen (siehe
 * keyboard_init_sanft(), keyboard.c): die liest nur das PS/2-
 * Controller-Konfigurationsbyte, ohne das eigentliche Geraet zu
 * befragen — kein vergleichbar verlaessliches ACK-Signal verfuegbar,
 * ohne eine eigene Identify/Echo-Anfrage an die Tastatur
 * nachzuruesten (bewusst nicht Teil dieser Aenderung, siehe
 * USBCFG_STATUS.md fuer die Einordnung).
 */

#define USBCFG_PFAD "C:\\WIN95OS\\SYSTEM\\USBCFG.DAT"
#define USBCFG_PFAD_ALT "C:\\SYSTEM\\USBCFG.DAT"   /* bis 23.10.2026 */

struct usb_einstellungen {
    int usb_trotz_ps2_erzwingen;   /* Standard AUS (0) — siehe oben */
};

/* Laedt die Einstellungen, oder setzt die sichere Vorgabe (0), falls
 * noch keine Datei existiert oder sie beschaedigt/falsch gross ist —
 * genau wie bei update_einstellungen_laden() (update.h), kein
 * Fehlerfall, ganz normaler Zustand vor der ersten Aenderung. */
int usb_einstellungen_laden(struct usb_einstellungen* out);
int usb_einstellungen_speichern(const struct usb_einstellungen* e);

#endif /* USBCFG_H */
