/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "eth.h"
#include "ip6.h"
#include "ip.h"
#include "netorder.h"
#include "string.h"
#include "serial.h"
#include "timer.h"
#include "http.h"   /* netz_diag() */

/* ARP-Paket (RFC 826), fest fuer Ethernet+IPv4 (die einzige
 * Kombination, die dieser Stack je braucht — kein generischer
 * Hardware-/Protokolltyp-Code). */
struct arp_paket {
    uint16_t hw_typ;        /* 1 = Ethernet */
    uint16_t proto_typ;     /* 0x0800 = IPv4 */
    uint8_t  hw_len;        /* 6 */
    uint8_t  proto_len;     /* 4 */
    uint16_t operation;     /* 1 = Request, 2 = Reply */
    uint8_t  quell_mac[6];
    uint8_t  quell_ip[4];
    uint8_t  ziel_mac[6];
    uint8_t  ziel_ip[4];
} __attribute__((packed));

#define ARP_OP_REQUEST 1
#define ARP_OP_REPLY   2
#define ARP_PROBE_ANZAHL            3
#define ARP_PROBE_ABSTAND_TICKS     25   /* 250 ms */
#define ARP_PROBE_LETZTE_WARTE_TICKS 50  /* 500 ms */

#define ARP_TABELLE_GROESSE 16
#define ARP_TIMEOUT_TICKS   500   /* 5s bei 100 Hz Timer */
#define ARP_EINTRAG_TTL_TICKS (300u * 100u)  /* 5 Minuten */
#define ARP_NEUSTART_SPERRE_TICKS 3000   /* Kartenneustart hoechstens alle 30 s (gegen Schleifen bei gezogenem Kabel) */
#define ARP_LINK_WARTEN_TICKS 200        /* 2 s nach dem Neustart auf den Link warten */

struct arp_eintrag {
    uint8_t  ip[4];
    uint8_t  mac[6];
    uint64_t ablauf_ticks;
    int      belegt;
};

static struct arp_eintrag g_arp_tabelle[ARP_TABELLE_GROESSE];
static int g_arp_fehl_gemeldet = 0;
/* Adresspruefung (RFC 5227, vereinfacht): waehrend arp_adresse_pruefen() meldet arp_empfangen() jedes ARP-Paket eines FREMDEN Geraets,
 * das diese Adresse als Absender traegt oder selbst danach fragt (eine gleichzeitige Pruefung durch ein anderes Geraet). */
static volatile int g_probe_aktiv = 0;
static volatile int g_probe_konflikt = 0;
static uint8_t g_probe_ip[4];
static uint8_t g_probe_mac[6];
static int g_konflikt_gemeldet = 0;
static uint8_t g_konflikt_mac5 = 0;
static int g_arp_anfrage_gesendet = 0;     /* siehe arp_aufloesen(): Anfragen aus der Empfangsschleife begrenzen */
static uint64_t g_arp_anfrage_tick = 0;   /* ARP-Fehlschlag schon in der Netzdiagnose? (erst nach einer Aufloesung wieder melden) */
static uint8_t g_eigene_ip[4] = {0, 0, 0, 0};

void eth_init(void) {
    memset(g_arp_tabelle, 0, sizeof(g_arp_tabelle));
}

void eth_set_eigene_ip(const uint8_t ip[4]) {
    for (int i = 0; i < 4; i++) g_eigene_ip[i] = ip[i];
}

static int ip_gleich(const uint8_t a[4], const uint8_t b[4]) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static struct arp_eintrag* arp_suchen(const uint8_t ip[4]) {
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < ARP_TABELLE_GROESSE; i++) {
        if (!g_arp_tabelle[i].belegt) continue;
        if (g_arp_tabelle[i].ablauf_ticks < jetzt) {
            g_arp_tabelle[i].belegt = 0;   /* abgelaufen, beim Durchsuchen aufraeumen */
            continue;
        }
        if (ip_gleich(g_arp_tabelle[i].ip, ip)) return &g_arp_tabelle[i];
    }
    return 0;
}

