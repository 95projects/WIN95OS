/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <string.h>
#include "tls.h"
#include "tcp.h"
#include "netdev.h"
#include "timer.h"
#include "serial.h"
/* Nur fuer die Diagnose in tls_verbinden() (genaue Handshake-
 * Zustandsnummer bei einem Fehlschlag) -- ansonsten bleibt tls.c
 * bewusst auf die oeffentliche mbedTLS-API beschraenkt. */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/pk.h"
#include "mbedtls/error.h"
#include "mbedtls/pem.h"
#include "psa/crypto.h"
#include "mbedtls/x509_crt.h"
#include "vfs.h"
#include "heap.h"

extern const unsigned char win95os_mozilla_root_zertifikate[];
extern const size_t win95os_mozilla_root_zertifikate_len;

/* ─── Gemeinsamer Zustand ───
 * Konfiguration und Vertrauensbasis werden EINMAL aufgebaut und von
 * allen Verbindungen gemeinsam genutzt (mbedTLS ist genau dafuer
 * ausgelegt — mbedtls_ssl_config ist schreibgeschuetzt, sobald der
 * Handshake einer Verbindung begonnen hat).
 *
 * ZWEI GETRENNTE Konfigurationen (Client/Server) — mbedTLS erlaubt
 * kein "beides gleichzeitig" in einem mbedtls_ssl_config-Objekt
 * (mbedtls_ssl_config_defaults() legt MBEDTLS_SSL_IS_CLIENT/_SERVER
 * unveraenderlich fuer das ganze Objekt fest). Beide teilen sich
 * trotzdem dieselbe tls_vertrauensanker (fuer die Client-Seite: fremde
 * Server pruefen; auf der Server-Seite ungenutzt, siehe unten — wir
 * verlangen KEIN Client-Zertifikat, reine Ein-Weg-Authentifizierung
 * wie bei praktisch jedem gewoehnlichen HTTPS-Server auch). */
static mbedtls_ssl_config tls_konfiguration;
static mbedtls_ssl_config tls_konfiguration_h2;      /* wie tls_konfiguration, bietet zusaetzlich ALPN "h2" und "http/1.1" an */
static int tls_h2_bereit = 0;
static const char* const g_alpn_h2[] = { "h2", "http/1.1", 0 };
static mbedtls_ssl_config tls_konfiguration_server;
static mbedtls_ssl_config tls_konfiguration_pin;   /* eigenes Zertifikat: keine Kettenpruefung, der Aufrufer entscheidet per Fingerabdruck */
static int tls_pin_bereit = 0;
static mbedtls_x509_crt tls_vertrauensanker;
static mbedtls_x509_crt tls_eigenes_zertifikat;
static mbedtls_pk_context tls_eigener_schluessel;
static int tls_initialisiert = 0;
static int tls_server_bereit = 0;   /* eigenes Zertifikat+Schluessel erfolgreich geladen? siehe tls_annehmen() */

struct tls_verbindung {
    int in_benutzung;
    volatile int reserviert;   /* Platz ist vergeben, der Aufbau laeuft noch (er wartet und gibt anderen Tasks Gelegenheit -- ohne Vormerkung bekaemen zwei den selben Platz) */
    tcp_handle tcp;
    mbedtls_ssl_context ssl;
    int nb;   /* 1 = Lesen wartet nicht (bio_recv liefert sofort WANT_READ) */
    int alpn_h2;   /* 1 = ALPN "h2" ausgehandelt */
    int klar; /* 1 = noch ohne TLS (STARTTLS-Vorlauf): senden/lesen gehen direkt ueber TCP, bis tls_hochstufen() */
};

static struct tls_verbindung tabelle[TLS_MAX_VERBINDUNGEN];

/* Grund des letzten fehlgeschlagenen tls_verbinden() (fuer verstaendliche Meldungen im Browser) */
static struct tls_fehler g_tls_fehler;
const struct tls_fehler* tls_letzter_fehler(void) { return &g_tls_fehler; }

void tls_init(void) {
    if (tls_initialisiert) return;

    /* KRITISCH: ohne diesen Aufruf bleibt PSA (und damit der
     * Zufallsgenerator) unintialisiert -- alles, was NICHT sofort
     * eine echte Zufallszahl braucht (Zertifikate parsen, Konfiguration
     * aufsetzen), funktioniert dann trotzdem scheinbar normal, bis
     * mitten im Handshake z.B. psa_generate_random() aufgerufen wird
     * und mit PSA_ERROR_BAD_STATE fehlschlaegt. Genau das ist der
     * Fehler, den wir laenger gesucht haben -- alle eigenen nativen
     * Testprogramme hatten diesen Aufruf immer schon direkt in ihrer
     * eigenen main(), weshalb er dort nie fehlte. */
    psa_status_t psa_status = psa_crypto_init();
    if (psa_status != PSA_SUCCESS) {
        serial_debug_print("[tls] FEHLER: psa_crypto_init fehlgeschlagen.\n");
        return;
    }

    mbedtls_x509_crt_init(&tls_vertrauensanker);
    int ret = mbedtls_x509_crt_parse(&tls_vertrauensanker,
                                     win95os_mozilla_root_zertifikate,
                                     win95os_mozilla_root_zertifikate_len);
    if (ret != 0) {
        serial_debug_print("[tls] WARNUNG: Wurzelzertifikate konnten nicht vollstaendig geladen werden.\n");
    }

    mbedtls_ssl_config_init(&tls_konfiguration);
    ret = mbedtls_ssl_config_defaults(&tls_konfiguration,
                                      MBEDTLS_SSL_IS_CLIENT,
                                      MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) {
        serial_debug_print("[tls] FEHLER: mbedtls_ssl_config_defaults fehlgeschlagen.\n");
        return;
    }

    mbedtls_ssl_conf_authmode(&tls_konfiguration, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&tls_konfiguration, &tls_vertrauensanker, NULL);

    /* Webverkehr: gleiche Einstellungen, plus ALPN (HTTP/2) */
    mbedtls_ssl_config_init(&tls_konfiguration_h2);
    if (mbedtls_ssl_config_defaults(&tls_konfiguration_h2, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) == 0) {
        mbedtls_ssl_conf_authmode(&tls_konfiguration_h2, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&tls_konfiguration_h2, &tls_vertrauensanker, NULL);
        if (mbedtls_ssl_conf_alpn_protocols(&tls_konfiguration_h2, g_alpn_h2) == 0) tls_h2_bereit = 1;
    }

    /* Konfiguration fuer Gegenstellen mit eigenem Zertifikat (Konferenz-
     * Server): keine Kettenpruefung, der Fingerabdruck wird in
     * tls_verbinden_pin() verglichen bzw. dem Nutzer vorgelegt. */
    mbedtls_ssl_config_init(&tls_konfiguration_pin);
    if (mbedtls_ssl_config_defaults(&tls_konfiguration_pin, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) == 0) {
        mbedtls_ssl_conf_authmode(&tls_konfiguration_pin, MBEDTLS_SSL_VERIFY_NONE);
        tls_pin_bereit = 1;
    }

    /* ─── Server-Seite: eigene Identitaet erst beim ersten tls_annehmen() (server_identitaet_bereitstellen) ─── */
    mbedtls_x509_crt_init(&tls_eigenes_zertifikat);
    mbedtls_pk_init(&tls_eigener_schluessel);

    for (int i = 0; i < TLS_MAX_VERBINDUNGEN; i++) {
        tabelle[i].in_benutzung = 0;
    }

    tls_initialisiert = 1;
    serial_debug_print("[tls] bereit (TLS 1.2/1.3, Vertrauensbasis geladen; Server-Identitaet beim ersten Bedarf).\n");
}

