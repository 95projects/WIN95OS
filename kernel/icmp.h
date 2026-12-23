/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ICMP_H
#define ICMP_H

#include <stdint.h>
#include "netdev.h"

/*
 * ICMP (Phase 8b, Plan-Abschnitt 12) — nur Echo Request/Reply, also
 * ping. Laut Plan "klein, aber beim Debuggen unbezahlbar": damit
 * laesst sich pruefen, ob ueberhaupt Pakete fliessen, bevor TCP
 * angefasst wird.
 */

void icmp_init(void);

/* Von ip_empfangen() fuer jedes ICMP-Paket aufgerufen. */
void icmp_empfangen(struct netdev* dev, const uint8_t quell_ip[4],
                     const uint8_t* data, uint16_t len);

/* Ping-Kommando (Plan Abschnitt 13). Sendet ein Echo Request, wartet
 * per Polling bis zu timeout_ticks (100 Hz-Timer-Ticks) auf die
 * passende Antwort. Gibt bei Erfolg die gemessene Rundlaufzeit in
 * Ticks nach rtt_ticks_out zurueck (falls != NULL) und liefert 1,
 * sonst 0. */
int icmp_ping(struct netdev* dev, const uint8_t ziel_ip[4], uint64_t timeout_ticks,
              uint64_t* rtt_ticks_out);

#endif /* ICMP_H */
