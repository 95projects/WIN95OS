/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SERIAL_H
#define SERIAL_H

#include <stdint.h>

/*
 * UART 16550 — serielle Schnittstelle
 *
 * Zwei Aufgaben:
 *
 *  1. Debug-Konsole. Auf echter Hardware sieht man damit das
 *     Boot-Log ueber ein Kabel, auch wenn der Bildschirm schwarz
 *     bleibt. In QEMU landet die Ausgabe mit -serial stdio direkt
 *     im Terminal.
 *
 *  2. Grundlage fuer die serielle Maus (COM1 oder COM2).
 *
 * Die Ports sind die seit dem IBM PC ueblichen.
 */

#define COM1 0x3F8
#define COM2 0x2F8
#define COM3 0x3E8
#define COM4 0x2E8

/* Port initialisieren. baud z.B. 115200, 9600 oder 1200.
 * data_bits 5-8, stop_bits 1-2, parity 0 = keine.
 * Rueckgabe: 1 wenn der UART antwortet, sonst 0. */
int serial_init(uint16_t port, uint32_t baud, uint8_t data_bits,
                uint8_t stop_bits, uint8_t parity);

/* Ein Zeichen senden (blockiert bis der Sendepuffer frei ist) */
void serial_putc(uint16_t port, char c);
void serial_nachschieben(void);        /* COM1-Ringpuffer weiter ausgeben (ohne Warten), aus der Hauptschleife */
uint32_t serial_verworfen(void);       /* wegen vollem Ringpuffer verworfene Zeichen */

/* Zeichenkette senden */
void serial_print(uint16_t port, const char* s);

/* Zahl als Hex senden (fuer Debug-Ausgaben) */
void serial_put_hex(uint16_t port, uint64_t value, int digits);

/* Liegt ein empfangenes Byte bereit? */
int serial_has_data(uint16_t port);

/* Ein Byte lesen. Blockiert, bis eines da ist. */
uint8_t serial_getc(uint16_t port);

/* Ein Byte lesen ohne zu blockieren.
 * Rueckgabe: das Byte, oder -1 wenn nichts da ist. */
int serial_getc_nonblock(uint16_t port);

/* Modem-Control-Leitungen setzen — wird von der seriellen Maus
 * gebraucht, die ihren Strom aus DTR und RTS zieht. */
void serial_set_dtr(uint16_t port, int on);
void serial_set_rts(uint16_t port, int on);

/* Empfangs-Interrupt ein-/ausschalten (IRQ4 fuer COM1/COM3,
 * IRQ3 fuer COM2/COM4) */
void serial_enable_rx_irq(uint16_t port, int enabled);

/* Bequemer Zugriff auf die Debug-Konsole (COM1) */
void serial_debug_init(void);
void serial_debug_putc(char c);
void serial_debug_print(const char* s);
/* Zeitmarken "[+A ms / B ms]" vor jeder Debug-Zeile (A = Abstand zur vorigen Zeile, B = Ausgabezeit). */
void serial_debug_zeitmarken(int an);

/* Wie serial_put_hex(), aber zusaetzlich auf den Bildschirm gespiegelt
 * (genau wie serial_debug_print()/serial_debug_putc() es fuer Text
 * tun) -- fuer Diagnose-Ausgaben auf Rechnern ohne serielles Kabel.
 * serial_put_hex() selbst bleibt bewusst reines COM1 (andere
 * Aufrufer erwarten das), daher diese eigene Variante statt einer
 * Verhaltensaenderung an serial_put_hex(). */
void serial_debug_put_hex(uint64_t value, int digits);

/* 1 = sehr ausfuehrliche Treiber-Debugausgabe (USB-Bulk-Transfers pro
 * Sektor usw.), 0 = nur Fehler/Warnungen. Vom Kernel nach der USB-
 * Enumeration auf 0 gestellt: beim Booten VOM STICK laufen sonst ~10
 * Logzeilen pro gelesenem Sektor ueber Konsole+COM1 (Boot kam in
 * QEMU nach 110 s nicht zu Ende). */
extern int serial_debug_viel;

/* Mitschnitt der COM1-Ausgabe in einen Puffer (Startprotokoll), siehe serial.c */
void serial_tee_start(char* buf, uint32_t cap, void (*hook)(void));
const char* serial_tee_inhalt(uint32_t* laenge);

#endif /* SERIAL_H */
