/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "quic_tls.h"
#include "tls.h"
#include "heap.h"
#include "string.h"
#include "serial.h"
#include "psa/crypto.h"
#include "mbedtls/pk.h"
#include "mbedtls/md.h"
#include "mbedtls/private/sha512.h"

#define HB_CAP 40000u

/* ───────── HKDF (RFC 5869) / TLS 1.3 Schluesselplan (RFC 8446 Abschnitt 7.1) ───────── */
static void hmac256(const uint8_t* key, uint32_t kl, const uint8_t* d1, uint32_t n1, const uint8_t* d2, uint32_t n2, uint8_t out[32]) {
    uint8_t k0[64], ip[64], op[64], inner[32];
    memset(k0, 0, 64);
    if (kl > 64) mbedtls_sha256(key, kl, k0, 0); else if (kl) memcpy(k0, key, kl);
    for (int i = 0; i < 64; i++) { ip[i] = k0[i] ^ 0x36; op[i] = k0[i] ^ 0x5c; }
    mbedtls_sha256_context c; mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0); mbedtls_sha256_update(&c, ip, 64);
    if (n1) mbedtls_sha256_update(&c, d1, n1);
    if (n2) mbedtls_sha256_update(&c, d2, n2);
    mbedtls_sha256_finish(&c, inner);
    mbedtls_sha256_starts(&c, 0); mbedtls_sha256_update(&c, op, 64); mbedtls_sha256_update(&c, inner, 32);
    mbedtls_sha256_finish(&c, out);
    mbedtls_sha256_free(&c);
}
static void hkdf_extract(const uint8_t* salt, uint32_t sl, const uint8_t* ikm, uint32_t il, uint8_t out[32]) { hmac256(salt, sl, ikm, il, 0, 0, out); }
/* HKDF-Expand-Label (ein Block genuegt: Ausgabe <= 32 Byte) */
static void expand_label(const uint8_t secret[32], const char* label, const uint8_t* ctx, uint32_t ctxl, uint8_t* out, uint32_t outl) {
    uint8_t info[2 + 1 + 6 + 16 + 1 + 32 + 1]; uint32_t p = 0; uint32_t ll = (uint32_t)strlen(label);
    info[p++] = (uint8_t)(outl >> 8); info[p++] = (uint8_t)outl; info[p++] = (uint8_t)(6 + ll);
    memcpy(info + p, "tls13 ", 6); p += 6; memcpy(info + p, label, ll); p += ll;
    info[p++] = (uint8_t)ctxl; if (ctxl) { memcpy(info + p, ctx, ctxl); p += ctxl; }
    info[p++] = 1;   /* Zaehler */
    uint8_t t[32]; hmac256(secret, 32, info, p, 0, 0, t);
    memcpy(out, t, outl);
}
static void derive_secret(const uint8_t secret[32], const char* label, const uint8_t hash[32], uint8_t out[32]) { expand_label(secret, label, hash, 32, out, 32); }

void qk_zufall(uint8_t* p, uint32_t n) {
    psa_crypto_init();
    if (psa_generate_random(p, n) != PSA_SUCCESS) for (uint32_t i = 0; i < n; i++) p[i] = (uint8_t)(i * 131u + 7u);   /* sollte nie vorkommen */
}

