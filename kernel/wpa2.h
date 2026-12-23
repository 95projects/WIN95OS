/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WPA2_H
#define WPA2_H

#include <stdint.h>

/* CCMP fuegt genau diese beiden festen Ueberhaenge ein — von
 * wlan80211.c gebraucht, um Sende-/Empfangspuffer richtig zu
 * bemessen (siehe dort). */
#define CCMP_HEADER_LEN 8
#define CCMP_MIC_LEN 8

/*
 * WPA2-Personal (PSK) — Phase 9.5, WLAN-Verschluesselung.
 *
 * NICHT abgedeckt (bewusst, siehe Gespraechsverlauf/WLAN_STATUS.md):
 *   - WEP, WPA1/TKIP — veraltet bzw. gebrochen, kein Neubau gerechtfertigt
 *   - WPA2-Enterprise (802.1X/RADIUS) — brauchte einen EAP-Stack
 *   - WPA3/SAE — komplett anderer Schluesselaustausch (Dragonfly)
 *
 * Kryptobausteine kommen aus der bereits vendorten mbedTLS/TF-PSA-
 * Crypto-Bibliothek (Phase 11) — PBKDF2-HMAC-SHA1, HMAC-SHA1, AES-CCM,
 * AES-Key-Wrap (RFC 3394). Die PROTOKOLLOGIK selbst (Vier-Wege-
 * Handshake, Schluesselableitung nach 802.11i-PRF, CCMP-Rahmenformat)
 * ist NICHT vendort, komplett eigener Code — siehe die Projekt-
 * entscheidung dazu (Kryptobausteine vendort wie bei TLS, Protokoll
 * selbst geschrieben wie ueberall sonst).
 *
 * KOMPLETT UNGETESTET gegen einen echten Access Point — kein WLAN in
 * dieser Sandbox moeglich. Siehe WLAN_STATUS.md fuer den vollen
 * Umfang der Unsicherheiten, bevor ihr euch darauf verlasst.
 */

struct wpa2_zustand {
    uint8_t pmk[32];
    uint8_t ptk[48];        /* KCK (Byte 0-15) | KEK (Byte 16-31) | TK (Byte 32-47) */
    uint8_t anonce[32];
    uint8_t snonce[32];

    uint8_t gtk[16];
    int     gtk_vorhanden;
    int     gtk_key_id;     /* 0-3, aus der GTK-KDE im dritten Handshake-Rahmen */

    uint64_t tx_pn;         /* unser eigener CCMP-Paketzaehler, ab 1 aufsteigend (0 ist per Definition schon "benutzt") */
};

/* KCK/KEK/TK als Zeiger in ptk[], nur zur Lesbarkeit im Aufrufer. */
#define WPA2_KCK(z) ((z)->ptk + 0)
#define WPA2_KEK(z) ((z)->ptk + 16)
#define WPA2_TK(z)  ((z)->ptk + 32)

/* PMK aus Passphrase+SSID ableiten (PBKDF2-HMAC-SHA1, 4096 Runden,
 * 256 Bit Ausgabe — Standardverfahren nach IEEE 802.11i/RFC 2898).
 * Passphrase muss 8-63 ASCII-Zeichen sein (Spezifikation), SSID bis
 * 32 Byte. 1 bei Erfolg, 0 bei ungueltiger Laenge oder PSA-Fehler. */
int wpa2_pmk_ableiten(const char* passphrase, const char* ssid, uint8_t pmk_out[32]);

/* ─── Vom Aufrufer (wlan80211.c) benutzte Bausteine — siehe dort fuer
 * den vollstaendigen Vier-Wege-Handshake-Ablauf, hier nur die
 * einzelnen kryptografischen Schritte. ─── */

/* 802.11-PRF (HMAC-SHA1-basiert, siehe IEEE 802.11-2016 Anhang) —
 * "Pairwise key expansion" fuer die PTK-Ableitung. B = Min(AA,SA) ||
 * Max(AA,SA) || Min(ANonce,SNonce) || Max(ANonce,SNonce) — 6+6+32+32
 * = 76 Byte, vom Aufrufer schon zusammengesetzt. */
void wpa2_ptk_ableiten(const uint8_t pmk[32], const uint8_t b_feld[76], uint8_t ptk_out[48]);

/* MIC eines EAPOL-Key-Rahmens berechnen (HMAC-SHA1, auf 16 Byte
 * gekuerzt — die fuer AKM=PSK+CCMP vorgeschriebene Variante). Das
 * Key-MIC-Feld im Rahmen selbst MUSS beim Aufruf schon auf 16
 * Null-Bytes gesetzt sein (siehe Spezifikation: MIC wird ueber den
 * Rahmen MIT genulltem MIC-Feld berechnet). */
