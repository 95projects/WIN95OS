/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DHCP_H
#define DHCP_H

#include <stdint.h>
#include "netdev.h"

/*
 * DHCP (Phase 8b, Plan-Abschnitt 12) — "Discover -> Offer -> Request
 * -> Ack. Ohne das muesste man IP-Adresse, Netzmaske, Gateway und
 * DNS-Server von Hand eintragen."
 *
 * Bewusste Vereinfachungen:
 *   - Lease-Erneuerung seit v13: bei T1 ein Broadcast-REQUEST (kein
 *     Unicast, kein eigener REBINDING-Zustand). Die Adresse bleibt nach
 *     NAK oder Ablauf in Benutzung und wird als Tatsache gemeldet.
 *   - Vor der Benutzung ARP-Adresspruefung; belegte Adresse -> DHCPDECLINE.
 *   - UDP-Pruefsumme wird beim Senden auf 0 gesetzt (laut RFC 768
 *     zulaessig — "keine Pruefsumme"), weil die eigene Quell-IP
 *     waehrend DHCP zwangslaeufig 0.0.0.0 ist und ein Pseudo-Header
 *     mit Nulladresse wenig Sinn ergibt.
 *   - Sendet direkt als Ethernet-Broadcast, UNTER Umgehung der
 *     normalen ip_senden()-Route (die eine bereits konfigurierte
 *     Adresse voraussetzt) — siehe dhcp.c fuer die Begruendung.
 *   - Ergebnis wird NUR im Laufzeitzustand gesetzt (ip_konfig_setzen()),
 *     NICHT automatisch auf Platte gespeichert — anders als eine
 *     manuelle Eingabe per Applet/'ipconfig'. Ein DHCP-Lease ist
 *     kein dauerhafter Nutzerwunsch, sondern ein Angebot des
 *     jeweiligen Netzes; erneutes dhcp_konfigurieren() beim naechsten
 *     Boot ist der richtige Normalfall, kein veraltetes Blatt Papier.
 */

void dhcp_init(void);

/* Fuehrt den kompletten Discover/Offer/Request/Ack-Ablauf durch.
 * Blockiert per Polling bis zu timeout_ticks (fuer Discover UND
 * Request zusammen — bei einem knappen Budget kann das fuer beide
 * Phasen zusammen eng werden, siehe dhcp.c fuer die interne
 * Aufteilung). Gibt bei Erfolg 1 zurueck (Konfiguration ist ab dann
 * per ip_konfig_get() aktiv), 0 bei Timeout oder DHCPNAK. */
int dhcp_konfigurieren(struct netdev* dev, uint64_t timeout_ticks);

/* Lease-Zustand (nur lesen). lease_s == 0: der Server hat keine Dauer mitgeteilt, 0xFFFFFFFF: unbegrenzt. */
struct dhcp_lease {
    int      aktiv;
    uint32_t lease_s, t1_s, t2_s;
    uint64_t beginn_tick, naechster_versuch_tick;
    int      erneuerungen;
    int      abgelaufen_gemeldet;
    char     domain[64];
    uint8_t  server[4];
};
const struct dhcp_lease* dhcp_lease_get(void);
int dhcp_erneuerung_faellig(void);                              /* 1 = T1 erreicht und kein Versuch gesperrt */
int dhcp_erneuern(struct netdev* dev, uint64_t timeout_ticks);  /* 1 = verlaengert, 0 = keine Antwort, -1 = NAK; Adresse bleibt immer */
extern int dhcp_kooperativ;   /* 1 = Aufruf aus Hintergrund-Task: gibt beim Warten die Kernel-Sperre frei */

#endif /* DHCP_H */
