/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef QUIC_TLS_H
#define QUIC_TLS_H

#include <stdint.h>
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "mbedtls/private/gcm.h"
#include "mbedtls/private/aes.h"
#include "mbedtls/private/sha256.h"
#include "mbedtls/x509_crt.h"

/*
 * TLS 1.3 fuer QUIC (RFC 9001): eigener Client-Handshake, weil QUIC keine TLS-Datensaetze kennt (die Handshake-Nachrichten reisen
 * in CRYPTO-Rahmen) und die Erweiterung quic_transport_parameters braucht, die mbedTLS nicht anbietet. Die Kryptografie liefert
 * mbedTLS (AES-GCM, AES-ECB, SHA-256, X25519 ueber PSA, X.509 und Signaturpruefung); die Zertifikatskette wird mit derselben
 * Vertrauensbasis geprueft wie bei HTTPS ueber TCP (tls_kette_pruefen).
 * Es wird nur TLS_AES_128_GCM_SHA256 angeboten (Pflicht-Suite, fuer jeden QUIC-Server verfuegbar).
 */

/* Paketschutz einer Richtung/Ebene */
struct qk {
    int ok;
    mbedtls_gcm_context gcm;
    mbedtls_aes_context hp;
    uint8_t iv[12];
};
void qk_setzen(struct qk* k, const uint8_t secret[32]);                                   /* Schluessel/IV/HP aus Verkehrsgeheimnis */
void qk_initial(struct qk* client, struct qk* server, const uint8_t* dcid, int dcid_len);  /* Initial-Schluessel aus der Ziel-Verbindungsnummer */
int  qk_versiegeln(const struct qk* k, uint64_t pn, const uint8_t* aad, uint32_t aad_len, const uint8_t* klar, uint32_t n, uint8_t* aus);   /* aus: n + 16 Byte; 0 = ok */
int  qk_oeffnen(const struct qk* k, uint64_t pn, const uint8_t* aad, uint32_t aad_len, const uint8_t* chiff, uint32_t n, uint8_t* aus);    /* n inkl. 16 Byte Tag; 0 = ok */
void qk_hp_maske(const struct qk* k, const uint8_t probe[16], uint8_t maske[5]);
void qk_freigeben(struct qk* k);
void qk_zufall(uint8_t* p, uint32_t n);

#define QTLS_TP_MAX 1024

enum { QTLS_FEHLER_KEINER = 0, QTLS_FEHLER_PROTOKOLL = 1, QTLS_FEHLER_ZERTIFIKAT = 2, QTLS_FEHLER_SIGNATUR = 3, QTLS_FEHLER_FINISHED = 4,
       QTLS_FEHLER_ALPN = 5, QTLS_FEHLER_SCHLUESSEL = 6, QTLS_FEHLER_HRR = 7, QTLS_FEHLER_SPEICHER = 8 };

struct qtls {
    int stufe;               /* 0 erwarte ServerHello, 1 EE, 2 Certificate, 3 CertificateVerify, 4 Finished, 5 fertig */
    int fehler;
    uint32_t zert_flags;     /* Ergebnis von tls_kette_pruefen */
    char sni[128]; int sni_senden;
    mbedtls_sha256_context th;
    uint32_t priv;           /* PSA-Schluessel (X25519) */
    uint8_t hs_secret[32], c_hs[32], s_hs[32], c_ap[32], s_ap[32];
    int hs_bereit, ap_bereit, fertig;
    uint8_t cfin[64]; uint32_t cfin_len;     /* fertige Finished-Nachricht des Clients (Handshake-Ebene zu senden) */
    uint8_t peer_tp[QTLS_TP_MAX]; uint32_t peer_tp_len; int alpn_ok;
    uint8_t* hb; uint32_t hb_n;              /* Handshake-Ebene: angesammelte Bytes */
    uint8_t ib[2048]; uint32_t ib_n;         /* Initial-Ebene */
    mbedtls_x509_crt leaf; int leaf_ok;
    uint8_t cvhash[32];
};

int  qtls_start(struct qtls* t, const char* sni, const uint8_t* tp, uint32_t tp_len, uint8_t* ch_aus, uint32_t max);   /* ClientHello erzeugen; Laenge oder -1 */
int  qtls_eingabe(struct qtls* t, int ebene, const uint8_t* d, uint32_t n);   /* ebene 0 = Initial, 2 = Handshake, 3 = 1-RTT (nur Tickets, verworfen); 0 = ok, -1 = Fehler (t->fehler) */
void qtls_freigeben(struct qtls* t);

#endif
