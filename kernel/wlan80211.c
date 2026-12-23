/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "wlan80211.h"
#include "eth.h"
#include "netorder.h"
#include "string.h"
#include "serial.h"
#include "timer.h"
#include "psa/crypto.h"
#include "sae.h"

/*
 * Alle Mehrbyte-Felder im 802.11-Header sind laut Spezifikation
 * LITTLE-ENDIAN — anders als TCP/IP (big-endian/"Netzwerk-Byte-
 * Reihenfolge")! Auf x86 (unserer einzigen Zielplattform) ist das
 * die native Byte-Reihenfolge, wir brauchen also HIER kein htons()/
 * ntohs() (im Unterschied zu eth.c/ip.c/udp.c/tcp.c). Bewusst NICHT
 * vergessen, sondern eine echte Eigenheit dieser Schicht.
 */

#define WLAN80211_TYPE_MGMT 0
#define WLAN80211_TYPE_DATA 2

#define WLAN80211_ST_ASSOC_REQ   0x0
#define WLAN80211_ST_ASSOC_RESP  0x1
#define WLAN80211_ST_PROBE_REQ   0x4
#define WLAN80211_ST_PROBE_RESP  0x5
#define WLAN80211_ST_BEACON      0x8
#define WLAN80211_ST_DISASSOC    0xA
#define WLAN80211_ST_AUTH        0xB
#define WLAN80211_ST_DEAUTH      0xC
#define WLAN80211_ST_DATA        0x0

#define FC_PROTECTED (1u << 14)
#define FC_TODS   (1u << 8)
#define FC_FROMDS (1u << 9)

#define IE_SSID            0
#define IE_SUPPORTED_RATES 1
#define IE_DS_PARAMETER_SET 3
#define IE_RSN             48

#define CAP_PRIVACY (1u << 4)

#define WLAN80211_AUTH_ALG_OPEN 0
#define WLAN80211_AUTH_ALG_SAE  3
#define IE_RSNXE 244
#define STATUS_ANTI_CLOGGING 76
#define STATUS_GRUPPE_NICHT_UNTERSTUETZT 77
#define STATUS_SAE_H2E 126

#define EAPOL_ETHERTYPE 0x888E
#define EAPOL_TYPE_KEY  3
#define EAPOL_KEY_DESCRIPTOR_RSN 2

/* Key-Info-Bits im EAPOL-Key-Rahmen (IEEE 802.11i 8.5.2) — nur die,
 * die wir tatsaechlich auswerten/setzen. */
#define EAPOL_KEYINFO_VERSION_AES_SHA1 2u   /* Key Descriptor Version 2: HMAC-SHA1-128-MIC + AES-Key-Wrap (WPA2-PSK/CCMP). Fehlte frueher -- ein echter AP verwirft Nachricht 2 ohne. Bei SAE (AKM-definiert) ist die Version 0. */
#define EAPOL_KEYINFO_KEYTYPE_PAIRWISE (1u << 3)
#define EAPOL_KEYINFO_INSTALL          (1u << 6)
#define EAPOL_KEYINFO_ACK              (1u << 7)
#define EAPOL_KEYINFO_MIC              (1u << 8)
#define EAPOL_KEYINFO_SECURE           (1u << 9)
#define EAPOL_KEYINFO_ENCRYPTED_KEYDATA (1u << 12)

struct wlan80211_mgmt_header {
    uint16_t frame_control;
    uint16_t duration;
    uint8_t  addr1[6];   /* Empfaenger (RA) */
    uint8_t  addr2[6];   /* Sender (TA) */
    uint8_t  addr3[6];   /* BSSID */
    uint16_t seq_ctrl;
} __attribute__((packed));

#define MGMT_HEADER_LEN 24

/* Datenrahmen-Header, NUR fuer unseren einzigen Fall: Infrastruktur-
 * Modus, Station -> Access Point (ToDS=1, FromDS=0). addr4 (fuer
 * WDS/Mesh) existiert bei uns nie, deshalb nicht Teil der Struktur —
 * eine vierte Adresse waere ein eigener, hier nicht gebrauchter Fall. */
struct wlan80211_data_header_tods {
    uint16_t frame_control;
    uint16_t duration;
    uint8_t  addr1[6];   /* BSSID (Empfaenger = AP) */
    uint8_t  addr2[6];   /* unsere eigene MAC (Sender) */
    uint8_t  addr3[6];   /* endgueltiges Ziel (Ethernet-Zieladresse) */
    uint16_t seq_ctrl;
} __attribute__((packed));

/* Gegenrichtung: AP -> Station (ToDS=0, FromDS=1) — Feldreihenfolge
 * unterscheidet sich, siehe RX-Pfad in wlan80211_rahmen_verarbeiten(). */
struct wlan80211_data_header_fromds {
    uint16_t frame_control;
    uint16_t duration;
    uint8_t  addr1[6];   /* wir selbst (Ziel) */
    uint8_t  addr2[6];   /* BSSID (Sender = AP) */
    uint8_t  addr3[6];   /* urspruengliche Ethernet-Quelladresse */
    uint16_t seq_ctrl;
} __attribute__((packed));

/* RFC-1042/SNAP-Kapselung — ersetzt bei 802.11-Datenrahmen das
 * EtherType-Feld, das der 802.11-Header selbst nicht hat. */
struct llc_snap_header {
    uint8_t  dsap;
    uint8_t  ssap;
    uint8_t  control;
    uint8_t  oui[3];
    uint16_t ethertype;   /* big-endian, wie bei echtem Ethernet auch */
} __attribute__((packed));

#define LLC_SNAP_LEN 8

struct auth_body {
    uint16_t algorithmus;
    uint16_t sequenznummer;
    uint16_t statuscode;
} __attribute__((packed));

struct assoc_req_body_fix {
    uint16_t capability_info;
    uint16_t listen_interval;
} __attribute__((packed));

struct assoc_resp_body_fix {
    uint16_t capability_info;
    uint16_t statuscode;
    uint16_t assoziations_id;
} __attribute__((packed));

/* EAPOL-Key-Rahmen (IEEE 802.1X-2010 11.3.2 + IEEE 802.11i 8.5.2) —
 * ALLE Mehrbyte-Felder hier sind BIG-ENDIAN (anders als der 802.11-
 * Header selbst, siehe Kommentar oben — 802.1X kommt aus der
 * "normalen" Ethernet-Welt, nicht aus 802.11). Deshalb htons()/htonl()
 * an dieser Stelle bewusst gebraucht. */
struct eapol_header {
    uint8_t  version;
    uint8_t  typ;      /* 3 = Key */
    uint16_t laenge;   /* big-endian, Laenge des Rests NACH diesem Feld */
} __attribute__((packed));

struct eapol_key_body {
    uint8_t  descriptor_typ;      /* 2 = RSN/WPA2 */
    uint16_t key_info;            /* big-endian */
    uint16_t key_length;          /* big-endian */
    uint8_t  replay_counter[8];   /* big-endian, als Byte-Array (64 Bit) */
    uint8_t  key_nonce[32];
    uint8_t  key_iv[16];
    uint8_t  key_rsc[8];
    uint8_t  reserviert[8];
    uint8_t  key_mic[16];
    uint16_t key_data_length;     /* big-endian */
    /* danach: key_data[key_data_length] */
} __attribute__((packed));

#define EAPOL_KEY_BODY_LEN 95   /* sizeof waere wegen Padding evtl. falsch, deshalb als Konstante */

/* Antwort-Polling-Zustand fuer Auth/Assoc — gleiches Muster wie
 * arp.c/icmp.c/dns.c/dhcp.c. Nur EINE Verbindung gleichzeitig in
 * Arbeit (kein Mehrfach-WLAN-Interface-Betrieb vorgesehen). */
static volatile int g_warte_auf_auth = 0;
static volatile int g_warte_auf_assoc = 0;
static volatile int g_antwort_da = 0;
static uint16_t g_antwort_statuscode = 0;
static uint16_t g_antwort_aid = 0;

/* EAPOL-Key-Handshake (WPA2, siehe wpa2.h) — gleiches Polling-Prinzip
 * wie oben bei Auth/Assoc. g_eapol_puffer haelt den kompletten
 * EAPOL-Rahmen (Header+Body+Key-Data) des zuletzt empfangenen
 * Schluessel-Rahmens waehrend ein Handshake laeuft. */
static volatile int g_warte_auf_eapol = 0;
static volatile int g_eapol_da = 0;
static uint8_t g_eapol_puffer[4 + EAPOL_KEY_BODY_LEN + 256];
static uint32_t g_eapol_laenge = 0;

static const uint8_t BROADCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static struct wlan80211_karte* g_karten[WLAN80211_MAX_KARTEN];
static int g_karten_anzahl = 0;

static uint16_t naechste_seq(struct wlan80211_karte* k) {
    uint16_t s = k->naechste_sequenznummer;
    k->naechste_sequenznummer = (uint16_t)((k->naechste_sequenznummer + 1) & 0x0FFF);
    return (uint16_t)(s << 4);   /* Fragmentnummer (untere 4 Bit) bleibt immer 0 — keine Fragmentierung */
}

/* Sucht ein Information Element mit gegebenem Tag in einem IE-Block.
 * Gibt bei Erfolg 1 zurueck und schreibt Zeiger+Laenge der reinen
 * Nutzdaten (ohne Tag/Laengen-Byte) nach *daten_out bzw. *len_out. */
