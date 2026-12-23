/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SERMOUSE_H
#define SERMOUSE_H

#include <stdint.h>

/*
 * Serielle Maus (RS-232)
 *
 * Die Bauart, die vor PS/2 ueblich war — und die es bis heute
 * neu zu kaufen gibt, weil Industrieanlagen, CNC-Maschinen und
 * SPS-Steuerungen sie weiter brauchen.
 *
 * Protokoll (Microsoft, der De-facto-Standard):
 *   1200 Baud, 7 Datenbits, 1 Stoppbit, keine Paritaet
 *
 *   Erkennung: Beim Umschalten von DTR/RTS meldet sich die Maus
 *   mit dem Buchstaben 'M' (0x4D). Logitech-Maeuse schicken
 *   danach noch ein '3' und koennen dann eine mittlere Taste.
 *
 *   Datenpaket, 3 Bytes:
 *     Byte 0: 1 L R Y7 Y6 X7 X6   (Bit 6 = 1, kennzeichnet Start)
 *     Byte 1: 0 X5 X4 X3 X2 X1 X0
 *     Byte 2: 0 Y5 Y4 Y3 Y2 Y1 Y0
 *
 *   Die Maus zieht ihren Strom aus den DTR- und RTS-Leitungen —
 *   beide muessen also aktiv bleiben.
 */

/* Serielle Maus an diesem Port suchen und einrichten.
 * port ist COM1..COM4 aus serial.h.
 * Rueckgabe: 1 wenn eine Maus antwortet, sonst 0. */
int sermouse_init(uint16_t port);

/* Empfangene Bytes verarbeiten. Wird aus dem IRQ-Handler
 * gerufen (IRQ4 bei COM1/COM3, IRQ3 bei COM2/COM4). */
void sermouse_irq_handler(void);

/* Ohne Interrupt betreiben: regelmaessig aufrufen, holt alle
 * wartenden Bytes ab. Nuetzlich zum Testen. */
void sermouse_poll(void);

/* Wurde eine Maus gefunden? */
int sermouse_present(void);

/* An welchem Port? 0 = keine */
uint16_t sermouse_port(void);

/* Hat die Maus eine mittlere Taste (Logitech)? */
int sermouse_has_middle(void);

#endif /* SERMOUSE_H */