/* ─── Kette ohne Verbindung pruefen (siehe tls.h) ─── */
struct kette_rueck { tls_kette_glied_fn glied; void* ctx; };
static int kette_vrfy(void* p, mbedtls_x509_crt* crt, int tiefe, uint32_t* flags) {
    struct kette_rueck* r = (struct kette_rueck*)p;
    int selbst = crt->subject_raw.len == crt->issuer_raw.len && memcmp(crt->subject_raw.p, crt->issuer_raw.p, crt->subject_raw.len) == 0;
    if (r->glied) r->glied(r->ctx, tiefe, crt->raw.p, (uint32_t)crt->raw.len, *flags, selbst);
    return 0;   /* nichts abbrechen: die Flags sammeln sich in *flags */
}
/* i-tes Wurzelzertifikat der Vertrauensbasis als DER: 0 = vorhanden, -1 = Ende (windows_crypt.c: Systemspeicher "ROOT") */
int tls_wurzel(int i, const uint8_t** der, uint32_t* len) {
    tls_init();
    for (const mbedtls_x509_crt* c = &tls_vertrauensanker; c && c->raw.p; c = c->next, i--)
        if (i == 0) { *der = c->raw.p; *len = (uint32_t)c->raw.len; return 0; }
    return -1;
}
int tls_kette_pruefen(const uint8_t* const* der, const uint32_t* len, int n, const char* name,
                      tls_kette_glied_fn glied, void* ctx, uint32_t* flags) {
    *flags = 0;
    if (!tls_initialisiert) tls_init();
    if (n < 1 || !der[0] || !len[0]) return -1;
    mbedtls_x509_crt kette; mbedtls_x509_crt_init(&kette);
    if (mbedtls_x509_crt_parse_der(&kette, der[0], len[0]) != 0) { mbedtls_x509_crt_free(&kette); return -1; }
    /* mbedTLS sucht den Aussteller nur HINTER dem jeweiligen Zertifikat: die Zusatzzertifikate deshalb in Kettenreihenfolge
     * anhaengen (Aussteller des letzten zuerst), Uebrige danach. */
    enum { KMAX = 16 };
    if (n > KMAX) n = KMAX;
    uint8_t genommen[KMAX] = { 0 };
    mbedtls_x509_crt* letzt = &kette;
    for (int runde = 1; runde < n; runde++) {
        int gef = -1;
        for (int i = 1; i < n && gef < 0; i++) {
            if (genommen[i] || !der[i] || !len[i]) continue;
            mbedtls_x509_crt t; mbedtls_x509_crt_init(&t);
            if (mbedtls_x509_crt_parse_der(&t, der[i], len[i]) == 0 && t.subject_raw.len == letzt->issuer_raw.len &&
                memcmp(t.subject_raw.p, letzt->issuer_raw.p, t.subject_raw.len) == 0) gef = i;
            mbedtls_x509_crt_free(&t);
        }
        if (gef < 0) break;
        genommen[gef] = 1;
        if (mbedtls_x509_crt_parse_der(&kette, der[gef], len[gef]) != 0) break;
        while (letzt->next && letzt->next->raw.p) letzt = letzt->next;
    }
    for (int i = 1; i < n; i++) if (!genommen[i] && der[i] && len[i]) mbedtls_x509_crt_parse_der(&kette, der[i], len[i]);   /* unlesbare auslassen */
    struct kette_rueck r = { glied, ctx };
    mbedtls_x509_crt_verify(&kette, &tls_vertrauensanker, NULL, name, flags, kette_vrfy, &r);
    mbedtls_x509_crt_free(&kette);
    return 0;
}

/* ─── BIO-Anbindung an unseren TCP-Stack ───
 * ctx ist der Index in die tabelle[] (per Zeiger-Trick uebergeben,
 * kein Umweg ueber eine eigene Struktur noetig). */
static int bio_send(void* ctx, const unsigned char* buf, size_t len) {
    struct tls_verbindung* v = (struct tls_verbindung*)ctx;
    /* Grosszuegiges, festes Timeout je Sendevorgang -- der Handshake
     * selbst wird durch tls_verbinden()s timeout_ticks begrenzt,
     * hier soll nur ein einzelner TCP-Sendevorgang nicht ewig haengen
     * bleiben (z.B. bei einer waehrenddessen abgerissenen Leitung). */
    int gesendet = tcp_senden(v->tcp, buf, (uint16_t)len, 500);
    if (gesendet < 0) return -1;   /* generischer Fehler -- die genauen
                                     * MBEDTLS_ERR_NET_*-Codes kommen aus
                                     * net_sockets.c, das wir nicht vendort
                                     * haben (eigener TCP-Stack statt BSD-
                                     * Sockets), mbedTLS braucht hier nur
                                     * "negativ = Fehler". */
    return gesendet;
}

/* Wartet auf eingehende Daten, ruft dabei netdev_poll_alle() auf --
 * unser TCP-Stack empfaengt kooperativ, nur beim Pollen kommt
 * ueberhaupt etwas an (siehe tcp.h).
 *
 * Bewusst als einfache f_recv-Funktion (KEIN f_recv_timeout) an
 * mbedTLS uebergeben: waehrend des Handshakes zieht mbedTLS den
 * Zeitwert fuer f_recv_timeout NICHT aus unserer Konfiguration,
 * sondern aus einem DTLS-spezifischen Wiederholungs-Feld
 * (handshake->retransmit_timeout, siehe ssl_msg.c) — fuer eine reine
 * TCP-Verbindung (STREAM-Transport, kein DTLS) ist das nicht
 * sinnvoll belegt und fuehrte zu einem viel zu kurzen Zeitlimit
 * (praktisch sofortiger Abbruch bei echter Internet-Latenz). Mit
 * einer einfachen f_recv-Funktion entscheiden WIR selbst, wie lange
 * gewartet wird -- siehe TLS_LESE_TIMEOUT_TICKS unten. */
