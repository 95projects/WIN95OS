/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TOUCHPAD_H
#define TOUCHPAD_H

#include <stdint.h>

/*
 * Synaptics-Touchpad — Aufsatz auf das normale PS/2-Maus-Protokoll
 * (Phase 9.5, Laptop-Unterstuetzung, Abschnitt 3.1)
 *
 * Ein Synaptics-Touchpad haengt am selben PS/2-AUX-Port wie eine
 * normale Maus und beantwortet zunaechst dieselben Grundbefehle
 * genau wie eine gewoehnliche 3-Byte-PS/2-Maus. Erst eine spezielle
 * "geschnittene" Befehlsfolge (sliced command, siehe unten) schaltet
 * es in einen erweiterten Modus mit 6-Byte-Absolutpaketen um
 * (echte Finger-X/Y-Position + Druck statt nur Bewegungs-Deltas).
 *
 * QUELLEN (mehrfach ueberkreuz bestaetigt, siehe Commit-Historie fuer
 * die genauen Fundstellen):
 *   - Linux-Kernel drivers/input/mouse/psmouse-base.c
 *     (psmouse_sliced_command — die 0xE6+4x(0xE8+2-Bit)-Kodierung)
 *   - Linux-Kernel drivers/input/mouse/synaptics.c/.h
 *     (Konstanten, synaptics_mode_cmd, synaptics_parse_hw_state —
 *     die Bit-Formeln fuer X/Y/Z/W/Buttons unten sind direkt daraus
 *     uebernommen, mehrfach in unabhaengigen Patches identisch
 *     bestaetigt gefunden)
 *   - Synaptics PS/2 TouchPad Interfacing Guide (PN 511-000275-01),
 *     oeffentlich als PDF verfuegbar — fuer die nominalen
 *     Koordinatengrenzen (siehe touchpad.c)
 *
 * EINE VERBLEIBENDE UNSICHERHEIT (ehrlich benannt, wie bei den
 * anderen Hardware-Treibern in diesem Projekt/RTL8125_REAL_HARDWARE.md):
 * Ob der Statusabfrage-Befehl (0xE9) VOR seinen 3 Antwortbytes noch
 * ein separates ACK-Byte sendet (Standard-PS/2-Konvention: JEDER
 * Befehl wird zuerst per ACK bestaetigt, DANACH kommen angeforderte
 * Daten — so hier umgesetzt) oder ob 0xE9 als Statusabfrage direkt
 * mit den 3 Datenbytes antwortet. Falls die Annahme falsch ist,
 * scheitert die Erkennung schlicht (byte[1]!=0x47) — ein SICHERER
 * Fehlschlag: das Geraet wird dann einfach als gewoehnliche PS/2-Maus
 * behandelt (Normalzustand vor dieser Aenderung), nichts bricht.
 *
 * Was NICHT Teil dieser ersten Fassung ist (siehe PHASE9_5_PLAN.md,
 * "wie viele Gesten?"): Zwei-Finger-Scrollen/Zoomen mit echter
 * Mehrfinger-Erkennung. Umgesetzt sind die zwei mit dem besten
 * Aufwand/Nutzen-Verhaeltnis:
 *   - Tippen als Klick (kurze Beruehrung ohne nennenswerte Bewegung)
 *   - Vertikales Scrollen ueber eine Kantenzone rechts (klassischer
 *     Trick vieler aelterer Touchpad-Treiber, braucht keine echten
 *     Mehrfinger-Pakete)
 */

/* Am PS/2-AUX-Port erkannt, waehrend mouse_init() laeuft? Muss VOR
 * "Enable Data Reporting" (0xF4) versucht werden — siehe mouse.c. */
int touchpad_erkennen_und_einrichten(void);

/* Wurde ein Touchpad erkannt? mouse_irq_handler() (mouse.c) nutzt
 * das, um zwischen 3-Byte-Mausdaten und 6-Byte-Touchpad-Absolut-
 * paketen zu unterscheiden — beide kommen ueber dieselbe IRQ12. */
int touchpad_aktiv(void);

/* Ein einzelnes rohes Byte vom AUX-Port verarbeiten (siehe
 * mouse_irq_handler()) — sammelt intern 6 Byte zu einem Paket und
 * speist bei vollstaendigem Paket ueber mouse_inject() (mouse.h)
 * in dieselbe Cursor-/Klick-Logik ein wie die normale PS/2-Maus. */
void touchpad_byte_verarbeiten(uint8_t data);

/* Periodisch aus der Hauptschleife aufrufen (siehe kernel.c, gleiches
 * Muster wie programm_scandisk_tick() etc.) — macht die Tippen-als-
 * Klick-Erkennung fuer den Fenstermanager sichtbar (siehe touchpad.c
 * fuer die Begruendung, warum das nicht direkt beim Erkennen
 * passieren kann). Wirkungslos, wenn kein Touchpad erkannt wurde. */
void touchpad_tick(void);

#endif /* TOUCHPAD_H */
