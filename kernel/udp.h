/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef UDP_H
#define UDP_H

#include <stdint.h>
#include "netdev.h"

/*
 * UDP (Phase 8b, Plan-Abschnitt 12) — "simpel: Kopf, Pruefsumme,
 * Ports. Wird fuer DHCP und DNS gebraucht."
 *
 * Kein Server-Betrieb noetig (Win95OS macht nie ausgehende UDP-
 * Server auf), deshalb reicht ein einfaches Registrierungsschema:
 * DNS/DHCP melden sich fuer ihren jeweiligen lokalen Port an, bevor
 * sie eine Anfrage senden, und werden bei einer Antwort auf genau
 * diesem Port zurueckgerufen. Passt zum bestehenden Polling-Modell
 * (kein Socket-Handle, kein Blockieren im Kernel).
 */

#define UDP_MAX_HANDLER 8

typedef void (*udp_handler_fn)(const uint8_t quell_ip[4], uint16_t quell_port,
                                const uint8_t* daten, uint16_t len);

void udp_init(void);

/* Von ip_empfangen() fuer jedes UDP-Paket aufgerufen. */
void udp_empfangen(struct netdev* dev, const uint8_t quell_ip[4], const uint8_t ziel_ip[4],
                    const uint8_t* data, uint16_t len);

/* UDP-Datagramm senden. Rueckgabe wie ip_senden(): 1 = erfolgreich
 * uebergeben, 0 = Fehler. */
int udp_senden(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ziel_port,
               uint16_t quell_port, const void* daten, uint16_t len);

/* Fuer ankommende Datagramme auf einem bestimmten lokalen Port einen
 * Handler registrieren (z.B. DNS-Client wartet auf Port-53-Antworten
 * an seinem eigenen ephemeren Quellport). Ueberschreibt einen
 * vorhandenen Handler auf demselben Port. Gibt 1 bei Erfolg, 0 wenn
 * UDP_MAX_HANDLER bereits erreicht ist. */
int udp_port_registrieren(uint16_t lokaler_port, udp_handler_fn handler);

/* Handler wieder entfernen, sobald die Anfrage beantwortet oder per
 * Timeout aufgegeben wurde — sonst sammeln sich tote Handler an. */
void udp_port_freigeben(uint16_t lokaler_port);

#endif /* UDP_H */