static int ie_suchen(const uint8_t* block, uint32_t block_len, uint8_t gesuchter_tag,
                     const uint8_t** daten_out, uint8_t* len_out) {
    uint32_t pos = 0;
    while (pos + 2 <= block_len) {
        uint8_t tag = block[pos];
        uint8_t laenge = block[pos + 1];
        if (pos + 2 + laenge > block_len) break;   /* beschaedigter Block */
        if (tag == gesuchter_tag) {
            *daten_out = block + pos + 2;
            *len_out = laenge;
            return 1;
        }
        pos += (uint32_t)2 + laenge;
    }
    return 0;
}

void wlan80211_karte_einrichten(struct wlan80211_karte* karte, struct netdev* nd) {
    karte->dev = nd;
    karte->naechste_sequenznummer = 0;
    karte->status = WLAN80211_GETRENNT;
    karte->gefundene_anzahl = 0;
    nd->priv = karte;
    nd->send = wlan80211_senden;

    if (g_karten_anzahl < WLAN80211_MAX_KARTEN) {
        g_karten[g_karten_anzahl++] = karte;
    }
}

struct wlan80211_karte* wlan80211_karte_get(int index) {
    if (index < 0 || index >= g_karten_anzahl) return 0;
    return g_karten[index];
}

int wlan80211_karten_anzahl(void) {
    return g_karten_anzahl;
}

int wlan80211_senden(struct netdev* dev, const void* data, uint16_t len) {
    struct wlan80211_karte* k = (struct wlan80211_karte*)dev->priv;
    if (k->status != WLAN80211_VERBUNDEN) {
        serial_debug_print("[wlan80211] Senden ohne Verbindung abgelehnt.\n");
        return 0;
    }
    if (len < ETH_HEADER_LEN) return 0;

    const uint8_t* eth_daten = (const uint8_t*)data;
    const uint8_t* eth_ziel = eth_daten;
    const uint8_t* eth_quelle = eth_daten + 6;
    uint16_t ethertype_roh;
    memcpy(&ethertype_roh, eth_daten + 12, 2);   /* bereits big-endian auf dem Draht, 1:1 uebernehmbar */

    uint8_t puffer[MGMT_HEADER_LEN + CCMP_HEADER_LEN + LLC_SNAP_LEN + 1520 + CCMP_MIC_LEN];
    struct wlan80211_data_header_tods* hdr = (struct wlan80211_data_header_tods*)puffer;
    hdr->frame_control = (uint16_t)((WLAN80211_TYPE_DATA << 2) | (WLAN80211_ST_DATA << 4) | FC_TODS |
                                    (k->wpa2_aktiv ? FC_PROTECTED : 0));
    hdr->duration = 0;
    memcpy(hdr->addr1, k->bssid, 6);
    memcpy(hdr->addr2, eth_quelle, 6);
    memcpy(hdr->addr3, eth_ziel, 6);
    hdr->seq_ctrl = naechste_seq(k);

    struct llc_snap_header* llc = (struct llc_snap_header*)(puffer + MGMT_HEADER_LEN);
    llc->dsap = 0xAA; llc->ssap = 0xAA; llc->control = 0x03;
    llc->oui[0] = 0; llc->oui[1] = 0; llc->oui[2] = 0;
    llc->ethertype = ethertype_roh;

    uint16_t nutzlast_len = (uint16_t)(len - ETH_HEADER_LEN);
    if ((uint32_t)MGMT_HEADER_LEN + LLC_SNAP_LEN + nutzlast_len + (k->wpa2_aktiv ? CCMP_HEADER_LEN + CCMP_MIC_LEN : 0) > sizeof(puffer)) {
        serial_debug_print("[wlan80211] Rahmen zu gross, verworfen.\n");
        return 0;
    }
    memcpy(puffer + MGMT_HEADER_LEN + LLC_SNAP_LEN, eth_daten + ETH_HEADER_LEN, nutzlast_len);

    uint16_t gesamt = (uint16_t)(MGMT_HEADER_LEN + LLC_SNAP_LEN + nutzlast_len);
    if (k->wpa2_aktiv) {
        gesamt = wpa2_ccmp_verschluesseln(&k->wpa2, puffer, MGMT_HEADER_LEN,
                                          (uint16_t)(LLC_SNAP_LEN + nutzlast_len), sizeof(puffer));
        if (gesamt == 0) {
            serial_debug_print("[wlan80211] CCMP-Verschluesselung fehlgeschlagen, Rahmen verworfen.\n");
            return 0;
        }
    }
    return k->roh_senden(k->chip_kontext, puffer, gesamt);
}

static void probe_request_senden(struct wlan80211_karte* k, const char* ssid, uint8_t kanal) {
    uint8_t puffer[MGMT_HEADER_LEN + 2 + WLAN80211_MAX_SSID_LEN + 2 + 8];
    struct wlan80211_mgmt_header* hdr = (struct wlan80211_mgmt_header*)puffer;
    hdr->frame_control = (uint16_t)((WLAN80211_TYPE_MGMT << 2) | (WLAN80211_ST_PROBE_REQ << 4));
    hdr->duration = 0;
    memcpy(hdr->addr1, BROADCAST_MAC, 6);
    memcpy(hdr->addr2, k->dev->mac, 6);
    memcpy(hdr->addr3, BROADCAST_MAC, 6);
    hdr->seq_ctrl = naechste_seq(k);

    uint32_t pos = MGMT_HEADER_LEN;
    uint8_t ssid_len = ssid ? (uint8_t)strlen(ssid) : 0;
    if (ssid_len > WLAN80211_MAX_SSID_LEN) ssid_len = WLAN80211_MAX_SSID_LEN;
    puffer[pos++] = IE_SSID;
    puffer[pos++] = ssid_len;
    if (ssid_len > 0) { memcpy(puffer + pos, ssid, ssid_len); pos += ssid_len; }
    /* SSID-Element mit Laenge 0 = "Wildcard", jeder AP antwortet —
     * genau das wollen wir beim Scannen (ssid == NULL). */

    /* Unterstuetzte Basisraten -- bandabhaengig: 5 GHz kennt kein CCK
     * (Raten 1/2/5.5/11 Mbit/s), nur OFDM. Ein Probe-Request mit CCK-
     * Raten auf einem 5-GHz-Kanal koennte von manchen APs als
     * unplausibel abgelehnt werden. Grenze bei Kanal 14 -- exakt
     * IS_CH_2G_BAND(kanal) aus main.h, dort bereits bestaetigt
     * (siehe rtl8822be.c/WLAN_STATUS.md dieser Sitzungsreihe). */
    static const uint8_t raten_2g[] = {0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24};
    static const uint8_t raten_5g[] = {0x0C, 0x12, 0x18, 0x24, 0x30, 0x48, 0x60, 0x6C};
    const uint8_t* raten = (kanal <= 14) ? raten_2g : raten_5g;
    uint8_t raten_anzahl = (uint8_t)((kanal <= 14) ? sizeof(raten_2g) : sizeof(raten_5g));
    puffer[pos++] = IE_SUPPORTED_RATES;
    puffer[pos++] = raten_anzahl;
    memcpy(puffer + pos, raten, raten_anzahl);
    pos += raten_anzahl;

    k->roh_senden(k->chip_kontext, puffer, (uint16_t)pos);
}

static void auth_request_senden(struct wlan80211_karte* k) {
    uint8_t puffer[MGMT_HEADER_LEN + sizeof(struct auth_body)];
    struct wlan80211_mgmt_header* hdr = (struct wlan80211_mgmt_header*)puffer;
    hdr->frame_control = (uint16_t)((WLAN80211_TYPE_MGMT << 2) | (WLAN80211_ST_AUTH << 4));
    hdr->duration = 0;
    memcpy(hdr->addr1, k->bssid, 6);
    memcpy(hdr->addr2, k->dev->mac, 6);
    memcpy(hdr->addr3, k->bssid, 6);
    hdr->seq_ctrl = naechste_seq(k);

    struct auth_body* body = (struct auth_body*)(puffer + MGMT_HEADER_LEN);
    body->algorithmus = WLAN80211_AUTH_ALG_OPEN;
    body->sequenznummer = 1;   /* Request ist immer Sequenz 1 bei Open System */
    body->statuscode = 0;

    k->roh_senden(k->chip_kontext, puffer, (uint16_t)sizeof(puffer));
}

/* PMKID der SAE-Authentifizierung und H2E-Merker -- gehen in RSN-IE (Assoziation und Nachricht 2). */
static uint8_t g_sae_pmkid[16];
static int g_sae_h2e_genutzt = 0;

/* Baut die RSN-IE (und bei SAE+H2E direkt danach das RSNXE-Element) -- DASSELBE Byte-Muster fuer Assoziation und
 * EAPOL-Nachricht 2 (der AP vergleicht beides). sae=0: WPA2-PSK/CCMP wie bisher (22 Byte). sae=1: AKM SAE, RSN-Capabilities
 * MFPC|MFPR (geschuetzte Management-Rahmen angekuendigt+verlangt), 1 PMKID, Gruppen-Management-Cipher BIP-CMAC-128. */
