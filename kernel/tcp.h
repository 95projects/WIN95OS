/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TCP_H
#define TCP_H

#include <stdint.h>
#include "netdev.h"

/*
 * TCP (Phase 8b, Plan-Abschnitt 12) — "der mit Abstand aufwendigste
 * Teil". Vereinfachungen laut Plan, alle bewusst uebernommen:
 *   - Urspruenglich NUR Client — seit Netzwerkordner-Plan Schritt A
 *     zusaetzlich EIN einzelner Server-Listener (tcp_listen()/
 *     tcp_annehmen(), siehe dort): kein Mehrfach-Listener, keine
 *     parallel angenommenen Verbindungen — waehrend eine eingehende
 *     Verbindung aussteht oder noch nicht per tcp_annehmen() abgeholt
 *     wurde, werden weitere SYNs auf den lauschenden Port still
 *     verworfen (der Client wiederholt automatisch, siehe TCP-
 *     Retransmit beim Verbindungsaufbau)
 *   - Wenige gleichzeitige Verbindungen (TCP_MAX_VERBINDUNGEN)
 *
 * Stand November 2026 (schneller, siehe tcp.c):
 *   - Fensterskalierung (RFC 7323), Empfangspuffer je Verbindung 64 KB bis 1 MB nach RAM (alle Puffer zusammen hoechstens
 *     ein Achtel des Kernel-Heaps), bis zu 8 Luecken-Bereiche fuer ausser der Reihe eingetroffene Segmente
 *   - Senden mit Sendepuffer und Sliding Window, MSS der Gegenseite, Ueberlastkontrolle (Slow Start, Congestion Avoidance,
 *     Fast Retransmit/Recovery nach RFC 5681), RTT-Messung und berechnete Wartezeit (RFC 6298, Karn)
 *   - SACK als Empfaenger (RFC 2018): unsere ACKs melden bis zu 4 Bereiche hinter einer Luecke, damit der Server genau das
 *     Fehlende wiederholt. Als Sender werten wir SACK nicht aus (NewReno, RFC 6582).
 *   - Weiterhin vereinfacht: keine Zeitstempel-Option, kein Delayed-ACK, nach einem Timeout Go-Back-N
 *   - TIME_WAIT wird nicht real abgewartet — die Verbindung wird
 *     sofort nach dem letzten ACK freigegeben (siehe tcp.c)
 *
 * Blockierendes Modell fuer Verbindungsaufbau/-abbau/-versand, genau
 * wie arp_aufloesen()/icmp_ping()/dns_aufloesen() — kein Socket-
 * Handle-Callback, das eigentliche Empfangen von Daten (tcp_lesen())
 * ist dagegen NICHT blockierend: Daten werden unabhaengig davon, ob
 * gerade eine tcp_*-Funktion aufgerufen wird, im Hintergrund
 * empfangen und sofort bestaetigt (tcp_empfangen() wird bei jedem
 * netdev_poll_alle()-Durchlauf der Hauptschleife aufgerufen, siehe
 * kernel.c) — tcp_lesen() liest nur, was schon angekommen ist.
 */

#define TCP_MAX_VERBINDUNGEN 80   /* war 4; langlebige Strom-Verbindungen (netstrom.c) belegen dauerhaft Platz */

typedef int tcp_handle;

/* Zaehler fuer Messungen (netbench): zuletzt aufgebaute Verbindung und empfangene Segmente seit dem letzten Zuruecksetzen */
struct tcp_statistik {
    uint32_t rx_folge, rx_luecke, rx_doppelt, rx_kein_platz;
    uint32_t ws_aktiv, ws_peer, ws_eigen, rcap, mss;
    uint32_t tx_schnell, tx_timeout, tx_teil;   /* Sendeseite: Fast Retransmits, Timeouts, NewReno-Teil-ACKs */
    uint32_t sack_aktiv;
};
extern struct tcp_statistik g_tcp_stat;   /* Index in die interne Tabelle, -1 = ungueltig/fehlgeschlagen */

void tcp_init(void);

/* Von ip_empfangen() fuer jedes TCP-Segment aufgerufen. */
void tcp_empfangen(struct netdev* dev, const uint8_t quell_ip[4],
                    const uint8_t* data, uint16_t len);

/* Verbindung aufbauen (3-Way-Handshake). Blockiert per Polling bis
 * ESTABLISHED oder timeout_ticks abgelaufen (mit eigenem, festem
 * Retransmit fuer den SYN, siehe tcp.c). -1 bei Fehlschlag. */
/* Grund des letzten gescheiterten Verbindungsaufbaus (Klartext) und Zaehler aller Fehlschlaege. */
const char* tcp_letzter_grund_text(void);
uint32_t    tcp_fehlschlaege(void);
int         tcp_zustand_text(char* aus, int max);   /* zwei Zeilen Gesamtzustand fuer Details >> */

tcp_handle tcp_verbinden(struct netdev* dev, const uint8_t ziel_ip[4],
                         uint16_t ziel_port, uint64_t timeout_ticks);