#define TLS_LESE_TIMEOUT_TICKS 1000   /* 10s bei 100 Hz -- grosszuegig fuer echte Internet-Umlaufzeiten ueber mehrere Handshake-Runden */

extern int http_abbruch_aktuell(void) __attribute__((weak));
static int bio_recv(void* ctx, unsigned char* buf, size_t len) {
    struct tls_verbindung* v = (struct tls_verbindung*)ctx;

    uint64_t start_ticks = timer_get_ticks();
    netzwerk_wegpunkt_setzen("tls: bio_recv (warte auf Daten)");

    if (v->nb) {
        netdev_poll_alle();
        int n = tcp_lesen(v->tcp, buf, (uint16_t)len);
        if (n > 0) return n;
        if (n == -2) return 0;
        if (n == -1) return -1;
        return MBEDTLS_ERR_SSL_WANT_READ;
    }

    for (;;) {
        netdev_poll_alle();
        timer_lebenszeichen();   /* wir warten legitim, kein echter Haenger -- siehe Notbremse in timer.h */
        if (netdev_bg_abbruch()) return -1;
        if (http_abbruch_aktuell && http_abbruch_aktuell()) return -1;   /* Hilfs-Task des Vorladers: Seitenwechsel */

        int n = tcp_lesen(v->tcp, buf, (uint16_t)len);
        if (n > 0) return n;
        if (n == -2) return 0;   /* TCP-EOF -- mbedTLS-Konvention: 0 = Verbindung zu */
        if (n == -1) return -1;   /* generischer Fehler, siehe bio_send() */

        /* n == 0: noch nichts da -- weiterwarten, falls Zeit uebrig */
        if (timer_get_ticks() - start_ticks >= TLS_LESE_TIMEOUT_TICKS) {
            return MBEDTLS_ERR_SSL_TIMEOUT;
        }
    }
}

/* ─── Verbindungsaufbau ─── */
/* Platz vormerken: der Aufbau (TCP, Handshake) wartet kooperativ -- Hilfs-Tasks des Vorladers bauen gleichzeitig Verbindungen auf.
 * Gilt bis zum Ende der jeweiligen *_roh()-Funktion; bei Erfolg setzt sie in_benutzung selbst. */
