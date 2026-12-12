/*
 * Win95OS, Phase 11: fuer Dateien aus mbedtls/library/ (z.B. X.509)
 * wird diese Datei tatsaechlich eingebunden (anders als bei reinen
 * TF-PSA-Crypto-Dateien, siehe VENDOR.md) — deshalb ab Schritt D
 * nicht mehr nur ein Platzhalter. Die meisten Schalter (PK, ASN.1,
 * MD, ...) stehen schon in psa/crypto_config.h, das tf-psa-crypto/
 * build_info.h VOR dieser Datei einbindet — hier nur, was
 * ausschliesslich X.509-seitig gebraucht wird.
 */
#ifndef MBEDTLS_CONFIG_H
#define MBEDTLS_CONFIG_H

/* Basis-X.509-Parsing (Namen, Zeitangaben, Erweiterungen, ...) */
#define MBEDTLS_X509_USE_C

/* Zertifikate speziell (Parsen + Kettenpruefung) */
#define MBEDTLS_X509_CRT_PARSE_C

/* Zertifikate schreiben (Nov 2026): selbstsigniertes Server-Zertifikat je Installation, erzeugt beim ersten
 * tls_annehmen() (tls.c) -- statt eines im Kernel eingebetteten, fuer alle gleichen Schluessels */
#define MBEDTLS_X509_CREATE_C
#define MBEDTLS_X509_CRT_WRITE_C

/* ─── TLS-Protokollschicht (Schritt E) ─── */
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_SRV_C

/* Fuer mbedtls_strerror() -- lesbare Fehlertexte statt nur Hex-Codes
 * bei einem fehlgeschlagenen TLS-Handshake (siehe tls.c, Chat-Verlauf:
 * "ret=-0x7780" ohne jede Erklaerung war beim Fehlersuchen unnoetig
 * muehsam). error.c selbst ist eine reine Nachschlagetabelle
 * (String je Fehlercode) -- generiert mit dem ORIGINALEN
 * scripts/generate_errors.pl aus dem unveraenderten mbedTLS-4.2.0-
 * Quellpaket, nicht handgeschrieben (die Tabelle waere zu gross/
 * fehleranfaellig, um sie von Hand zu pflegen). */
#define MBEDTLS_ERROR_C

/* AES-Key-Wrap (RFC 3394/NIST SP 800-38F) — fuer WPA2-Personal
 * (Phase 9.5, WLAN-Verschluesselung): der Access Point verpackt den
 * Gruppenschluessel (GTK) im dritten Rahmen des Vier-Wege-Handshakes
 * genau damit, siehe wpa2.c. Reine Bibliotheksfunktion (mbedtls_nist_kw_*),
 * die Handshake-Logik selbst ist NICHT vendort. */
#define MBEDTLS_NIST_KW_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_PROTO_TLS1_3
/* WebRTC-Datenkanaele (webrtc.c): DTLS 1.2 ueber UDP, ohne HelloVerifyRequest/Cookies */
#define MBEDTLS_SSL_PROTO_DTLS
#define MBEDTLS_SSL_DTLS_ANTI_REPLAY
#define MBEDTLS_SSL_DTLS_SRTP   /* Erweiterung use_srtp: manche Gegenstellen (aiortc) verlangen sie auch fuer reine Datenkanaele */

/* ECHTER BUG (HTTPS-Test in QEMU, siehe HTTPS_STATUS.md): Ohne dieses Flag baut mbedTLS 4.x die
 * SNI-Erweiterung (Server Name Indication) NICHT in den ClientHello ein, mbedtls_ssl_set_hostname()
 * prueft dann nur den Namen, sendet ihn aber nicht. Server mit mehreren Domains je IP (praktisch
 * alle grossen Seiten: CDNs, Amazon, Cloudflare ...) liefern dann das Standardzertifikat -> der
 * Namenstest schlaegt fehl oder der Server bricht ab. */
#define MBEDTLS_SSL_SERVER_NAME_INDICATION

/* ALPN (RFC 7301): HTTP/2 ("h2") im Handshake aushandeln */
#define MBEDTLS_SSL_ALPN
/* TLS 1.2: Extended Master Secret (RFC 7627) und Encrypt-then-MAC (RFC 7366) - von Servern erwartet */
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
#define MBEDTLS_SSL_ENCRYPT_THEN_MAC