/* IPv6 (Etappe 8b): wie tcp_verbinden(), Ziel als 16-Byte-Adresse; tcp_empfangen6() ruft ip6.c fuer jedes TCP-Segment auf. */
tcp_handle tcp_verbinden6(struct netdev* dev, const uint8_t ziel[16], uint16_t ziel_port, uint64_t timeout_ticks);
void tcp_empfangen6(struct netdev* dev, const uint8_t quell[16], const uint8_t ziel[16], const uint8_t* data, uint16_t len);

/* Server-Seite (Schritt A, Netzwerkordner-Plan): auf lokalem Port
 * lauschen. Nimmt eingehende SYNs ab sofort im Hintergrund entgegen
 * (siehe tcp_empfangen()/netdev_poll_alle(), oben) — der Handshake
 * laeuft bereits, BEVOR tcp_annehmen() ueberhaupt aufgerufen wird.
 * Ersetzt einen evtl. vorherigen Listener auf demselben oder einem
 * anderen Port (nur EIN Listener gleichzeitig, siehe oben). */
void tcp_listen(struct netdev* dev, uint16_t port);

/* Lauschen wieder beenden — eine bereits angenommene oder noch
 * aushandelnde Verbindung bleibt davon unberuehrt, nur KEINE neuen
 * SYNs mehr entgegennehmen. */
void tcp_horchen_beenden(void);

/* Blockiert per Polling (wie tcp_verbinden()), bis eine im
 * Hintergrund bereits begonnene eingehende Verbindung ETABLIERT ist,
 * oder timeout_ticks abgelaufen ist. Handle wie von tcp_verbinden()
 * zurueckgegeben, -1 bei Timeout/Fehlschlag (dann bleibt der Listener
 * fuer den naechsten Versuch offen). Ohne aktiven tcp_listen() sofort
 * -1. */
tcp_handle tcp_annehmen(uint64_t timeout_ticks);

/* Nicht blockierend: 1, wenn eine eingehende Verbindung bereits etabliert ist und tcp_annehmen() sie sofort liefern wuerde.
 * (tcp_annehmen(0) taugt dafuer nicht: mit Zeitbudget 0 prueft es gar nicht erst.) */
int tcp_eingehend_bereit(void);

/* Port, auf dem gerade gelauscht wird, 0 = niemand lauscht (es gibt nur EINEN Listener). */
int tcp_horch_port(void);
/* Freie Bytes im Sendepuffer (so viel nimmt tcp_senden() ohne zu warten), -1 = Verbindung zu. */
int tcp_sendeplatz(tcp_handle h);
/* Sofort abbrechen (RST), ohne zu warten; Ungesendetes geht verloren. */
void tcp_verwerfen(tcp_handle h);

/* Daten senden (seit Nov 2026 mit Sendepuffer): legt die Daten in den Sendepuffer der Verbindung und kehrt zurueck, sobald alles
 * darin liegt. Verschickt (mehrere Segmente gleichzeitig, MSS der Gegenseite) und bei Verlust wiederholt wird im Hintergrund, bei
 * jedem netdev_poll_alle() (tcp_bedienen). Blockiert nur, solange der Puffer voll ist; gibt auf, wenn die Gegenseite timeout_ticks
 * lang nichts bestaetigt. Rueckgabe: Anzahl uebernommener Bytes (bei Timeout/Abbruch weniger als len), -1 bei ungueltigem Handle
 * oder bereits geschlossener Verbindung. tcp_schliessen() wartet, bis der Puffer bestaetigt ist. */
int tcp_senden(tcp_handle h, const void* daten, uint16_t len, uint64_t timeout_ticks);

/* Aus netdev_poll_alle(): Sendepuffer aller Verbindungen weiter abarbeiten (Versand, Wiederholungen). */
void tcp_bedienen(void);

/* Bereits empfangene, aber noch nicht gelesene Daten abholen — NICHT
 * blockierend, gibt sofort zurueck. 0 = gerade nichts da (weiter
 * pollen), -1 = ungueltiger Handle, -2 = Verbindungsende (FIN
 * empfangen UND Puffer leer — "EOF"). */
int tcp_lesen(tcp_handle h, void* puffer, uint16_t max_len);

/* Verbindung noch nutzbar (nicht CLOSED/RST)? Sagt nichts ueber
 * "hat der Server schon FIN geschickt" aus — dafuer tcp_lesen()s
 * -2-Rueckgabe pruefen. */
int tcp_ist_offen(tcp_handle h);

/* Ordentlicher Verbindungsabbau (FIN senden). Blockiert kurz, bis
 * unser FIN bestaetigt ist oder timeout_ticks ablaeuft — muss NICHT
 * auf das FIN der Gegenseite warten, das wird im Hintergrund
 * abgewickelt (siehe Kommentar oben). Nach dem Aufruf ist der Handle
 * ungueltig, unabhaengig vom Ergebnis. */
void tcp_schliessen(tcp_handle h, uint64_t timeout_ticks);

#endif /* TCP_H */