/* ───────── Paketschutz ───────── */
void qk_setzen(struct qk* k, const uint8_t secret[32]) {
    uint8_t key[16], hp[16];
    if (k->ok) qk_freigeben(k);
    mbedtls_gcm_init(&k->gcm); mbedtls_aes_init(&k->hp);
    expand_label(secret, "quic key", 0, 0, key, 16);
    expand_label(secret, "quic iv", 0, 0, k->iv, 12);
    expand_label(secret, "quic hp", 0, 0, hp, 16);
    if (mbedtls_gcm_setkey(&k->gcm, MBEDTLS_CIPHER_ID_AES, key, 128) != 0) { k->ok = 0; return; }
    if (mbedtls_aes_setkey_enc(&k->hp, hp, 128) != 0) { k->ok = 0; return; }
    k->ok = 1;
}
void qk_freigeben(struct qk* k) { if (!k->ok) return; mbedtls_gcm_free(&k->gcm); mbedtls_aes_free(&k->hp); k->ok = 0; }
void qk_initial(struct qk* client, struct qk* server, const uint8_t* dcid, int dcid_len) {
    static const uint8_t salt[20] = { 0x38, 0x76, 0x2c, 0xf7, 0xf5, 0x59, 0x34, 0xb3, 0x4d, 0x17, 0x9a, 0xe6, 0xa4, 0xc8, 0x0c, 0xad, 0xcc, 0xbb, 0x7f, 0x0a };
    uint8_t init[32], c[32], s[32];
    hkdf_extract(salt, 20, dcid, (uint32_t)dcid_len, init);
    expand_label(init, "client in", 0, 0, c, 32); expand_label(init, "server in", 0, 0, s, 32);
    qk_setzen(client, c); qk_setzen(server, s);
}
static void nonce_bilden(const struct qk* k, uint64_t pn, uint8_t n[12]) {
    memcpy(n, k->iv, 12);
    for (int i = 0; i < 8; i++) n[11 - i] ^= (uint8_t)(pn >> (8 * i));
}
int qk_versiegeln(const struct qk* k, uint64_t pn, const uint8_t* aad, uint32_t aad_len, const uint8_t* klar, uint32_t n, uint8_t* aus) {
    uint8_t nc[12]; nonce_bilden(k, pn, nc);
    return mbedtls_gcm_crypt_and_tag((mbedtls_gcm_context*)&k->gcm, MBEDTLS_GCM_ENCRYPT, n, nc, 12, aad, aad_len, klar, aus, 16, aus + n);
}
int qk_oeffnen(const struct qk* k, uint64_t pn, const uint8_t* aad, uint32_t aad_len, const uint8_t* chiff, uint32_t n, uint8_t* aus) {
    if (n < 16) return -1;
    uint8_t nc[12]; nonce_bilden(k, pn, nc);
    return mbedtls_gcm_auth_decrypt((mbedtls_gcm_context*)&k->gcm, n - 16, nc, 12, aad, aad_len, chiff + n - 16, 16, chiff, aus);
}
void qk_hp_maske(const struct qk* k, const uint8_t probe[16], uint8_t maske[5]) {
    uint8_t o[16];
    mbedtls_aes_crypt_ecb((mbedtls_aes_context*)&k->hp, MBEDTLS_AES_ENCRYPT, probe, o);
    memcpy(maske, o, 5);
}

/* ───────── ClientHello ───────── */
struct wr { uint8_t* p; uint32_t n, max; int err; };
static void w8(struct wr* w, uint32_t v) { if (w->n + 1 > w->max) { w->err = 1; return; } w->p[w->n++] = (uint8_t)v; }
static void w16(struct wr* w, uint32_t v) { w8(w, v >> 8); w8(w, v); }
static void wb(struct wr* w, const void* d, uint32_t n) { if (w->n + n > w->max) { w->err = 1; return; } memcpy(w->p + w->n, d, n); w->n += n; }
static void patch16(struct wr* w, uint32_t pos, uint32_t v) { if (pos + 2 <= w->n) { w->p[pos] = (uint8_t)(v >> 8); w->p[pos + 1] = (uint8_t)v; } }

static int ist_ip_name(const char* s) {
    int punkt = 0, nur_ziffern = 1;
    for (const char* q = s; *q; q++) { if (*q == ':') return 1; if (*q == '.') punkt++; else if (*q < '0' || *q > '9') nur_ziffern = 0; }
    return nur_ziffern && punkt == 3;
}

