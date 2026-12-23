/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SAE_H
#define SAE_H

#include <stdint.h>
#include <stddef.h>

/*
 * SAE ("Simultaneous Authentication of Equals", WPA3-Personal, IEEE 802.11-2020 12.4) fuer Gruppe 19
 * (NIST P-256) -- die einzige Gruppe, die jeder WPA3-Access-Point unterstuetzen muss. Zwei Wege zur
 * Passwort-Element-Ableitung:
 *   - "Hunting and Pecking" (HnP, Standard bis 2018, noch in allen Uebergangs-APs)
 *   - "Hash to Element" (H2E, SSWU-Abbildung; Pflicht fuer 6 GHz und neuere APs)
 *
 * Die Rechnung mit grossen Zahlen und Kurvenpunkten macht die mitgelieferte mbedTLS (ecp/bignum).
 * BEWUSSTE EINSCHRAENKUNGEN (ehrlich):
 *   - NICHT konstantzeitig: die Zeit der Passwort-Ableitung haengt (wie bei einer naiven Umsetzung des
 *     Standards) vom Passwort ab. Ein Angreifer, der die Rechenzeit dieses Geraets messen kann, koennte
 *     daraus Informationen ueber das Passwort gewinnen ("Dragonblood", Seitenkanal). Fuer ein Geraet, das
 *     nicht von aussen zeitlich vermessen wird, ist das ein theoretisches Risiko.
 *   - Nur Gruppe 19, kein Password Identifier, kein SAE-PK, keine "Rejected Groups".
 *   - Anti-Clogging-Token wird unterstuetzt (Status 76).
 * Format-Quelle: hostap src/common/sae.c, dragonfly.c, crypto/sha256-prf.c (Abgleich Zeile fuer Zeile).
 */

#define SAE_PRIME_LEN 32

struct sae_ctx;   /* undurchsichtig -- wird intern per Heap angelegt (mbedTLS-Strukturen) */

struct sae_ctx* sae_neu(void);
void sae_frei(struct sae_ctx* c);

/* PWE ableiten. h2e=1: Hash-to-Element (ssid wird gebraucht), h2e=0: Hunting-and-Pecking.
 * own_mac/peer_mac je 6 Byte. 0 = Erfolg. */
int sae_pwe_ableiten(struct sae_ctx* c, const uint8_t own_mac[6], const uint8_t peer_mac[6],
                     const uint8_t* ssid, size_t ssid_len, const uint8_t* passwort, size_t pw_len, int h2e);

/* Eigenen Commit (Scalar + Element) erzeugen. 0 = Erfolg. */
int sae_commit_erzeugen(struct sae_ctx* c);

/* Commit-Rumpf schreiben (OHNE die 6 Byte Auth-Kopf Algorithmus/Sequenz/Status):
 *   Gruppe(2) [HnP: Token] Scalar(32) Element(64) [H2E: Anti-Clogging-Token-Element].
 * Gibt die Laenge zurueck, 0 bei Fehler. token darf 0 sein. */
size_t sae_commit_schreiben(struct sae_ctx* c, uint8_t* out, size_t kapazitaet, const uint8_t* token, size_t token_len);

/* Commit des AP einlesen (Rumpf NACH dem 6-Byte-Auth-Kopf) und daraus K, KCK, PMK, PMKID ableiten.
 * 0 = Erfolg, sonst -1 (ungueltiger Scalar/Punkt, Spiegelung, K = unendlich ...). */
int sae_commit_lesen(struct sae_ctx* c, const uint8_t* rumpf, size_t laenge);

/* Confirm schreiben: Send-Confirm(2) || Confirm(32) = 34 Byte. */
size_t sae_confirm_schreiben(struct sae_ctx* c, uint8_t* out);

/* Confirm des AP pruefen (Rumpf NACH dem Auth-Kopf: Send-Confirm(2) || Confirm(32)). 0 = ok. */
int sae_confirm_pruefen(struct sae_ctx* c, const uint8_t* rumpf, size_t laenge);

/* Ergebnisse (gueltig nach erfolgreichem sae_commit_lesen()). */
const uint8_t* sae_pmk(const struct sae_ctx* c);     /* 32 Byte */
const uint8_t* sae_pmkid(const struct sae_ctx* c);   /* 16 Byte */

/* Nur fuer Tests: Gibt die abgeleitete PWE (x||y, 64 Byte) aus. */
int sae_test_pwe(const struct sae_ctx* c, uint8_t out[64]);
/* Nur fuer Tests: fester rand/mask (je 32 Byte) statt Zufall -- NULL = Zufall. */
void sae_test_zufall_setzen(const uint8_t* rand32, const uint8_t* mask32);

/* Gemeinsame Hilfen (auch von wpa2.c fuer die SHA-256-Schluesselableitung benutzt). */
int sae_hmac_sha256(const uint8_t* key, size_t key_len, const uint8_t* msg, size_t msg_len, uint8_t out[32]);
/* IEEE 802.11 KDF-Hash-Length mit SHA-256 (sha256_prf_bits): out_bits Bits Ausgabe. */
int sae_kdf_sha256(const uint8_t* key, size_t key_len, const char* label, const uint8_t* data, size_t data_len,
                   uint8_t* out, size_t out_bits);

#endif