static void arp_eintragen(const uint8_t ip[4], const uint8_t mac[6]) {
    struct arp_eintrag* vorhanden = arp_suchen(ip);
    struct arp_eintrag* ziel = vorhanden;
    if (!ziel) {
        /* Freien oder, falls keiner frei, den am laengsten bestehenden
         * (Index 0 nach einfachem Rundlauf) Eintrag verwenden — fuer
         * eine Handvoll gleichzeitiger Verbindungen (Plan-Vorgabe fuer
         * TCP: "z.B. 8") reicht ein simples Ersetzungsschema. */
        for (int i = 0; i < ARP_TABELLE_GROESSE; i++) {
            if (!g_arp_tabelle[i].belegt) { ziel = &g_arp_tabelle[i]; break; }
        }
        if (!ziel) ziel = &g_arp_tabelle[0];
    }
    for (int i = 0; i < 4; i++) ziel->ip[i] = ip[i];
    for (int i = 0; i < 6; i++) ziel->mac[i] = mac[i];
    ziel->ablauf_ticks = timer_get_ticks() + ARP_EINTRAG_TTL_TICKS;
    ziel->belegt = 1;
}

static void eth_frame_senden(struct netdev* dev, const uint8_t ziel_mac[6],
                              uint16_t ethertype, const void* nutzlast, uint16_t nutzlast_len) {
    uint8_t puffer[NETDEV_MAX_FRAME];
    if ((uint32_t)ETH_HEADER_LEN + nutzlast_len > sizeof(puffer)) {
        serial_debug_print("[eth] Rahmen zu gross, verworfen.\n");
        return;
    }
    struct eth_header* hdr = (struct eth_header*)puffer;
    for (int i = 0; i < 6; i++) hdr->ziel_mac[i] = ziel_mac[i];
    for (int i = 0; i < 6; i++) hdr->quell_mac[i] = dev->mac[i];
    hdr->ethertype = htons(ethertype);
    memcpy(puffer + ETH_HEADER_LEN, nutzlast, nutzlast_len);

    uint16_t gesamt = ETH_HEADER_LEN + nutzlast_len;
    /* Ethernet verlangt mindestens 60 Byte vor der CRC (die die Karte
     * selbst anhaengt) — kuerzere Rahmen mit Nullen auffuellen, sonst
     * lehnen manche Controller/Switches den Rahmen ab. */
    if (gesamt < 60) {
        memset(puffer + gesamt, 0, 60 - gesamt);
        gesamt = 60;
    }
    if (dev->send(dev, puffer, gesamt)) { dev->tx_ok++; dev->tx_bytes += gesamt; } else dev->tx_fehl++;
}

static void arp_anfrage_senden(struct netdev* dev, const uint8_t ziel_ip[4]) {
    struct arp_paket paket;
    memset(&paket, 0, sizeof(paket));
    paket.hw_typ = htons(1);
    paket.proto_typ = htons(ETH_TYPE_IPV4);
    paket.hw_len = 6;
    paket.proto_len = 4;
    paket.operation = htons(ARP_OP_REQUEST);
    for (int i = 0; i < 6; i++) paket.quell_mac[i] = dev->mac[i];
    for (int i = 0; i < 4; i++) paket.quell_ip[i] = g_eigene_ip[i];
    memset(paket.ziel_mac, 0, 6);   /* im Request unbekannt/ignoriert */
    for (int i = 0; i < 4; i++) paket.ziel_ip[i] = ziel_ip[i];

    uint8_t broadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    eth_frame_senden(dev, broadcast, ETH_TYPE_ARP, &paket, sizeof(paket));
}

/* Ein ARP-Versuch: Anfrage senden, bis zu `ticks` auf die Antwort warten.
 * 1 = MAC gefunden, 0 = keine Antwort, -1 = Abbruch durch den Aufrufer (netdev_bg_abbruch). */
static int arp_versuch(struct netdev* dev, const uint8_t ip[4], uint8_t ziel_mac_out[6], uint64_t ticks) {
    arp_anfrage_senden(dev, ip);

    uint64_t start = timer_get_ticks();
    netzwerk_wegpunkt_setzen("eth: arp_aufloesen (warte auf ARP-Antwort)");
    while (timer_get_ticks() - start < ticks) {
        netdev_poll_alle();
        timer_lebenszeichen();   /* wir warten legitim, kein echter Haenger -- siehe Notbremse in timer.h */
        struct arp_eintrag* jetzt_da = arp_suchen(ip);
        if (jetzt_da) {
            for (int i = 0; i < 6; i++) ziel_mac_out[i] = jetzt_da->mac[i];
            return 1;
        }
        if (netdev_bg_abbruch()) return -1;
    }
    return 0;
}