int qtls_start(struct qtls* t, const char* sni, const uint8_t* tp, uint32_t tp_len, uint8_t* ch, uint32_t max) {
    memset(t, 0, sizeof *t);
    psa_crypto_init();
    { uint32_t k = 0; while (sni[k] && k < sizeof t->sni - 1) { t->sni[k] = sni[k]; k++; } t->sni[k] = 0; }
    t->sni_senden = !ist_ip_name(t->sni);
    mbedtls_sha256_init(&t->th); mbedtls_sha256_starts(&t->th, 0);
    t->hb = (uint8_t*)kmalloc(HB_CAP);
    if (!t->hb) { t->fehler = QTLS_FEHLER_SPEICHER; return -1; }
    /* X25519-Schluesselpaar */
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_MONTGOMERY)); psa_set_key_bits(&a, 255);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_DERIVE); psa_set_key_algorithm(&a, PSA_ALG_ECDH);
    mbedtls_svc_key_id_t id = 0;
    if (psa_generate_key(&a, &id) != PSA_SUCCESS) { t->fehler = QTLS_FEHLER_SCHLUESSEL; return -1; }
    t->priv = (uint32_t)id;
    uint8_t pub[32]; size_t pl = 0;
    if (psa_export_public_key(id, pub, sizeof pub, &pl) != PSA_SUCCESS || pl != 32) { t->fehler = QTLS_FEHLER_SCHLUESSEL; return -1; }
    uint8_t rnd[32]; qk_zufall(rnd, 32);

    struct wr w = { ch, 0, max, 0 };
    w8(&w, 1); w8(&w, 0); w16(&w, 0);            /* Typ ClientHello, Laenge folgt */
    w16(&w, 0x0303); wb(&w, rnd, 32);
    w8(&w, 0);                                   /* legacy_session_id leer (QUIC) */
    w16(&w, 2); w16(&w, 0x1301);                 /* TLS_AES_128_GCM_SHA256 */
    w8(&w, 1); w8(&w, 0);                        /* keine Komprimierung */
    uint32_t extl = w.n; w16(&w, 0);
    if (t->sni_senden) {
        uint32_t nl = (uint32_t)strlen(t->sni);
        w16(&w, 0); w16(&w, nl + 5); w16(&w, nl + 3); w8(&w, 0); w16(&w, nl); wb(&w, t->sni, nl);
    }
    w16(&w, 10); w16(&w, 4); w16(&w, 2); w16(&w, 0x001d);                       /* supported_groups: x25519 */
    w16(&w, 13); w16(&w, 10); w16(&w, 8); w16(&w, 0x0403); w16(&w, 0x0804); w16(&w, 0x0503); w16(&w, 0x0805);   /* signature_algorithms */
    w16(&w, 16); w16(&w, 5); w16(&w, 3); w8(&w, 2); w8(&w, 'h'); w8(&w, '3');   /* ALPN h3 */
    w16(&w, 43); w16(&w, 3); w8(&w, 2); w16(&w, 0x0304);                        /* supported_versions: TLS 1.3 */
    w16(&w, 45); w16(&w, 2); w8(&w, 1); w8(&w, 1);                              /* psk_key_exchange_modes: psk_dhe_ke */
    w16(&w, 51); w16(&w, 38); w16(&w, 36); w16(&w, 0x001d); w16(&w, 32); wb(&w, pub, 32);   /* key_share */
    w16(&w, 0x39); w16(&w, tp_len); wb(&w, tp, tp_len);                         /* quic_transport_parameters */
    if (w.err) { t->fehler = QTLS_FEHLER_SPEICHER; return -1; }
    patch16(&w, extl, w.n - extl - 2);
    w.p[1] = (uint8_t)((w.n - 4) >> 16); w.p[2] = (uint8_t)((w.n - 4) >> 8); w.p[3] = (uint8_t)(w.n - 4);
    mbedtls_sha256_update(&t->th, ch, w.n);
    return (int)w.n;
}

/* ───────── Nachrichten des Servers ───────── */
static void th_hash(struct qtls* t, uint8_t out[32]) {
    mbedtls_sha256_context c; mbedtls_sha256_init(&c); mbedtls_sha256_clone(&c, &t->th);
    mbedtls_sha256_finish(&c, out); mbedtls_sha256_free(&c);
}
static uint32_t r16(const uint8_t* p) { return ((uint32_t)p[0] << 8) | p[1]; }
static uint32_t r24(const uint8_t* p) { return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]; }
static int fehl(struct qtls* t, int code) { if (!t->fehler) t->fehler = code; return -1; }