static int slot_vormerken(void) {
    for (int i = 0; i < TLS_MAX_VERBINDUNGEN; i++)
        if (!tabelle[i].in_benutzung && !tabelle[i].reserviert) { tabelle[i].reserviert = 1; return i; }
    return -1;
}
/* Hoechstens so viele Verbindungsaufbauten (TCP + Handshake) zugleich: der Rechenanteil laeuft ohnehin unter der Kernel-Sperre hintereinander, mehr bringt nur Wartezeit */
#ifndef TLS_HS_GLEICHZEIT
#define TLS_HS_GLEICHZEIT 4
#endif
static volatile int g_hs_aktiv = 0;
static void hs_betreten(void) {
    uint64_t start = timer_get_ticks();
    while (g_hs_aktiv >= TLS_HS_GLEICHZEIT && timer_get_ticks() - start < 3000) {
        timer_lebenszeichen();
        netdev_poll_alle();
        netdev_bg_schritt();
        if (netdev_bg_abbruch()) break;
    }
    g_hs_aktiv++;
}
static void hs_verlassen(void) { if (g_hs_aktiv > 0) g_hs_aktiv--; }
static const uint8_t* g_tls_ziel6_vorgabe = 0;   /* vom Aufrufer gesetzt, von tls_verbinden_x() unter der Sperre uebernommen */
static const uint8_t* g_tls_ziel6 = 0;   /* gesetzt (unter der Handshake-Sperre), solange tls_verbinden_web6() verbindet */
static tls_handle tls_verbinden_roh(int slot, struct netdev* dev, const uint8_t ziel_ip[4],
                         uint16_t ziel_port, const char* hostname,
                         uint64_t timeout_ticks, int mit_alpn) {
    struct tls_verbindung* v = &tabelle[slot];

    v->tcp = g_tls_ziel6 ? tcp_verbinden6(dev, g_tls_ziel6, ziel_port, timeout_ticks) : tcp_verbinden(dev, ziel_ip, ziel_port, timeout_ticks);
    if (v->tcp < 0) {
        serial_debug_print("[tls] TCP-Verbindung fehlgeschlagen.\n");
        g_tls_fehler.art = TLS_FEHLER_TCP;
        return -1;
    }

    mbedtls_ssl_init(&v->ssl);
    int ret = mbedtls_ssl_setup(&v->ssl, (mit_alpn && tls_h2_bereit) ? &tls_konfiguration_h2 : &tls_konfiguration);
    v->alpn_h2 = 0;
    if (ret != 0) {
        serial_debug_print("[tls] mbedtls_ssl_setup fehlgeschlagen.\n");
        g_tls_fehler.art = TLS_FEHLER_SPEICHER; g_tls_fehler.ret = ret;
        tcp_schliessen(v->tcp, 100);
        mbedtls_ssl_free(&v->ssl);
        return -1;
    }

    if (hostname) {
        mbedtls_ssl_set_hostname(&v->ssl, hostname);
    }

    mbedtls_ssl_set_bio(&v->ssl, v, bio_send, bio_recv, NULL);

    /* Handshake -- bei einem blockierenden recv_timeout (siehe oben)
     * braucht mbedtls_ssl_handshake() keine Wiederholungsschleife
     * fuer WANT_READ/WANT_WRITE, ein einziger Aufruf reicht. */
    netzwerk_wegpunkt_setzen("tls: mbedtls_ssl_handshake");
    ret = mbedtls_ssl_handshake(&v->ssl);
    if (ret != 0) {
        uint32_t fehlerflags = mbedtls_ssl_get_verify_result(&v->ssl);
        g_tls_fehler.ret = ret;
        if (fehlerflags != 0 && fehlerflags != (uint32_t)-1) {
            g_tls_fehler.art = TLS_FEHLER_ZERTIFIKAT; g_tls_fehler.zert_flags = fehlerflags;
            char info[256];
            mbedtls_x509_crt_verify_info(info, sizeof(info), "  ! ", fehlerflags);
            char kopf[96];
            extern int win95os_mbedtls_snprintf(char*, size_t, const char*, ...);
            win95os_mbedtls_snprintf(kopf, sizeof(kopf), "[tls] Zertifikatspruefung fehlgeschlagen: flags=0x%08X ret=-0x%04X\n",
                                     (unsigned int)fehlerflags, (unsigned int)(-ret));
            serial_debug_print(kopf);
            serial_debug_print(info);
        } else {
            g_tls_fehler.art = (ret == MBEDTLS_ERR_SSL_TIMEOUT || ret == MBEDTLS_ERR_SSL_CONN_EOF) ? TLS_FEHLER_KEINE_ANTWORT : TLS_FEHLER_HANDSHAKE;
            char meldung[96];
            extern int win95os_mbedtls_snprintf(char*, size_t, const char*, ...);
            win95os_mbedtls_snprintf(meldung, sizeof(meldung),
                "[tls] TLS-Handshake fehlgeschlagen: ret=-0x%04X, Zustand=%d\n",
                (unsigned int)(-ret), (int)v->ssl.MBEDTLS_PRIVATE(state));
            serial_debug_print(meldung);

            char klartext[128];
            mbedtls_strerror(ret, klartext, sizeof(klartext));
            serial_debug_print("[tls] ");
            serial_debug_print(klartext);
            serial_debug_print("\n");
            {   /* auch unter "Details >>" im Browser sichtbar (netz_diag): Code, Klartext, Zustand, ggf. Alarm-Nummer des Servers */
                extern void netz_diag(const char* a, const char* b, long x, long y);
                char dz[90]; win95os_mbedtls_snprintf(dz, sizeof dz, "-0x%04X %s", (unsigned int)(-ret), klartext);
                long al = -1;
                if (ret == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE) al = (long)v->ssl.MBEDTLS_PRIVATE(in_msg)[1];
                netz_diag("TLS-Handshake fehlgeschlagen:", dz, (long)v->ssl.MBEDTLS_PRIVATE(state), al);
            }

            if (ret == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE) {
                unsigned char* alert = v->ssl.MBEDTLS_PRIVATE(in_msg);
                char alert_diag[80];
                win95os_mbedtls_snprintf(alert_diag, sizeof(alert_diag),
                    "[DIAG] Alert-Level=%u, Alert-Beschreibung=%u (siehe RFC 8446 Abschnitt B.2)\n",
                    (unsigned int)alert[0], (unsigned int)alert[1]);
                serial_debug_print(alert_diag);
            }
        }
        mbedtls_ssl_free(&v->ssl);
        tcp_schliessen(v->tcp, 100);
        return -1;
    }

    {   /* ausgehandeltes Protokoll */
        const char* ap = mit_alpn ? mbedtls_ssl_get_alpn_protocol(&v->ssl) : 0;
        v->alpn_h2 = (ap && ap[0] == 'h' && ap[1] == '2' && ap[2] == 0) ? 1 : 0;
    }
    v->in_benutzung = 1;
    return slot;
}
static tls_handle tls_verbinden_x(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ziel_port, const char* hostname, uint64_t timeout_ticks, int mit_alpn);
tls_handle tls_verbinden(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ziel_port, const char* hostname, uint64_t timeout_ticks) {
    return tls_verbinden_x(dev, ziel_ip, ziel_port, hostname, timeout_ticks, 0);
}
tls_handle tls_verbinden_web(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ziel_port, const char* hostname, uint64_t timeout_ticks) {
    return tls_verbinden_x(dev, ziel_ip, ziel_port, hostname, timeout_ticks, 1);
}
tls_handle tls_verbinden_web6(struct netdev* dev, const uint8_t ziel[16], uint16_t ziel_port, const char* hostname, uint64_t timeout_ticks) {
    static const uint8_t n4[4] = { 0, 0, 0, 0 };
    g_tls_ziel6_vorgabe = ziel;
    tls_handle r = tls_verbinden_x(dev, n4, ziel_port, hostname, timeout_ticks, 1);
    g_tls_ziel6_vorgabe = 0;
    return r;
}
int tls_alpn_h2(tls_handle h) { return (h >= 0 && h < TLS_MAX_VERBINDUNGEN && tabelle[h].in_benutzung) ? tabelle[h].alpn_h2 : 0; }
static tls_handle tls_verbinden_x(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ziel_port, const char* hostname, uint64_t timeout_ticks, int mit_alpn) {
    if (!tls_initialisiert) tls_init();
    memset(&g_tls_fehler, 0, sizeof(g_tls_fehler));
    int slot = slot_vormerken();
    if (slot < 0) {
        serial_debug_print("[tls] Keine freie Verbindung mehr (TLS_MAX_VERBINDUNGEN erreicht).\n");
        g_tls_fehler.art = TLS_FEHLER_KEIN_PLATZ;
        return -1;
    }
    hs_betreten();
    g_tls_ziel6 = g_tls_ziel6_vorgabe; g_tls_ziel6_vorgabe = 0;
    tls_handle r = tls_verbinden_roh(slot, dev, ziel_ip, ziel_port, hostname, timeout_ticks, mit_alpn);
    g_tls_ziel6 = 0;
    hs_verlassen();
    tabelle[slot].reserviert = 0;
    return r;
}

/* Verbindung zu einer Gegenstelle mit eigenem Zertifikat. Der SHA-256-
 * Fingerabdruck des Zertifikats (DER) wird in fp_aus geschrieben.
 * pin != NULL: nur verbinden, wenn der Fingerabdruck gleich ist
 * (sonst -2). pin == NULL: Probe, die Verbindung bleibt offen (der
 * Aufrufer schliesst sie, wenn er nur den Fingerabdruck wollte).
 * Danach arbeitet Lesen nicht blockierend. */
static tls_handle tls_verbinden_pin_roh(int slot, struct netdev* dev, const uint8_t ziel_ip[4],
                             uint16_t ziel_port, uint64_t timeout_ticks,
                             const uint8_t pin[32], uint8_t fp_aus[32]) {
    struct tls_verbindung* v = &tabelle[slot];
    v->nb = 0;
    v->tcp = tcp_verbinden(dev, ziel_ip, ziel_port, timeout_ticks);
    if (v->tcp < 0) return -1;
    mbedtls_ssl_init(&v->ssl);
    if (mbedtls_ssl_setup(&v->ssl, &tls_konfiguration_pin) != 0) {
        tcp_schliessen(v->tcp, 100); mbedtls_ssl_free(&v->ssl); return -1;
    }
    mbedtls_ssl_set_bio(&v->ssl, v, bio_send, bio_recv, NULL);
    int ret = mbedtls_ssl_handshake(&v->ssl);
    const mbedtls_x509_crt* c = (ret == 0) ? mbedtls_ssl_get_peer_cert(&v->ssl) : NULL;
    if (!c) {
        serial_debug_print("[tls] pin: Handshake fehlgeschlagen\n");
        mbedtls_ssl_free(&v->ssl); tcp_schliessen(v->tcp, 100); return -1;
    }
    size_t hl = 0;
    if (psa_hash_compute(PSA_ALG_SHA_256, c->raw.p, c->raw.len, fp_aus, 32, &hl) != PSA_SUCCESS || hl != 32) {
        mbedtls_ssl_free(&v->ssl); tcp_schliessen(v->tcp, 100); return -1;
    }
    if (pin) {
        uint8_t d = 0;
        for (int i = 0; i < 32; i++) d |= (uint8_t)(pin[i] ^ fp_aus[i]);
        if (d) {
            mbedtls_ssl_free(&v->ssl); tcp_schliessen(v->tcp, 100); return -2;
        }
    }
    v->nb = 1;
    v->in_benutzung = 1;
    return slot;
}
tls_handle tls_verbinden_pin(struct netdev* dev, const uint8_t ziel_ip[4],
                             uint16_t ziel_port, uint64_t timeout_ticks,
                             const uint8_t pin[32], uint8_t fp_aus[32]) {
    if (!tls_initialisiert) tls_init();
    if (!tls_pin_bereit) return -1;
    int slot = slot_vormerken();
    if (slot < 0) return -1;
    tls_handle r = tls_verbinden_pin_roh(slot, dev, ziel_ip, ziel_port, timeout_ticks, pin, fp_aus);
    tabelle[slot].reserviert = 0;
    return r;
}