int arp_aufloesen(struct netdev* dev, const uint8_t ip[4], uint8_t ziel_mac_out[6]) {
    if (!dev) return 0;

    struct arp_eintrag* vorhanden = arp_suchen(ip);
    if (vorhanden) {
        for (int i = 0; i < 6; i++) ziel_mac_out[i] = vorhanden->mac[i];
        vorhanden->ablauf_ticks = timer_get_ticks() + ARP_EINTRAG_TTL_TICKS;   /* gleitend: ein benutzter Eintrag laeuft nicht mitten im Transfer ab */
        return 1;
    }

    /* Aus einer Treiber-Empfangsschleife heraus (z.B. ein ACK fuer ein empfangenes TCP-Segment braucht die MAC des Gateways)
     * wird NICHT gewartet: das Warten pollt weiter, das naechste Segment loest das naechste ACK und damit die naechste Wartezeit
     * aus, ineinander verschachtelt (ca. 3 KB Stack je Ebene, ein 32-KB-TCP-Fenster sind 22 Segmente = 66 KB bei 64 KB Task-
     * Stack -> Stackueberlauf in den Nachbarblock). Stattdessen: hoechstens alle 100 ms eine ARP-Anfrage senden und diesen
     * Rahmen verwerfen; TCP wiederholt, die ARP-Antwort lernt die aeussere Schleife. */
    if (netdev_in_poll()) {
        uint64_t jetzt = timer_get_ticks();
        if (!g_arp_anfrage_gesendet || jetzt - g_arp_anfrage_tick >= 10) {
            g_arp_anfrage_gesendet = 1; g_arp_anfrage_tick = jetzt;
            arp_anfrage_senden(dev, ip);
        }
        return 0;
    }

    int r = arp_versuch(dev, ip, ziel_mac_out, ARP_TIMEOUT_TICKS);
    if (r == 1) { g_arp_fehl_gemeldet = 0; return 1; }
    if (r < 0) return 0;   /* Aufrufer hat abgebrochen: kein Fehler der Karte */

    serial_debug_print("[arp] Aufloesung per Timeout fehlgeschlagen.\n");
    /* Nur die Tatsachen: was der Stack uebergeben und bekommen hat. Ob TX oder RX der Karte haengt, ergibt sich
     * daraus nicht von selbst -- es wird hier nichts gedeutet. Einmal je Ausfall, damit die zehn Zeilen reichen. */
    int erste_meldung = !g_arp_fehl_gemeldet;
    if (erste_meldung) {
        g_arp_fehl_gemeldet = 1;
        netz_diag("ARP ohne Antwort nach 5 s, Ziel-IP letztes Byte:", 0, ip[3], -1);
        netz_diag("  Karte: Senden ok/fehl:", dev->name, (long)dev->tx_ok, (long)dev->tx_fehl);
        netz_diag("  Karte: Empfangen gesamt / 1/100 s seit letztem (-2=nie):", 0, (long)dev->rx_rahmen,
                  dev->rx_tick ? (long)(timer_get_ticks() - dev->rx_tick) : -2);
    }

    /* Neustart der Karte (Wartung, siehe eth_karte_neu_starten()), danach genau ein neuer ARP-Versuch. */
    int nr = eth_karte_neu_starten(dev);
    if (nr == ETH_NEUSTART_KEIN_TREIBER) {
        if (erste_meldung) netz_diag("  Kein Neustart: dieser Treiber kann die Karte nicht neu starten:", dev->name, -1, -1);
        return 0;
    }
    if (nr == ETH_NEUSTART_KEIN_LINK) {
        if (erste_meldung) netz_diag("  Kein Neustart: Karte meldet keinen Link (Kabel?):", dev->name, -1, -1);
        return 0;
    }
    if (nr == ETH_NEUSTART_GESPERRT) return 0;   /* erst kuerzlich neu gestartet; der Ausfall ist schon gemeldet */
    netz_diag("  Grund des Neustarts: ARP ohne Antwort", 0, -1, -1);

    r = arp_versuch(dev, ip, ziel_mac_out, ARP_TIMEOUT_TICKS);
    if (r == 1) {
        g_arp_fehl_gemeldet = 0;
        netz_diag("  Nach dem Neustart: ARP-Antwort da, Netz wieder erreichbar:", dev->name, -1, -1);
        return 1;
    }
    if (r == 0) netz_diag("  Nach dem Neustart: weiter keine ARP-Antwort (Router/Kabel/Karte?):", dev->name, -1, -1);
    return 0;
}