static uint32_t rsn_ie_bauen(uint8_t* o, int sae) {
    uint32_t p = 0;
    o[p++] = IE_RSN; o[p++] = 0;
    o[p++] = 0x01; o[p++] = 0x00;
    o[p++] = 0x00; o[p++] = 0x0F; o[p++] = 0xAC; o[p++] = 0x04;        /* Gruppen-Cipher CCMP */
    o[p++] = 0x01; o[p++] = 0x00; o[p++] = 0x00; o[p++] = 0x0F; o[p++] = 0xAC; o[p++] = 0x04;   /* 1 Pairwise: CCMP */
    o[p++] = 0x01; o[p++] = 0x00; o[p++] = 0x00; o[p++] = 0x0F; o[p++] = 0xAC; o[p++] = sae ? 0x08 : 0x02;   /* 1 AKM: SAE bzw. PSK */
    if (!sae) { o[p++] = 0x00; o[p++] = 0x00; }                          /* RSN-Capabilities: keine */
    else {
        o[p++] = 0xC0; o[p++] = 0x00;                                    /* MFPR (Bit 6) | MFPC (Bit 7) */
        o[p++] = 0x01; o[p++] = 0x00; memcpy(o + p, g_sae_pmkid, 16); p += 16;   /* PMKID-Liste */
        o[p++] = 0x00; o[p++] = 0x0F; o[p++] = 0xAC; o[p++] = 0x06;      /* Gruppen-Management-Cipher: BIP-CMAC-128 */
    }
    o[1] = (uint8_t)(p - 2);
    if (sae && g_sae_h2e_genutzt) { o[p++] = IE_RSNXE; o[p++] = 1; o[p++] = 0x20; }   /* RSNXE: SAE-H2E-Unterstuetzung (Bit 5) */
    return p;
}

static void assoc_request_senden(struct wlan80211_karte* k, const char* ssid, int mit_rsn_ie) {
    uint8_t puffer[MGMT_HEADER_LEN + sizeof(struct assoc_req_body_fix) + 2 + WLAN80211_MAX_SSID_LEN + 2 + 8 + 64];
    struct wlan80211_mgmt_header* hdr = (struct wlan80211_mgmt_header*)puffer;
    hdr->frame_control = (uint16_t)((WLAN80211_TYPE_MGMT << 2) | (WLAN80211_ST_ASSOC_REQ << 4));
    hdr->duration = 0;
    memcpy(hdr->addr1, k->bssid, 6);
    memcpy(hdr->addr2, k->dev->mac, 6);
    memcpy(hdr->addr3, k->bssid, 6);
    hdr->seq_ctrl = naechste_seq(k);

    struct assoc_req_body_fix* fix = (struct assoc_req_body_fix*)(puffer + MGMT_HEADER_LEN);
    /* ESS-Bit — "ich will mich mit einem Infrastruktur-Netz
     * verbinden" — und bei WPA2 zusaetzlich das Privacy-Bit, wie es
     * ein echter Client auch setzen wuerde (manche APs pruefen das). */
    fix->capability_info = (uint16_t)(0x0001 | (mit_rsn_ie ? CAP_PRIVACY : 0));
    fix->listen_interval = 1;

    uint32_t pos = MGMT_HEADER_LEN + sizeof(struct assoc_req_body_fix);
    uint8_t ssid_len = (uint8_t)strlen(ssid);
    puffer[pos++] = IE_SSID;
    puffer[pos++] = ssid_len;
    memcpy(puffer + pos, ssid, ssid_len);
    pos += ssid_len;

    static const uint8_t raten[] = {0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24};
    puffer[pos++] = IE_SUPPORTED_RATES;
    puffer[pos++] = (uint8_t)sizeof(raten);
    memcpy(puffer + pos, raten, sizeof(raten));
    pos += sizeof(raten);

    if (mit_rsn_ie) pos += rsn_ie_bauen(puffer + pos, mit_rsn_ie == 2);

    k->roh_senden(k->chip_kontext, puffer, (uint16_t)pos);
}

/* Baut einen EAPOL-Key-Rahmen (Header+Body+Key-Data) in puffer,
 * MIC-Feld dabei IMMER auf Null (siehe wpa2_eapol_mic_berechnen() —
 * der Aufrufer berechnet die MIC danach ueber genau dieses Ergebnis
 * und patcht sie erst dann rein, falls key_info das MIC-Bit gesetzt
 * hat). Gibt die Gesamtlaenge zurueck. */
static uint16_t eapol_key_rahmen_bauen(uint8_t* puffer, uint16_t key_info, const uint8_t replay_counter[8],
                                       const uint8_t* nonce_oder_null, const uint8_t* key_data, uint16_t key_data_len) {
    struct eapol_header* eh = (struct eapol_header*)puffer;
    eh->version = 2;   /* 802.1X-2004 — gaengiger, von so gut wie jedem AP akzeptierter Wert */
    eh->typ = EAPOL_TYPE_KEY;

    struct eapol_key_body* body = (struct eapol_key_body*)(puffer + sizeof(struct eapol_header));
    memset(body, 0, EAPOL_KEY_BODY_LEN);
    body->descriptor_typ = EAPOL_KEY_DESCRIPTOR_RSN;
    uint16_t ki_be = htons(key_info);
    memcpy(&body->key_info, &ki_be, 2);
    uint16_t kl_be = htons(16);   /* Key Length = 16 (CCMP-TK-Groesse) — informativ, siehe IEEE 802.11i */
    memcpy(&body->key_length, &kl_be, 2);
    memcpy(body->replay_counter, replay_counter, 8);
    if (nonce_oder_null) memcpy(body->key_nonce, nonce_oder_null, 32);
    uint16_t kdl_be = htons(key_data_len);
    memcpy(&body->key_data_length, &kdl_be, 2);
    if (key_data_len > 0) memcpy(puffer + sizeof(struct eapol_header) + EAPOL_KEY_BODY_LEN, key_data, key_data_len);

    uint16_t body_gesamt = (uint16_t)(EAPOL_KEY_BODY_LEN + key_data_len);
    uint16_t laenge_be = htons(body_gesamt);
    memcpy(&eh->laenge, &laenge_be, 2);

    return (uint16_t)(sizeof(struct eapol_header) + body_gesamt);
}

/* Einen fertigen EAPOL-Rahmen als 802.11-Datenrahmen verschicken —
 * bewusst NICHT ueber wlan80211_senden() (das lehnt alles ab, solange
 * k->status != VERBUNDEN, und genau das ist waehrend des Handshakes
 * ja noch nicht der Fall, siehe wpa2.h). Immer unverschluesselt —
 * fuer die ersten drei Rahmen zwingend (TK existiert noch nicht),
 * fuer Nachricht 4 von der Spezifikation ausdruecklich auch erlaubt
 * (IEEE 802.11i), deshalb hier bewusst kein Sonderfall. */
static void eapol_frame_senden(struct wlan80211_karte* k, const uint8_t* eapol_daten, uint16_t eapol_len) {
    uint8_t puffer[MGMT_HEADER_LEN + LLC_SNAP_LEN + 256];
    if ((uint32_t)MGMT_HEADER_LEN + LLC_SNAP_LEN + eapol_len > sizeof(puffer)) {
        serial_debug_print("[wlan80211] EAPOL-Rahmen zu gross, verworfen.\n");
        return;
    }

    struct wlan80211_data_header_tods* hdr = (struct wlan80211_data_header_tods*)puffer;
    hdr->frame_control = (uint16_t)((WLAN80211_TYPE_DATA << 2) | (WLAN80211_ST_DATA << 4) | FC_TODS);
    hdr->duration = 0;
    memcpy(hdr->addr1, k->bssid, 6);
    memcpy(hdr->addr2, k->dev->mac, 6);
    memcpy(hdr->addr3, k->bssid, 6);
    hdr->seq_ctrl = naechste_seq(k);

    struct llc_snap_header* llc = (struct llc_snap_header*)(puffer + MGMT_HEADER_LEN);
    llc->dsap = 0xAA; llc->ssap = 0xAA; llc->control = 0x03;
    llc->oui[0] = 0; llc->oui[1] = 0; llc->oui[2] = 0;
    llc->ethertype = htons(EAPOL_ETHERTYPE);

    memcpy(puffer + MGMT_HEADER_LEN + LLC_SNAP_LEN, eapol_daten, eapol_len);
    k->roh_senden(k->chip_kontext, puffer, (uint16_t)(MGMT_HEADER_LEN + LLC_SNAP_LEN + eapol_len));
}

/* Prueft, ob eine RSN-IE (Tag 48) GENAU unsere unterstuetzte
 * Kombination anbietet: CCMP als Pairwise-Cipher UND PSK als AKM
 * (siehe wpa2.h — kein TKIP, kein Enterprise/802.1X, kein WPA3/SAE).
 * Ein Netzwerk kann durchaus MEHRERE Pairwise-Cipher/AKMs gleichzeitig
 * anbieten (Abwaertskompatibilitaet); es reicht, wenn CCMP+PSK
 * IRGENDWO in den jeweiligen Listen vorkommt. */
