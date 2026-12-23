/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef IO_H
#define IO_H

#include <stdint.h>

/*
 * x86 Port I/O — Inline Assembly
 *
 * Kommunikation mit Hardware über I/O-Ports:
 * outb/outw = Byte/Word an Port senden
 * inb/inw   = Byte/Word von Port lesen
 * io_wait   = Kurze Verzögerung (manche Hardware braucht das)
 */

/*
 * mfence() — vollstaendige Speicher-Fence (Intel SDM Vol. 3, 8.2.2).
 *
 * x86 garantiert eigentlich schon von sich aus, dass normale (WB-)
 * Speicherzugriffe nicht ueber einen nachfolgenden Zugriff auf
 * unzwischengespeicherten (UC-)Speicher hinweg umsortiert werden —
 * genau das ist bei MMIO-Registern (wie unseren xHCI-Registern) der
 * Fall. Diese Fence ist also auf x86 im Normalfall reine Absicherung,
 * kein bekannter Bugfix.
 *
 * Trotzdem eingefuehrt, weil FreeBSDs xHCI-Treiber (PR 237666) genau
 * an dieser Stelle explizit einen Cache-/Speicher-Flush einbaut, BEVOR
 * ERSTBA geschrieben wird: das Schreiben von ERSTBA laesst die
 * Hardware den Event-Ring-Segment-Tabelleneintrag SOFORT einlesen,
 * noch bevor der Event-Ring ueberhaupt auf RUN/STOP achtet. Kostet auf
 * x86 nichts, schliesst aber eine ansonsten offene Erklaerungsluecke
 * (unsere Situation ist "administrative Kommandos laufen, aber ab dem
 * ersten echten Event-Ring-Zugriff nie wieder Busaktivitaet") ganz
 * ohne Restzweifel aus. Direkt vor xHCI_IR_ERSTBA / XHCI_CRCR /
 * XHCI_DCBAAP genutzt — ueberall dort, wo eine zuvor im Speicher
 * gefuellte Struktur per nachfolgendem Registerschreiben "scharf
 * geschaltet" wird. */
static inline void mfence(void) {
    __asm__ volatile("mfence" ::: "memory");
}

static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    __asm__ volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline void outw(uint16_t port, uint16_t val) {
    __asm__ volatile("outw %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint16_t inw(uint16_t port) {
    uint16_t ret;
    __asm__ volatile("inw %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

/* 32-Bit-Zugriffe — noetig fuer den PCI-Konfigurationsraum
 * (0xCF8/0xCFC), siehe pci.c. Bisher nicht gebraucht, da alle
 * bisherigen Treiber (ATA, PS/2, seriell) mit 8/16-Bit auskamen. */
static inline void outl(uint16_t port, uint32_t val) {
    __asm__ volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint32_t inl(uint16_t port) {
    uint32_t ret;
    __asm__ volatile("inl %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

/* I/O Verzögerung — schreibt an ungenutzten Port 0x80 */
static inline void io_wait(void) {
    outb(0x80, 0);
}

#endif /* IO_H */
