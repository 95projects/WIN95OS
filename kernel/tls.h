/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TLS_H
#define TLS_H

#include <stdint.h>
#include "netdev.h"

/*
 * TLS-Client (Phase 11, Schritt E) — duenne Anbindungsschicht
 * zwischen unserem eigenen TCP-Stack (tcp.h) und der vendorten
 * mbedTLS/TF-PSA-Crypto-Bibliothek (kernel/thirdparty/mbedtls/).
 *
 * API bewusst im selben Stil wie tcp.h gehalten (Handle = Index in
 * eine feste Tabelle, blockierendes Verbindungsaufbau-/Sende-Modell,
 * nicht-blockierendes Lesen) — fuer den Aufrufer (spaeter http.c/
 * browser.c) soll sich eine TLS-Verbindung so anfuehlen wie eine
 * normale TCP-Verbindung, nur eben verschluesselt.
 *
 * Unterstuetzt TLS 1.2 UND TLS 1.3 — mbedTLS handelt beim Handshake
 * automatisch die hoechste gemeinsame Version aus, wir muessen hier
 * nicht unterscheiden.
 *
 * Vertrauensbasis: die eingebetteten Mozilla-Wurzelzertifikate
 * (kernel/mozilla_root_zertifikate.c, Schritt D) — eine bewusste
 * Teilmenge von 6 der meistgenutzten Wurzeln, nicht alle ~140.
 *
 * Server-Seite (Phase 11, Schritt G): eigene Identitaet je Installation
 * (C:\WIN95OS\TLS\SERVER.KEY/.CRT, beim ersten tls_annehmen() erzeugt,
 * siehe tls.c "Eigene Server-Identitaet") — komplett getrennte
 * mbedtls_ssl_config von der Client-Seite (mbedTLS erlaubt keine
 * gemischte Client/Server-Konfiguration in einem config-Objekt,
 * siehe tls.c), aber dieselbe tabelle[]/denselben tls_handle-
 * Adressraum wie Client-Verbindungen — ein angenommener TLS-Server-
 * Handle sieht fuer tls_senden()/tls_lesen()/tls_schliessen() exakt
 * gleich aus wie ein per tls_verbinden() aufgebauter.
 */

#define TLS_MAX_VERBINDUNGEN 40   /* war 4, dann 10; 8 davon kann der HTTP-Pool im Leerlauf halten */

typedef int tls_handle;

/* Grund des letzten fehlgeschlagenen tls_verbinden() - fuer verstaendliche Meldungen (http.c/Browser) */
enum { TLS_FEHLER_KEINER = 0, TLS_FEHLER_TCP, TLS_FEHLER_ZERTIFIKAT, TLS_FEHLER_HANDSHAKE,
       TLS_FEHLER_KEINE_ANTWORT, TLS_FEHLER_SPEICHER, TLS_FEHLER_KEIN_PLATZ };
struct tls_fehler {
    int      art;          /* TLS_FEHLER_* */
    uint32_t zert_flags;   /* bei TLS_FEHLER_ZERTIFIKAT: MBEDTLS_X509_BADCERT_*-Bits */
    int      ret;          /* mbedTLS-Rueckgabewert (negativ) */
};
const struct tls_fehler* tls_letzter_fehler(void);
#define TLS_ZERT_ABGELAUFEN     0x0001u   /* = MBEDTLS_X509_BADCERT_EXPIRED */
#define TLS_ZERT_NAME           0x0004u   /* = MBEDTLS_X509_BADCERT_CN_MISMATCH */
#define TLS_ZERT_NICHT_VERTRAUT 0x0008u   /* = MBEDTLS_X509_BADCERT_NOT_TRUSTED */
#define TLS_ZERT_NOCH_NICHT     0x0200u   /* = MBEDTLS_X509_BADCERT_FUTURE */   /* Index in die interne Tabelle, -1 = ungueltig/fehlgeschlagen */