static int server_hello(struct qtls* t, const uint8_t* m, uint32_t n) {
    static const uint8_t hrr[32] = { 0xCF, 0x21, 0xAD, 0x74, 0xE5, 0x9A, 0x61, 0x11, 0xBE, 0x1D, 0x8C, 0x02, 0x1E, 0x65, 0xB8, 0x91,
                                     0xC2, 0xA2, 0x11, 0x16, 0x7A, 0xBB, 0x8C, 0x5E, 0x07, 0x9E, 0x09, 0xE2, 0xC8, 0xA8, 0x33, 0x9C };
    uint32_t p = 0;
    if (n < 2 + 32 + 1) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    p = 2;
    if (!memcmp(m + p, hrr, 32)) return fehl(t, QTLS_FEHLER_HRR);
    p += 32;
    uint32_t sl = m[p++]; p += sl;
    if (p + 3 > n) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    uint32_t suite = r16(m + p); p += 2; p++;
    if (suite != 0x1301) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    if (p + 2 > n) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    uint32_t el = r16(m + p); p += 2;
    if (p + el > n) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    const uint8_t* ks = 0; int ver13 = 0;
    for (uint32_t e = p, ende = p + el; e + 4 <= ende; ) {
        uint32_t typ = r16(m + e), l = r16(m + e + 2); e += 4;
        if (e + l > ende) return fehl(t, QTLS_FEHLER_PROTOKOLL);
        if (typ == 43 && l == 2 && r16(m + e) == 0x0304) ver13 = 1;
        else if (typ == 51 && l == 36 && r16(m + e) == 0x001d && r16(m + e + 2) == 32) ks = m + e + 4;
        e += l;
    }
    if (!ver13 || !ks) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    uint8_t ecdhe[32]; size_t el2 = 0;
    if (psa_raw_key_agreement(PSA_ALG_ECDH, (mbedtls_svc_key_id_t)t->priv, ks, 32, ecdhe, sizeof ecdhe, &el2) != PSA_SUCCESS || el2 != 32) return fehl(t, QTLS_FEHLER_SCHLUESSEL);
    psa_destroy_key((mbedtls_svc_key_id_t)t->priv); t->priv = 0;
    uint8_t zero[32] = { 0 }, early[32], leer[32], derived[32], h[32];
    mbedtls_sha256(0, 0, leer, 0);
    hkdf_extract(zero, 32, zero, 32, early);
    derive_secret(early, "derived", leer, derived);
    hkdf_extract(derived, 32, ecdhe, 32, t->hs_secret);
    th_hash(t, h);   /* ClientHello .. ServerHello (die ServerHello-Nachricht wurde vor dem Aufruf eingerechnet) */
    derive_secret(t->hs_secret, "c hs traffic", h, t->c_hs);
    derive_secret(t->hs_secret, "s hs traffic", h, t->s_hs);
    t->hs_bereit = 1; t->stufe = 1;
    return 0;
}

static int encrypted_extensions(struct qtls* t, const uint8_t* m, uint32_t n) {
    if (n < 2) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    uint32_t el = r16(m); if (2 + el > n) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    for (uint32_t e = 2, ende = 2 + el; e + 4 <= ende; ) {
        uint32_t typ = r16(m + e), l = r16(m + e + 2); e += 4;
        if (e + l > ende) return fehl(t, QTLS_FEHLER_PROTOKOLL);
        if (typ == 16) { if (l >= 5 && r16(m + e) == l - 2 && m[e + 2] == 2 && m[e + 3] == 'h' && m[e + 4] == '3' && l == 5) t->alpn_ok = 1; }
        else if (typ == 0x39) { if (l > QTLS_TP_MAX) return fehl(t, QTLS_FEHLER_PROTOKOLL); memcpy(t->peer_tp, m + e, l); t->peer_tp_len = l; }
        e += l;
    }
    if (!t->alpn_ok) return fehl(t, QTLS_FEHLER_ALPN);
    if (!t->peer_tp_len) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    t->stufe = 2;
    return 0;
}