/* Kartenneustart: Wartung, damit das Netz benutzbar bleibt. Er aendert keine Einstellung und keine Daten, wird aber
 * immer in "Details >>" gemeldet. Hoechstens einmal je ETH_NEUSTART_SPERRE_TICKS und Karte; der Aufrufer macht danach
 * genau einen neuen Versuch. Rueckgabe: 1 = neu gestartet (Link-Wartezeit abgelaufen), sonst ETH_NEUSTART_*. */
int eth_karte_neu_starten(struct netdev* dev) {
    if (!dev || !dev->neu_starten) return ETH_NEUSTART_KEIN_TREIBER;
    if (!dev->verbunden) return ETH_NEUSTART_KEIN_LINK;
    if (dev->neustart_tick && timer_get_ticks() - dev->neustart_tick < ARP_NEUSTART_SPERRE_TICKS) return ETH_NEUSTART_GESPERRT;
    if (netdev_in_poll()) {
        /* Wir stecken in der Empfangsschleife dieses Treibers (z.B. ein ACK braucht ARP). Ein Reset hier wuerde Ring und
         * Zeiger unter der Schleife wegziehen: erst nach der Schleife (netdev_poll_alle). */
        if (!dev->neustart_offen) netz_diag("Kartenneustart aufgeschoben (Empfangsschleife):", dev->name, -1, -1);
        dev->neustart_offen = 1;
        return ETH_NEUSTART_GESPERRT;
    }

    dev->neustart_tick = timer_get_ticks();
    dev->neustarts++;
    netz_diag("Karte wird neu gestartet, Neustart Nr.:", dev->name, (long)dev->neustarts, -1);
    serial_debug_print("[eth] Karte wird neu gestartet.\n");
    dev->neu_starten(dev);

    /* Link nach dem Reset aufbauen lassen (Auto-Negotiation), dabei weiter empfangen */
    uint64_t t0 = timer_get_ticks();
    while (timer_get_ticks() - t0 < ARP_LINK_WARTEN_TICKS) {
        netdev_poll_alle();
        timer_lebenszeichen();
        if (netdev_bg_abbruch()) break;
    }
    return 1;
}

int eth_senden_mac(struct netdev* dev, const uint8_t ziel_mac[6], uint16_t ethertype, const void* nutzlast, uint16_t nutzlast_len) {
    if (!dev) return 0;
    eth_frame_senden(dev, ziel_mac, ethertype, nutzlast, nutzlast_len);
    return 1;
}

int eth_senden(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ethertype,
               const void* nutzlast, uint16_t nutzlast_len) {
    if (!dev) return 0;

    uint8_t ziel_mac[6];
    if (!arp_aufloesen(dev, ziel_ip, ziel_mac)) return 0;

    eth_frame_senden(dev, ziel_mac, ethertype, nutzlast, nutzlast_len);
    return 1;
}

/* ARP-Adresspruefung (RFC 5227, vereinfacht). Sendet 3 Probes (Absender 0.0.0.0, Abstand 250 ms) und wartet danach 500 ms.
 * Rueckgabe: ARP_PRUEFUNG_KEINE_ANTWORT (0) = niemand hat geantwortet -- das heisst NICHT, dass die Adresse frei ist (ein Geraet
 * kann schlafen oder ARP filtern); ARP_PRUEFUNG_BELEGT (1) = ein anderes Geraet hat geantwortet (MAC in beleger_mac);
 * ARP_PRUEFUNG_KEIN_SENDEN (-1) = die Karte hat kein Paket gesendet (Ergebnis unbekannt); ARP_PRUEFUNG_ABBRUCH (-2).
 * warte (optional) wird in jeder Warteschleife aufgerufen, damit Aufrufer kooperativ weiterlaufen koennen. */
