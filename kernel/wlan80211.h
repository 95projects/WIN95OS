/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WLAN80211_H
#define WLAN80211_H

#include <stdint.h>
#include "netdev.h"
#include "wpa2.h"

/*
 * Gemeinsame 802.11-Schicht (WLAN-Projekt, Etappe 1 von 3)
 *
 * Chip-unabhaengiger Teil: Frame-Formate, Scan (Probe Request/
 * Response, Beacons), Authentifizierung + Assoziation (NUR offene
 * Netze, kein WEP/WPA — siehe Projektentscheidung), und die
 * Uebersetzung zwischen 802.11-Datenrahmen und ganz normalen
 * Ethernet-Rahmen. Wird von ath5k.c UND ath9k.c gleichermassen
 * genutzt (Etappe 2/3) — genau der Teil, der bei beiden Chips
 * identisch ist.
 *
 * Architektur: ein WLAN-Chip-Treiber meldet sich bei netdev.c mit
 *   nd->send = wlan80211_senden;              (dieser Datei)
 *   nd->poll = <eigene Chip-Poll-Funktion>;
 *   nd->priv = <eigene struct wlan80211_karte>;
 * Der Chip-Treiber ruft bei jedem empfangenen rohen 802.11-Rahmen
 * wlan80211_rahmen_verarbeiten() auf (statt direkt netdev_empfangen()
 * — das macht diese Datei erst am Ende fuer Datenrahmen). Zum Senden
 * ruft wlan80211_senden() das vom Chip-Treiber hinterlegte
 * roh_senden()-Funktionszeiger auf, der den fertigen 802.11-Rahmen
 * tatsaechlich ueber die Hardware rausschickt.
 *
 * Damit muss ip.c/eth.c/der Rest des Stacks NICHTS von WLAN wissen —
 * ein WLAN-Chip sieht von aussen genauso aus wie RTL8139 & Co.
 *
 * Bewusste Vereinfachungen:
 *   - Nur Infrastruktur-Modus (Verbindung zu einem Access Point),
 *     kein Ad-Hoc/IBSS, kein Access-Point-Betrieb.
 *   - Nur offene Authentifizierung, keine Verschluesselung
 *     (WEP/WPA/WPA2) — Projektentscheidung, siehe Chat-Verlauf.
 *   - Nur 2,4-GHz-Kanaele 1–11 (der ueberall gueltige Kernbereich,
 *     keine 5-GHz-Kanalliste/Regulatory-Domain-Behandlung).
 *   - Keine Fragmentierung, kein Power-Management, kein QoS
 *     (802.11e) — reine Data-Subtype-Rahmen.
 *   - Kanalwechsel ist optional: Chip-Treiber, die kein
 *     kanal_setzen() anbieten, werden nur auf ihrem aktuell
 *     eingestellten Kanal gescannt (kein Kanal-Hopping).
 */

#define WLAN80211_MAX_SSID_LEN 32
#define WLAN80211_MAX_NETZE 16

struct wlan80211_netzwerk {
    char    ssid[WLAN80211_MAX_SSID_LEN + 1];
    uint8_t bssid[6];
    uint8_t kanal;
    int     verschluesselt;   /* Privacy-Bit aus dem Capability-Info-Feld */
    int     belegt;

    /* WPA2-Personal (Phase 9.5, WLAN-Verschluesselung, siehe wpa2.h) —
     * NUR gesetzt, wenn das RSN-Information-Element (Tag 48) genau
     * unsere unterstuetzte Kombination anbietet: Pairwise-Cipher
     * CCMP (AES) UND AKM PSK. Andere Kombinationen (TKIP/WPA1,
     * Enterprise/802.1X, WPA3/SAE) bleiben rsn_psk == 0 — verschluesselt
     * ist dann zwar 1, aber wlan80211_verbinden_wpa2() lehnt das
     * Netzwerk sauber ab statt es falsch zu behandeln. */
    int     rsn_psk;