static int certificate(struct qtls* t, const uint8_t* m, uint32_t n) {
    if (n < 4) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    uint32_t p = 0, cl = m[p++]; p += cl;
    if (p + 3 > n) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    uint32_t ll = r24(m + p); p += 3;
    if (p + ll > n) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    enum { KMAX = 8 };
    const uint8_t* der[KMAX]; uint32_t dl[KMAX]; int k = 0;
    for (uint32_t e = p, ende = p + ll; e + 3 <= ende; ) {
        uint32_t l = r24(m + e); e += 3;
        if (e + l + 2 > ende) return fehl(t, QTLS_FEHLER_PROTOKOLL);
        if (k < KMAX) { der[k] = m + e; dl[k] = l; k++; }
        e += l; uint32_t xl = r16(m + e); e += 2 + xl;
    }
    if (k < 1) return fehl(t, QTLS_FEHLER_ZERTIFIKAT);
    mbedtls_x509_crt_init(&t->leaf);
    if (mbedtls_x509_crt_parse_der(&t->leaf, der[0], dl[0]) != 0) return fehl(t, QTLS_FEHLER_ZERTIFIKAT);
    t->leaf_ok = 1;
    uint32_t flags = 0;
    if (tls_kette_pruefen(der, dl, k, t->sni, 0, 0, &flags) != 0 || flags != 0) { t->zert_flags = flags; return fehl(t, QTLS_FEHLER_ZERTIFIKAT); }
    t->stufe = 3;
    return 0;
}

static int certificate_verify(struct qtls* t, const uint8_t* m, uint32_t n) {
    if (n < 4) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    uint32_t sa = r16(m), sl = r16(m + 2);
    if (4 + sl > n || !t->leaf_ok) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    uint8_t inh[64 + 34 + 32]; memset(inh, 0x20, 64);
    memcpy(inh + 64, "TLS 1.3, server CertificateVerify", 33); inh[97] = 0;
    memcpy(inh + 98, t->cvhash, 32);
    uint8_t h[48]; uint32_t hl; mbedtls_md_type_t md; mbedtls_pk_sigalg_t art;
    switch (sa) {
    case 0x0403: art = MBEDTLS_PK_SIGALG_ECDSA; md = MBEDTLS_MD_SHA256; break;
    case 0x0804: art = MBEDTLS_PK_SIGALG_RSA_PSS; md = MBEDTLS_MD_SHA256; break;
    case 0x0503: art = MBEDTLS_PK_SIGALG_ECDSA; md = MBEDTLS_MD_SHA384; break;
    case 0x0805: art = MBEDTLS_PK_SIGALG_RSA_PSS; md = MBEDTLS_MD_SHA384; break;
    default: return fehl(t, QTLS_FEHLER_SIGNATUR);
    }
    if (md == MBEDTLS_MD_SHA256) { mbedtls_sha256(inh, sizeof inh, h, 0); hl = 32; } else { mbedtls_sha512(inh, sizeof inh, h, 1); hl = 48; }
    if (mbedtls_pk_verify_ext(art, &t->leaf.pk, md, h, hl, m + 4, sl) != 0) return fehl(t, QTLS_FEHLER_SIGNATUR);
    t->stufe = 4;
    return 0;
}

static int finished(struct qtls* t, const uint8_t* m, uint32_t n, uint8_t* hbasis) {
    (void)hbasis;
    if (n != 32) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    uint8_t fk[32], h[32], erw[32];
    th_hash(t, h);   /* bis einschliesslich CertificateVerify */
    expand_label(t->s_hs, "finished", 0, 0, fk, 32);
    hmac256(fk, 32, h, 32, 0, 0, erw);
    uint8_t d = 0; for (int i = 0; i < 32; i++) d |= (uint8_t)(erw[i] ^ m[i]);
    if (d) return fehl(t, QTLS_FEHLER_FINISHED);
    /* Server-Finished in die Abschrift (vom Aufrufer schon geschehen: siehe verarbeiten) */
    return 0;
}