void wpa2_eapol_mic_berechnen(const uint8_t kck[16], const uint8_t* eapol_rahmen, uint32_t laenge,
                              uint8_t mic_out[16]);

/* GTK aus dem (schon mit KEK entschluesselten) Key-Data-Feld der
 * dritten Handshake-Nachricht herausparsen (KDE-Format, siehe .c).
 * 1 bei Erfolg (gtk_out/key_id_out gesetzt), 0 wenn keine GTK-KDE
 * gefunden wurde (kein Fehler an sich -- manche AP-Konfigurationen
 * schicken die GTK separat per Group-Key-Handshake, den wir nicht
 * unterstuetzen, siehe WLAN_STATUS.md). */
int wpa2_gtk_aus_key_data_lesen(const uint8_t* key_data, uint32_t laenge,
                                uint8_t gtk_out[16], int* key_id_out);

/* KEK-Key-Wrap entschluesseln (RFC 3394, AES-Key-Wrap ohne Padding —
 * das von der dritten Handshake-Nachricht benutzte Format). Gibt die
 * entschluesselte Laenge zurueck (immer eingabe_laenge - 8), -1 bei
 * ungueltigem Integritaets-Wert (falscher KEK oder manipulierte
 * Daten). ausgabe muss mindestens eingabe_laenge - 8 Byte Platz haben. */
int wpa2_key_data_entschluesseln(const uint8_t kek[16], const uint8_t* eingabe, uint32_t eingabe_laenge,
                                 uint8_t* ausgabe);

/* ─── CCMP (Datenrahmen-Ver-/Entschluesselung) ───
 * Beide Funktionen arbeiten auf einem KOMPLETTEN 802.11-Rahmen
 * (MAC-Header + [CCMP-Header +] Nutzlast [+ MIC]) — der MAC-Header
 * muss beim Aufruf schon vollstaendig gesetzt sein (fuer AAD/Nonce,
 * siehe .c), FCS/Duration ausgenommen (nicht Teil der Berechnung).
 */

/* Verschluesselt puffer[header_len .. header_len+nutzlast_len) IN
 * puffer[header_len+8 .. ] (CCMP-Header wird bei header_len
 * eingefuegt, 8 Byte MIC ans Ende angehaengt) -- puffer braucht ab
 * header_len also 16 Byte MEHR Platz als die reine Nutzlast.
 * puffer_kapazitaet ist die Gesamtgroesse von puffer. Erhoeht
 * z->tx_pn. Gibt die neue Gesamtlaenge zurueck (header_len + 8 +
 * nutzlast_len + 8), 0 bei zu wenig Platz. */
uint16_t wpa2_ccmp_verschluesseln(struct wpa2_zustand* z, uint8_t* puffer, uint16_t header_len,
                                  uint16_t nutzlast_len, uint16_t puffer_kapazitaet);

/* Entschluesselt einen empfangenen, geschuetzten Rahmen IN-PLACE
 * (rahmen[header_len..] wird zu reiner LLC/SNAP+Nutzlast, um 16 Byte
 * kuerzer). schluessel: TK fuer an uns adressierte Unicast-Rahmen,
 * GTK fuer Broadcast/Multicast (siehe wlan80211.c, wer welchen waehlt).
 * Gibt die neue Nutzlastlaenge zurueck, -1 bei ungueltigem MIC
 * (falscher Schluessel oder manipulierter Rahmen -- Rahmen verwerfen,
 * kein Teilvertrauen). */
int wpa2_ccmp_entschluesseln(const uint8_t schluessel[16], uint8_t* rahmen, uint16_t header_len,
                             uint16_t rahmen_len);

/* WPA3-Personal (SAE): PTK per KDF-SHA256, MIC per AES-128-CMAC, Key-Descriptor-Version 0. */
void wpa2_ptk_ableiten_sha256(const uint8_t pmk[32], const uint8_t b_feld[76], uint8_t ptk_out[48]);
void wpa2_eapol_mic_cmac(const uint8_t kck[16], const uint8_t* eapol_rahmen, uint32_t laenge, uint8_t mic_out[16]);
/* Prueft die MIC eines geschuetzten (PMF) Management-Rahmens, z.B. Deauth/Disassoc. 0 = gueltig. */
int wpa2_ccmp_mgmt_pruefen(const uint8_t schluessel[16], const uint8_t* rahmen, uint16_t rahmen_len);

#endif /* WPA2_H */