static int rsn_ie_ist_unsere_kombination(const uint8_t* rsn, uint8_t rsn_len) {
    if (rsn_len < 8) return 0;   /* Version(2)+Gruppen-Cipher(4)+Pairwise-Anzahl(2), Mindestgroesse */
    uint16_t pairwise_anzahl;
    memcpy(&pairwise_anzahl, rsn + 6, 2);

    uint32_t pos = 8;
    int ccmp_gefunden = 0;
    for (uint16_t i = 0; i < pairwise_anzahl; i++) {
        if (pos + 4 > rsn_len) return 0;
        if (rsn[pos] == 0x00 && rsn[pos + 1] == 0x0F && rsn[pos + 2] == 0xAC && rsn[pos + 3] == 4) {
            ccmp_gefunden = 1;
        }
        pos += 4;
    }
    if (!ccmp_gefunden) return 0;

    if (pos + 2 > rsn_len) return 0;
    uint16_t akm_anzahl;
    memcpy(&akm_anzahl, rsn + pos, 2);
    pos += 2;

    for (uint16_t i = 0; i < akm_anzahl; i++) {
        if (pos + 4 > rsn_len) return 0;
        if (rsn[pos] == 0x00 && rsn[pos + 1] == 0x0F && rsn[pos + 2] == 0xAC && rsn[pos + 3] == 2) {
            return 1;   /* PSK gefunden */
        }
        pos += 4;
    }
    return 0;
}

/* WPA3-Personal: CCMP als Pairwise-Cipher UND AKM 00-0F-AC:8 (SAE) irgendwo in der Liste. *pmf_pflicht = RSN-Capabilities-Bit 6 (MFPR). */
static int rsn_ie_sae_pruefen(const uint8_t* rsn, uint8_t rsn_len, int* pmf_pflicht) {
    if (pmf_pflicht) *pmf_pflicht = 0;
    if (rsn_len < 8) return 0;
    uint16_t pw_n; memcpy(&pw_n, rsn + 6, 2);
    uint32_t pos = 8; int ccmp = 0;
    for (uint16_t i = 0; i < pw_n; i++) {
        if (pos + 4 > rsn_len) return 0;
        if (rsn[pos] == 0x00 && rsn[pos + 1] == 0x0F && rsn[pos + 2] == 0xAC && rsn[pos + 3] == 4) ccmp = 1;
        pos += 4;
    }
    if (!ccmp || pos + 2 > rsn_len) return 0;
    uint16_t akm_n; memcpy(&akm_n, rsn + pos, 2); pos += 2;
    int sae = 0;
    for (uint16_t i = 0; i < akm_n; i++) {
        if (pos + 4 > rsn_len) return 0;
        if (rsn[pos] == 0x00 && rsn[pos + 1] == 0x0F && rsn[pos + 2] == 0xAC && rsn[pos + 3] == 8) sae = 1;
        pos += 4;
    }
    if (pos + 2 <= rsn_len && pmf_pflicht) { uint16_t caps; memcpy(&caps, rsn + pos, 2); *pmf_pflicht = (caps & 0x0040) ? 1 : 0; }
    return sae;
}

static void beacon_oder_probe_resp_verarbeiten(struct wlan80211_karte* k,
                                               const struct wlan80211_mgmt_header* hdr,
                                               const uint8_t* body, uint32_t body_len) {
    if (body_len < 12) return;   /* Timestamp(8)+Interval(2)+Capability(2) */
    uint16_t capability;
    memcpy(&capability, body + 10, 2);

    const uint8_t* ssid_daten; uint8_t ssid_len;
    const uint8_t* ie_block = body + 12;
    uint32_t ie_len = body_len - 12;
    if (!ie_suchen(ie_block, ie_len, IE_SSID, &ssid_daten, &ssid_len)) return;
    if (ssid_len > WLAN80211_MAX_SSID_LEN) ssid_len = WLAN80211_MAX_SSID_LEN;
    if (ssid_len == 0) return;   /* Wildcard-SSID in einer Antwort ergibt keinen Sinn, ueberspringen */

    uint8_t kanal = 0;
    const uint8_t* ds_daten; uint8_t ds_len;
    if (ie_suchen(ie_block, ie_len, IE_DS_PARAMETER_SET, &ds_daten, &ds_len) && ds_len >= 1) {
        kanal = ds_daten[0];
    }

    /* Bestehenden Eintrag (gleiche BSSID) aktualisieren, sonst neuen
     * anlegen — einfaches Ersetzungsschema wie bei der ARP-Tabelle,
     * wenn die Liste voll ist. */
    struct wlan80211_netzwerk* ziel = 0;
    for (int i = 0; i < k->gefundene_anzahl; i++) {
        if (memcmp(k->gefundene_netze[i].bssid, hdr->addr2, 6) == 0) { ziel = &k->gefundene_netze[i]; break; }
    }
    if (!ziel) {
        if (k->gefundene_anzahl < WLAN80211_MAX_NETZE) {
            ziel = &k->gefundene_netze[k->gefundene_anzahl++];
        } else {
            ziel = &k->gefundene_netze[0];
        }
    }
    memcpy(ziel->ssid, ssid_daten, ssid_len);
    ziel->ssid[ssid_len] = 0;
    memcpy(ziel->bssid, hdr->addr2, 6);
    ziel->kanal = kanal;
    ziel->verschluesselt = (capability & CAP_PRIVACY) ? 1 : 0;

    const uint8_t* rsn_daten; uint8_t rsn_len;
    int hat_rsn = ie_suchen(ie_block, ie_len, IE_RSN, &rsn_daten, &rsn_len);
    ziel->rsn_psk = hat_rsn && rsn_ie_ist_unsere_kombination(rsn_daten, rsn_len);
    ziel->rsn_sae = hat_rsn && rsn_ie_sae_pruefen(rsn_daten, rsn_len, &ziel->rsn_pmf_pflicht);
    const uint8_t* rsnxe; uint8_t rsnxe_len;
    ziel->rsn_sae_h2e = ie_suchen(ie_block, ie_len, IE_RSNXE, &rsnxe, &rsnxe_len) && rsnxe_len >= 1 && (rsnxe[0] & 0x20);

    ziel->belegt = 1;
}

/* SAE-Authentifizierungsrahmen (Algorithmus 3) landen in einer kleinen Warteschlange: der AP schickt Commit UND Confirm
 * oft unmittelbar hintereinander, noch bevor wir unser eigenes Confirm gesendet haben. */
#define SAE_RX_MAX 4
#define SAE_RX_BODY 224
struct sae_rx_rahmen { uint16_t seq, status, laenge; uint8_t body[SAE_RX_BODY]; };
static struct sae_rx_rahmen g_sae_rx[SAE_RX_MAX];
static volatile int g_sae_rx_n = 0;
static volatile int g_warte_auf_sae = 0;

static void auth_antwort_verarbeiten(struct wlan80211_karte* k, const uint8_t* body, uint32_t body_len) {
    if (body_len >= sizeof(struct auth_body)) {
        const struct auth_body* sb = (const struct auth_body*)body;
        if (sb->algorithmus == WLAN80211_AUTH_ALG_SAE) {
            if (g_warte_auf_sae && g_sae_rx_n < SAE_RX_MAX && body_len - sizeof(struct auth_body) <= SAE_RX_BODY) {
                struct sae_rx_rahmen* r = &g_sae_rx[g_sae_rx_n];
                r->seq = sb->sequenznummer; r->status = sb->statuscode;
                r->laenge = (uint16_t)(body_len - sizeof(struct auth_body));
                memcpy(r->body, body + sizeof(struct auth_body), r->laenge);
                g_sae_rx_n++;
            }
            return;
        }
    }
    if (!g_warte_auf_auth || body_len < sizeof(struct auth_body)) return;
    const struct auth_body* b = (const struct auth_body*)body;
    if (b->sequenznummer != 2) return;   /* nur die Antwort interessiert uns, nicht ein Echo unserer eigenen Anfrage */
    g_antwort_statuscode = b->statuscode;
    g_antwort_da = 1;
}

static void assoc_antwort_verarbeiten(struct wlan80211_karte* k, const uint8_t* body, uint32_t body_len) {
    (void)k;
    if (!g_warte_auf_assoc || body_len < sizeof(struct assoc_resp_body_fix)) return;
    const struct assoc_resp_body_fix* b = (const struct assoc_resp_body_fix*)body;
    g_antwort_statuscode = b->statuscode;
    g_antwort_aid = (uint16_t)(b->assoziations_id & 0x3FFF);   /* obere 2 Bit sind laut Spezifikation immer 1, keine Nutzinformation */
    g_antwort_da = 1;
}