    /* WPA3-Personal (SAE, AKM 00-0F-AC:8) -- siehe sae.h. rsn_sae_h2e: der AP kuendigt "Hash to Element" an
     * (RSNXE-Element, Bit 5); rsn_pmf_pflicht: geschuetzte Management-Rahmen sind Pflicht (MFPR). */
    int     rsn_sae;
    int     rsn_sae_h2e;
    int     rsn_pmf_pflicht;
};

enum wlan80211_status {
    WLAN80211_GETRENNT = 0,
    WLAN80211_AUTHENTIFIZIERT,
    WLAN80211_VERBUNDEN,
};

/* Vom jeweiligen Chip-Treiber (ath5k.c/ath9k.c) ausgefuellt. */
struct wlan80211_karte {
    struct netdev* dev;

    void* chip_kontext;
    int  (*roh_senden)(void* chip_kontext, const void* frame, uint16_t len);
    int  (*kanal_setzen)(void* chip_kontext, uint8_t kanal);   /* optional, kann NULL sein */

    /* Optional, kann NULL sein: Der Chip durchsucht die Kanaele selbst (Firmware-Scan, so arbeitet auch der Linux-Treiber).
     * Rueckgabe 1 = gestartet (Rahmen laufen danach wie gewohnt ueber roh-Empfang ein), 0 = nicht moeglich. */
    int  (*firmware_scan)(void* chip_kontext);

    /* Optional, kann NULL sein (nur von Chips gebraucht, die vor dem
     * Senden/Empfangen roher Rahmen erst eine Firmware-Gegenstelle
     * konfigurieren muessen -- z.B. MT7922s BSS_INFO/STA_REC, siehe
     * mt7922.c Schritt 7). conn_state benutzt bewusst dieselben
     * Zahlenwerte wie MediaTeks eigenes CONN_STATE_*: 0 = getrennt,
     * 1 = verbunden/nicht gesichert (Management-Rahmen duerfen schon
     * raus/rein), 2 = Datenpfad frei (nach WPA2-Handshake bzw. sofort
     * bei offenen Netzen). Wird VOR der Authentifizierung (aid=0,
     * conn_state=1) und nach vollstaendigem Verbindungsaufbau (aid,
     * conn_state=2) aufgerufen -- NICHT bei jedem Fehlschlag waehrend
     * des Handshakes (siehe wlan80211.c-Kommentar an den Aufrufstellen:
     * bewusste Vereinfachung, naechster Verbindungsversuch ueberschreibt
     * den alten Firmware-Zustand ohnehin). */
    int  (*firmware_verbindung_setzen)(void* chip_kontext, const uint8_t bssid[6],
                                        uint16_t aid, uint8_t conn_state);

    uint16_t naechste_sequenznummer;

    enum wlan80211_status status;
    uint8_t  bssid[6];       /* des Access Points, mit dem wir verbunden/dabei sind */
    uint16_t assoziations_id;

    struct wlan80211_netzwerk gefundene_netze[WLAN80211_MAX_NETZE];
    int gefundene_anzahl;

    /* WPA2-Personal (siehe wpa2.h) — wpa2_aktiv entscheidet, ob
     * wlan80211_senden()/wlan80211_rahmen_verarbeiten() Datenrahmen
     * per CCMP ver-/entschluesseln (1) oder unveraendert lassen (0,
     * offenes Netz). wpa2 selbst bleibt ungenutzt/genullt, solange
     * wpa2_aktiv == 0. */
    int wpa2_aktiv;
    int pmf_aktiv;   /* 1 = geschuetzte Management-Rahmen ausgehandelt (WPA3) */
    struct wpa2_zustand wpa2;
};

/* Von einem Chip-Treiber beim Erkennen einer Karte aufgerufen,
 * NACHDEM netdev_registrieren() den netdev schon angelegt hat.
 * Verdrahtet karte->dev und setzt nd->send/priv passend. */
void wlan80211_karte_einrichten(struct wlan80211_karte* karte, struct netdev* nd);

/* Wird als nd->send eingetragen (siehe wlan80211_karte_einrichten()) —
 * nimmt einen fertigen ETHERNET-Rahmen entgegen (wie jeder andere
 * netdev auch), verpackt ihn in einen 802.11-Datenrahmen (802.11-
 * Header + LLC/SNAP statt Ethernet-Header) und ruft roh_senden() auf. */
