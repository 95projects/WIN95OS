/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "netbench.h"
#include "timer.h"
#include "tcp.h"
#include "netdev.h"
#include "ip.h"
#include "string.h"
#include "psa/crypto.h"
#include "tls.h"

static void zahl_an(char* z, uint32_t v) { int n = (int)strlen(z); char t[12]; int k = 0; if (!v) t[k++] = '0'; while (v) { t[k++] = (char)('0' + v % 10); v /= 10; } while (k) z[n++] = t[--k]; z[n] = 0; }
static void text_an2(char* z, const char* s) { int n = (int)strlen(z); for (int i = 0; s[i] && n < 118; i++) z[n++] = s[i]; z[n] = 0; }

#define BLOCK 16384u
static uint8_t g_ein[BLOCK], g_aus[BLOCK + 64];

/* Fuehrt f() aus, bis mindestens 100 Ticks (1 s) vergangen sind; liefert KB/s ueber die verarbeiteten Bytes. */
static uint32_t messen(int (*f)(void), uint32_t bytes_je_aufruf) {
    uint64_t t0 = timer_get_ticks(), n = 0;
    while (timer_get_ticks() - t0 < 100) { if (!f()) return 0; n++; }
    uint64_t dt = timer_get_ticks() - t0; if (!dt) dt = 1;
    return (uint32_t)(n * bytes_je_aufruf * 100ull / dt / 1024ull);
}

static int g_ok_init = 0;
static mbedtls_svc_key_id_t g_k;
static psa_algorithm_t g_alg;
static uint8_t g_nonce[12] = {1};

static int f_sha(void) { size_t l; return psa_hash_compute(PSA_ALG_SHA_256, g_ein, BLOCK, g_aus, 32, &l) == PSA_SUCCESS; }
static int f_aead(void) { size_t l; g_nonce[0]++; return psa_aead_encrypt(g_k, g_alg, g_nonce, 12, g_ein, 13, g_ein, BLOCK, g_aus, sizeof(g_aus), &l) == PSA_SUCCESS; }

static void aead_test(const char* name, psa_key_type_t typ, size_t bits, psa_algorithm_t alg, void (*aus)(const char*)) {
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, typ); psa_set_key_bits(&a, bits); psa_set_key_usage_flags(&a, PSA_KEY_USAGE_ENCRYPT); psa_set_key_algorithm(&a, alg);
    uint8_t key[32]; for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 7 + 1);
    char z[120]; z[0] = 0; text_an2(z, name); text_an2(z, ": ");
    if (psa_import_key(&a, key, bits / 8, &g_k) != PSA_SUCCESS) { text_an2(z, "Schluessel nicht moeglich"); aus(z); return; }
    g_alg = alg;
    uint32_t kbs = messen(f_aead, BLOCK);
    zahl_an(z, kbs / 1024); text_an2(z, ","); zahl_an(z, (kbs % 1024) * 10 / 1024); text_an2(z, " MB/s");
    aus(z);
    psa_destroy_key(g_k);
}