/* Lesen nicht blockierend machen (fuer Programme, die selbst pollen). */
void tls_nb_setzen(tls_handle h, int nb) {
    if (h < 0 || h >= TLS_MAX_VERBINDUNGEN || !tabelle[h].in_benutzung) return;
    tabelle[h].nb = nb ? 1 : 0;
}

/* STARTTLS, Teil 1: nur TCP, ohne TLS. senden/lesen arbeiten im Klartext, bis tls_hochstufen() gerufen wird. */
tls_handle tls_klartext_verbinden(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ziel_port, uint64_t timeout_ticks) {
    if (!tls_initialisiert) tls_init();
    memset(&g_tls_fehler, 0, sizeof(g_tls_fehler));
    int slot = slot_vormerken();
    if (slot < 0) { g_tls_fehler.art = TLS_FEHLER_KEIN_PLATZ; return -1; }
    struct tls_verbindung* v = &tabelle[slot];
    v->nb = 1; v->klar = 0;
    v->tcp = tcp_verbinden(dev, ziel_ip, ziel_port, timeout_ticks);
    if (v->tcp < 0) { g_tls_fehler.art = TLS_FEHLER_TCP; v->reserviert = 0; return -1; }
    v->klar = 1; v->in_benutzung = 1; v->reserviert = 0;
    return slot;
}

/* STARTTLS, Teil 2: TLS-Handshake auf der bestehenden TCP-Verbindung.
 * pruef = 1: Kette + Hostname (hostname Pflicht); pruef = 0: Fingerabdruck wie tls_verbinden_pin (pin darf NULL sein = nur messen).
 * Rueckgabe: 0 = ok (Handle bleibt dasselbe, Lesen danach nicht blockierend), -1 Fehler, -2 Fingerabdruck weicht ab.
 * Bei Fehler wird die Verbindung geschlossen (Handle ungueltig). */
int tls_hochstufen(tls_handle h, const char* hostname, int pruef, const uint8_t* pin, uint8_t fp_aus[32]) {
    if (h < 0 || h >= TLS_MAX_VERBINDUNGEN || !tabelle[h].in_benutzung || !tabelle[h].klar) return -1;
    struct tls_verbindung* v = &tabelle[h];
    memset(&g_tls_fehler, 0, sizeof(g_tls_fehler));
    if (!pruef && !tls_pin_bereit) goto fehler;
    v->nb = 0;
    mbedtls_ssl_init(&v->ssl);
    if (mbedtls_ssl_setup(&v->ssl, pruef ? &tls_konfiguration : &tls_konfiguration_pin) != 0) {
        g_tls_fehler.art = TLS_FEHLER_SPEICHER; mbedtls_ssl_free(&v->ssl); goto fehler;
    }
    if (pruef && hostname) mbedtls_ssl_set_hostname(&v->ssl, hostname);
    mbedtls_ssl_set_bio(&v->ssl, v, bio_send, bio_recv, NULL);
    int ret = mbedtls_ssl_handshake(&v->ssl);
    if (ret != 0) {
        uint32_t fl = mbedtls_ssl_get_verify_result(&v->ssl);
        g_tls_fehler.ret = ret;
        if (pruef && fl != 0 && fl != (uint32_t)-1) { g_tls_fehler.art = TLS_FEHLER_ZERTIFIKAT; g_tls_fehler.zert_flags = fl; }
        else g_tls_fehler.art = (ret == MBEDTLS_ERR_SSL_TIMEOUT || ret == MBEDTLS_ERR_SSL_CONN_EOF) ? TLS_FEHLER_KEINE_ANTWORT : TLS_FEHLER_HANDSHAKE;
        mbedtls_ssl_free(&v->ssl); goto fehler;
    }
    if (!pruef) {
        const mbedtls_x509_crt* c = mbedtls_ssl_get_peer_cert(&v->ssl);
        size_t hl = 0;
        if (!c || psa_hash_compute(PSA_ALG_SHA_256, c->raw.p, c->raw.len, fp_aus, 32, &hl) != PSA_SUCCESS || hl != 32) { mbedtls_ssl_free(&v->ssl); goto fehler; }
        if (pin) {
            uint8_t d = 0; for (int i = 0; i < 32; i++) d |= (uint8_t)(pin[i] ^ fp_aus[i]);
            if (d) { mbedtls_ssl_free(&v->ssl); tcp_schliessen(v->tcp, 100); v->in_benutzung = 0; v->klar = 0; v->nb = 0; return -2; }
        }
    }
    v->klar = 0; v->nb = 1;
    return 0;
fehler:
    tcp_schliessen(v->tcp, 100); v->in_benutzung = 0; v->klar = 0; v->nb = 0;
    return -1;
}

/* ─── Server-Seite (Schritt G) ─── */

void tls_horchen(struct netdev* dev, uint16_t port) {
    if (!tls_initialisiert) tls_init();
    tcp_listen(dev, port);
}

void tls_horchen_beenden(void) {
    tcp_horchen_beenden();
}