/* Eine vollstaendige Nachricht (roh = mit Kopf) verarbeiten */
static int verarbeiten(struct qtls* t, const uint8_t* roh, uint32_t rl) {
    uint8_t typ = roh[0]; const uint8_t* m = roh + 4; uint32_t n = rl - 4;
    int r = 0;
    switch (t->stufe) {
    case 0:
        if (typ != 2) return fehl(t, QTLS_FEHLER_PROTOKOLL);
        mbedtls_sha256_update(&t->th, roh, rl);
        return server_hello(t, m, n);
    case 1:
        if (typ != 8) return fehl(t, QTLS_FEHLER_PROTOKOLL);
        r = encrypted_extensions(t, m, n); break;
    case 2:
        if (typ != 11) return fehl(t, QTLS_FEHLER_PROTOKOLL);
        r = certificate(t, m, n); break;
    case 3:
        if (typ != 15) return fehl(t, QTLS_FEHLER_PROTOKOLL);
        th_hash(t, t->cvhash);   /* Abschrift bis einschliesslich Certificate */
        r = certificate_verify(t, m, n); break;
    case 4: {
        if (typ != 20) return fehl(t, QTLS_FEHLER_PROTOKOLL);
        r = finished(t, m, n, 0);
        if (r < 0) return r;
        mbedtls_sha256_update(&t->th, roh, rl);
        uint8_t h[32], leer[32], derived[32], zero[32] = { 0 }, fk[32], vd[32];
        th_hash(t, h);   /* bis einschliesslich Server-Finished */
        mbedtls_sha256(0, 0, leer, 0);
        derive_secret(t->hs_secret, "derived", leer, derived);
        { uint8_t master[32]; hkdf_extract(derived, 32, zero, 32, master);
          derive_secret(master, "c ap traffic", h, t->c_ap); derive_secret(master, "s ap traffic", h, t->s_ap); }
        expand_label(t->c_hs, "finished", 0, 0, fk, 32);
        hmac256(fk, 32, h, 32, 0, 0, vd);
        t->cfin[0] = 20; t->cfin[1] = 0; t->cfin[2] = 0; t->cfin[3] = 32; memcpy(t->cfin + 4, vd, 32); t->cfin_len = 36;
        t->ap_bereit = 1; t->fertig = 1; t->stufe = 5;
        return 0;
    }
    default:
        return 0;   /* nach dem Handshake: NewSessionTicket u.a. werden verworfen */
    }
    if (r < 0) return r;
    mbedtls_sha256_update(&t->th, roh, rl);
    return 0;
}

int qtls_eingabe(struct qtls* t, int ebene, const uint8_t* d, uint32_t n) {
    if (t->fehler) return -1;
    if (ebene == 3) return 0;
    uint8_t* b; uint32_t* bn; uint32_t cap;
    if (ebene == 0) { b = t->ib; bn = &t->ib_n; cap = sizeof t->ib; } else { b = t->hb; bn = &t->hb_n; cap = HB_CAP; }
    if (!b) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    if (*bn + n > cap) return fehl(t, QTLS_FEHLER_PROTOKOLL);
    memcpy(b + *bn, d, n); *bn += n;
    while (*bn >= 4) {
        uint32_t l = r24(b + 1);
        if (l + 4 > cap) return fehl(t, QTLS_FEHLER_PROTOKOLL);
        if (*bn < l + 4) break;
        if (verarbeiten(t, b, l + 4) < 0) return -1;
        memmove(b, b + l + 4, *bn - (l + 4)); *bn -= l + 4;
    }
    return 0;
}

void qtls_freigeben(struct qtls* t) {
    if (t->hb) { kfree(t->hb); t->hb = 0; }
    if (t->priv) { psa_destroy_key((mbedtls_svc_key_id_t)t->priv); t->priv = 0; }
    if (t->leaf_ok) { mbedtls_x509_crt_free(&t->leaf); t->leaf_ok = 0; }
    mbedtls_sha256_free(&t->th);
}
