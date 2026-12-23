/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef NETDEV_H
#define NETDEV_H

#include <stdint.h>

/*
 * netdev — gemeinsame Schnittstelle fuer Netzwerkkarten (Phase 8b,
 * Plan-Abschnitt 11)
 *
 * Genau dasselbe Prinzip wie blockdev.h aus Phase 8c: die
 * Protokollschicht (Ethernet/ARP/IP/...) soll nicht wissen muessen,
 * ob darunter ein RTL8139, ein e1000 oder virtio-net steckt. Jeder
 * Treiber meldet sich hier mit send()/poll() an, der Rest des Stacks
 * bleibt fuer alle Karten identisch.
 *
 * Empfangsmodell: reines Polling, kein Interrupt-Handler noetig.
 * netdev_poll_alle() wird regelmaessig aus der Hauptschleife
 * gerufen (analog zum bestehenden PS/2-Polling-Muster) und ruft
 * dabei jeder registrierten Karte ihre eigene ->poll()-Funktion,
 * die intern ihren Empfangsring abklappert und fuer jeden fertigen
 * Rahmen netdev_empfangen() aufruft. Spart einen IRQ-Dispatch-Eintrag
 * pro Karte und passt zum bereits etablierten Muster (Maus/Tastatur
 * nutzen zwar echte IRQs, aber die xHCI/USB-Schicht pollt ebenfalls
 * an mehreren Stellen). Spaeter auf echte IRQs umstellbar, ohne dass
 * sich an dieser Schnittstelle etwas aendern muesste.
 */

#define NETDEV_MAX_KARTEN 4
#define NETDEV_MAX_FRAME  1518   /* Ethernet-MTU 1500 + 14 Byte Header + 4 Byte CRC-Reserve */

struct netdev {
    char     name[16];      /* z.B. "eth0" */
    uint8_t  mac[6];
    int      entfernt;      /* 1 = Karte wurde abgezogen (USB); Platz bleibt, damit Zeiger gueltig bleiben */
    int      verbunden;     /* Link-Status, falls vom Treiber ermittelbar; sonst immer 1 */

    /* Einen fertigen Ethernet-Rahmen (inkl. Header, OHNE CRC) senden.
     * Rueckgabe: 1 = erfolgreich uebergeben, 0 = Fehler (z.B. Ring voll). */
    int    (*send)(struct netdev*, const void* data, uint16_t len);

    /* Regelmaessig gerufen — Treiber prueft eigenen Empfangsring und
     * ruft netdev_empfangen() fuer jeden fertigen Rahmen. */
    void   (*poll)(struct netdev*);

    void* priv;  /* treiberspezifischer Zustand (z.B. struct rtl8139_karte*) */

    /* Karte neu aufsetzen (Reset, Ringe/Puffer bleiben, Registrierung bleibt; derselbe Weg wie nach dem
     * Ruhezustand). NULL = der Treiber kann das nicht. Wird von eth.c gerufen, wenn ARP zum Gateway nach
     * 5 s ohne Antwort bleibt (siehe arp_aufloesen()). Setzt ggf. auch gleichartige Karten zurueck. */
    void   (*neu_starten)(struct netdev*);
    uint32_t neustarts;     /* wie oft das System diese Karte neu gestartet hat */
    int      neustart_offen; /* 1 = Neustart wurde waehrend der Empfangsschleife angefordert und wird danach ausgefuehrt */
    uint64_t neustart_tick; /* timer_get_ticks() beim letzten Neustart (0 = noch nie) */

    /* Zaehler der Protokollschicht (nicht der Karte): was der Stack uebergeben und bekommen hat.
     * Dient der Netzdiagnose ("Details >>"): trennt "Karte nimmt nichts mehr an" von "es kommt nichts an". */
    uint32_t tx_ok;        /* send() hat 1 geliefert */
    uint32_t tx_fehl;      /* send() hat 0 geliefert (z.B. Ring voll) */
    uint32_t rx_rahmen;    /* Rahmen, die netdev_empfangen() erreicht haben */
    uint64_t tx_bytes;     /* Bytes der erfolgreich uebergebenen Rahmen (Ressourcenmonitor) */
    uint64_t rx_bytes;     /* Bytes der empfangenen Rahmen */
    uint64_t rx_tick;      /* timer_get_ticks() beim letzten Empfang (0 = noch nie) */
    /* Nov 2026 (Steam-Langsamkeit am LAN): wie oft der Empfangsring beim Abholen randvoll war (dann hat die Karte
     * weitere Rahmen verworfen), und wie gross er ist. 0 = Treiber misst das nicht. */
    uint32_t rx_ring_voll;
    uint16_t rx_ring_groesse;
};

