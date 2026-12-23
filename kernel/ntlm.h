/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef NTLM_H
#define NTLM_H

#include <stdint.h>
#include <stddef.h>

/*
 * Kleine Hash- und Anmelde-Bausteine fuer den SMB-Client (smb.c).
 *
 * MD4 und MD5 sind kryptografisch gebrochen. Hier werden sie trotzdem gebraucht, weil das Anmeldeverfahren NTLMv2
 * (so reden Windows und Samba) sie vorschreibt; mbedTLS im Projekt hat MD4 gar nicht mehr. SHA-256 dient der
 * SMB-Signatur (HMAC-SHA256). Alles ohne Abhaengigkeiten, damit es auf dem Rechner mit gcc getestet werden kann
 * (tools/ntlm_test.c). Kein Timing-Schutz: die Werte gehen nie an einen Angreifer zurueck, der sie messen koennte.
 */

void md4(const void* daten, size_t len, uint8_t aus[16]);
void md5(const void* daten, size_t len, uint8_t aus[16]);
void sha256(const void* daten, size_t len, uint8_t aus[32]);

/* HMAC ueber zwei aneinandergehaengte Stuecke (d2 darf leer sein) */
void hmac_md5(const uint8_t* schluessel, size_t klen, const void* d1, size_t l1, const void* d2, size_t l2, uint8_t aus[16]);
void hmac_sha256(const uint8_t* schluessel, size_t klen, const void* daten, size_t len, uint8_t aus[32]);

/* UTF-8 -> UTF-16LE (Zeichen oberhalb U+FFFF als Ersatzpaar). Rueckgabe: Anzahl 16-Bit-Zeichen. max = Platz in Zeichen. */
size_t utf8_zu_utf16(const char* s, uint16_t* aus, size_t max);

/* NT-Hash eines Kennworts: MD4(UTF-16LE(kennwort)) */
void ntlm_nt_hash(const char* kennwort, uint8_t aus[16]);

/*
 * NTLMv2-Antwort berechnen (MS-NLMP 3.3.2).
 *   benutzer, domain       so wie sie in der AUTHENTICATE-Nachricht stehen (Gross-/Kleinschreibung des Benutzers egal)
 *   server_challenge       8 Bytes aus der CHALLENGE-Nachricht
 *   target_info, ti_len    AV-Paare aus der CHALLENGE-Nachricht (inklusive Endkennung)
 *   zeit                   FILETIME (100 ns seit 1601), vom Server (MsvAvTimestamp) oder die eigene Uhr
 *   client_challenge       8 Zufallsbytes
 * Ausgabe:
 *   nt_antwort   mindestens 16 + 28 + ti_len + 4 Bytes, *nt_len = tatsaechliche Laenge
 *   lm_antwort   24 Bytes
 *   sitzungsschluessel   16 Bytes (SessionBaseKey; ohne Schluesselaustausch ist das der SMB-Sitzungsschluessel)
 */
void ntlm_v2_antwort(const char* benutzer, const char* domain, const uint8_t nt_hash[16],
                     const uint8_t server_challenge[8], const uint8_t* target_info, uint32_t ti_len,
                     uint64_t zeit, const uint8_t client_challenge[8],
                     uint8_t* nt_antwort, uint32_t* nt_len, uint8_t lm_antwort[24], uint8_t sitzungsschluessel[16]);

#endif
