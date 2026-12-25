/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef KEYBOARD_H
#define KEYBOARD_H

/* Pfeiltasten als Steuerzeichen (frei: 0x1C-0x1F = FS/GS/RS/US). Sie
 * werden NUR an Programmfenster (ELF) zugestellt; Kernel-Fenster
 * ignorieren sie (wm_handle_key), damit kein Editor/Shell Muell
 * einfuegt. Programme: KEY_HOCH usw. in w95lib.h. */
#define KEY_CODE_HOCH    0x1C
#define KEY_CODE_RUNTER  0x1D
#define KEY_CODE_LINKS   0x1E
#define KEY_CODE_RECHTS  0x1F
/* Pos1/Ende/Einfg/Entf: ebenfalls nur an Programmfenster. */
#define KEY_CODE_POS1    0x01
#define KEY_CODE_ENDE    0x02
#define KEY_CODE_EINFG   0x03
#define KEY_CODE_ENTF    0x7F

/* Funktionstasten F1-F12 als Steuercodes 0x0E-0x19 (nur an Programmfenster, wie die Pfeiltasten). */
#define KEY_CODE_F1      0x0E
#define KEY_CODE_F12     0x19

#include <stdint.h>

/*
 * PS/2 Tastatur-Treiber
 *
 * Liest Scancodes von Port 0x60 und konvertiert zu ASCII.
 * Unterstützt: Buchstaben, Zahlen, Sonderzeichen, Shift, Caps Lock.
 */

void keyboard_init(void);
void keyboard_irq_handler(void);

/* Config-Byte sicher auslesen (mit cli). 0xEE = Zeitablauf. */
uint8_t keyboard_read_config(void);

/* Scannen erneut einschalten. 1 = Tastatur bestaetigt mit 0xFA. */
int keyboard_reenable_scanning(void);

/* Wiederholrate/-verzoegerung setzen (PS/2-Befehl 0xF3). Gibt 1
 * zurueck bei Bestaetigung durch die Tastatur (0xFA), sonst 0. */
int keyboard_wiederholrate_setzen(uint8_t byte);

/* Zuletzt erfolgreich gesetzter Wert (Werksvorgabe 0x2B, falls nie
 * geaendert) — die Hardware selbst kann das nicht zurueckmelden. */
uint8_t keyboard_wiederholrate_lesen(void);

/* Vollstaendige Neuinitialisierung mit Controller-Selbsttests
 * (0xAA, 0xAB) nach OVMF-Vorbild. Meldet jeden Schritt auf COM1.
 * Rueckgabe: 1 wenn alle Antworten stimmten. */
int keyboard_full_reinit(void);

/* Sanfte Initialisierung: erbt den Zustand der Firmware und
 * setzt nur das IRQ1-Bit. Rueckgabe: Config-Byte danach. */
uint8_t keyboard_init_sanft(void);

/* Welchen Scancode-Satz liefert die Tastatur? 1 oder 2 */
uint8_t keyboard_get_scancode_set(void);

/* Letztes gedrücktes Zeichen holen (0 wenn nichts) */
char keyboard_getchar(void);

/* Zeichen von einem anderen Treiber einspeisen (USB-Tastatur, siehe
 * usb_hid.c) — landet im selben Puffer wie echte PS/2-Tasten, die
 * Hauptschleife (kernel.c) liest beide ununterscheidbar ueber
 * keyboard_getchar(). Analog zu mouse_inject() in mouse.h. */
void keyboard_inject_char(char c);

/* Ist Strg GERADE gehalten? Reiner Lesezugriff, kein Verbrauch aus
 * dem Zeichenpuffer — analog zu mouse_button_held() in mouse.h.
 * Normale Buchstaben werden weiterhin unabhaengig davon als ganz
 * normale Zeichen in den Puffer geschrieben (siehe keyboard.c); wer
 * "Strg+C" erkennen will, muss beim Verarbeiten des Zeichens 'c'
 * selbst zusaetzlich hier nachfragen. */
int keyboard_ctrl_gehalten(void);

/* Ist gerade Shift gehalten? Fuer Bereichsauswahl (Shift-Klick),
 * analog zu keyboard_ctrl_gehalten(). */
int keyboard_shift_gehalten(void);

/* Modifier einer USB-Tastatur melden (HID-Modifier-Byte -> ctrl/shift).
 * Wird mit den PS/2-Zustaenden ODER-verknuepft. */
/* Strg(1)/Shift(2) beim Druck des zuletzt per keyboard_getchar() geholten Zeichens. */
int keyboard_letzte_mods(void);

/* Gemeinsame Tastenschicht: key = Set-1-Code (| 0x100 erweitert), down 1/0, quelle 0 = PS/2, 1 = USB/BT. */
void keyboard_taste(int key, int down, int quelle);
void keyboard_usb_modifier_byte(uint8_t neu);       /* HID-Modifier-Byte */
void keyboard_usb_taste(int key, int down);          /* mit Selbstwiederholung */
void keyboard_usb_wiederholung_tick(void);
void keyboard_usb_alle_losgelassen(void);

/* Layouts (kbd_layouts.c) */
int keyboard_layout_anzahl(void);
const char* keyboard_layout_name(int i);
const char* keyboard_layout_kurz(int i);
int keyboard_layout_aktuell(void);
int keyboard_layout_setzen(int i);
int keyboard_layout_suchen(const char* kurz);        /* -1 = unbekannt */

/* Ist eine Tastatur angeschlossen? PS/2 (Probe beim Start, spaetestens der erste Tastendruck), USB-HID-Tastatur oder
 * verbundene Bluetooth-Tastatur. Grundlage fuer die automatische Bildschirmtastatur (osk.h). */
void keyboard_ps2_pruefen(void);
int  keyboard_physisch_da(void);

/* Beschriftung einer Layout-Taste (Index in kbd_tasten_scan[]) fuer die Bildschirmtastatur: Layout-Eintrag der gewaehlten
 * Ebene (Umschalt/AltGr, Feststelltaste beruecksichtigt); Format wie kbd_layouts.h (KBD_TOT = Tot-Taste). */
uint16_t keyboard_taste_beschriftung(int idx, int umsch, int altgr);

/* Num-/Feststell-LEDs */
int keyboard_led_maske(void);        /* Bit 1 = Num, Bit 2 = Caps (HID-LED-Format) */
int keyboard_led_neu(void);          /* 1 = seit dem letzten Aufruf geaendert */
int keyboard_numlock(void);
int keyboard_capslock(void);
void keyboard_led_ps2_markieren(void);
void keyboard_led_ps2_tick(void);

/* Warten auf Tastendruck und Zeichen zurückgeben */
char keyboard_wait_char(void);

/* Dez 2026: hat die PS/2-Probe (oder ein PS/2-Tastendruck) eine Tastatur gezeigt? + Geraete-Manager nachziehen */
int keyboard_ps2_da(void);
void keyboard_ps2_eintrag_tick(void);

void keyboard_controller_uebersetzt(void);

#endif /* KEYBOARD_H */
