/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef IP_H
#define IP_H

#include <stdint.h>
#include "netdev.h"

/*
 * IPv4 (Phase 8b, Plan-Abschnitt 12)
 *
 * Vereinfachung laut Plan: keine Fragmentierung beim Senden (MTU
 * beachten — Nutzlast wird vom Aufrufer klein genug gehalten, siehe
 * IP_MAX_NUTZLAST), beim Empfang wird nicht zusammengesetzt (ein
 * fragmentiertes Paket wird verworfen, nicht falsch verarbeitet).
 * Fuer HTTP ueber Ethernet reicht das laut Plan "fast immer".
 */

#define IP_PROTO_ICMP 1
#define IP_PROTO_TCP  6
#define IP_PROTO_UDP  17

#define IP_HEADER_LEN 20   /* ohne Optionen — Optionen werden nie gesendet, beim Empfang uebersprungen */
#define ETH_HEADER_LEN_INTERN 14   /* Duplikat von ETH_HEADER_LEN, um eth.h hier nicht einbinden zu muessen */
#define IP_MAX_NUTZLAST (NETDEV_MAX_FRAME - ETH_HEADER_LEN_INTERN - IP_HEADER_LEN)

struct ip_header {
    uint8_t  version_ihl;    /* oberes Nibble Version(4), unteres IHL in 32-Bit-Worten */
    uint8_t  tos;
    uint16_t gesamtlaenge;
    uint16_t id;
    uint16_t flags_fragment;
    uint8_t  ttl;
    uint8_t  protokoll;
    uint16_t pruefsumme;
    uint8_t  quell_ip[4];
    uint8_t  ziel_ip[4];
} __attribute__((packed));

struct ip_konfig {
    uint8_t ip[4];
    uint8_t netzmaske[4];
    uint8_t gateway[4];
    uint8_t dns[4];
    int     konfiguriert;   /* 0 = noch keine gueltige Konfiguration (Systemsteuerung/DHCP) */
};

void ip_init(void);

/* Systemsteuerung "Netzwerk" (Plan Abschnitt 13) setzt hierueber die
 * feste Konfiguration; DHCP (spaeter) ruft dieselbe Funktion auf. */
void ip_konfig_setzen(const uint8_t ip[4], const uint8_t netzmaske[4],
                       const uint8_t gateway[4], const uint8_t dns[4]);
const struct ip_konfig* ip_konfig_get(void);
/* Zweiter DNS-Server (nur Laufzeit; ip_konfig_setzen() loescht ihn). NULL/0.0.0.0 = keiner. ip_dns2_get(): NULL, wenn keiner. */
void ip_dns2_setzen(const uint8_t dns2[4]);
const uint8_t* ip_dns2_get(void);

/* Von eth_empfangen() fuer jeden IPv4-Rahmen aufgerufen. */
void ip_empfangen(struct netdev* dev, const uint8_t* data, uint16_t len);

/* IP-Paket senden. nutzlast_len darf hoechstens IP_MAX_NUTZLAST sein
 * (keine Fragmentierung, siehe oben) — laengere Aufrufe werden
 * verworfen und melden 0. */
int ip_senden(struct netdev* dev, const uint8_t ziel_ip[4], uint8_t protokoll,
              const void* nutzlast, uint16_t nutzlast_len);

/* Internet-Prüfsumme (RFC 1071) — auch von ICMP/UDP/TCP fuer den
 * Pseudo-Header gebraucht, deshalb hier oeffentlich statt static. */
uint16_t ip_pruefsumme(const void* data, uint32_t len);

/* "192.168.1.1"-Notation nach 4 Byte parsen. Gibt 1 bei Erfolg,
 * 0 bei ungueltiger Eingabe (kein Absturz, keine Teilbefuellung von
 * ip_out bei Fehler). Wird von der Shell (ping) und spaeter der
 * Netzwerk-Systemsteuerung gebraucht. */
int ip_aus_string(const char* text, uint8_t ip_out[4]);

/* Gegenrichtung, fuer Anzeigezwecke — puffer muss mindestens 16 Byte
 * gross sein ("255.255.255.255\0"). */
void ip_zu_string(const uint8_t ip[4], char* puffer);

/* Persistenz (Netzwerk-Systemsteuerung-Applet, siehe programme.c) —
 * gleiches Muster wie update_einstellungen_laden/speichern in
 * update.c: flache Struktur direkt per VFS weggeschrieben, kein
 * Fehler wenn die Datei noch nicht existiert (Zustand vor der ersten
 * Einrichtung). ip_konfig_laden() setzt bei Erfolg automatisch auch
 * die Laufzeit-Konfiguration (ip_konfig_setzen()) — von kernel.c
 * einmal beim Boot nach ip_init() aufgerufen. */
#define IP_KONFIG_PFAD "C:\\WIN95OS\\SYSTEM\\NETWORK.CFG"
#define IP_KONFIG_PFAD_ALT "C:\\SYSTEM\\NETWORK.CFG"   /* bis 23.10.2026 */

int ip_konfig_laden(void);     /* 0 = geladen (oder bewusst keine Datei -> unkonfiguriert), -1 = Lesefehler */
int ip_konfig_speichern(void);
/* 1, wenn NETWORK.CFG zwar existiert, aber IP oder Netzmaske leer sind: dann wird sie beim Laden NICHT angewendet. */
int ip_konfig_unvollstaendig_gelesen(void);

/* Woher die laufende Konfiguration stammt (nur Anzeige/Entscheidung beim Start, "ipconfig" nennt es ehrlich):
 * FEST = vom Nutzer gesetzt und gespeichert (Applet/ipconfig), DHCP = von einem DHCP-Server (nur diese Sitzung). */
#define IP_QUELLE_KEINE 0
#define IP_QUELLE_FEST  1
#define IP_QUELLE_DHCP  2
#define IP_QUELLE_FEST_OHNE_DATEI 3   /* feste Werte laufen noch, die gespeicherte Datei (NETWORK.CFG) wurde aber geloescht */
int  ip_quelle_get(void);
void ip_quelle_setzen(int quelle);

/* Gespeicherte feste Konfiguration (C:\WIN95OS\NETWORK.CFG): vorhanden? / loeschen. Das Loeschen passiert NUR auf ausdruecklichen
 * Nutzerwunsch ("ipconfig dhcp"); die laufende Sitzung behaelt ihre Werte bis DHCP neue liefert. */
int ip_konfig_gespeichert(void);
int ip_konfig_gespeicherte_loeschen(void);

#endif /* IP_H */