void netdev_init(void);

/* Von einem Treiber beim Erkennen einer Karte aufgerufen. Gibt den
 * registrierten netdev zurueck (Speicher wird intern verwaltet,
 * Treiber muss nichts freigeben), oder NULL wenn NETDEV_MAX_KARTEN
 * bereits erreicht ist. */
struct netdev* netdev_registrieren(const char* name, const uint8_t mac[6]);

/* Karte wurde abgezogen (USB-Netzwerk): bleibt in der Liste, sendet/empfaengt aber nichts mehr. */
void netdev_entfernen(struct netdev* dev);

int             netdev_anzahl(void);
struct netdev*  netdev_get(int index);
void            netdev_standard_waehlen(struct netdev* dev);   /* NULL = wieder die erste Karte */
struct netdev*  netdev_default(void);  /* erste registrierte Karte, oder NULL */

/* Aus der Hauptschleife regelmaessig aufrufen — pollt alle
 * registrierten Karten. */
void netdev_poll_alle(void);
/* Laengste Pause zwischen zwei Abholrunden (ms, seit dem Start) und wie oft eine Pause 100 ms ueberschritt. */
uint32_t netdev_poll_pause_max_ms(void);
uint32_t netdev_poll_pausen_lang(void);
/* Aus langen Schleifen der Hauptschleife (Skripte, Seitenaufbau): Empfangsringe zwischendurch leeren, hoechstens alle 10 ms,
 * ohne Sperrabgabe; aus einer laufenden Abholrunde heraus wirkungslos. */
void netdev_poll_zwischendurch(void);
uint32_t netdev_zwischen_runden(void);
int  netdev_in_poll(void);   /* 1 = der Aufruf kommt aus einer Treiber-Empfangsschleife (poll) */

/* ─── Hintergrund-Task (z.B. Browser-Bilder) ───
 * Genau EINE Kernel-Task darf sich hier als "kooperativ" anmelden (id >= 0). Fuer sie gilt:
 *  - netdev_poll_alle() und netdev_bg_schritt() geben die Kernel-Sperre frei und die CPU ab, damit
 *    Desktop und Maus waehrend langer Downloads/Dekodierungen weiterlaufen (Muster wie dhcp_bg);
 *  - netdev_bg_abbruch() liefert 1, sobald netdev_bg_abbrechen() gerufen wurde -- die Warteschleifen
 *    in tcp/tls/dns/http brechen dann ab (der Aufruf scheitert wie bei einem Timeout).
 * Fuer alle anderen Tasks (Hauptschleife, Shell ...) aendert sich nichts. */
void netdev_bg_task_setzen(int task_id);   /* -1 = niemand */
int  netdev_bg_task_belegt(void);   /* 1 = ein Hintergrund-Netz-Task laeuft (es gibt nur einen) */
void netdev_bg_abbrechen(int an);
int  netdev_ist_bg_task(void);             /* 1 = die AUFRUFENDE Task ist der eingetragene Netz-Hintergrund-Task */
int  netdev_bg_abbruch(void);              /* 1 = die AUFRUFENDE Task soll aufhoeren */
void netdev_bg_schritt(void);
/* Weitere kooperative Netz-Tasks (langlebige Verbindungen: WebSocket, Server-Sent-Events, fortlaufende Downloads; netstrom.c). Sie duerfen sich
 * zusaetzlich zum einen Hintergrund-Task anmelden (bis NETDEV_KOOP_MAX): netdev_poll_alle()/netdev_bg_schritt() geben fuer sie ebenfalls die
 * Kernel-Sperre frei. Der Abbruch-Merker des Hintergrund-Tasks gilt fuer sie NICHT (jede Verbindung hat ihre eigene Abbruchmarke). */
#define NETDEV_KOOP_MAX 28
void netdev_koop_anmelden(int task_id);
void netdev_koop_abmelden(int task_id);              /* kooperieren (nur in der angemeldeten Task wirksam) + Notbremse fuettern */

/* Vom jeweiligen Treiber aus dessen ->poll() fuer jeden empfangenen
 * Rahmen aufgerufen. Reicht den Rahmen an die Ethernet-Schicht
 * (eth_empfangen(), siehe eth.c) weiter — netdev.c selbst kennt keine
 * Protokolldetails, das waere eine Schichtenverletzung. */
void netdev_empfangen(struct netdev* dev, const uint8_t* data, uint16_t len);

#endif /* NETDEV_H */
