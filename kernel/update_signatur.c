/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <string.h>
#include "update_signatur.h"
#include "vfs.h"
#include "heap.h"
#include "serial.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/pk.h"
#include "psa/crypto.h"

/* Siehe update_signatur.h. */

/* Vom Makefile erzeugt: static const char update_schluessel_pem[] (leer = kein Schluessel). */
#include "update_schluessel.inc"

static int schluessel_geladen = 0;   /* 0 = noch nicht versucht, 1 = ok, -1 = keiner/kaputt */
static mbedtls_x509_crt schluessel_crt;
static char schluessel_fp[32];
static char schluessel_cn[64];

static int hexwert(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex_lesen(const char* s, int n_bytes, uint8_t* out) {
    for (int i = 0; i < n_bytes; i++) {
        int a = hexwert(s[2 * i]), b = hexwert(s[2 * i + 1]);
        if (a < 0 || b < 0) return -1;
        out[i] = (uint8_t)(a * 16 + b);
    }
    return 0;
}

static int sha256_puffer(const void* d, uint32_t n, uint8_t out[32]) {
    size_t l = 0;
    return psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t*)d, n, out, 32, &l) == PSA_SUCCESS && l == 32 ? 0 : -1;
}

static void schluessel_laden(void) {
    if (schluessel_geladen) return;
    schluessel_geladen = -1;
    if (sizeof(update_schluessel_pem) <= 1) return;
    if (psa_crypto_init() != PSA_SUCCESS) return;
    mbedtls_x509_crt_init(&schluessel_crt);
    if (mbedtls_x509_crt_parse(&schluessel_crt, (const unsigned char*)update_schluessel_pem,
                               sizeof(update_schluessel_pem)) != 0) {
        serial_debug_print("[update] eingebautes Signierzertifikat unlesbar\n");
        return;
    }
    uint8_t h[32];
    if (sha256_puffer(schluessel_crt.raw.p, (uint32_t)schluessel_crt.raw.len, h) == 0) {
        static const char hx[] = "0123456789ABCDEF";
        int p = 0;
        for (int i = 0; i < 8; i++) {
            if (i) schluessel_fp[p++] = ':';
            schluessel_fp[p++] = hx[h[i] >> 4];
            schluessel_fp[p++] = hx[h[i] & 15];
        }
        schluessel_fp[p] = 0;
    }
    /* CN aus dem Subject (fuer die Anzeige) */
    schluessel_cn[0] = 0;
    for (const mbedtls_x509_name* n = &schluessel_crt.subject; n; n = n->next) {
        static const unsigned char oid_cn[] = { 0x55, 0x04, 0x03 };
        if (n->oid.len == 3 && memcmp(n->oid.p, oid_cn, 3) == 0) {
            size_t l = n->val.len; if (l > sizeof(schluessel_cn) - 1) l = sizeof(schluessel_cn) - 1;
            memcpy(schluessel_cn, n->val.p, l); schluessel_cn[l] = 0;
            break;
        }
    }
    schluessel_geladen = 1;
}

int update_schluessel_fingerabdruck(char* fp, int max) {
    schluessel_laden();
    if (schluessel_geladen != 1) { if (max > 0) fp[0] = 0; return 0; }
    int l = (int)strlen(schluessel_fp);
    if (l >= max) l = max - 1;
    memcpy(fp, schluessel_fp, (size_t)l); fp[l] = 0;
    return 1;
}

const char* update_schluessel_name(void) {
    schluessel_laden();
    return schluessel_geladen == 1 ? schluessel_cn : "";
}

const char* update_signatur_text(enum update_sig_zustand z) {
    switch (z) {
    case USIG_OK:              return "Signatur geprueft: Herkunft bestaetigt.";
    case USIG_KEIN_SCHLUESSEL: return "Kein Pruefschluessel eingebaut: Herkunft offen.";
    case USIG_FEHLT:           return "Update nicht signiert (UPDATE.SIG fehlt).";
    case USIG_FORMAT:          return "UPDATE.SIG unlesbar: Herkunft offen.";
    case USIG_FALSCH:          return "Signatur stimmt NICHT (veraendert/fremd).";
    case USIG_MANIFEST_ANDERS: return "UPDATE.DAT passt nicht zur Signatur.";
    }
    return "";
}

/* Eine Zeile (ohne \r\n) ab *pos holen. 0 = Ende. */
static int zeile_holen(const char* t, uint32_t len, uint32_t* pos, const char** z, uint32_t* zl) {
    if (*pos >= len) return 0;
    uint32_t a = *pos, e = a;
    while (e < len && t[e] != '\n') e++;
    *pos = e < len ? e + 1 : e;
    uint32_t l = e - a;
    if (l > 0 && t[a + l - 1] == '\r') l--;
    *z = t + a; *zl = l;
    return 1;
}