int arp_adresse_pruefen(struct netdev* dev, const uint8_t ip[4], uint8_t beleger_mac[6], void (*warte)(void)) {
    if (!dev) return ARP_PRUEFUNG_KEIN_SENDEN;
    uint32_t tx_vorher = dev->tx_ok;
    for (int i = 0; i < 4; i++) g_probe_ip[i] = ip[i];
    g_probe_konflikt = 0;
    g_probe_aktiv = 1;

    int ergebnis = ARP_PRUEFUNG_KEINE_ANTWORT;
    for (int versuch = 0; versuch < ARP_PROBE_ANZAHL && ergebnis == ARP_PRUEFUNG_KEINE_ANTWORT; versuch++) {
        struct arp_paket p;
        memset(&p, 0, sizeof(p));
        p.hw_typ = htons(1); p.proto_typ = htons(ETH_TYPE_IPV4); p.hw_len = 6; p.proto_len = 4;
        p.operation = htons(ARP_OP_REQUEST);
        for (int i = 0; i < 6; i++) p.quell_mac[i] = dev->mac[i];
        for (int i = 0; i < 4; i++) p.ziel_ip[i] = ip[i];   /* quell_ip bleibt 0.0.0.0 */
        uint8_t bc[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        eth_frame_senden(dev, bc, ETH_TYPE_ARP, &p, sizeof(p));

        uint64_t start = timer_get_ticks();
        uint64_t dauer = (versuch == ARP_PROBE_ANZAHL - 1) ? ARP_PROBE_LETZTE_WARTE_TICKS : ARP_PROBE_ABSTAND_TICKS;
        while (timer_get_ticks() - start < dauer) {
            netdev_poll_alle();
            timer_lebenszeichen();
            if (warte) warte();
            if (g_probe_konflikt) { ergebnis = ARP_PRUEFUNG_BELEGT; break; }
            if (netdev_bg_abbruch()) { ergebnis = ARP_PRUEFUNG_ABBRUCH; break; }
        }
    }
    g_probe_aktiv = 0;
    if (ergebnis == ARP_PRUEFUNG_BELEGT && beleger_mac) for (int i = 0; i < 6; i++) beleger_mac[i] = g_probe_mac[i];
    if (ergebnis == ARP_PRUEFUNG_KEINE_ANTWORT && dev->tx_ok == tx_vorher) ergebnis = ARP_PRUEFUNG_KEIN_SENDEN;
    return ergebnis;
}

/* Gratis-ARP: "Diese IP gehoert dieser MAC" -- 2x im Abstand von 2 s waere RFC-konform; hier 2 Rahmen direkt hintereinander,
 * damit der Aufrufer nicht warten muss. */
void arp_ankuendigen(struct netdev* dev, const uint8_t ip[4]) {
    if (!dev) return;
    for (int n = 0; n < 2; n++) {
        struct arp_paket p;
        memset(&p, 0, sizeof(p));
        p.hw_typ = htons(1); p.proto_typ = htons(ETH_TYPE_IPV4); p.hw_len = 6; p.proto_len = 4;
        p.operation = htons(ARP_OP_REQUEST);
        for (int i = 0; i < 6; i++) p.quell_mac[i] = dev->mac[i];
        for (int i = 0; i < 4; i++) { p.quell_ip[i] = ip[i]; p.ziel_ip[i] = ip[i]; }
        uint8_t bc[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        eth_frame_senden(dev, bc, ETH_TYPE_ARP, &p, sizeof(p));
    }
}

static void arp_empfangen(struct netdev* dev, const struct arp_paket* paket) {
    if (ntohs(paket->hw_typ) != 1 || ntohs(paket->proto_typ) != ETH_TYPE_IPV4) return;

    if (g_probe_aktiv) {
        int fremd = 0;
        for (int i = 0; i < 6; i++) if (paket->quell_mac[i] != dev->mac[i]) fremd = 1;
        int absender_null = !(paket->quell_ip[0] || paket->quell_ip[1] || paket->quell_ip[2] || paket->quell_ip[3]);
        if (fremd && (ip_gleich(paket->quell_ip, g_probe_ip) || (absender_null && ip_gleich(paket->ziel_ip, g_probe_ip)))) {
            g_probe_konflikt = 1;
            for (int i = 0; i < 6; i++) g_probe_mac[i] = paket->quell_mac[i];
        }
    }
    int absender_null2 = !(paket->quell_ip[0] || paket->quell_ip[1] || paket->quell_ip[2] || paket->quell_ip[3]);
    /* ARP-Probe eines anderen Geraets (Absender 0.0.0.0): nichts lernen. Fragt es nach UNSERER Adresse, antworten wir unten wie
     * gewohnt (wir verteidigen sie). */
    if (!absender_null2) {
        /* Jede gesehene Zuordnung merken, nicht nur direkt an uns gerichtete Antworten — spart spaetere eigene Anfragen (wie es
         * echte Stacks per "ARP-Gratis-Lernen" auch machen). */
        /* IP-Konflikt (rein passiv, keine Verhaltensaenderung): Ein ARP-Paket mit UNSERER IP als Absender, aber fremder MAC heisst:
         * ein anderes Geraet im Netz benutzt dieselbe Adresse. Dann landet ein Teil der Antworten beim anderen Geraet (Pakete "gehen
         * verloren", ARP/DNS bleiben stumm). Das System sagt es ehrlich: einmal je fremder MAC in "Details >>". */
        int eigene_ip_gesetzt = g_eigene_ip[0] || g_eigene_ip[1] || g_eigene_ip[2] || g_eigene_ip[3];
        if (eigene_ip_gesetzt && ip_gleich(paket->quell_ip, g_eigene_ip)) {
            int fremd = 0;
            for (int i = 0; i < 6; i++) if (paket->quell_mac[i] != dev->mac[i]) fremd = 1;
            if (fremd) {
                if (g_konflikt_mac5 != paket->quell_mac[5] || !g_konflikt_gemeldet) {
                    g_konflikt_gemeldet = 1; g_konflikt_mac5 = paket->quell_mac[5];
                    netz_diag("IP-KONFLIKT: unsere IP (letztes Byte, dann MAC-Bytes 4/5 des anderen Geraets):", 0, g_eigene_ip[3],
                              (long)(paket->quell_mac[4] * 256 + paket->quell_mac[5]));
                    serial_debug_print("[eth] IP-KONFLIKT: ein anderes Geraet benutzt unsere IP-Adresse.\n");
                }
                return;   /* nicht in die ARP-Tabelle uebernehmen: unsere eigene IP gehoert nicht in die Tabelle */
            }
        }
        arp_eintragen(paket->quell_ip, paket->quell_mac);
    }

    if (ntohs(paket->operation) != ARP_OP_REQUEST) return;
    if (g_eigene_ip[0] == 0 && g_eigene_ip[1] == 0 && g_eigene_ip[2] == 0 && g_eigene_ip[3] == 0) {
        return;   /* keine eigene IP konfiguriert, auf nichts antworten */
    }
    if (!ip_gleich(paket->ziel_ip, g_eigene_ip)) return;   /* nicht an uns gerichtet */

    struct arp_paket antwort;
    memset(&antwort, 0, sizeof(antwort));
    antwort.hw_typ = htons(1);
    antwort.proto_typ = htons(ETH_TYPE_IPV4);
    antwort.hw_len = 6;
    antwort.proto_len = 4;
    antwort.operation = htons(ARP_OP_REPLY);
    for (int i = 0; i < 6; i++) antwort.quell_mac[i] = dev->mac[i];
    for (int i = 0; i < 4; i++) antwort.quell_ip[i] = g_eigene_ip[i];
    for (int i = 0; i < 6; i++) antwort.ziel_mac[i] = paket->quell_mac[i];
    for (int i = 0; i < 4; i++) antwort.ziel_ip[i] = paket->quell_ip[i];

    eth_frame_senden(dev, paket->quell_mac, ETH_TYPE_ARP, &antwort, sizeof(antwort));
}

void eth_empfangen(struct netdev* dev, const uint8_t* data, uint16_t len) {
    if (len < ETH_HEADER_LEN) return;
    const struct eth_header* hdr = (const struct eth_header*)data;
    uint16_t ethertype = ntohs(hdr->ethertype);
    const uint8_t* nutzlast = data + ETH_HEADER_LEN;
    uint16_t nutzlast_len = len - ETH_HEADER_LEN;

    if (ethertype == ETH_TYPE_ARP) {
        if (nutzlast_len < sizeof(struct arp_paket)) return;
        arp_empfangen(dev, (const struct arp_paket*)nutzlast);
    } else if (ethertype == ETH_TYPE_IPV4) {
        ip_empfangen(dev, nutzlast, nutzlast_len);
    } else if (ethertype == ETH_TYPE_IPV6) {
        ip6_empfangen(dev, nutzlast, nutzlast_len, hdr->quell_mac);
    }
    /* Andere EtherTypes (IPv6, VLAN-Tags, ...) bewusst ignoriert —
     * ausserhalb des Plan-Umfangs. */
}