int wlan80211_senden(struct netdev* dev, const void* data, uint16_t len);

/* Kleine Registrierung aller WLAN-Karten (befuellt automatisch durch
 * wlan80211_karte_einrichten()) — die Shell/spaetere UI kann so eine
 * WLAN-Karte finden, ohne dev->priv bei jedem netdev raten zu muessen
 * (das koennte auch ein ganz anderer Chip-Treiber sein). */
#define WLAN80211_MAX_KARTEN NETDEV_MAX_KARTEN
struct wlan80211_karte* wlan80211_karte_get(int index);
int wlan80211_karten_anzahl(void);

/* Sucht nach Netzwerken (Probe Request auf jedem Kanal, falls
 * kanal_setzen() vorhanden — sonst nur auf dem aktuellen Kanal).
 * Blockiert per Polling, aehnlich wie arp_aufloesen()/dns_aufloesen().
 * Fuellt karte->gefundene_netze, gibt die Anzahl gefundener Netze
 * zurueck. */
int wlan80211_scannen(struct wlan80211_karte* karte, uint64_t timeout_pro_kanal_ticks);

/* Verbindet mit einem SSID aus der Scan-Liste (scannt automatisch
 * neu, falls das SSID noch nicht bekannt ist). NUR offene Netze
 * (verschluesselt == 0) — ein verschluesseltes Netz mit demselben
 * SSID fuehrt zu einem klaren Fehlschlag, keinem stillen Fallback.
 * Blockiert bis VERBUNDEN oder timeout_ticks abgelaufen. Gibt 1 bei
 * Erfolg zurueck. */
int wlan80211_verbinden(struct wlan80211_karte* karte, const char* ssid, uint64_t timeout_ticks);

/* WPA2-Personal-Gegenstueck zu wlan80211_verbinden() (siehe dort) —
 * NUR wenn netz->rsn_psk gesetzt ist (siehe struct wlan80211_netzwerk),
 * sonst klarer Fehlschlag (kein TKIP/WPA1, kein Enterprise, kein WPA3).
 * Fuehrt Open-System-Auth + Assoziation (wie beim offenen Netz) UND
 * danach den WPA2-Vier-Wege-Handshake durch (siehe wpa2.c). Blockiert
 * bis VERBUNDEN oder timeout_ticks abgelaufen (gilt fuer JEDEN
 * einzelnen Schritt, nicht die Summe — bei sehr knappem Budget kann
 * die Gesamtzeit ein Vielfaches von timeout_ticks betragen). */
int wlan80211_verbinden_wpa2(struct wlan80211_karte* karte, const char* ssid,
                             const char* passphrase, uint64_t timeout_ticks);

/* WPA3-Personal-Gegenstueck zu wlan80211_verbinden_wpa2() -- NUR wenn netz->rsn_sae gesetzt ist. SAE-Austausch (Auth-Rahmen
 * Algorithmus 3), danach Assoziation (AKM 8, geschuetzte Management-Rahmen angekuendigt) und Vier-Wege-Handshake mit
 * KDF-SHA256 und AES-CMAC. Gleiches Zeitbudget-Verhalten wie bei wlan80211_verbinden_wpa2(). */
int wlan80211_verbinden_wpa3(struct wlan80211_karte* karte, const char* ssid,
                             const char* passphrase, uint64_t timeout_ticks);

/* Kurzer Text zum letzten Fehlschlag eines Verbindungsversuchs (leer bei Erfolg/noch nichts). */
const char* wlan80211_letzter_fehler(void);

/* Vom Chip-Treiber fuer JEDEN empfangenen rohen 802.11-Rahmen
 * aufgerufen (Management- und Datenrahmen gleichermassen — diese
 * Funktion unterscheidet selbst). */
void wlan80211_rahmen_verarbeiten(struct wlan80211_karte* karte, const uint8_t* rahmen, uint16_t len);

#endif /* WLAN80211_H */