/* Einmal beim Hochfahren aufrufen (nach win95os_mbedtls_calloc/free
 * bereits ueber die Konfiguration verdrahtet sind, siehe
 * mbedtls_anbindung.c) — laedt die eingebetteten Wurzelzertifikate,
 * bereitet die gemeinsame TLS-Konfiguration vor. */
void tls_init(void);

/* Zertifikatskette pruefen, ohne Verbindung (Windows-Schicht: CRYPT32 CertGetCertificateChain/-Policy). der[0] = Endzertifikat,
 * der[1..n-1] = weitere (Zwischen-)Zertifikate in beliebiger Reihenfolge, DER. Geprueft gegen dieselbe Vertrauensbasis wie
 * HTTPS. name != 0: zusaetzlich den Servernamen pruefen (TLS_ZERT_NAME). glied() wird fuer jedes Glied der gefundenen Kette
 * aufgerufen, vom obersten (Wurzel, groesste Tiefe) zum Endzertifikat (Tiefe 0), mit den Problemen genau dieses Glieds
 * (MBEDTLS_X509_BADCERT_*); die DER-Daten gelten nur waehrend des Aufrufs. Rueckgabe: 0 = Kette ausgewertet (*flags =
 * alle Probleme, 0 = vertrauenswuerdig), -1 = Endzertifikat nicht lesbar. */
typedef void (*tls_kette_glied_fn)(void* ctx, int tiefe, const uint8_t* der, uint32_t len, uint32_t flags, int selbst_signiert);
int tls_wurzel(int i, const uint8_t** der, uint32_t* len);   /* Wurzel i der Vertrauensbasis (DER), -1 = Ende */
int tls_kette_pruefen(const uint8_t* const* der, const uint32_t* len, int n, const char* name,
                      tls_kette_glied_fn glied, void* ctx, uint32_t* flags);

/* Verbindung aufbauen: TCP-Handshake (tcp_verbinden) gefolgt vom
 * TLS-Handshake (Zertifikatspruefung eingeschlossen — schlaegt fehl,
 * wenn das Serverzertifikat nicht zu einer unserer Wurzeln passt
 * oder der Hostname nicht zum Zertifikat passt). "hostname" wird
 * sowohl fuer SNI (Server Name Indication, damit der Server bei
 * mehreren Domains auf einer IP das richtige Zertifikat waehlt) als
 * auch fuer die Hostnamen-Pruefung nach dem Handshake gebraucht --
 * bei einer reinen IP-Verbindung ohne Namen kann NULL uebergeben
 * werden (dann entfaellt die Hostnamen-Pruefung, nur die
 * Kettenpruefung findet noch statt).
 *
 * Blockiert bis Verbindung steht, fehlschlaegt oder timeout_ticks
 * abgelaufen ist (deckt TCP- UND TLS-Handshake gemeinsam ab -- bei
 * langsamen Verbindungen ggf. grosszuegiger bemessen als bei
 * tcp_verbinden allein). -1 bei Fehlschlag (Grund im Boot-Log). */
tls_handle tls_verbinden(struct netdev* dev, const uint8_t ziel_ip[4],
                         uint16_t ziel_port, const char* hostname,
                         uint64_t timeout_ticks);

/* Wie tls_verbinden(), bietet aber ALPN "h2"/"http/1.1" an (Webverkehr). tls_alpn_h2(): 1 = der Server hat "h2" gewaehlt. */
tls_handle tls_verbinden_web(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ziel_port, const char* hostname, uint64_t timeout_ticks);
/* wie tls_verbinden_web(), Ziel IPv6 (Etappe 8b) */
tls_handle tls_verbinden_web6(struct netdev* dev, const uint8_t ziel[16], uint16_t ziel_port, const char* hostname, uint64_t timeout_ticks);
int tls_alpn_h2(tls_handle h);

/* Verbindung zu einer Gegenstelle mit eigenem Zertifikat (siehe tls.c):
 * fp_aus bekommt den SHA-256-Fingerabdruck des Zertifikats; mit pin
 * wird verglichen (-2 bei Abweichung), ohne pin (NULL) nur gemessen.
 * Lesen ist danach nicht blockierend. */
