/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdint.h>
#include <string.h>
#include "webrtc.h"
#include "udp.h"
#include "dns.h"
#include "ip.h"
#include "netdev.h"
#include "timer.h"
#include "heap.h"
#include "serial.h"
#include "quic_tls.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/pk.h"
#include "mbedtls/error.h"
#include "psa/crypto.h"

int tls_identitaet_neu(unsigned char* key_pem, unsigned char* crt_pem);   /* tls.c */

#define SLOTS 4
#define UQ_N 24
#define DQ_N 16
#define PKT 1500

struct upaket { uint8_t ip[4]; uint16_t port; uint16_t n; uint8_t d[PKT]; };
struct usock { int belegt; uint16_t port; struct upaket* q; uint32_t qs, qk; };
static struct usock S[SLOTS];

static void u_rx(int i, const uint8_t ip[4], uint16_t port, const uint8_t* d, uint16_t n) {
    struct usock* s = &S[i]; if (!s->belegt || !s->q || n > PKT) return;
    if (s->qk - s->qs >= UQ_N) return;
    struct upaket* p = &s->q[s->qk % UQ_N]; memcpy(p->ip, ip, 4); p->port = port; p->n = n; memcpy(p->d, d, n); s->qk++;
}
#define UH(i) static void uh##i(const uint8_t ip[4], uint16_t port, const uint8_t* d, uint16_t n) { u_rx(i, ip, port, d, n); }
UH(0) UH(1) UH(2) UH(3)
static udp_handler_fn const UHT[SLOTS] = { uh0, uh1, uh2, uh3 };

/* ───────── DTLS ───────── */
struct dt {
    int belegt, rolle, fertig, fehler;
    mbedtls_ssl_context ssl; mbedtls_ssl_config conf; mbedtls_x509_crt crt; mbedtls_pk_context pk;
    uint8_t (*in)[PKT]; uint16_t* in_n; uint32_t is, ik;
    uint8_t (*out)[PKT]; uint16_t* out_n; uint32_t os, ok;
    uint64_t t_start; uint32_t t_int, t_fin;
    uint8_t fp[32];
};
static struct dt* T[SLOTS];

static uint64_t ms(void) { return timer_get_ticks() * 10; }
static void t_set(void* c, uint32_t i, uint32_t f) { struct dt* d = c; d->t_int = i; d->t_fin = f; d->t_start = ms(); }
static int t_get(void* c) { struct dt* d = c; if (!d->t_fin) return -1; uint64_t e = ms() - d->t_start; if (e >= d->t_fin) return 2; if (e >= d->t_int) return 1; return 0; }
static int b_send(void* c, const unsigned char* b, size_t n) {
    struct dt* d = c; if (n > PKT) return MBEDTLS_ERR_SSL_BAD_INPUT_DATA;
    if (d->ok - d->os >= DQ_N) return (int)n;   /* voll: wie verlorenes Paket */
    uint32_t k = d->ok % DQ_N; memcpy(d->out[k], b, n); d->out_n[k] = (uint16_t)n; d->ok++; return (int)n;
}
static int b_recv(void* c, unsigned char* b, size_t n) {
    struct dt* d = c; if (d->ik == d->is) return MBEDTLS_ERR_SSL_WANT_READ;
    uint32_t k = d->is % DQ_N; size_t l = d->in_n[k]; if (l > n) l = n; memcpy(b, d->in[k], l); d->is++; return (int)l;
}

static void dt_frei(int i) {
    struct dt* d = T[i]; if (!d) return;
    if (d->belegt) { mbedtls_ssl_free(&d->ssl); mbedtls_ssl_config_free(&d->conf); mbedtls_x509_crt_free(&d->crt); mbedtls_pk_free(&d->pk); }
    if (d->in) kfree(d->in); if (d->in_n) kfree(d->in_n); if (d->out) kfree(d->out); if (d->out_n) kfree(d->out_n);
    kfree(d); T[i] = 0;
}