void netbench_ausfuehren(const char* arg, void (*aus)(const char*)) {
    char z[120];
    if (!g_ok_init) { if (psa_crypto_init() != PSA_SUCCESS) { aus("Kryptobibliothek nicht verfuegbar."); return; } g_ok_init = 1; }
    for (uint32_t i = 0; i < BLOCK; i++) g_ein[i] = (uint8_t)(i * 31);

    aus("Kryptoleistung (je 1 s, 16-KB-Bloecke wie TLS-Datensaetze):");
    z[0] = 0; text_an2(z, "  SHA-256: "); { uint32_t k = messen(f_sha, BLOCK); zahl_an(z, k / 1024); text_an2(z, ","); zahl_an(z, (k % 1024) * 10 / 1024); text_an2(z, " MB/s"); } aus(z);
    aead_test("  AES-128-GCM", PSA_KEY_TYPE_AES, 128, PSA_ALG_GCM, aus);
    aead_test("  ChaCha20-Poly1305", PSA_KEY_TYPE_CHACHA20, 256, PSA_ALG_CHACHA20_POLY1305, aus);

    {   /* ECDH P-256: Dauer je Schluesselvereinbarung (Teil jedes TLS-Handshakes) */
        psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT; mbedtls_svc_key_id_t k;
        psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1)); psa_set_key_bits(&a, 256);
        psa_set_key_usage_flags(&a, PSA_KEY_USAGE_DERIVE); psa_set_key_algorithm(&a, PSA_ALG_ECDH);
        z[0] = 0; text_an2(z, "  ECDH P-256: ");
        uint8_t pub[65]; size_t pl = 0, ol = 0;
        if (psa_generate_key(&a, &k) != PSA_SUCCESS || psa_export_public_key(k, pub, sizeof(pub), &pl) != PSA_SUCCESS) text_an2(z, "nicht moeglich");
        else {
            uint64_t t0 = timer_get_ticks(); int n = 0;
            while (timer_get_ticks() - t0 < 100 && n < 200) { if (psa_raw_key_agreement(PSA_ALG_ECDH, k, pub, pl, g_aus, 64, &ol) != PSA_SUCCESS) break; n++; }
            uint64_t dt = timer_get_ticks() - t0;
            if (n) { uint32_t us10 = (uint32_t)(dt * 10000ull / (uint64_t)n); zahl_an(z, us10 / 1000); text_an2(z, ","); zahl_an(z, (us10 % 1000) / 100); text_an2(z, " ms je Vereinbarung"); }
            else text_an2(z, "Fehler");
            psa_destroy_key(k);
        }
        aus(z);
    }

    if (!arg || !arg[0]) { aus("TCP-Durchsatz: netbench <ip> <port> [pfad]  (HTTP-GET, 6 s lang gelesen)"); aus("Hochladen:    netbench hoch <ip> <port> <KB>  (HTTP-POST)"); return; }

    /* HTTPS: netbench tls <ip> <port> <pfad> -- Zertifikat wird NICHT geprueft (nur gemessen, wie bei Konferenz-Verbindungen),
       nur fuer Messungen gegen einen eigenen Testserver. Liest bis Verbindungsende, SHA-256 ueber den Inhalt nach dem HTTP-Kopf. */
    if (arg[0] == 't' && arg[1] == 'l' && arg[2] == 's' && arg[3] == ' ') {
        char q[100]; int k = 0; const char* a2 = arg + 4; while (a2[k] && k < 99) { q[k] = a2[k]; k++; } q[k] = 0;
        char* port_s = 0; char* tpfad = "/";
        for (char* c = q; *c; c++) if (*c == ' ') { *c = 0; if (!port_s) port_s = c + 1; else { tpfad = c + 1; break; } }
        uint8_t tip[4];
        if (!port_s || !ip_aus_string(q, tip)) { aus("Syntax: netbench tls <ip> <port> [pfad]"); return; }
        uint32_t tpt = 0; for (int j = 0; port_s[j] >= '0' && port_s[j] <= '9'; j++) tpt = tpt * 10 + (uint32_t)(port_s[j] - '0');
        struct netdev* tdev = netdev_default();
        if (!tdev) { aus("Keine Netzwerkkarte gefunden."); return; }
        uint8_t fp[32];
        uint64_t tt0 = timer_get_ticks();
        tls_handle th = tls_verbinden_pin(tdev, tip, (uint16_t)tpt, 500, 0, fp);
        if (th < 0) { aus("TLS-Verbindung fehlgeschlagen."); return; }
        uint64_t thand = timer_get_ticks() - tt0;
        char req[160]; req[0] = 0; text_an2(req, "GET "); text_an2(req, tpfad); text_an2(req, " HTTP/1.0\r\nHost: netbench\r\n\r\n");
        tls_senden(th, req, (uint16_t)strlen(req), 300);
        psa_hash_operation_t op = PSA_HASH_OPERATION_INIT; psa_hash_setup(&op, PSA_ALG_SHA_256);
        static uint8_t tpuf[8192]; uint64_t koerper = 0, ges = 0; int kopf = 1; uint32_t kz = 0; /* "\r\n\r\n"-Suche */
        uint64_t t1 = timer_get_ticks(), last = t1;
        while (timer_get_ticks() - t1 < 3000) {
            netdev_poll_alle();
            int n = tls_lesen(th, tpuf, sizeof tpuf);
            if (n > 0) {
                ges += (uint64_t)n; last = timer_get_ticks();
                int ab = 0;
                if (kopf) { for (; ab < n; ab++) { kz = (kz << 8) | tpuf[ab]; if (kz == 0x0D0A0D0Au) { ab++; kopf = 0; break; } } }
                if (!kopf && ab < n) { psa_hash_update(&op, tpuf + ab, (size_t)(n - ab)); koerper += (uint64_t)(n - ab); }
            } else if (n < 0) break;
            else if (timer_get_ticks() - last > 1000) break;
        }
        uint64_t tdt = last - t1; if (!tdt) tdt = 1;
        uint8_t hsum[32]; size_t hl = 0; psa_hash_finish(&op, hsum, sizeof hsum, &hl);
        tls_schliessen(th, 50);
        z[0] = 0; text_an2(z, "HTTPS: "); zahl_an(z, (uint32_t)(koerper / 1024)); text_an2(z, " KB in "); zahl_an(z, (uint32_t)(tdt * 10)); text_an2(z, " ms = ");
        zahl_an(z, (uint32_t)(ges * 100ull / 1024ull / tdt)); text_an2(z, " KB/s, Handshake "); zahl_an(z, (uint32_t)(thand * 10)); text_an2(z, " ms");
        aus(z);
        static const char hx[] = "0123456789abcdef";
        z[0] = 0; text_an2(z, "     SHA-256 Inhalt: "); { int n = (int)strlen(z); for (int b = 0; b < 8; b++) { z[n++] = hx[hsum[b] >> 4]; z[n++] = hx[hsum[b] & 15]; } z[n] = 0; }
        aus(z);
        return;
    }

    /* Hochladen: POST mit <KB> Kilobyte an den Server, Zeit bis alles bestaetigt ist */
    if (arg[0] == 'h' && arg[1] == 'o' && arg[2] == 'c' && arg[3] == 'h' && arg[4] == ' ') {
        char q[100]; int k = 0; const char* a2 = arg + 5; while (a2[k] && k < 99) { q[k] = a2[k]; k++; } q[k] = 0;
        char* port_s = 0; char* kb_s = 0;
        for (char* c = q; *c; c++) if (*c == ' ') { *c = 0; if (!port_s) port_s = c + 1; else { kb_s = c + 1; break; } }
        uint8_t hip[4];
        if (!port_s || !kb_s || !ip_aus_string(q, hip)) { aus("Syntax: netbench hoch <ip> <port> <KB>"); return; }
        uint32_t hpt = 0, kb = 0;
        for (int j = 0; port_s[j] >= '0' && port_s[j] <= '9'; j++) hpt = hpt * 10 + (uint32_t)(port_s[j] - '0');
        for (int j = 0; kb_s[j] >= '0' && kb_s[j] <= '9'; j++) kb = kb * 10 + (uint32_t)(kb_s[j] - '0');
        if (!kb || kb > 1048576) kb = 4096;
        struct netdev* hdev = netdev_default();
        if (!hdev) { aus("Keine Netzwerkkarte gefunden."); return; }
        tcp_handle hh = tcp_verbinden(hdev, hip, (uint16_t)hpt, 300);
        if (hh < 0) { aus("Verbindungsaufbau fehlgeschlagen."); return; }
        char kopf[160]; kopf[0] = 0; text_an2(kopf, "POST /hoch HTTP/1.0\r\nHost: netbench\r\nContent-Length: ");
        zahl_an(kopf, kb * 1024u); text_an2(kopf, "\r\n\r\n");
        for (uint32_t b = 0; b < BLOCK; b++) g_ein[b] = (uint8_t)(b * 13 + 7);
        uint64_t ht0 = timer_get_ticks();
        uint64_t gesendet = 0, ziel = (uint64_t)kb * 1024u;
        if (tcp_senden(hh, kopf, (uint16_t)strlen(kopf), 300) > 0) {
            while (gesendet < ziel) {
                uint32_t n = (uint32_t)(ziel - gesendet); if (n > BLOCK) n = BLOCK;
                int r = tcp_senden(hh, g_ein, (uint16_t)n, 500);
                if (r <= 0) break;
                gesendet += (uint64_t)r;
                if ((uint32_t)r < n) break;
            }
        }
        uint64_t hdt = timer_get_ticks() - ht0; if (!hdt) hdt = 1;
        tcp_schliessen(hh, 50);
        z[0] = 0; text_an2(z, "Hochladen: "); zahl_an(z, (uint32_t)(gesendet / 1024)); text_an2(z, " KB in "); zahl_an(z, (uint32_t)(hdt * 10)); text_an2(z, " ms = ");
        zahl_an(z, (uint32_t)(gesendet * 100ull / 1024ull / hdt)); text_an2(z, " KB/s");
        aus(z);
        return;
    }

    char p[100]; int i = 0; while (arg[i] && i < 99) { p[i] = arg[i]; i++; } p[i] = 0;
    char* port = 0; char* pfad = "/";
    for (char* c = p; *c; c++) if (*c == ' ') { *c = 0; if (!port) port = c + 1; else { pfad = c + 1; break; } }
    uint8_t ip[4];
    if (!port || !ip_aus_string(p, ip)) { aus("Syntax: netbench <ip> <port> [pfad]"); return; }
    uint32_t pt = 0; for (int j = 0; port[j] >= '0' && port[j] <= '9'; j++) pt = pt * 10 + (uint32_t)(port[j] - '0');
    struct netdev* dev = netdev_default();
    if (!dev) { aus("Keine Netzwerkkarte gefunden."); return; }
    memset(&g_tcp_stat, 0, sizeof g_tcp_stat);
    tcp_handle h = tcp_verbinden(dev, ip, (uint16_t)pt, 300);
    if (h < 0) { aus("Verbindungsaufbau fehlgeschlagen."); return; }
    char req[160]; req[0] = 0; text_an2(req, "GET "); text_an2(req, pfad); text_an2(req, " HTTP/1.0\r\nHost: netbench\r\n\r\n");
    uint64_t t0 = timer_get_ticks();
    tcp_senden(h, req, (uint16_t)strlen(req), 300);
    uint64_t erstes = 0, letztes = 0, gesamt = 0; static uint8_t puf[4096];
    uint32_t pause_max = 0, pause = 0; uint64_t last = t0;
    while (timer_get_ticks() - t0 < 600) {
        netdev_poll_alle();
        int n = tcp_lesen(h, puf, sizeof(puf));
        uint64_t jetzt = timer_get_ticks();
        if (n > 0) { if (!erstes) erstes = jetzt - t0; gesamt += (uint64_t)n; letztes = jetzt - t0; pause = (uint32_t)(jetzt - last); if (pause > pause_max) pause_max = pause; last = jetzt; }
        else if (n < 0 || !tcp_ist_offen(h)) { if (!gesamt || jetzt - last > 5) break; }
    }
    tcp_schliessen(h, 50);
    z[0] = 0; text_an2(z, "TCP: "); zahl_an(z, (uint32_t)(gesamt / 1024)); text_an2(z, " KB in "); zahl_an(z, (uint32_t)(letztes * 10)); text_an2(z, " ms");
    if (letztes) { text_an2(z, " = "); zahl_an(z, (uint32_t)(gesamt * 100ull / 1024ull / letztes)); text_an2(z, " KB/s"); }
    aus(z);
    z[0] = 0; text_an2(z, "     erstes Byte nach "); zahl_an(z, (uint32_t)(erstes * 10)); text_an2(z, " ms, laengste Pause zwischen Daten "); zahl_an(z, pause_max * 10); text_an2(z, " ms");
    aus(z);
    z[0] = 0; text_an2(z, "     Puffer "); zahl_an(z, g_tcp_stat.rcap / 1024); text_an2(z, " KB, Skalierung ");
    if (g_tcp_stat.ws_aktiv) { zahl_an(z, g_tcp_stat.ws_eigen); text_an2(z, "/"); zahl_an(z, g_tcp_stat.ws_peer); } else text_an2(z, "aus");
    text_an2(z, ", MSS "); zahl_an(z, g_tcp_stat.mss);
    aus(z);
    z[0] = 0; text_an2(z, "     Segmente: Folge "); zahl_an(z, g_tcp_stat.rx_folge); text_an2(z, " Luecke "); zahl_an(z, g_tcp_stat.rx_luecke);
    text_an2(z, " doppelt "); zahl_an(z, g_tcp_stat.rx_doppelt); text_an2(z, " voll "); zahl_an(z, g_tcp_stat.rx_kein_platz);
    aus(z);
}