tls_handle tls_verbinden_pin(struct netdev* dev, const uint8_t ziel_ip[4],
                             uint16_t ziel_port, uint64_t timeout_ticks,
                             const uint8_t pin[32], uint8_t fp_aus[32]);

/* Lesen nicht blockierend (fuer Programme, die selbst pollen). */
void tls_nb_setzen(tls_handle h, int nb);
/* STARTTLS: erst nur TCP (Klartext, senden/lesen direkt), dann tls_hochstufen() (siehe tls.c). */
tls_handle tls_klartext_verbinden(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ziel_port, uint64_t timeout_ticks);
int tls_hochstufen(tls_handle h, const char* hostname, int pruef, const uint8_t* pin, uint8_t fp_aus[32]);

/* Daten verschluesselt senden. Blockiert bis alles gesendet ist oder
 * timeout_ticks abgelaufen ist. Gibt die Anzahl tatsaechlich
 * gesendeter Klartext-Bytes zurueck (kann bei Timeout kleiner als
 * len sein), -1 bei ungueltigem Handle oder TLS-Fehler. */
int tls_senden(tls_handle h, const void* daten, uint16_t len, uint64_t timeout_ticks);

/* Bereits empfangene, entschluesselte Daten abholen — NICHT
 * blockierend, gibt sofort zurueck (mtcp_lesen()-Semantik). 0 = gerade
 * nichts da (weiter pollen), -1 = ungueltiger Handle/TLS-Fehler,
 * -2 = Verbindungsende (sauberes TLS "close_notify" ODER
 * zugrundeliegendes TCP-EOF). */
int tls_lesen(tls_handle h, void* puffer, uint16_t max_len);

/* Verbindung noch nutzbar? */
int tls_ist_offen(tls_handle h);

/* Ordentlicher Verbindungsabbau: TLS "close_notify" senden (wenn
 * moeglich, siehe tls.c fuer den Umgang mit Fehlern dabei), dann
 * TCP schliessen. Nach dem Aufruf ist der Handle ungueltig. */
void tls_schliessen(tls_handle h, uint64_t timeout_ticks);

/* ─── Server-Seite (Schritt G) ───
 * API bewusst im selben Stil wie tcp_listen()/tcp_annehmen()
 * (tcp.h) — EIN Listener, EINE gleichzeitig aushandelnde Verbindung,
 * gleiche Begruendung (siehe dort). */

/* Auf lokalem Port lauschen (wrapt tcp_listen() — der TCP-3-Way-
 * Handshake laeuft bereits im Hintergrund, bevor tls_annehmen()
 * ueberhaupt aufgerufen wird; der TLS-Handshake selbst erst
 * innerhalb von tls_annehmen()). Ruft bei Bedarf tls_init() nach. */
void tls_horchen(struct netdev* dev, uint16_t port);
void tls_horchen_beenden(void);

/* Blockiert bis eine eingehende TCP-Verbindung ETABLIERT ist (siehe
 * tcp_annehmen()) und fuehrt DANACH den TLS-Server-Handshake durch
 * (eigene Identitaet dieser Installation, siehe tls.h oben) — beides
 * zusammen deckt timeout_ticks ab. -1 bei Fehlschlag (Grund im Boot-Log)
 * ODER wenn keine eigene Identitaet geladen/erzeugt werden konnte. */
tls_handle tls_annehmen(uint64_t timeout_ticks);
const char* tls_server_identitaet_text(void);
int  tls_server_fingerabdruck(uint8_t fp[32]);                        /* eigene Identitaet, erzeugt sie bei Bedarf; 0 = ok */
void tls_fingerabdruck_text(const uint8_t fp[32], int bytes, char* aus);   /* "AB:CD:...", aus mind. 3*bytes Zeichen */   /* Herkunft + Anfang des Fingerabdrucks, fuer Anzeigen */

#endif /* TLS_H */