static int dt_neu(int i, uint8_t* fp_out) {
    if (T[i]) dt_frei(i);
    struct dt* d = (struct dt*)kmalloc(sizeof *d); if (!d) return -1; memset(d, 0, sizeof *d); T[i] = d;
    d->in = kmalloc(DQ_N * PKT); d->in_n = kmalloc(DQ_N * 2); d->out = kmalloc(DQ_N * PKT); d->out_n = kmalloc(DQ_N * 2);
    unsigned char* kp = kmalloc(4096); unsigned char* cp = kmalloc(4096);
    if (!d->in || !d->in_n || !d->out || !d->out_n || !kp || !cp) { if (kp) kfree(kp); if (cp) kfree(cp); dt_frei(i); return -1; }
    memset(kp, 0, 4096); memset(cp, 0, 4096);
    d->rolle = -1;
    mbedtls_ssl_init(&d->ssl); mbedtls_ssl_config_init(&d->conf); mbedtls_x509_crt_init(&d->crt); mbedtls_pk_init(&d->pk); d->belegt = 1;
    int r = tls_identitaet_neu(kp, cp);
    if (r == 0) r = mbedtls_x509_crt_parse(&d->crt, cp, strlen((char*)cp) + 1);
    if (r == 0) r = mbedtls_pk_parse_key(&d->pk, kp, strlen((char*)kp) + 1, NULL, 0);
    memset(kp, 0, 4096); kfree(kp); kfree(cp);
    if (r != 0) { dt_frei(i); return -2; }
    size_t fl = 0; if (psa_hash_compute(PSA_ALG_SHA_256, d->crt.raw.p, d->crt.raw.len, d->fp, 32, &fl) != PSA_SUCCESS) { dt_frei(i); return -3; }
    memcpy(fp_out, d->fp, 32);
    return 32;
}


static int dt_start(int i, int rolle) {
    struct dt* d = T[i]; if (!d || d->rolle >= 0) return d ? 0 : -1;
    d->rolle = rolle;
    if (mbedtls_ssl_config_defaults(&d->conf, rolle ? MBEDTLS_SSL_IS_SERVER : MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_DATAGRAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) { d->fehler = 1; return -4; }
    mbedtls_ssl_conf_authmode(&d->conf, rolle ? MBEDTLS_SSL_VERIFY_OPTIONAL : MBEDTLS_SSL_VERIFY_NONE);   /* Pruefung per Fingerabdruck im JS */
    if (mbedtls_ssl_conf_own_cert(&d->conf, &d->crt, &d->pk) != 0) { d->fehler = 1; return -5; }
    { static const mbedtls_ssl_srtp_profile prof[] = { MBEDTLS_TLS_SRTP_AES128_CM_HMAC_SHA1_80, MBEDTLS_TLS_SRTP_UNSET }; mbedtls_ssl_conf_dtls_srtp_protection_profiles(&d->conf, prof); }
    mbedtls_ssl_conf_handshake_timeout(&d->conf, 1000, 8000);
    if (mbedtls_ssl_setup(&d->ssl, &d->conf) != 0) { d->fehler = 1; return -6; }
    mbedtls_ssl_set_bio(&d->ssl, d, b_send, b_recv, NULL);
    mbedtls_ssl_set_timer_cb(&d->ssl, d, t_set, t_get);
    mbedtls_ssl_set_mtu(&d->ssl, 1200);
    return 0;
}

static int dt_schritt(struct dt* d) {
    if (d->rolle < 0) return 0;
    if (d->fehler) return -1;
    if (!d->fertig) {
        int r = mbedtls_ssl_handshake(&d->ssl);
        if (r == 0) { mbedtls_dtls_srtp_info si; mbedtls_ssl_get_dtls_srtp_negotiation_result(&d->ssl, &si); serial_debug_print(si.MBEDTLS_PRIVATE(chosen_dtls_srtp_profile) ? "[webrtc] SRTP-Profil ausgehandelt\n" : "[webrtc] kein SRTP-Profil\n"); d->fertig = 1; return 1; }
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS) return 0;
        d->fehler = r; serial_debug_print("[webrtc] DTLS-Handshake gescheitert\n"); return -1;
    }
    return 1;
}