static int beginnt(const char* z, uint32_t zl, const char* p) {
    uint32_t pl = (uint32_t)strlen(p);
    return zl >= pl && memcmp(z, p, pl) == 0;
}

static int pfad_gleich(const char* a, const char* b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x == '/') x = '\\';
        if (y == '/') y = '\\';
        if (x != y) return 0;
        if (!x) return 1;
    }
}

const struct update_sig_eintrag* update_signatur_eintrag(const struct update_signatur* s, const char* pfad) {
    if (!s || s->zustand != USIG_OK) return 0;
    for (int i = 0; i < s->anzahl; i++)
        if (pfad_gleich(s->eintraege[i].pfad, pfad)) return &s->eintraege[i];
    return 0;
}

static void pruefen_intern(const char* text, uint32_t len, const struct manifest* m,
                           struct update_signatur* out, mbedtls_pk_context* pk) {
    out->anzahl = 0;
    if (!text || len == 0) { out->zustand = USIG_FEHLT; return; }
    if (!pk) { out->zustand = USIG_KEIN_SCHLUESSEL; return; }
    out->zustand = USIG_FORMAT;

    uint32_t pos = 0, signiert_ende = 0;
    const char* z; uint32_t zl;
    uint8_t dat_soll[32]; int dat_da = 0;
    const char* sig_hex = 0; uint32_t sig_hex_len = 0;

    if (!zeile_holen(text, len, &pos, &z, &zl) || !beginnt(z, zl, "WIN95OS-UPDATE-SIGNATUR 1")) return;
    while (zeile_holen(text, len, &pos, &z, &zl)) {
        if (zl == 0) continue;
        if (beginnt(z, zl, "ENDE") && zl == 4) { signiert_ende = pos; break; }
        if (beginnt(z, zl, "DAT ")) {
            if (zl < 4 + 64 || hex_lesen(z + 4, 32, dat_soll) != 0) return;
            dat_da = 1;
        } else if (beginnt(z, zl, "D ")) {
            /* D <64 hex> <groesse> <pfad> */
            if (zl < 2 + 64 + 2 || z[66] != ' ' || out->anzahl >= MANIFEST_MAX_EINTRAEGE) return;
            struct update_sig_eintrag* e = &out->eintraege[out->anzahl];
            if (hex_lesen(z + 2, 32, e->sha256) != 0) return;
            uint32_t i = 67, g = 0;
            if (i >= zl || z[i] < '0' || z[i] > '9') return;
            while (i < zl && z[i] >= '0' && z[i] <= '9') { g = g * 10 + (uint32_t)(z[i] - '0'); i++; }
            if (i >= zl || z[i] != ' ') return;
            i++;
            uint32_t pl = zl - i;
            if (pl == 0 || pl >= MANIFEST_PFAD_LAENGE) return;
            memcpy(e->pfad, z + i, pl); e->pfad[pl] = 0;
            e->groesse = g;
            out->anzahl++;
        } else {
            return;   /* unbekannte Zeile im signierten Teil */
        }
    }
    if (!signiert_ende || !dat_da) return;
    while (zeile_holen(text, len, &pos, &z, &zl)) {
        if (beginnt(z, zl, "SIG ")) { sig_hex = z + 4; sig_hex_len = zl - 4; break; }
    }
    if (!sig_hex || sig_hex_len < 2 || (sig_hex_len & 1) || sig_hex_len / 2 > 1024) return;

    uint8_t sig[1024];
    uint32_t sig_len = sig_hex_len / 2;
    if (hex_lesen(sig_hex, (int)sig_len, sig) != 0) return;

    uint8_t h[32];
    if (sha256_puffer(text, signiert_ende, h) != 0) return;
    if (mbedtls_pk_verify(pk, MBEDTLS_MD_SHA256, h, 32, sig, sig_len) != 0) {
        out->zustand = USIG_FALSCH;
        out->anzahl = 0;
        return;
    }

    /* Gehoert UPDATE.DAT (so wie geladen) zu dieser Signatur? Das Manifest ist eine feste
     * Struktur und wird 1:1 aus der Datei gelesen (manifest.h), die Datei hat genau diese Groesse. */
    uint8_t dh[32];
    if (sha256_puffer(m, (uint32_t)sizeof(*m), dh) != 0 || memcmp(dh, dat_soll, 32) != 0) {
        out->zustand = USIG_MANIFEST_ANDERS;
        out->anzahl = 0;
        return;
    }
    /* Jeder Manifest-Eintrag braucht eine signierte Zeile mit gleicher Groesse. */
    for (uint32_t i = 0; i < m->eintrag_anzahl; i++) {
        const struct manifest_eintrag* me = &m->eintraege[i];
        int gef = 0;
        for (int k = 0; k < out->anzahl; k++)
            if (pfad_gleich(out->eintraege[k].pfad, me->pfad) && out->eintraege[k].groesse == me->groesse) { gef = 1; break; }
        if (!gef) { out->zustand = USIG_MANIFEST_ANDERS; out->anzahl = 0; return; }
    }
    out->zustand = USIG_OK;
}