void wlan80211_rahmen_verarbeiten(struct wlan80211_karte* k, const uint8_t* rahmen, uint16_t len) {
    if (len < MGMT_HEADER_LEN) return;
    uint16_t fc;
    memcpy(&fc, rahmen, 2);
    uint8_t typ = (uint8_t)((fc >> 2) & 0x03);
    uint8_t subtyp = (uint8_t)((fc >> 4) & 0x0F);

    if (typ == WLAN80211_TYPE_MGMT) {
        const struct wlan80211_mgmt_header* hdr = (const struct wlan80211_mgmt_header*)rahmen;
        const uint8_t* body = rahmen + MGMT_HEADER_LEN;
        uint32_t body_len = (uint32_t)len - MGMT_HEADER_LEN;

        if (subtyp == WLAN80211_ST_BEACON || subtyp == WLAN80211_ST_PROBE_RESP) {
            beacon_oder_probe_resp_verarbeiten(k, hdr, body, body_len);
        } else if (subtyp == WLAN80211_ST_AUTH) {
            if (memcmp(hdr->addr1, k->dev->mac, 6) == 0) auth_antwort_verarbeiten(k, body, body_len);
        } else if (subtyp == WLAN80211_ST_ASSOC_RESP) {
            if (memcmp(hdr->addr1, k->dev->mac, 6) == 0) assoc_antwort_verarbeiten(k, body, body_len);
        } else if (subtyp == WLAN80211_ST_DEAUTH || subtyp == WLAN80211_ST_DISASSOC) {
            if (memcmp(hdr->addr1, k->dev->mac, 6) == 0 && memcmp(hdr->addr2, k->bssid, 6) == 0) {
                /* Mit geschuetzten Management-Rahmen (WPA3) zaehlt nur ein Deauth/Disassoc mit gueltiger Pruefsumme --
                 * ein ungeschuetzter ist genau der Angriff, gegen den PMF schuetzt. */
                if (k->pmf_aktiv && k->status == WLAN80211_VERBUNDEN) {
                    if (!(fc & FC_PROTECTED) || wpa2_ccmp_mgmt_pruefen(WPA2_TK(&k->wpa2), rahmen, len) != 0) {
                        serial_debug_print("[wlan80211] Ungeschuetztes/ungueltiges Deauth ignoriert (PMF aktiv).\n");
                        return;
                    }
                }
                serial_debug_print("[wlan80211] Access Point hat die Verbindung beendet.\n");
                k->status = WLAN80211_GETRENNT;
            }
        }
        return;
    }

    if (typ == WLAN80211_TYPE_DATA && subtyp == WLAN80211_ST_DATA) {
        /* Waehrend eines laufenden Handshakes sind wir erst
         * AUTHENTIFIZIERT, noch nicht VERBUNDEN — EAPOL-Rahmen
         * muessen trotzdem durchkommen (siehe unten), normale
         * Nutzdaten erst nach VERBUNDEN (weiter unten geprueft). */
        if (k->status != WLAN80211_VERBUNDEN && k->status != WLAN80211_AUTHENTIFIZIERT) return;
        if (len < MGMT_HEADER_LEN) return;

        const struct wlan80211_data_header_fromds* hdr = (const struct wlan80211_data_header_fromds*)rahmen;
        int an_uns = (memcmp(hdr->addr1, k->dev->mac, 6) == 0);
        int broadcast = (memcmp(hdr->addr1, BROADCAST_MAC, 6) == 0);
        if (!an_uns && !broadcast) return;
        if (memcmp(hdr->addr2, k->bssid, 6) != 0) return;   /* nicht von unserem AP */

        /* Arbeitskopie -- rahmen ist const, CCMP-Entschluesselung
         * arbeitet aber in-place (siehe wpa2.h). */
        static uint8_t arbeitspuffer[MGMT_HEADER_LEN + CCMP_HEADER_LEN + 1536 + CCMP_MIC_LEN];
        if (len > sizeof(arbeitspuffer)) return;
        memcpy(arbeitspuffer, rahmen, len);
        uint16_t effektive_len = len;

        if (fc & FC_PROTECTED) {
            if (!k->wpa2_aktiv) return;   /* Verschluesselung ohne aktive WPA2-Verbindung -- verwerfen */
            const uint8_t* schluessel = broadcast ? k->wpa2.gtk : WPA2_TK(&k->wpa2);
            if (broadcast && !k->wpa2.gtk_vorhanden) return;   /* koennen Broadcast noch nicht entschluesseln, siehe wpa2.h */

            int neue_nutzlast = wpa2_ccmp_entschluesseln(schluessel, arbeitspuffer, MGMT_HEADER_LEN, effektive_len);
            if (neue_nutzlast < 0) {
                serial_debug_print("[wlan80211] CCMP-Entschluesselung fehlgeschlagen (falscher Schluessel oder manipulierter Rahmen) - verworfen.\n");
                return;
            }
            effektive_len = (uint16_t)(MGMT_HEADER_LEN + neue_nutzlast);
        } else if (k->wpa2_aktiv) {
            /* Nach abgeschlossenem Handshake erwarten wir NUR noch
             * geschuetzte Datenrahmen -- ein unverschluesselter
             * Rahmen waere ein klassischer Klartext-Einschleusungs-
             * versuch, verwerfen statt vertrauensvoll verarbeiten. */
            return;
        }

        if (effektive_len < MGMT_HEADER_LEN + LLC_SNAP_LEN) return;
        const struct llc_snap_header* llc = (const struct llc_snap_header*)(arbeitspuffer + MGMT_HEADER_LEN);
        if (!(llc->dsap == 0xAA && llc->ssap == 0xAA)) return;   /* keine RFC-1042-Kapselung, ueberspringen */

        uint16_t nutzlast_len = (uint16_t)(effektive_len - MGMT_HEADER_LEN - LLC_SNAP_LEN);
        uint16_t ethertype = ntohs(llc->ethertype);

        if (ethertype == EAPOL_ETHERTYPE) {
            /* Handshake-Rahmen -- an wlan80211_verbinden_wpa2()
             * weiterreichen (Polling, siehe dort), NICHT an
             * netdev_empfangen(). Laenge/Inhalt hier nur grob
             * geprueft, die eigentliche Feldpruefung passiert beim
             * Verarbeiten der Nachricht selbst. */
            if (g_warte_auf_eapol && nutzlast_len >= 4 + EAPOL_KEY_BODY_LEN &&
                nutzlast_len <= sizeof(g_eapol_puffer)) {
                memcpy(g_eapol_puffer, arbeitspuffer + MGMT_HEADER_LEN + LLC_SNAP_LEN, nutzlast_len);
                g_eapol_laenge = nutzlast_len;
                g_eapol_da = 1;
            }
            return;
        }

        if (k->status != WLAN80211_VERBUNDEN) return;   /* normale Nutzdaten erst nach abgeschlossenem Handshake */

        uint8_t eth_puffer[ETH_HEADER_LEN + 1520];
        if ((uint32_t)ETH_HEADER_LEN + nutzlast_len > sizeof(eth_puffer)) return;

        const struct wlan80211_data_header_fromds* fhdr = (const struct wlan80211_data_header_fromds*)arbeitspuffer;
        memcpy(eth_puffer, fhdr->addr1, 6);        /* Ziel = wir selbst (oder Broadcast) */
        memcpy(eth_puffer + 6, fhdr->addr3, 6);    /* Quelle = urspruenglicher Ethernet-Absender */
        memcpy(eth_puffer + 12, &llc->ethertype, 2);
        memcpy(eth_puffer + ETH_HEADER_LEN, arbeitspuffer + MGMT_HEADER_LEN + LLC_SNAP_LEN, nutzlast_len);

        netdev_empfangen(k->dev, eth_puffer, (uint16_t)(ETH_HEADER_LEN + nutzlast_len));
    }
}

/* 5-GHz-Kanalliste -- exakt aus rtw_channel_idx_5g[] (phy.c, diese
 * Sitzungsreihe bereits bestaetigt), 49 Kanaele ueber alle vier
 * Baender. 2,4-GHz-Kanaele werden separat als einfacher Zaehler 1-14
 * durchlaufen (kein Tabellenbedarf, fortlaufend). */
static const uint8_t g_scan_kanaele_5g[] = {
    36,  38,  40,  42,  44,  46,  48,
    52,  54,  56,  58,  60,  62,  64,
    100, 102, 104, 106, 108, 110, 112,
    116, 118, 120, 122, 124, 126, 128,
    132, 134, 136, 138, 140, 142, 144,
    149, 151, 153, 155, 157, 159, 161,
    165, 167, 169, 171, 173, 175, 177
};
#define SCAN_KANAELE_5G_ANZAHL (sizeof(g_scan_kanaele_5g) / sizeof(g_scan_kanaele_5g[0]))

static void scan_auf_kanal(struct wlan80211_karte* karte, uint8_t kanal,
                           uint64_t timeout_pro_kanal_ticks) {
    if (karte->kanal_setzen) karte->kanal_setzen(karte->chip_kontext, kanal);
    probe_request_senden(karte, 0, kanal);   /* Wildcard-SSID, siehe probe_request_senden() */
    uint64_t start = timer_get_ticks();
    while (timer_get_ticks() - start < timeout_pro_kanal_ticks) {
        netdev_poll_alle();
        timer_lebenszeichen();   /* wir warten legitim, kein echter Haenger -- siehe Notbremse in timer.h */
    }
}

int wlan80211_scannen(struct wlan80211_karte* karte, uint64_t timeout_pro_kanal_ticks) {
    karte->gefundene_anzahl = 0;

    /* Firmware-Scan zuerst (sofern der Chip ihn kann); findet er nichts, folgt der Kanalwechsel von Hand. */
    if (karte->firmware_scan && karte->firmware_scan(karte->chip_kontext)) {
        uint64_t start = timer_get_ticks();
        uint64_t dauer = timeout_pro_kanal_ticks * 24;
        while (timer_get_ticks() - start < dauer) {
            netdev_poll_alle();
            timer_lebenszeichen();
        }
        if (karte->gefundene_anzahl > 0) return karte->gefundene_anzahl;
    }

    if (karte->kanal_setzen) {
        /* 2,4-GHz-Kanaele 1-14 (vorher nur bis 11 -- Kanaele 12-14
         * sind in vielen Regionen ausserhalb Nordamerikas zulaessig
         * und wurden zuvor stillschweigend uebersprungen). */
        for (uint8_t kanal = 1; kanal <= 14; kanal++) {
            scan_auf_kanal(karte, kanal, timeout_pro_kanal_ticks);
        }
        /* 5-GHz-Kanaele -- vorher komplett fehlend. */
        for (uint32_t i = 0; i < SCAN_KANAELE_5G_ANZAHL; i++) {
            scan_auf_kanal(karte, g_scan_kanaele_5g[i], timeout_pro_kanal_ticks);
        }
    } else {
        serial_debug_print("[wlan80211] Chip bietet keinen Kanalwechsel - scanne nur aktuellen Kanal.\n");
        probe_request_senden(karte, 0, 0);
        uint64_t start = timer_get_ticks();
        while (timer_get_ticks() - start < timeout_pro_kanal_ticks) {
            netdev_poll_alle();
            timer_lebenszeichen();   /* wir warten legitim, kein echter Haenger -- siehe Notbremse in timer.h */
        }
    }

    return karte->gefundene_anzahl;
}