static tls_handle tls_annehmen_roh(int slot, uint64_t timeout_ticks) {
    struct tls_verbindung* v = &tabelle[slot];

    /* TCP-Handshake zuerst (tcp_annehmen() selbst wartet auf ein im
     * Hintergrund bereits laufendes ETABLIERT, siehe tcp.h) — der
     * TLS-Handshake unten teilt sich dasselbe timeout_ticks-Budget
     * nicht automatisch mit tcp_annehmen(); ein grosszuegiges
     * Gesamtbudget beim Aufrufer vorausgesetzt, genau wie bei
     * tls_verbinden() (TCP- und TLS-Handshake zusammen). */
    v->tcp = tcp_annehmen(timeout_ticks);
    if (v->tcp < 0) return -1;   /* Timeout oder kein Listener aktiv, siehe tcp_annehmen() */

    mbedtls_ssl_init(&v->ssl);
    int ret = mbedtls_ssl_setup(&v->ssl, &tls_konfiguration_server);
    if (ret != 0) {
        serial_debug_print("[tls] mbedtls_ssl_setup (Server) fehlgeschlagen.\n");
        tcp_schliessen(v->tcp, 100);
        mbedtls_ssl_free(&v->ssl);
        return -1;
    }

    mbedtls_ssl_set_bio(&v->ssl, v, bio_send, bio_recv, NULL);

    netzwerk_wegpunkt_setzen("tls: mbedtls_ssl_handshake (Server)");
    ret = mbedtls_ssl_handshake(&v->ssl);
    if (ret != 0) {
        char meldung[96];
        extern int win95os_mbedtls_snprintf(char*, size_t, const char*, ...);
        win95os_mbedtls_snprintf(meldung, sizeof(meldung),
            "[tls] TLS-Server-Handshake fehlgeschlagen: ret=-0x%04X, Zustand=%d\n",
            (unsigned int)(-ret), (int)v->ssl.MBEDTLS_PRIVATE(state));
        serial_debug_print(meldung);

        char klartext[128];
        mbedtls_strerror(ret, klartext, sizeof(klartext));
        serial_debug_print("[tls] ");
        serial_debug_print(klartext);
        serial_debug_print("\n");

        mbedtls_ssl_free(&v->ssl);
        tcp_schliessen(v->tcp, 100);
        return -1;
    }

    v->in_benutzung = 1;
    return slot;
}
/* ─── Eigene Server-Identitaet je Installation (Nov 2026) ───
 * Frueher war ein privater Schluessel samt Zertifikat in den Kernel eingebettet -- in jedem Image derselbe, wer das Image hat, hat
 * den Schluessel. Jetzt: beim ersten tls_annehmen() wird C:\WIN95OS\TLS\SERVER.KEY/SERVER.CRT geladen; fehlen sie, wird ein
 * neuer Schluessel (ECDSA P-256, Zufall aus der PSA-Schicht = RDRAND/RDSEED, siehe mbedtls_anbindung.c) und ein selbstsigniertes
 * Zertifikat erzeugt und dort gespeichert. Ein installiertes System erzeugt ihn also beim ersten Gebrauch genau einmal; ein
 * frisch geschriebenes Image enthaelt keinen. Laesst sich nicht speichern (schreibgeschuetztes Medium), gilt der Schluessel nur
 * bis zum Neustart. SERVER.CRT ist der oeffentliche Teil (kann auf Gegenstellen als vertrauenswuerdig eingetragen werden).
 * Grenze: C:\WIN95OS ist fuer angemeldete Benutzer lesbar; der Schluessel ist nicht zusaetzlich verschluesselt. */
#define TLS_ID_ORDNER "C:\\WIN95OS\\SYSTEM\\TLS"
#define TLS_ID_KEY TLS_ID_ORDNER "\\SERVER.KEY"
#define TLS_ID_CRT TLS_ID_ORDNER "\\SERVER.CRT"
static int tls_id_versucht = 0;
static int tls_id_fehler = 0;      /* letzter Fehlercode beim Erzeugen (nur Protokoll) */
static char g_tls_id_text[96];
const char* tls_server_identitaet_text(void) { return g_tls_id_text[0] ? g_tls_id_text : "noch nicht erzeugt"; }

static unsigned char* datei_lesen_ganz(const char* pfad, size_t max, size_t* len) {
    int fd = vfs_open(pfad);
    if (fd < 0) return 0;
    unsigned char* b = (unsigned char*)kmalloc(max + 1);
    if (!b) { vfs_close(fd); return 0; }
    size_t n = 0;
    for (;;) { int r = vfs_read(fd, b + n, max - n); if (r <= 0) break; n += (size_t)r; if (n >= max) break; }
    vfs_close(fd);
    b[n] = 0; *len = n;
    return b;
}
static int datei_schreiben_ganz(const char* pfad, const unsigned char* d, size_t n) {
    if (vfs_exists(pfad)) vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return -1;
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int r = vfs_write(fd, d, n);
    vfs_close(fd);
    return r == (int)n ? 0 : -1;
}
static void hex8(char* o, const unsigned char* b, int n) { const char* h = "0123456789ABCDEF"; for (int i = 0; i < n; i++) { o[2 * i] = h[b[i] >> 4]; o[2 * i + 1] = h[b[i] & 15]; } o[2 * n] = 0; }

