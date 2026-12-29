/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MOUSE_H
#define MOUSE_H

#include <stdint.h>

/*
 * PS/2 Maus-Treiber
 *
 * Kommuniziert über den 8042 Controller (Port 0x60/0x64).
 * Die Maus sendet 3-Byte-Pakete:
 *   Byte 0: Buttons + Flags (Y overflow, X overflow, Y sign, X sign, 1, Middle, Right, Left)
 *   Byte 1: X-Bewegung (Delta)
 *   Byte 2: Y-Bewegung (Delta)
 *
 * IRQ12 (ISR 44) wird bei jeder Mausbewegung/Klick ausgelöst.
 */

/* Maus-Button Flags */
#define MOUSE_LEFT   (1 << 0)
#define MOUSE_RIGHT  (1 << 1)
#define MOUSE_MIDDLE (1 << 2)
#define MOUSE_BACK    (1 << 3)   /* Seitentaste 4 ("Zurueck") */
#define MOUSE_FORWARD (1 << 4)   /* Seitentaste 5 ("Vor") */

struct mouse_state {
    int32_t  x;              /* Aktuelle X-Position (Pixel) */
    int32_t  y;              /* Aktuelle Y-Position (Pixel) */
    int32_t  dx;             /* Letzte X-Bewegung */
    int32_t  dy;             /* Letzte Y-Bewegung */
    uint8_t  buttons;        /* Button-Status (MOUSE_LEFT etc.) */
    uint8_t  prev_buttons;   /* Vorheriger Button-Status */
    uint8_t  updated;        /* Flag: neue Daten seit letztem Lesen */
};

void mouse_init(void);
void mouse_irq_handler(void);

/* Low-Level PS/2-AUX-Grundbausteine — urspruenglich nur fuer diese
 * Datei gedacht, jetzt auch fuer touchpad.c freigegeben: ein
 * Touchpad haengt am SELBEN AUX-Port/derselben IRQ12 wie eine
 * normale Maus, die Synaptics-Erkennungs-/Moduswechsel-Sequenz
 * braucht dieselben Grundbefehle (0xD4-Praefix-Schreiben, Byte
 * lesen). Rueckgabe von mouse_write(): 1 = gesendet, 0 = Controller
 * nicht bereit (siehe Kommentar an der Definition in mouse.c). */
int mouse_write(uint8_t data);
uint8_t mouse_read(void);

/* Hat die PS/2-Maus beim Init WIRKLICH mit ACK (0xFA) geantwortet —
 * nicht nur der Controller existiert (der tut das immer)? Siehe
 * mouse_init(). Genutzt von kernel.c, um zu entscheiden, ob der
 * xHCI-BIOS-Handoff (bricht ggf. eine BIOS-PS/2-Emulation) riskiert
 * werden soll — siehe dortigen Kommentar. */
int mouse_ps2_bestaetigt(void);

/* Bewegung von einem anderen Treiber einspeisen (serielle Maus).
 * dx/dy sind Pixel-Deltas, buttons nutzt MOUSE_LEFT usw. */
void mouse_inject(int32_t dx, int32_t dy, uint8_t buttons);

/* Absolute Position (Touchscreen): Zeiger springt auf (x, y) in Bildschirmpixeln. Geschwindigkeits- und
 * Linkshaender-Einstellung der Maus gelten hier bewusst NICHT -- ein Finger trifft immer dort, wo er aufsetzt. */
void mouse_zeiger_setzen(int32_t x, int32_t y);
void mouse_position_inject(int32_t x, int32_t y, uint8_t buttons);

/* Mausrad. Rasten seit dem letzten Abholen, POSITIV = nach unten
 * (Rad zum Nutzer gedreht, Inhalt soll nach unten scrollen), negativ =
 * nach oben. Quellen: PS/2-IntelliMouse (4-Byte-Pakete), USB-HID-Maus,
 * Touchpad-Kantenscroll. Eine Abholstelle (Hauptschleife in kernel.c) —
 * mouse_wheel_take() setzt den Zaehler zurueck. */
void mouse_wheel_inject(int rasten);
int  mouse_wheel_take(void);

/* Aktuellen Zustand lesen (setzt updated-Flag zurück) */
struct mouse_state mouse_get_state(void);

/* Wurde gerade ein Button gedrückt (Flanke)? */
int mouse_button_pressed(uint8_t button);
int mouse_button_released(uint8_t button);

/* Ist der Button GERADE gehalten (Pegel, keine Flanke)? Im Gegensatz
 * zu mouse_get_state() rein lesend — kein Zuruecksetzen von
 * updated/dx/dy. Fuer Paint (Phase 7, Schritt 4): waehrend eines
 * Zeichenvorgangs bei jedem WM_EVENT_MOVE pruefen, ob die Maustaste
 * noch unten ist. */
int mouse_button_held(uint8_t button);

/* Einstellungen (Phase 6, Schritt 15). Gelten fuer BEIDE
 * Eingabewege (echte PS/2-Maus und mouse_inject()) gleichermassen —
 * siehe mouse_state_aktualisieren() in mouse.c. */
void mouse_geschwindigkeit_setzen(int prozent);   /* 10-400, 100 = normal */
int  mouse_geschwindigkeit_lesen(void);
void mouse_haende_tauschen_setzen(int aktiv);      /* 1 = Linkshaender */
int  mouse_haende_tauschen_lesen(void);

void mouse_touch_unten_setzen(int unten);   /* Touchscreen: Finger liegt auf */
int  mouse_touch_unten(void);
void mouse_position_lesen(int32_t* x, int32_t* y);   /* aktuelle Zeigerposition, ohne den Zustand zu veraendern */
void mouse_skalierung_geaendert(uint32_t alt_w, uint32_t alt_h);   /* nach einer UI-Skalierungsaenderung: Zeigerposition umrechnen */
#endif /* MOUSE_H */