/* Kleiner Wrapper um den optionalen firmware_verbindung_setzen()-Zeiger
 * (siehe wlan80211.h) -- Chips ohne diesen Bedarf (ath5k/ath9k/RTL8822BE)
 * lassen ihn NULL, dann passiert hier nichts. */
static void firmware_verbindung_melden(struct wlan80211_karte* karte, uint16_t aid, uint8_t conn_state) {
    if (karte->firmware_verbindung_setzen) {
        karte->firmware_verbindung_setzen(karte->chip_kontext, karte->bssid, aid, conn_state);
    }
}

int wlan80211_verbinden(struct wlan80211_karte* karte, const char* ssid, uint64_t timeout_ticks) {
    struct wlan80211_netzwerk* netz = 0;
    for (int i = 0; i < karte->gefundene_anzahl; i++) {
        if (strcmp(karte->gefundene_netze[i].ssid, ssid) == 0) { netz = &karte->gefundene_netze[i]; break; }
    }
    if (!netz) {
        wlan80211_scannen(karte, timeout_ticks / 63 > 0 ? timeout_ticks / 63 : 1);   /* 14 (2,4GHz) + 49 (5GHz) Kanaele */
        for (int i = 0; i < karte->gefundene_anzahl; i++) {
            if (strcmp(karte->gefundene_netze[i].ssid, ssid) == 0) { netz = &karte->gefundene_netze[i]; break; }
        }
    }
    if (!netz) {
        serial_debug_print("[wlan80211] SSID nicht gefunden.\n");
        return 0;
    }
    if (netz->verschluesselt) {
        serial_debug_print("[wlan80211] Netzwerk ist verschluesselt - nur offene Netze werden unterstuetzt.\n");
        return 0;
    }

    if (karte->kanal_setzen) karte->kanal_setzen(karte->chip_kontext, netz->kanal);
    memcpy(karte->bssid, netz->bssid, 6);

    /* Firmware-Gegenstelle VOR dem ersten gesendeten Rahmen einrichten
     * (aid=0, noch nicht bekannt) -- ohne chip-eigenen Bedarf (die
     * meisten Chips) ist das ein No-Op, siehe wlan80211.h. */
    firmware_verbindung_melden(karte, 0, 1 /* CONN_STATE_CONNECT */);

    /* Authentifizierung (Open System, 2 Rahmen) */
    g_warte_auf_auth = 1;
    g_antwort_da = 0;
    auth_request_senden(karte);
    uint64_t start = timer_get_ticks();
    while (timer_get_ticks() - start < timeout_ticks && !g_antwort_da) { netdev_poll_alle(); timer_lebenszeichen(); }
    g_warte_auf_auth = 0;
    if (!g_antwort_da || g_antwort_statuscode != 0) {
        serial_debug_print("[wlan80211] Authentifizierung fehlgeschlagen (Timeout oder abgelehnt).\n");
        return 0;
    }
    karte->status = WLAN80211_AUTHENTIFIZIERT;

    /* Assoziation */
    g_warte_auf_assoc = 1;
    g_antwort_da = 0;
    assoc_request_senden(karte, ssid, 0);
    start = timer_get_ticks();
    while (timer_get_ticks() - start < timeout_ticks && !g_antwort_da) { netdev_poll_alle(); timer_lebenszeichen(); }
    g_warte_auf_assoc = 0;
    if (!g_antwort_da || g_antwort_statuscode != 0) {
        serial_debug_print("[wlan80211] Assoziation fehlgeschlagen (Timeout oder abgelehnt).\n");
        karte->status = WLAN80211_GETRENNT;
        return 0;
    }

    karte->assoziations_id = g_antwort_aid;
    karte->status = WLAN80211_VERBUNDEN;
    karte->dev->verbunden = 1;
    firmware_verbindung_melden(karte, karte->assoziations_id, 2 /* CONN_STATE_PORT_SECURE -- offenes Netz, sofort */);
    serial_debug_print("[wlan80211] Verbunden.\n");
    return 1;
}

/* ─── SAE-Austausch (WPA3-Personal) ─── */

static char g_fehler[96];
const char* wlan80211_letzter_fehler(void) { return g_fehler; }
static void fehler_setzen(const char* t) { int i = 0; while (t[i] && i < (int)sizeof(g_fehler) - 1) { g_fehler[i] = t[i]; i++; } g_fehler[i] = 0; serial_debug_print("[wlan80211] "); serial_debug_print(t); serial_debug_print("\n"); }

static void auth_frame_senden(struct wlan80211_karte* k, uint16_t algo, uint16_t seq, uint16_t status, const uint8_t* body, uint16_t blen) {
    uint8_t puffer[MGMT_HEADER_LEN + sizeof(struct auth_body) + 256];
    if (blen > 256) return;
    struct wlan80211_mgmt_header* hdr = (struct wlan80211_mgmt_header*)puffer;
    hdr->frame_control = (uint16_t)((WLAN80211_TYPE_MGMT << 2) | (WLAN80211_ST_AUTH << 4));
    hdr->duration = 0;
    memcpy(hdr->addr1, k->bssid, 6);
    memcpy(hdr->addr2, k->dev->mac, 6);
    memcpy(hdr->addr3, k->bssid, 6);
    hdr->seq_ctrl = naechste_seq(k);
    struct auth_body* ab = (struct auth_body*)(puffer + MGMT_HEADER_LEN);
    ab->algorithmus = algo; ab->sequenznummer = seq; ab->statuscode = status;
    if (blen) memcpy(puffer + MGMT_HEADER_LEN + sizeof(struct auth_body), body, blen);
    k->roh_senden(k->chip_kontext, puffer, (uint16_t)(MGMT_HEADER_LEN + sizeof(struct auth_body) + blen));
}

/* Wartet auf einen SAE-Rahmen mit der Sequenznummer want (andere bleiben in der Warteschlange). 1 = gefunden. */
static int sae_rx_holen(uint16_t want, struct sae_rx_rahmen* out, uint64_t timeout_ticks) {
    uint64_t start = timer_get_ticks();
    for (;;) {
        for (int i = 0; i < g_sae_rx_n; i++) {
            if (g_sae_rx[i].seq == want) {
                *out = g_sae_rx[i];
                for (int j = i; j + 1 < g_sae_rx_n; j++) g_sae_rx[j] = g_sae_rx[j + 1];
                g_sae_rx_n--;
                return 1;
            }
        }
        if (timer_get_ticks() - start >= timeout_ticks) return 0;
        netdev_poll_alle(); timer_lebenszeichen();
    }
}