/* Neuen Schluessel und selbstsigniertes Zertifikat erzeugen; PEM in key_pem/crt_pem (je 4096 Byte). 0 = ok */
static int identitaet_erzeugen(unsigned char* key_pem, unsigned char* crt_pem) {
    /* Privaten Schluessel selbst ziehen (32 Zufallsbytes) und in PSA einfuehren: so liegen die Bytes fuer die Datei vor, ohne den
     * Export aus PSA zu brauchen. psa_import_key prueft den Bereich [1, n-1]; liegt der Wert ausserhalb (Wahrscheinlichkeit ~2^-32),
     * wird neu gezogen. */
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    mbedtls_svc_key_id_t id = MBEDTLS_SVC_KEY_ID_INIT;
    unsigned char d[32]; int versuch = 0; psa_status_t st = PSA_ERROR_GENERIC_ERROR;
    for (; versuch < 8 && st != PSA_SUCCESS; versuch++) {
        if (psa_generate_random(d, sizeof d) != PSA_SUCCESS) { tls_id_fehler = 1; return -1; }
        st = psa_import_key(&a, d, sizeof d, &id);
    }
    if (st != PSA_SUCCESS) { tls_id_fehler = (int)st; memset(d, 0, sizeof d); return -1; }
    unsigned char pub[65]; size_t pl = 0;
    st = psa_export_public_key(id, pub, sizeof pub, &pl);
    if (st != PSA_SUCCESS || pl != 65) { tls_id_fehler = (int)st; memset(d, 0, sizeof d); psa_destroy_key(id); return -2; }
    /* SEC1 ECPrivateKey (RFC 5915): SEQUENCE { 1, OCTET STRING d, [0] prime256v1, [1] BIT STRING pub } */
    unsigned char der[121]; int k = 0;
    der[k++] = 0x30; der[k++] = 0x77; der[k++] = 0x02; der[k++] = 0x01; der[k++] = 0x01;
    der[k++] = 0x04; der[k++] = 0x20; memcpy(der + k, d, 32); k += 32;
    { static const unsigned char kurve[12] = { 0xA0, 0x0A, 0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07 }; memcpy(der + k, kurve, 12); k += 12; }
    der[k++] = 0xA1; der[k++] = 0x44; der[k++] = 0x03; der[k++] = 0x42; der[k++] = 0x00; memcpy(der + k, pub, 65); k += 65;
    memset(d, 0, sizeof d);
    size_t olen = 0;
    int ret = mbedtls_pem_write_buffer("-----BEGIN EC PRIVATE KEY-----\n", "-----END EC PRIVATE KEY-----\n", der, (size_t)k, key_pem, 4096, &olen);
    memset(der, 0, sizeof der);
    if (ret != 0) { tls_id_fehler = ret; psa_destroy_key(id); return -3; }
    mbedtls_pk_context pk; mbedtls_pk_init(&pk);
    ret = mbedtls_pk_wrap_psa(&pk, id);               /* zum Signieren des Zertifikats; der PSA-Schluessel lebt bis zum Ende dieser Funktion */
    if (ret != 0) { tls_id_fehler = ret; mbedtls_pk_free(&pk); psa_destroy_key(id); return -6; }

    unsigned char serial[16];
    if (psa_generate_random(serial, sizeof serial) != PSA_SUCCESS) { mbedtls_pk_free(&pk); psa_destroy_key(id); return -4; }
    serial[0] &= 0x7F; serial[0] |= 0x01;             /* positiv, ohne fuehrende Null */
    char name[80]; char kenn[9]; hex8(kenn, serial + 1, 4);
    { const char* p = "CN=Win95OS "; int k = 0; while (*p) name[k++] = *p++; for (int i = 0; kenn[i]; i++) name[k++] = kenn[i];
      p = ",O=Win95OS"; while (*p) name[k++] = *p++; name[k] = 0; }

    mbedtls_x509write_cert crt; mbedtls_x509write_crt_init(&crt);
    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &pk);
    mbedtls_x509write_crt_set_issuer_key(&crt, &pk);
    ret = mbedtls_x509write_crt_set_subject_name(&crt, name);
    if (!ret) ret = mbedtls_x509write_crt_set_issuer_name(&crt, name);
    if (!ret) ret = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof serial);
    if (!ret) ret = mbedtls_x509write_crt_set_validity(&crt, "20250101000000", "20541231235959");
    if (!ret) ret = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
    if (!ret) ret = mbedtls_x509write_crt_set_key_usage(&crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
    if (!ret) ret = mbedtls_x509write_crt_set_subject_key_identifier(&crt);
    if (!ret) ret = mbedtls_x509write_crt_pem(&crt, crt_pem, 4096);
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&pk);
    psa_destroy_key(id);
    if (ret) tls_id_fehler = ret;
    return ret ? -5 : 0;
}

static int identitaet_laden(const unsigned char* key_pem, size_t kl, const unsigned char* crt_pem, size_t cl) {
    mbedtls_x509_crt_free(&tls_eigenes_zertifikat); mbedtls_x509_crt_init(&tls_eigenes_zertifikat);
    mbedtls_pk_free(&tls_eigener_schluessel); mbedtls_pk_init(&tls_eigener_schluessel);
    if (mbedtls_x509_crt_parse(&tls_eigenes_zertifikat, crt_pem, cl + 1) != 0) return -1;
    if (mbedtls_pk_parse_key(&tls_eigener_schluessel, key_pem, kl + 1, NULL, 0) != 0) return -1;
    return 0;
}

int tls_identitaet_neu(unsigned char* key_pem, unsigned char* crt_pem) { return identitaet_erzeugen(key_pem, crt_pem); }