/* TLS 1.2: ECDHE + Zertifikat (RSA oder ECDSA) — passt zu unserer in
 * Schritt B gewaehlten Cipher-Suite-Auswahl (X25519/ECDHE, AES-GCM/
 * ChaCha20-Poly1305). Kein PSK, kein reines RSA-Schluesselaustausch
 * (kein Forward Secrecy), kein EC-J-PAKE. */
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED

/* TLS 1.3: nur der reine ephemere Modus (frischer ECDHE-Schluessel-
 * austausch pro Verbindung) — kein PSK-Modus (keine Sitzungs-
 * wiederaufnahme in dieser Stufe), kein 0-RTT/Early-Data (fuegt
 * eigene Replay-Risiken hinzu, fuer einen ersten funktionierenden
 * Handshake nicht noetig). */
#define MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL_ENABLED

/* ECHTER BUG, gefunden beim TLS-1.3-Bughunt (siehe Chat-Verlauf/
 * TLS_STATUS.md): TLS 1.3 handshakes gegen so gut wie jeden Server mit
 * einem RSA-Zertifikat schlugen mit "fatal alert 40 (handshake_failure)"
 * fehl, TLS 1.2 gegen denselben Server aber nicht. Ursache: unsere
 * ClientHello bot in der "signature_algorithms"-Erweiterung fuer RSA
 * nur die alten PKCS#1-v1.5-Verfahren an (rsa_pkcs1_sha256/384/512) --
 * die sind fuer die TLS-1.3-CertificateVerify-Signatur aber laut RFC
 * 8446 Abschnitt 4.2.3 UNGUELTIG. TLS 1.3 verlangt fuer RSA zwingend
 * RSASSA-PSS (rsa_pss_rsae_sha256/384/512), egal ob der Server selbst
 * ueberhaupt "PSS" im Zertifikat stehen hat. mbedTLS kann das
 * (ssl_tls.c: ssl_preset_default_sig_algs enthaelt die PSS-Eintraege
 * bereits fertig), schaltet sie aber nur frei, wenn dieses Flag hier
 * gesetzt ist -- unsere PSA_WANT_ALG_RSA_PSS in crypto_config.h aktiviert
 * nur den kryptografischen PSS-PRIMITIV, nicht dessen Nutzung in der
 * TLS-Signaturliste. Ein Server mit RSA-Zertifikat findet dadurch in
 * unserer angebotenen Liste keinen einzigen fuer TLS 1.3 erlaubten
 * Signaturalgorithmus und lehnt komplett ab -- reproduziert und bestaetigt
 * mit einem lokalen openssl-s_server-Testaufbau in QEMU (echter Fehler
 * serverseitig: "tls_choose_sigalg:no suitable signature algorithm"). */
#define MBEDTLS_X509_RSASSA_PSS_SUPPORT

/* Das volle Server-Zertifikat nach dem Handshake aufbewahren (nicht
 * nur einen Fingerabdruck) — brauchen wir fuer die Hostnamen-
 * Pruefung und eine spaetere "verbunden mit..."-Anzeige im Browser. */
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE

/* TLS-1.3-"Middlebox Compatibility Mode" (RFC 8446 Abschnitt 4.1.2):
 * schickt eine nicht-leere, zufaellige legacy_session_id, obwohl die
 * eigentliche TLS-1.3-Sitzung das gar nicht braucht — rein, damit
 * aeltere Vermittlungsstellen/Proxys, die nur TLS 1.2 verstehen, die
 * ClientHello nicht als kaputt/verdaechtig ablehnen. Ohne dieses Flag
 * schickten wir eine leere legacy_session_id, was manche strengeren
 * Proxys (vermutlich auch der in dieser Entwicklungsumgebung, siehe
 * Chat-Verlauf) mit einem sofortigen Fatal Alert quittieren. */
#define MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE

/* Win95OS: dieselbe Host-vs-Ziel-Verwechslung wie schon bei
 * explicit_bzero/gmtime_r/inet_pton — x509_crt.c prueft per
 * __has_include(<sys/socket.h>)/AF_INET6, ob eine echte Plattform-
 * inet_pton() verfuegbar ist, und unser HOST-Compiler (mit dem wir
 * bauen) findet dabei seine eigenen Header. Erzwingt die eigene,
 * portable Software-Umsetzung der Bibliothek. */
#define MBEDTLS_TEST_SW_INET_PTON

#endif