/* Fuehrt Commit/Confirm mit dem AP aus. 1 = Erfolg (pmk/pmkid gefuellt), 0 = Fehlschlag (fehler_setzen() hat den Grund). */
static int sae_austausch(struct wlan80211_karte* k, const char* ssid, const char* passwort,
                         const struct wlan80211_netzwerk* netz, uint64_t timeout_ticks, uint8_t pmk[32], uint8_t pmkid[16]) {
    int h2e = netz->rsn_sae_h2e ? 1 : 0;
    int ergebnis = 0;
    struct sae_ctx* c = 0;
    g_warte_auf_sae = 1;
    for (int runde = 0; runde < 2; runde++) {
        g_sae_rx_n = 0;
        sae_frei(c);
        c = sae_neu();
        if (!c) { fehler_setzen("WPA3: Speicher fuer die Schluesselberechnung fehlt."); goto ende; }
        if (sae_pwe_ableiten(c, k->dev->mac, k->bssid, (const uint8_t*)ssid, strlen(ssid),
                             (const uint8_t*)passwort, strlen(passwort), h2e) != 0 || sae_commit_erzeugen(c) != 0) {
            fehler_setzen("WPA3: Schluesselberechnung (SAE) fehlgeschlagen."); goto ende;
        }
        uint8_t token[96]; size_t token_len = 0;
        struct sae_rx_rahmen ap;
        int commit_da = 0, neu_mit_h2e = 0;
        for (int versuch = 0; versuch < 4 && !commit_da; versuch++) {
            uint8_t body[224];
            size_t bl = sae_commit_schreiben(c, body, sizeof body, token_len ? token : 0, token_len);
            if (!bl) { fehler_setzen("WPA3: Commit konnte nicht erzeugt werden."); goto ende; }
            auth_frame_senden(k, WLAN80211_AUTH_ALG_SAE, 1, h2e ? STATUS_SAE_H2E : 0, body, (uint16_t)bl);
            if (!sae_rx_holen(1, &ap, timeout_ticks)) continue;               /* keine Antwort: Commit erneut senden */
            if (ap.status == STATUS_ANTI_CLOGGING) {                          /* AP verlangt einen Token */
                size_t off = 2, n = ap.laenge > 2 ? ap.laenge - 2 : 0;
                if (h2e && n >= 3 && ap.body[off] == 255 && ap.body[off + 2] == 93) { n = (size_t)ap.body[off + 1] - 1; off += 3; }
                if (n == 0 || n > sizeof token) { fehler_setzen("WPA3: Token des Access Points unbrauchbar."); goto ende; }
                memcpy(token, ap.body + off, n); token_len = n;
                continue;
            }
            if (ap.status == STATUS_SAE_H2E && !h2e && runde == 0) { neu_mit_h2e = 1; break; }   /* AP verlangt Hash-to-Element */
            if (ap.status == STATUS_GRUPPE_NICHT_UNTERSTUETZT) { fehler_setzen("WPA3: Der Access Point lehnt die Schluesselgruppe 19 ab."); goto ende; }
            if (ap.status != (h2e ? STATUS_SAE_H2E : 0)) { fehler_setzen("WPA3: Der Access Point hat die Anmeldung abgelehnt."); goto ende; }
            commit_da = 1;
        }
        if (neu_mit_h2e) { h2e = 1; continue; }
        if (!commit_da) { fehler_setzen("WPA3: Keine Antwort des Access Points auf die Anmeldung (Commit)."); goto ende; }
        if (sae_commit_lesen(c, ap.body, ap.laenge) != 0) { fehler_setzen("WPA3: Antwort des Access Points ungueltig (Commit)."); goto ende; }
        uint8_t cf[34];
        if (sae_confirm_schreiben(c, cf) != 34) { fehler_setzen("WPA3: Confirm konnte nicht erzeugt werden."); goto ende; }
        auth_frame_senden(k, WLAN80211_AUTH_ALG_SAE, 2, 0, cf, 34);
        if (!sae_rx_holen(2, &ap, timeout_ticks)) {
            auth_frame_senden(k, WLAN80211_AUTH_ALG_SAE, 2, 0, cf, 34);        /* einmal wiederholen */
            if (!sae_rx_holen(2, &ap, timeout_ticks)) { fehler_setzen("WPA3: Keine Bestaetigung (Confirm) vom Access Point."); goto ende; }
        }
        if (ap.status != 0 || sae_confirm_pruefen(c, ap.body, ap.laenge) != 0) {
            fehler_setzen("WPA3: Bestaetigung ungueltig - das Passwort stimmt vermutlich nicht."); goto ende;
        }
        memcpy(pmk, sae_pmk(c), 32); memcpy(pmkid, sae_pmkid(c), 16);
        g_sae_h2e_genutzt = h2e;
        ergebnis = 1;
        break;
    }
ende:
    g_warte_auf_sae = 0; g_sae_rx_n = 0;
    sae_frei(c);
    return ergebnis;
}