static void server_identitaet_bereitstellen(void) {
    if (tls_id_versucht) return;
    tls_id_versucht = 1;
    size_t kl = 0, cl = 0;
    unsigned char* k = datei_lesen_ganz(TLS_ID_KEY, 8192, &kl);
    unsigned char* c = k ? datei_lesen_ganz(TLS_ID_CRT, 8192, &cl) : 0;
    int ok = 0; const char* herkunft = "";
    if (k && c && identitaet_laden(k, kl, c, cl) == 0) { ok = 1; herkunft = "gespeichert"; }
    if (k) kfree(k);
    if (c) kfree(c);
    if (!ok) {
        unsigned char* kp = (unsigned char*)kmalloc(4096); unsigned char* cp = (unsigned char*)kmalloc(4096);
        if (kp && cp) {
            memset(kp, 0, 4096); memset(cp, 0, 4096);
            int r = identitaet_erzeugen(kp, cp);
            if (r == 0 && identitaet_laden(kp, strlen((char*)kp), cp, strlen((char*)cp)) == 0) {
                ok = 1;
                vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM"); vfs_mkdir(TLS_ID_ORDNER);
                int s1 = datei_schreiben_ganz(TLS_ID_KEY, kp, strlen((char*)kp));
                int s2 = s1 == 0 ? datei_schreiben_ganz(TLS_ID_CRT, cp, strlen((char*)cp)) : -1;
                herkunft = (s1 == 0 && s2 == 0) ? "neu erzeugt und gespeichert" : "neu erzeugt, nicht gespeichert (gilt bis zum Neustart)";
                if (s1 != 0 || s2 != 0) { vfs_delete(TLS_ID_KEY); vfs_delete(TLS_ID_CRT); }
            } else {
                char z[80]; const char* m = "[tls] Server-Schluessel konnte nicht erzeugt werden, Schritt "; int k = 0; while (*m) z[k++] = *m++;
                int rr = r < 0 ? -r : r; z[k++] = (char)('0' + rr % 10); z[k++] = ' '; z[k++] = '-'; z[k++] = '0'; z[k++] = 'x';
                { unsigned v = (unsigned)(tls_id_fehler < 0 ? -tls_id_fehler : tls_id_fehler); const char* h = "0123456789ABCDEF"; for (int sh = 12; sh >= 0; sh -= 4) z[k++] = h[(v >> sh) & 15]; }
                z[k++] = '\n'; z[k] = 0; serial_debug_print(z);
            }
            memset(kp, 0, 4096);                  /* Kopie des privaten Schluessels nicht im Heap liegen lassen */
        }
        if (kp) kfree(kp);
        if (cp) kfree(cp);
    }
    if (!ok) { const char* t = "Fehler: keine Server-Identitaet"; int i = 0; for (; t[i]; i++) g_tls_id_text[i] = t[i]; g_tls_id_text[i] = 0; return; }

    mbedtls_ssl_config_init(&tls_konfiguration_server);
    if (mbedtls_ssl_config_defaults(&tls_konfiguration_server, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) return;
    mbedtls_ssl_conf_authmode(&tls_konfiguration_server, MBEDTLS_SSL_VERIFY_NONE);   /* kein Client-Zertifikat verlangt */
    if (mbedtls_ssl_conf_own_cert(&tls_konfiguration_server, &tls_eigenes_zertifikat, &tls_eigener_schluessel) != 0) return;
    tls_server_bereit = 1;
    {   /* Anzeige: Herkunft + Anfang des SHA-256-Fingerabdrucks des Zertifikats */
        unsigned char fp[32]; size_t fl = 0;
        int p = 0; const char* t = herkunft; while (*t && p < 60) g_tls_id_text[p++] = *t++;
        if (psa_hash_compute(PSA_ALG_SHA_256, tls_eigenes_zertifikat.raw.p, tls_eigenes_zertifikat.raw.len, fp, sizeof fp, &fl) == PSA_SUCCESS) {
            const char* m = ", SHA-256 "; while (*m) g_tls_id_text[p++] = *m++;
            hex8(g_tls_id_text + p, fp, 8); p += 16; g_tls_id_text[p++] = '.'; g_tls_id_text[p++] = '.'; g_tls_id_text[p++] = '.';
        }
        g_tls_id_text[p] = 0;
    }
    serial_debug_print("[tls] Server-Identitaet: "); serial_debug_print(g_tls_id_text); serial_debug_print("\n");
}

/* Vollstaendiger SHA-256-Fingerabdruck des eigenen Zertifikats (fuer Anzeigen wie Dateifreigabe > Details).
 * Erzeugt die Identitaet bei Bedarf. 0 = ok. Gleiche Berechnung wie tls_verbinden_pin() auf der Gegenseite. */
int tls_server_fingerabdruck(uint8_t fp[32]) {
    if (!tls_initialisiert) tls_init();
    server_identitaet_bereitstellen();
    if (!tls_server_bereit) return -1;
    size_t fl = 0;
    return psa_hash_compute(PSA_ALG_SHA_256, tls_eigenes_zertifikat.raw.p, tls_eigenes_zertifikat.raw.len, fp, 32, &fl) == PSA_SUCCESS && fl == 32 ? 0 : -1;
}

/* Fingerabdruck als "AB:CD:..." (32 Byte -> 95 Zeichen + 0); gruppen = Anzahl Bytes (z. B. 32 oder 8) */
void tls_fingerabdruck_text(const uint8_t fp[32], int bytes, char* aus) {
    static const char hx[] = "0123456789ABCDEF";
    int p = 0;
    for (int i = 0; i < bytes && i < 32; i++) {
        if (i) aus[p++] = ':';
        aus[p++] = hx[fp[i] >> 4]; aus[p++] = hx[fp[i] & 15];
    }
    aus[p] = 0;
}

tls_handle tls_annehmen(uint64_t timeout_ticks) {
    if (!tls_initialisiert) tls_init();
    server_identitaet_bereitstellen();
    if (!tls_server_bereit) {
        static int gemeldet = 0;
        if (!gemeldet) { gemeldet = 1; serial_debug_print("[tls] tls_annehmen() ohne Server-Identitaet aufgerufen.\n"); }
        return -1;
    }
    int slot = slot_vormerken();
    if (slot < 0) {
        serial_debug_print("[tls] Keine freie Verbindung mehr (TLS_MAX_VERBINDUNGEN erreicht).\n");
        return -1;
    }
    tls_handle r = tls_annehmen_roh(slot, timeout_ticks);
    tabelle[slot].reserviert = 0;
    return r;
}

int tls_senden(tls_handle h, const void* daten, uint16_t len, uint64_t timeout_ticks) {
    (void)timeout_ticks;   /* Einzel-Sendevorgaenge sind ueber bio_send begrenzt, siehe dort */
    if (h < 0 || h >= TLS_MAX_VERBINDUNGEN || !tabelle[h].in_benutzung) return -1;
    struct tls_verbindung* v = &tabelle[h];

    if (v->klar) {
        size_t g = 0;
        while (g < len) { int n = tcp_senden(v->tcp, (const uint8_t*)daten + g, (uint16_t)(len - g), 500); if (n <= 0) return g > 0 ? (int)g : -1; g += (size_t)n; }
        return (int)g;
    }
    size_t gesamt = 0;
    while (gesamt < len) {
        int n = mbedtls_ssl_write(&v->ssl, (const unsigned char*)daten + gesamt, len - gesamt);
        if (n < 0) {
            if (n == MBEDTLS_ERR_SSL_WANT_WRITE || n == MBEDTLS_ERR_SSL_WANT_READ) continue;
            return gesamt > 0 ? (int)gesamt : -1;
        }
        gesamt += (size_t)n;
    }
    return (int)gesamt;
}

int tls_lesen(tls_handle h, void* puffer, uint16_t max_len) {
    if (h < 0 || h >= TLS_MAX_VERBINDUNGEN || !tabelle[h].in_benutzung) return -1;
    struct tls_verbindung* v = &tabelle[h];

    if (v->klar) {
        netdev_poll_alle();
        int r = tcp_lesen(v->tcp, puffer, max_len);
        return r;   /* >0 Bytes, 0 nichts, -2 Ende, -1 Fehler (wie tcp_lesen) */
    }
    int n = mbedtls_ssl_read(&v->ssl, (unsigned char*)puffer, max_len);
    if (n > 0) return n;
    if (n == 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return -2;
    if (n == MBEDTLS_ERR_SSL_TIMEOUT || n == MBEDTLS_ERR_SSL_WANT_READ) return 0;   /* nichts da, wie tcp_lesen()s "0" */
    return -1;
}

int tls_ist_offen(tls_handle h) {
    if (h < 0 || h >= TLS_MAX_VERBINDUNGEN || !tabelle[h].in_benutzung) return 0;
    return tcp_ist_offen(tabelle[h].tcp);
}

void tls_schliessen(tls_handle h, uint64_t timeout_ticks) {
    if (h < 0 || h >= TLS_MAX_VERBINDUNGEN || !tabelle[h].in_benutzung) return;
    struct tls_verbindung* v = &tabelle[h];

    if (v->klar) {
        tcp_schliessen(v->tcp, timeout_ticks);
        v->in_benutzung = 0; v->nb = 0; v->klar = 0;
        return;
    }
    /* close_notify best-effort -- ein Fehlschlag hier (z.B. Leitung
     * schon weg) soll den Abbau nicht verhindern. */
    mbedtls_ssl_close_notify(&v->ssl);
    mbedtls_ssl_free(&v->ssl);
    tcp_schliessen(v->tcp, timeout_ticks);

    v->in_benutzung = 0;
    v->nb = 0;
}