int wrtc_aufruf(int op, int a, int b, const uint8_t* in, uint32_t in_len, uint8_t* out, uint32_t out_max) {
    if (a < 0 || a >= SLOTS) { if (op != WRT_LOKALE_IP && op != WRT_UDP_OEFFNEN && op != WRT_DNS) return -1; }
    switch (op) {
    case WRT_LOKALE_IP: {
        const struct ip_konfig* k = ip_konfig_get(); if (!k || !k->konfiguriert || out_max < 16) return 0;
        ip_zu_string(k->ip, (char*)out); return (int)strlen((char*)out);
    }
    case WRT_UDP_OEFFNEN: {
        for (int i = 0; i < SLOTS; i++) if (!S[i].belegt) {
            struct usock* s = &S[i]; s->q = kmalloc(UQ_N * sizeof(struct upaket)); if (!s->q) return -1;
            for (int t = 0; t < 40; t++) {
                uint8_t r[2]; qk_zufall(r, 2); uint16_t p = (uint16_t)(30000 + (((uint16_t)r[0] << 8 | r[1]) % 10000));
                if (udp_port_registrieren(p, UHT[i])) { s->belegt = 1; s->port = p; s->qs = s->qk = 0; if (out_max >= 2) { out[0] = (uint8_t)(p >> 8); out[1] = (uint8_t)p; } return i; }
            }
            kfree(s->q); s->q = 0; return -1;
        }
        return -1;
    }
    case WRT_UDP_SENDEN: {
        if (!S[a].belegt || in_len < 5 || in_len > 4 + PKT) return -1;
        struct netdev* dev = netdev_default(); if (!dev) return -1;
        return udp_senden(dev, in, (uint16_t)b, S[a].port, in + 4, (uint16_t)(in_len - 4)) ? 1 : 0;
    }
    case WRT_UDP_EMPFANGEN: {
        struct usock* s = &S[a]; if (!s->belegt || s->qk == s->qs) return 0;
        struct upaket* p = &s->q[s->qs % UQ_N]; if (out_max < (uint32_t)p->n + 6) return -1;
        memcpy(out, p->ip, 4); out[4] = (uint8_t)(p->port >> 8); out[5] = (uint8_t)p->port; memcpy(out + 6, p->d, p->n); s->qs++; return p->n + 6;
    }
    case WRT_UDP_SCHLIESSEN: {
        struct usock* s = &S[a]; if (!s->belegt) return 0; udp_port_freigeben(s->port); kfree(s->q); s->q = 0; s->belegt = 0; return 0;
    }
    case WRT_DNS: {
        char h[128]; if (in_len == 0 || in_len >= sizeof h || out_max < 4) return 0; memcpy(h, in, in_len); h[in_len] = 0;
        struct netdev* dev = netdev_default(); if (!dev) return 0;
        return dns_aufloesen(dev, h, out) ? 4 : 0;
    }
    case WRT_DTLS_NEU: { if (out_max < 32) return -1; return dt_neu(a, out); }
    case WRT_DTLS_START: return dt_start(a, b);
    case WRT_DTLS_EIN: {
        struct dt* d = T[a]; if (!d || in_len > PKT || in_len == 0) return -1;
        if (d->ik - d->is >= DQ_N) return 0; uint32_t k = d->ik % DQ_N; memcpy(d->in[k], in, in_len); d->in_n[k] = (uint16_t)in_len; d->ik++; return 1;
    }
    case WRT_DTLS_SCHRITT: { struct dt* d = T[a]; if (!d) return -1; return dt_schritt(d); }
    case WRT_DTLS_AUS: {
        struct dt* d = T[a]; if (!d || d->ok == d->os) return 0;
        uint32_t k = d->os % DQ_N; uint16_t n = d->out_n[k]; if (n > out_max) return -1; memcpy(out, d->out[k], n); d->os++; return n;
    }
    case WRT_DTLS_SCHREIBEN: {
        struct dt* d = T[a]; if (!d || !d->fertig) return -1;
        size_t off = 0; while (off < in_len) {
            int r = mbedtls_ssl_write(&d->ssl, in + off, in_len - off);
            if (r > 0) { off += (size_t)r; continue; }
            if (r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_WANT_READ) continue;
            d->fehler = r; return -1;
        }
        return 1;
    }
    case WRT_DTLS_LESEN: {
        struct dt* d = T[a]; if (!d || !d->fertig) return 0;
        int r = mbedtls_ssl_read(&d->ssl, out, out_max);
        if (r > 0) return r;
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS || r == 0) return 0;
        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) { d->fehler = r; return -1; }
        return 0;   /* z. B. ungueltiger Datensatz: DTLS verwirft ihn */
    }
    case WRT_DTLS_PEER: {
        struct dt* d = T[a]; if (!d || out_max < 32) return 0;
        const mbedtls_x509_crt* c = mbedtls_ssl_get_peer_cert(&d->ssl); if (!c) return 0;
        size_t fl = 0; if (psa_hash_compute(PSA_ALG_SHA_256, c->raw.p, c->raw.len, out, 32, &fl) != PSA_SUCCESS) return 0;
        return 32;
    }
    case WRT_DTLS_ENDE: { struct dt* d = T[a]; if (d && d->fertig && !d->fehler) { mbedtls_ssl_close_notify(&d->ssl); } return 0; }
    default: return -1;
    }
}