static int verbinden_rsn(struct wlan80211_karte* karte, const char* ssid, const char* passphrase, uint64_t timeout_ticks, int sae) {
    g_fehler[0] = 0;
    struct wlan80211_netzwerk* netz = 0;
    for (int i = 0; i < karte->gefundene_anzahl; i++) {
        if (strcmp(karte->gefundene_netze[i].ssid, ssid) == 0) { netz = &karte->gefundene_netze[i]; break; }
    }
    if (!netz) {
        wlan80211_scannen(karte, timeout_ticks / 63 > 0 ? timeout_ticks / 63 : 1);   /* 14 (2,4GHz) + 49 (5GHz) Kanaele */
        for (int i = 0; i < karte->gefundene_anzahl; i++) {
            if (strcmp(karte->gefundene_netze[i].ssid, ssid) == 0) { netz = &karte->gefundene_netze[i]; break; }
        }
    }
    if (!netz) {
        fehler_setzen("SSID nicht gefunden.");
        return 0;
    }
    if (sae ? !netz->rsn_sae : !netz->rsn_psk) {
        fehler_setzen(sae ? "Das Netz bietet kein WPA3-Personal (SAE/CCMP) an."
                          : "Netzwerk bietet nicht die unterstuetzte WPA2-PSK/CCMP-Kombination (TKIP/WPA1, Enterprise/802.1X oder offen?).");
        return 0;
    }

    uint8_t pmk[32];
    uint8_t pmkid[16];
    karte->pmf_aktiv = 0;
    g_sae_h2e_genutzt = 0;
    memset(g_sae_pmkid, 0, sizeof g_sae_pmkid);
    if (!sae) {
        if (!wpa2_pmk_ableiten(passphrase, ssid, pmk)) {
            fehler_setzen("Ungueltige Passphrase (8-63 Zeichen erwartet) oder SSID zu lang.");
            return 0;
        }
    } else if (!passphrase[0]) {
        fehler_setzen("Leeres Passwort.");
        return 0;
    }

    if (karte->kanal_setzen) karte->kanal_setzen(karte->chip_kontext, netz->kanal);
    memcpy(karte->bssid, netz->bssid, 6);

    /* Firmware-Gegenstelle VOR dem ersten gesendeten Rahmen einrichten
     * (aid=0, noch nicht bekannt) -- siehe wlan80211_verbinden(). */
    firmware_verbindung_melden(karte, 0, 1 /* CONN_STATE_CONNECT */);

    /* Authentifizierung — IDENTISCH zum offenen Netz, WPA2 aendert
     * daran nichts (der Schluesselaustausch passiert komplett NACH
     * der 802.11-Assoziation, siehe wpa2.h). */
    uint64_t start = timer_get_ticks();
    if (sae) {
        /* WPA3: statt Open-System-Auth der SAE-Austausch (Algorithmus 3) -- liefert den PMK. */
        if (!sae_austausch(karte, ssid, passphrase, netz, timeout_ticks, pmk, pmkid)) return 0;
        memcpy(g_sae_pmkid, pmkid, 16);
    } else {
        g_warte_auf_auth = 1;
        g_antwort_da = 0;
        auth_request_senden(karte);
        while (timer_get_ticks() - start < timeout_ticks && !g_antwort_da) { netdev_poll_alle(); timer_lebenszeichen(); }
        g_warte_auf_auth = 0;
        if (!g_antwort_da || g_antwort_statuscode != 0) {
            fehler_setzen("Authentifizierung fehlgeschlagen (Timeout oder abgelehnt).");
            return 0;
        }
    }
    karte->status = WLAN80211_AUTHENTIFIZIERT;

    /* Assoziation — MIT RSN-IE, damit der AP unsere Cipher/AKM-Wahl kennt. */
    g_warte_auf_assoc = 1;
    g_antwort_da = 0;
    assoc_request_senden(karte, ssid, sae ? 2 : 1);
    start = timer_get_ticks();
    while (timer_get_ticks() - start < timeout_ticks && !g_antwort_da) { netdev_poll_alle(); timer_lebenszeichen(); }
    g_warte_auf_assoc = 0;
    if (!g_antwort_da || g_antwort_statuscode != 0) {
        fehler_setzen(g_antwort_da ? "Assoziation vom Access Point abgelehnt." : "Assoziation fehlgeschlagen (keine Antwort).");
        karte->status = WLAN80211_GETRENNT;
        return 0;
    }
    karte->assoziations_id = g_antwort_aid;

    /* ─── Vier-Wege-Handshake ─── */
    memset(&karte->wpa2, 0, sizeof(karte->wpa2));
    memcpy(karte->wpa2.pmk, pmk, 32);

    /* Nachricht 1 (ANonce vom AP) abwarten. */
    g_warte_auf_eapol = 1;
    g_eapol_da = 0;
    start = timer_get_ticks();
    while (timer_get_ticks() - start < timeout_ticks && !g_eapol_da) { netdev_poll_alle(); timer_lebenszeichen(); }
    g_warte_auf_eapol = 0;
    if (!g_eapol_da) {
        serial_debug_print("[wlan80211] Kein Vier-Wege-Handshake-Start (Nachricht 1) erhalten.\n");
        karte->status = WLAN80211_GETRENNT;
        return 0;
    }

    struct eapol_key_body* m1 = (struct eapol_key_body*)(g_eapol_puffer + sizeof(struct eapol_header));
    memcpy(karte->wpa2.anonce, m1->key_nonce, 32);
    uint8_t replay_counter[8];
    memcpy(replay_counter, m1->replay_counter, 8);

    /* SNonce — echte Zufallszahlen aus PSA, dieselbe Quelle wie TLS
     * (siehe tls.c). */
    if (psa_generate_random(karte->wpa2.snonce, 32) != PSA_SUCCESS) {
        serial_debug_print("[wlan80211] Zufallszahlengenerierung fuer SNonce fehlgeschlagen.\n");
        karte->status = WLAN80211_GETRENNT;
        return 0;
    }

    /* B-Feld: Min(AA,SA) || Max(AA,SA) || Min(ANonce,SNonce) || Max(ANonce,SNonce) — siehe wpa2.h */
    uint8_t b_feld[76];
    const uint8_t* aa = karte->bssid;
    const uint8_t* sa = karte->dev->mac;
    if (memcmp(aa, sa, 6) <= 0) { memcpy(b_feld, aa, 6); memcpy(b_feld + 6, sa, 6); }
    else { memcpy(b_feld, sa, 6); memcpy(b_feld + 6, aa, 6); }
    if (memcmp(karte->wpa2.anonce, karte->wpa2.snonce, 32) <= 0) {
        memcpy(b_feld + 12, karte->wpa2.anonce, 32);
        memcpy(b_feld + 44, karte->wpa2.snonce, 32);
    } else {
        memcpy(b_feld + 12, karte->wpa2.snonce, 32);
        memcpy(b_feld + 44, karte->wpa2.anonce, 32);
    }
    if (sae) wpa2_ptk_ableiten_sha256(karte->wpa2.pmk, b_feld, karte->wpa2.ptk);
    else wpa2_ptk_ableiten(karte->wpa2.pmk, b_feld, karte->wpa2.ptk);
    const uint16_t key_ver = sae ? 0 : EAPOL_KEYINFO_VERSION_AES_SHA1;

    /* Nachricht 2: unsere SNonce, MIC gesetzt, KEIN Install/ACK.
     * Key-Data = unsere eigene RSN-IE (Bestaetigung, was wir
     * gesendet haben — von manchen APs erwartet). */
    uint8_t rsn_ie_fuer_m2[64];
    uint32_t rsn_ie_fuer_m2_len = rsn_ie_bauen(rsn_ie_fuer_m2, sae);
    uint8_t m2_puffer[4 + EAPOL_KEY_BODY_LEN + sizeof(rsn_ie_fuer_m2)];
    uint16_t m2_len = eapol_key_rahmen_bauen(m2_puffer, key_ver | EAPOL_KEYINFO_KEYTYPE_PAIRWISE | EAPOL_KEYINFO_MIC,
                                             replay_counter, karte->wpa2.snonce, rsn_ie_fuer_m2, (uint16_t)rsn_ie_fuer_m2_len);
    struct eapol_key_body* m2_body = (struct eapol_key_body*)(m2_puffer + sizeof(struct eapol_header));
    if (sae) wpa2_eapol_mic_cmac(WPA2_KCK(&karte->wpa2), m2_puffer, m2_len, m2_body->key_mic);
    else wpa2_eapol_mic_berechnen(WPA2_KCK(&karte->wpa2), m2_puffer, m2_len, m2_body->key_mic);
    eapol_frame_senden(karte, m2_puffer, m2_len);

    /* Nachricht 3 (GTK, Install-Bit) abwarten. */
    g_warte_auf_eapol = 1;
    g_eapol_da = 0;
    start = timer_get_ticks();
    while (timer_get_ticks() - start < timeout_ticks && !g_eapol_da) { netdev_poll_alle(); timer_lebenszeichen(); }
    g_warte_auf_eapol = 0;
    if (!g_eapol_da) {
        serial_debug_print("[wlan80211] Nachricht 3 des Handshakes nicht erhalten (Timeout).\n");
        karte->status = WLAN80211_GETRENNT;
        return 0;
    }

    /* MIC von Nachricht 3 pruefen — DAS ist der Punkt, an dem eine
     * falsche Passphrase sich zeigt (falscher PMK -> falscher PTK ->
     * falsche KCK -> MIC passt nicht). Feld vor der eigenen
     * Berechnung nullen (siehe wpa2_eapol_mic_berechnen()). */
    uint16_t m3_kdl_raw;
    memcpy(&m3_kdl_raw, g_eapol_puffer + 4 + 93, 2);
    uint32_t m3_len = 4 + EAPOL_KEY_BODY_LEN + (uint32_t)ntohs(m3_kdl_raw);
    if (m3_len > g_eapol_laenge || m3_len < 4 + EAPOL_KEY_BODY_LEN) {
        serial_debug_print("[wlan80211] Nachricht 3 hat eine unplausible Laenge - verworfen.\n");
        karte->status = WLAN80211_GETRENNT;
        return 0;
    }
    uint8_t m3_kopie[4 + EAPOL_KEY_BODY_LEN + 256];
    if (m3_len > sizeof(m3_kopie)) {
        serial_debug_print("[wlan80211] Nachricht 3 zu gross fuer den Arbeitspuffer - verworfen.\n");
        karte->status = WLAN80211_GETRENNT;
        return 0;
    }
    memcpy(m3_kopie, g_eapol_puffer, m3_len);
    struct eapol_key_body* m3_body = (struct eapol_key_body*)(m3_kopie + sizeof(struct eapol_header));
    uint8_t empfangene_mic[16];
    memcpy(empfangene_mic, m3_body->key_mic, 16);
    memset(m3_body->key_mic, 0, 16);

    uint8_t berechnete_mic[16];
    if (sae) wpa2_eapol_mic_cmac(WPA2_KCK(&karte->wpa2), m3_kopie, (uint32_t)m3_len, berechnete_mic);
    else wpa2_eapol_mic_berechnen(WPA2_KCK(&karte->wpa2), m3_kopie, (uint32_t)m3_len, berechnete_mic);
    if (memcmp(empfangene_mic, berechnete_mic, 16) != 0) {
        serial_debug_print("[wlan80211] Nachricht 3: MIC ungueltig - falsche Passphrase oder manipulierter Rahmen.\n");
        karte->status = WLAN80211_GETRENNT;
        return 0;
    }

    /* WICHTIG: Nachricht 4 muss den Replay-Counter aus Nachricht 3
     * spiegeln (der AP erhoeht ihn typischerweise gegenueber
     * Nachricht 1) -- NICHT den alten Wert aus Nachricht 1 weiter-
     * verwenden. Viele Access Points pruefen das strikt und wuerden
     * eine Nachricht 4 mit falschem Zaehler stillschweigend verwerfen,
     * der Handshake bliebe trotz korrekter MIC-Pruefungen haengen. */
    memcpy(replay_counter, m3_body->replay_counter, 8);

    /* GTK aus dem (verschluesselten) Key-Data-Feld holen, falls die
     * AP-Konfiguration eine mitschickt (siehe wpa2.h — kein harter
     * Fehler, falls nicht: Broadcast-Datenverkehr bleibt dann
     * unentschluesselbar, DHCP/ARP koennten Probleme machen, siehe
     * WLAN_STATUS.md). */
    uint16_t kdl_raw2;
    memcpy(&kdl_raw2, m3_kopie + 4 + 93, 2);
    uint16_t key_data_len = ntohs(kdl_raw2);
    const uint8_t* key_data_roh = m3_kopie + 4 + EAPOL_KEY_BODY_LEN;
    uint8_t key_data_klartext[256];
    if (key_data_len > 0 && key_data_len <= sizeof(key_data_klartext) + 8) {
        int klartext_len = wpa2_key_data_entschluesseln(WPA2_KEK(&karte->wpa2), key_data_roh, key_data_len, key_data_klartext);
        if (klartext_len > 0) {
            karte->wpa2.gtk_vorhanden = wpa2_gtk_aus_key_data_lesen(key_data_klartext, (uint32_t)klartext_len,
                                                                    karte->wpa2.gtk, &karte->wpa2.gtk_key_id);
        } else {
            serial_debug_print("[wlan80211] Key-Data von Nachricht 3 konnte nicht entschluesselt werden (KEK-Fehler) - Broadcast-Verkehr bleibt unverschluesselbar.\n");
        }
    }

    /* Nachricht 4: Bestaetigung, leeres Key-Data, MIC gesetzt. Nutzt
     * jetzt replay_counter aus Nachricht 3 (siehe oben), nicht mehr
     * den veralteten Wert aus Nachricht 1. */
    uint8_t m4_puffer[4 + EAPOL_KEY_BODY_LEN];
    uint16_t m4_len = eapol_key_rahmen_bauen(m4_puffer, key_ver | EAPOL_KEYINFO_KEYTYPE_PAIRWISE | EAPOL_KEYINFO_MIC | EAPOL_KEYINFO_SECURE,
                                             replay_counter, 0, 0, 0);
    struct eapol_key_body* m4_body = (struct eapol_key_body*)(m4_puffer + sizeof(struct eapol_header));
    if (sae) wpa2_eapol_mic_cmac(WPA2_KCK(&karte->wpa2), m4_puffer, m4_len, m4_body->key_mic);
    else wpa2_eapol_mic_berechnen(WPA2_KCK(&karte->wpa2), m4_puffer, m4_len, m4_body->key_mic);
    eapol_frame_senden(karte, m4_puffer, m4_len);

    karte->wpa2_aktiv = 1;
    karte->pmf_aktiv = sae;
    karte->status = WLAN80211_VERBUNDEN;
    karte->dev->verbunden = 1;
    firmware_verbindung_melden(karte, karte->assoziations_id, 2 /* CONN_STATE_PORT_SECURE -- Handshake fertig */);
    serial_debug_print(karte->wpa2.gtk_vorhanden
        ? "[wlan80211] WPA2-Handshake abgeschlossen, verbunden (inkl. Gruppenschluessel).\n"
        : "[wlan80211] WPA2-Handshake abgeschlossen, verbunden (OHNE Gruppenschluessel - siehe WLAN_STATUS.md).\n");
    return 1;
}

int wlan80211_verbinden_wpa2(struct wlan80211_karte* karte, const char* ssid, const char* passphrase, uint64_t timeout_ticks) {
    return verbinden_rsn(karte, ssid, passphrase, timeout_ticks, 0);
}

int wlan80211_verbinden_wpa3(struct wlan80211_karte* karte, const char* ssid, const char* passphrase, uint64_t timeout_ticks) {
    return verbinden_rsn(karte, ssid, passphrase, timeout_ticks, 1);
}