void update_signatur_pruefen(const char* text, uint32_t len, const struct manifest* m,
                             struct update_signatur* out) {
    schluessel_laden();
    pruefen_intern(text, len, m, out, schluessel_geladen == 1 ? &schluessel_crt.pk : 0);
}

/* Oeffentlichen Schluessel aus PEM laden: "-----BEGIN PUBLIC KEY-----" oder ein Zertifikat (dann dessen Schluessel).
 * pk muss vorher mbedtls_pk_init() sein; bei 0 gehoert er dem Aufrufer (mbedtls_pk_free). */
static int pk_aus_pem(const char* pem, uint32_t len, mbedtls_pk_context* pk) {
    if (!pem || !len || len > 8192) return -1;
    if (psa_crypto_init() != PSA_SUCCESS) return -1;
    char* t = (char*)kmalloc(len + 1);
    if (!t) return -1;
    memcpy(t, pem, len); t[len] = 0;
    int r = -1;
    if (mbedtls_pk_parse_public_key(pk, (const unsigned char*)t, len + 1) == 0) r = 0;
    else {
        mbedtls_x509_crt crt; mbedtls_x509_crt_init(&crt);
        uint8_t der[1400];
        if (mbedtls_x509_crt_parse(&crt, (const unsigned char*)t, len + 1) == 0) {
            int dl = mbedtls_pk_write_pubkey_der(&crt.pk, der, sizeof der);   /* Ende des Puffers */
            if (dl > 0 && mbedtls_pk_parse_public_key(pk, der + sizeof der - dl, (size_t)dl) == 0) r = 0;
        }
        mbedtls_x509_crt_free(&crt);
    }
    kfree(t);
    return r;
}

static int pk_fingerabdruck(mbedtls_pk_context* pk, char* fp, int max) {
    uint8_t der[1400], h[32];
    int dl = mbedtls_pk_write_pubkey_der(pk, der, sizeof der);
    if (dl <= 0 || max < 24) return -1;
    if (sha256_puffer(der + sizeof der - dl, (uint32_t)dl, h) != 0) return -1;
    static const char hx[] = "0123456789ABCDEF";
    int p = 0;
    for (int i = 0; i < 8; i++) { if (i) fp[p++] = ':'; fp[p++] = hx[h[i] >> 4]; fp[p++] = hx[h[i] & 15]; }
    fp[p] = 0;
    return 0;
}

int update_schluessel_pem_pruefen(const char* pem, uint32_t len, char* fp, int max) {
    mbedtls_pk_context pk; mbedtls_pk_init(&pk);
    int r = pk_aus_pem(pem, len, &pk);
    if (r == 0 && !mbedtls_pk_can_do_psa(&pk, PSA_ALG_RSA_PKCS1V15_SIGN(PSA_ALG_SHA_256), PSA_KEY_USAGE_VERIFY_HASH)) r = -2;   /* geprueft wird RSA PKCS#1 v1.5 */
    if (r == 0 && fp && pk_fingerabdruck(&pk, fp, max) != 0) r = -1;
    mbedtls_pk_free(&pk);
    return r;
}

void update_signatur_pruefen_schluessel(const char* text, uint32_t len, const struct manifest* m,
                                        struct update_signatur* out, const char* pem, uint32_t pem_len) {
    mbedtls_pk_context pk; mbedtls_pk_init(&pk);
    if (pk_aus_pem(pem, pem_len, &pk) != 0) { out->anzahl = 0; out->zustand = text && len ? USIG_KEIN_SCHLUESSEL : USIG_FEHLT; mbedtls_pk_free(&pk); return; }
    pruefen_intern(text, len, m, out, &pk);
    mbedtls_pk_free(&pk);
}

int update_datei_sha256(const char* pfad, uint8_t out[32], uint32_t* groesse_out) {
    if (psa_crypto_init() != PSA_SUCCESS) return -1;
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    uint8_t* puffer = (uint8_t*)kmalloc(1024 * 1024);
    if (!puffer) { vfs_close(fd); return -1; }
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    int erg = psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS ? 0 : -1;
    uint32_t gesamt = 0;
    while (erg == 0) {
        int n = vfs_read(fd, puffer, 1024 * 1024);
        if (n < 0) { erg = -1; break; }
        if (n == 0) break;
        if (psa_hash_update(&op, puffer, (size_t)n) != PSA_SUCCESS) erg = -1;
        gesamt += (uint32_t)n;
    }
    size_t l = 0;
    if (erg == 0 && (psa_hash_finish(&op, out, 32, &l) != PSA_SUCCESS || l != 32)) erg = -1;
    if (erg != 0) psa_hash_abort(&op);
    vfs_close(fd);
    kfree(puffer);
    if (groesse_out) *groesse_out = gesamt;
    return erg;
}
