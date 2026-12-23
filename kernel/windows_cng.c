/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: CNG (bcrypt.dll) und NCrypt-Pruefpfad (Dez 2026).
 *
 * Gebraucht wird die Signaturpruefung von Erweiterungen (vsce-sign.exe, .NET): Hashen (SHA-1/224/256/384/512, HMAC),
 * oeffentliche RSA-/ECDSA-Schluessel aus Windows-Blobs einlesen und Signaturen pruefen. Die Mathematik macht PSA (mbedTLS) --
 * dieselbe Grundlage wie TLS im Browser. Es gibt bewusst KEINE privaten Schluessel, keine Signaturerzeugung und keinen
 * Schluesselspeicher: BCryptGenerateKeyPair/FinalizeKeyPair und alles Persistente melden ehrlich "nicht unterstuetzt".
 * MD5 ist in der PSA-Konfiguration nicht enthalten -> "Algorithmus nicht gefunden".
 *
 * Handles: kleine Zahlen (Index in eine Tabelle, 0x4300 + i), gueltig fuer alle Windows-Prozesse gemeinsam; ungueltige
 * Handles -> STATUS_INVALID_HANDLE. */
#include "windows_abi.h"
#include "heap.h"
#include "serial.h"
#include "string.h"
#include "psa/crypto.h"

#define A(n) { #n, f_##n, 0 }
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return p && w_uok(w, p, n); }

#define ST_OK        0x00000000u
#define ST_INV_HANDLE 0xC0000008u
#define ST_INV_PARAM 0xC000000Du
#define ST_NOT_SUPP  0xC00000BBu
#define ST_NOT_FOUND 0xC0000225u
#define ST_BUF_SMALL 0xC0000023u
#define ST_BAD_SIG   0xC000A000u
#define ST_NO_MEM    0xC0000017u
#define NTE_BAD_SIG  0x80090006u
#define NTE_BAD_DATA 0x80090005u
#define NTE_NOT_SUPP 0x80090029u
#define NTE_NO_MEM   0x8009000Eu

enum { O_ALG = 1, O_HASH, O_KEY, O_PROV };
enum { AL_NONE = 0, AL_SHA1, AL_SHA224, AL_SHA256, AL_SHA384, AL_SHA512, AL_RSA, AL_ECDSA, AL_RNG };

struct cng {
    int typ, alg, bits, hmac;
    int ec_bits;                 /* ECDSA/ECDH: 256/384/521 */
    psa_hash_operation_t op;     /* O_HASH */
    int op_aktiv;
    uint8_t kblock[128]; int blk, dl;   /* HMAC: Schluessel (aufgefuellt), Blocklaenge, Digestlaenge */
    uint8_t* der; uint32_t derl;        /* O_KEY: RSA = RSAPublicKey (DER); ECDSA = unkomprimierter Punkt */
    uint8_t* blob; uint32_t blobl; int blobmagic; /* Originalblob fuer BCryptExportKey */
};
#define CNG_MAX 512
static struct cng* g_t[CNG_MAX];
static int psa_ok;

static int psa_start(void) { if (!psa_ok && psa_crypto_init() == PSA_SUCCESS) psa_ok = 1; return psa_ok; }
static uint64_t neu(int typ, struct cng** out) {
    for (int i = 0; i < CNG_MAX; i++) if (!g_t[i]) {
        struct cng* c = kmalloc(sizeof *c); if (!c) return 0;
        memset(c, 0, sizeof *c); c->typ = typ; g_t[i] = c; *out = c; return 0x4300u + (uint64_t)i;
    }
    return 0;
}
static struct cng* hol(uint64_t h, int typ) {
    if (h < 0x4300u || h >= 0x4300u + CNG_MAX) return 0;
    struct cng* c = g_t[h - 0x4300u];
    return c && (typ == 0 || c->typ == typ) ? c : 0;
}
static void frei(uint64_t h) {
    struct cng* c = hol(h, 0); if (!c) return;
    if (c->op_aktiv) psa_hash_abort(&c->op);
    if (c->der) kfree(c->der);
    if (c->blob) kfree(c->blob);
    kfree(c); g_t[h - 0x4300u] = 0;
}
static void puth(struct w_proz* w, uint64_t p, uint64_t v) { if (w->pe32) *(uint32_t*)p = (uint32_t)v; else *(uint64_t*)p = v; }
static int hsz(struct w_proz* w) { return w->pe32 ? 4 : 8; }

static int alg_name(struct w_proz* w, uint64_t p, char* n, int m) { return p ? w_wstr(w, p, n, m) : -1; }
static int hash_alg(int a, psa_algorithm_t* pa, int* dl, int* blk) {
    switch (a) {
    case AL_SHA1:   *pa = PSA_ALG_SHA_1;   *dl = 20; *blk = 64; return 0;
    case AL_SHA224: *pa = PSA_ALG_SHA_224; *dl = 28; *blk = 64; return 0;
    case AL_SHA256: *pa = PSA_ALG_SHA_256; *dl = 32; *blk = 64; return 0;
    case AL_SHA384: *pa = PSA_ALG_SHA_384; *dl = 48; *blk = 128; return 0;
    case AL_SHA512: *pa = PSA_ALG_SHA_512; *dl = 64; *blk = 128; return 0;
    }
    return -1;
}
static int name_alg(const char* n, int* ecb) {
    *ecb = 0;
    if (!strcmp(n, "SHA1")) return AL_SHA1;
    if (!strcmp(n, "SHA256")) return AL_SHA256;
    if (!strcmp(n, "SHA384")) return AL_SHA384;
    if (!strcmp(n, "SHA512")) return AL_SHA512;
    if (!strcmp(n, "RSA")) return AL_RSA;
    if (!strcmp(n, "ECDSA_P256")) { *ecb = 256; return AL_ECDSA; }
    if (!strcmp(n, "ECDSA_P384")) { *ecb = 384; return AL_ECDSA; }
    if (!strcmp(n, "ECDSA_P521")) { *ecb = 521; return AL_ECDSA; }
    if (!strcmp(n, "RNG")) return AL_RNG;
    return AL_NONE;
}

/* ─── Algorithmen-Anbieter ─── */
static uint64_t f_BCryptOpenAlgorithmProvider(struct w_proz* w, struct interrupt_frame* f) {   /* (phAlg, pszAlgId, pszImpl, flags) */
    char n[32]; int ecb;
    if (!wl(w, P1, hsz(w)) || alg_name(w, P2, n, sizeof n) < 0) return ST_INV_PARAM;
    int a = name_alg(n, &ecb); if (a == AL_NONE) return ST_NOT_FOUND;
    struct cng* c; uint64_t h = neu(O_ALG, &c); if (!h) return ST_NO_MEM;
    c->alg = a; c->ec_bits = ecb; c->hmac = (P4 & 8) != 0;   /* BCRYPT_ALG_HANDLE_HMAC_FLAG */
    puth(w, P1, h); return ST_OK;
}
static uint64_t f_BCryptCloseAlgorithmProvider(struct w_proz* w, struct interrupt_frame* f) { (void)w; if (!hol(P1, O_ALG)) return ST_INV_HANDLE; frei(P1); return ST_OK; }

static uint64_t f_BCryptGetProperty(struct w_proz* w, struct interrupt_frame* f) {   /* (h, name, out, cb, pcb, flags) -- 5./6. Argument: P5 = pcbResult */
    char n[40]; struct cng* c = hol(P1, 0);
    if (!c) return ST_INV_HANDLE;
    if (w_wstr(w, P2, n, sizeof n) < 0) return ST_INV_PARAM;
    psa_algorithm_t pa; int dl = 0, blk = 0, a = c->alg;
    uint64_t pcb = P5;
    #define RES(v) do { if (!wl(w, pcb, 4)) return ST_INV_PARAM; *(uint32_t*)pcb = 4; if (!P3) return ST_OK; if ((uint32_t)P4 < 4 || !wl(w, P3, 4)) return ST_BUF_SMALL; *(uint32_t*)P3 = (v); return ST_OK; } while (0)
    if (!strcmp(n, "ObjectLength")) RES(16);
    if (!strcmp(n, "HashDigestLength") || !strcmp(n, "HashLength")) { if (hash_alg(a, &pa, &dl, &blk)) return ST_NOT_SUPP; RES((uint32_t)dl); }
    if (!strcmp(n, "HashBlockLength")) { if (hash_alg(a, &pa, &dl, &blk)) return ST_NOT_SUPP; RES((uint32_t)blk); }
    if (!strcmp(n, "KeyLength") || !strcmp(n, "KeyStrength")) { if (c->typ != O_KEY) return ST_NOT_SUPP; RES((uint32_t)c->bits); }
    if (!strcmp(n, "AlgorithmName")) {
        const char* an = a == AL_SHA1 ? "SHA1" : a == AL_SHA256 ? "SHA256" : a == AL_SHA384 ? "SHA384" : a == AL_SHA512 ? "SHA512" : a == AL_RSA ? "RSA" : "ECDSA";
        uint32_t l = (uint32_t)(strlen(an) + 1) * 2;
        if (!wl(w, pcb, 4)) return ST_INV_PARAM; *(uint32_t*)pcb = l;
        if (!P3) return ST_OK; if ((uint32_t)P4 < l || !wl(w, P3, l)) return ST_BUF_SMALL;
        for (uint32_t i = 0; i * 2 < l; i++) ((uint16_t*)P3)[i] = (uint16_t)(unsigned char)an[i];
        return ST_OK;
    }
    #undef RES
    return ST_NOT_SUPP;
}

/* ─── Hash / HMAC ─── */
static uint64_t f_BCryptCreateHash(struct w_proz* w, struct interrupt_frame* f) {   /* (hAlg, phHash, pbObj, cbObj, pbSecret, cbSecret, flags) */
    struct cng* a = hol(P1, O_ALG); psa_algorithm_t pa; int dl, blk;
    if (!a) return ST_INV_HANDLE;
    if (hash_alg(a->alg, &pa, &dl, &blk)) return ST_NOT_SUPP;
    if (!wl(w, P2, hsz(w)) || !psa_start()) return ST_INV_PARAM;
    uint64_t secret = P5; uint32_t sl = (uint32_t)P6;
    if (sl && !wl(w, secret, sl)) return ST_INV_PARAM;
    struct cng* c; uint64_t h = neu(O_HASH, &c); if (!h) return ST_NO_MEM;
    c->alg = a->alg; c->dl = dl; c->blk = blk; c->op = psa_hash_operation_init();
    c->hmac = a->hmac || sl > 0;
    if (c->hmac) {
        uint8_t k[128]; memset(k, 0, sizeof k);
        if (sl > (uint32_t)blk) { size_t n; if (psa_hash_compute(pa, (const uint8_t*)secret, sl, k, sizeof k, &n) != PSA_SUCCESS) { frei(h); return ST_NO_MEM; } }
        else if (sl) memcpy(k, (const void*)secret, sl);
        memcpy(c->kblock, k, (size_t)blk);
        uint8_t ip[128]; for (int i = 0; i < blk; i++) ip[i] = k[i] ^ 0x36;
        if (psa_hash_setup(&c->op, pa) != PSA_SUCCESS) { frei(h); return ST_NO_MEM; }
        c->op_aktiv = 1; psa_hash_update(&c->op, ip, (size_t)blk);
    } else {
        if (psa_hash_setup(&c->op, pa) != PSA_SUCCESS) { frei(h); return ST_NO_MEM; }
        c->op_aktiv = 1;
    }
    puth(w, P2, h); return ST_OK;
}
static uint64_t f_BCryptHashData(struct w_proz* w, struct interrupt_frame* f) {   /* (hHash, pb, cb, flags) */
    struct cng* c = hol(P1, O_HASH); if (!c || !c->op_aktiv) return ST_INV_HANDLE;
    uint32_t n = (uint32_t)P3; if (n && !wl(w, P2, n)) return ST_INV_PARAM;
    if (n && psa_hash_update(&c->op, (const uint8_t*)P2, n) != PSA_SUCCESS) return ST_INV_PARAM;
    return ST_OK;
}
static uint64_t f_BCryptFinishHash(struct w_proz* w, struct interrupt_frame* f) {   /* (hHash, pbOut, cbOut, flags) */
    struct cng* c = hol(P1, O_HASH); psa_algorithm_t pa; int dl, blk;
    if (!c || !c->op_aktiv) return ST_INV_HANDLE;
    hash_alg(c->alg, &pa, &dl, &blk);
    if ((uint32_t)P3 < (uint32_t)dl || !wl(w, P2, (uint64_t)dl)) return ST_BUF_SMALL;
    uint8_t in[64]; size_t n = 0;
    if (psa_hash_finish(&c->op, in, sizeof in, &n) != PSA_SUCCESS) { c->op_aktiv = 0; return ST_INV_PARAM; }
    c->op_aktiv = 0;
    c->op = psa_hash_operation_init();
    if (psa_hash_setup(&c->op, pa) == PSA_SUCCESS) {   /* BCRYPT_HASH_REUSABLE_FLAG: nach dem Abschluss gleich wieder bereit (bei HMAC mit dem inneren Schluessel) */
        c->op_aktiv = 1;
        if (c->hmac) { uint8_t ip[128]; for (int i = 0; i < blk; i++) ip[i] = c->kblock[i] ^ 0x36; psa_hash_update(&c->op, ip, (size_t)blk); }
    }
    if (c->hmac) {
        uint8_t op[128]; for (int i = 0; i < blk; i++) op[i] = c->kblock[i] ^ 0x5C;
        size_t m;
        psa_hash_operation_t o2 = psa_hash_operation_init();
        if (psa_hash_setup(&o2, pa) != PSA_SUCCESS) return ST_INV_PARAM;
        psa_hash_update(&o2, op, (size_t)blk); psa_hash_update(&o2, in, n);
        if (psa_hash_finish(&o2, (uint8_t*)P2, (size_t)dl, &m) != PSA_SUCCESS) return ST_INV_PARAM;
    } else memcpy((void*)P2, in, (size_t)dl);
   
    return ST_OK;
}
static uint64_t f_BCryptHash(struct w_proz* w, struct interrupt_frame* f) {   /* (hAlg, pbSecret, cbSecret, pbInput, cbInput, pbOutput, cbOutput) */
    struct cng* a = hol(P1, O_ALG); psa_algorithm_t pa; int dl, blk; static struct cng ps_alg; int pal = 0;
    if (!a) {   /* Pseudo-Handles BCRYPT_SHA1/256/384/512_ALG_HANDLE (0x31/0x41/0x51/0x61, HMAC +0x08) */
        uint64_t h = P1;
        if ((h & ~0x8ull) == 0x31) pal = AL_SHA1; else if ((h & ~0x8ull) == 0x41) pal = AL_SHA256; else if ((h & ~0x8ull) == 0x51) pal = AL_SHA384; else if ((h & ~0x8ull) == 0x61) pal = AL_SHA512;
        if (!pal) return ST_INV_HANDLE;
        memset(&ps_alg, 0, sizeof ps_alg); ps_alg.alg = pal; ps_alg.hmac = (h & 8) != 0; a = &ps_alg;
    }
    if (hash_alg(a->alg, &pa, &dl, &blk)) return ST_NOT_SUPP;
    uint32_t sl = (uint32_t)P3, il = (uint32_t)P5, ol = (uint32_t)P7; uint64_t out = P6;
    if (!psa_start() || (sl && !wl(w, P2, sl)) || (il && !wl(w, P4, il)) || ol < (uint32_t)dl || !wl(w, out, (uint64_t)dl)) return ST_INV_PARAM;
    size_t n = 0;
    if (!a->hmac && !sl) return psa_hash_compute(pa, (const uint8_t*)P4, il, (uint8_t*)out, (size_t)dl, &n) == PSA_SUCCESS ? ST_OK : ST_INV_PARAM;
    uint8_t k[128]; memset(k, 0, sizeof k);
    if (sl > (uint32_t)blk) { if (psa_hash_compute(pa, (const uint8_t*)P2, sl, k, sizeof k, &n) != PSA_SUCCESS) return ST_NO_MEM; }
    else if (sl) memcpy(k, (const void*)P2, sl);
    uint8_t pad[128], in[64]; size_t m;
    psa_hash_operation_t o1 = psa_hash_operation_init();
    for (int i = 0; i < blk; i++) pad[i] = k[i] ^ 0x36;
    if (psa_hash_setup(&o1, pa) != PSA_SUCCESS) return ST_NO_MEM;
    psa_hash_update(&o1, pad, (size_t)blk); if (il) psa_hash_update(&o1, (const uint8_t*)P4, il);
    if (psa_hash_finish(&o1, in, sizeof in, &m) != PSA_SUCCESS) return ST_INV_PARAM;
    psa_hash_operation_t o2 = psa_hash_operation_init();
    for (int i = 0; i < blk; i++) pad[i] = k[i] ^ 0x5C;
    if (psa_hash_setup(&o2, pa) != PSA_SUCCESS) return ST_NO_MEM;
    psa_hash_update(&o2, pad, (size_t)blk); psa_hash_update(&o2, in, m);
    return psa_hash_finish(&o2, (uint8_t*)out, (size_t)dl, &m) == PSA_SUCCESS ? ST_OK : ST_INV_PARAM;
}
static uint64_t f_BCryptDestroyHash(struct w_proz* w, struct interrupt_frame* f) { (void)w; if (!hol(P1, O_HASH)) return ST_INV_HANDLE; frei(P1); return ST_OK; }

/* ─── oeffentliche Schluessel ─── */
static const uint8_t* be_ohne_null(const uint8_t* p, uint32_t* n) { while (*n > 1 && *p == 0) { p++; (*n)--; } return p; }
static int der_laenge(uint8_t* o, uint32_t l) { if (l < 128) { o[0] = (uint8_t)l; return 1; } if (l < 256) { o[0] = 0x81; o[1] = (uint8_t)l; return 2; } o[0] = 0x82; o[1] = (uint8_t)(l >> 8); o[2] = (uint8_t)l; return 3; }
static uint32_t der_int(uint8_t* o, const uint8_t* v, uint32_t n) {   /* INTEGER aus vorzeichenloser Big-Endian-Zahl */
    v = be_ohne_null(v, &n); int pad = (v[0] & 0x80) != 0; uint32_t k = 0;
    o[k++] = 0x02; k += (uint32_t)der_laenge(o + k, n + (uint32_t)pad); if (pad) o[k++] = 0; memcpy(o + k, v, n); return k + n;
}
/* Rueckgabe: 0 ok. Setzt c->der/derl, bits, ec_bits, alg */
static int blob_lesen(struct cng* c, const uint8_t* b, uint32_t n, int* alg_hint) {
    (void)alg_hint;
    if (n < 8) return -1;
    uint32_t magic = *(const uint32_t*)b;
    if (magic == 0x31415352u) {   /* "RSA1": BCRYPT_RSAKEY_BLOB */
        if (n < 24) return -1;
        uint32_t bits = *(const uint32_t*)(b + 4), ce = *(const uint32_t*)(b + 8), cm = *(const uint32_t*)(b + 12);
        if (!ce || !cm || ce > 16 || cm > 1024 || 24 + ce + cm > n) return -1;
        const uint8_t* e = b + 24; const uint8_t* m = e + ce;
        uint8_t* d = kmalloc(cm + ce + 32); if (!d) return -2;
        uint8_t* q = d + 8; q[0] = 0;   /* Platz fuer SEQUENCE-Kopf hinten anfuegen */
        uint32_t k = der_int(d + 8, m, cm); k += der_int(d + 8 + k, e, ce);
        uint8_t kopf[4]; int hl = 1 + der_laenge(kopf + 1, k); kopf[0] = 0x30;
        memmove(d + 8 - hl, kopf, (size_t)hl); memmove(d, d + 8 - hl, (size_t)hl + k);
        c->der = d; c->derl = (uint32_t)hl + k; c->alg = AL_RSA; c->bits = (int)bits; c->ec_bits = 0;
        return 0;
    }
    if (magic == 0x31534345u || magic == 0x33534345u || magic == 0x35534345u ||     /* ECS1/3/5 = ECDSA_PUBLIC_P256/384/521 */
        magic == 0x314B4345u || magic == 0x334B4345u || magic == 0x354B4345u) {      /* ECK1/3/5 = ECDH_PUBLIC_* (nur lesen) */
        uint32_t cb = *(const uint32_t*)(b + 4);
        if (!cb || cb > 66 || 8 + 2 * cb > n) return -1;
        uint8_t* d = kmalloc(1 + 2 * cb); if (!d) return -2;
        d[0] = 4; memcpy(d + 1, b + 8, 2 * cb);
        c->der = d; c->derl = 1 + 2 * cb; c->alg = AL_ECDSA; c->ec_bits = cb == 32 ? 256 : cb == 48 ? 384 : 521; c->bits = c->ec_bits;
        return 0;
    }
    return -1;
}
static uint64_t schluessel_import(struct w_proz* w, uint64_t pblob, uint32_t cb, uint64_t pout, uint64_t* hout, int ncrypt) {
    if (!wl(w, pout, hsz(w)) || !wl(w, pblob, cb)) return ncrypt ? NTE_BAD_DATA : ST_INV_PARAM;
    struct cng* c; uint64_t h = neu(O_KEY, &c); if (!h) return ncrypt ? NTE_NO_MEM : ST_NO_MEM;
    int r = blob_lesen(c, (const uint8_t*)pblob, cb, 0);
    if (r) { frei(h); return r == -2 ? (ncrypt ? NTE_NO_MEM : ST_NO_MEM) : (ncrypt ? NTE_NOT_SUPP : ST_NOT_SUPP); }
    c->blob = kmalloc(cb); if (c->blob) { memcpy(c->blob, (const void*)pblob, cb); c->blobl = cb; }
    *hout = h; return 0;
}
static uint64_t f_BCryptImportKeyPair(struct w_proz* w, struct interrupt_frame* f) {   /* (hAlg, hImportKey, pszBlobType, phKey, pbInput, cbInput, flags) */
    char t[40]; if (!hol(P1, O_ALG)) return ST_INV_HANDLE;
    if (P2) return ST_NOT_SUPP;
    if (w_wstr(w, P3, t, sizeof t) < 0) return ST_INV_PARAM;
    if (strcmp(t, "RSAPUBLICBLOB") && strcmp(t, "ECCPUBLICBLOB")) return ST_NOT_SUPP;   /* nur oeffentliche Schluessel */
    uint64_t h = 0; uint64_t st = schluessel_import(w, P5, (uint32_t)P6, P4, &h, 0);
    if (st) return st;
    puth(w, P4, h); return ST_OK;
}
static uint64_t f_BCryptDestroyKey(struct w_proz* w, struct interrupt_frame* f) { (void)w; if (!hol(P1, O_KEY)) return ST_INV_HANDLE; frei(P1); return ST_OK; }
static uint64_t f_BCryptExportKey(struct w_proz* w, struct interrupt_frame* f) {   /* (hKey, hExport, type, out, cb, pcb, flags) */
    struct cng* c = hol(P1, O_KEY); if (!c) return ST_INV_HANDLE;
    if (!c->blob) return ST_NOT_SUPP;
    if (!wl(w, P6, 4)) return ST_INV_PARAM;
    *(uint32_t*)P6 = c->blobl;
    if (!P4) return ST_OK;
    if ((uint32_t)P5 < c->blobl || !wl(w, P4, c->blobl)) return ST_BUF_SMALL;
    memcpy((void*)P4, c->blob, c->blobl); return ST_OK;
}
static uint64_t f_BCryptGenerateKeyPair(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return ST_NOT_SUPP; }   /* keine privaten Schluessel */
static uint64_t f_BCryptFinalizeKeyPair(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return ST_NOT_SUPP; }

/* ─── Signatur pruefen ─── */
static int hash_nach_name(struct w_proz* w, uint64_t p, psa_algorithm_t* pa) {
    char n[24]; int ecb, dl, blk; if (alg_name(w, p, n, sizeof n) < 0) return -1;
    int a = name_alg(n, &ecb); return hash_alg(a, pa, &dl, &blk);
}
static psa_algorithm_t hash_nach_laenge(uint32_t l) {
    switch (l) { case 20: return PSA_ALG_SHA_1; case 28: return PSA_ALG_SHA_224; case 32: return PSA_ALG_SHA_256; case 48: return PSA_ALG_SHA_384; case 64: return PSA_ALG_SHA_512; }
    return 0;
}
/* 0 = gueltig, 1 = Signatur falsch, 2 = nicht unterstuetzt/Fehler */
static int verifizieren(struct w_proz* w, struct cng* k, uint64_t pad, const uint8_t* h, uint32_t hl, const uint8_t* s, uint32_t sl, uint32_t flags) {
    if (!psa_start()) return 2;
    psa_key_attributes_t at = PSA_KEY_ATTRIBUTES_INIT; psa_algorithm_t alg; psa_key_id_t id = 0;
    if (k->alg == AL_RSA) {
        psa_algorithm_t ha;
        if (flags & 0x2) {   /* BCRYPT_PAD_PKCS1: BCRYPT_PKCS1_PADDING_INFO { pszAlgId } */
            uint64_t pn = hsz(w) == 8 ? *(uint64_t*)pad : *(uint32_t*)pad;
            if (!pad || !wl(w, pad, (uint64_t)hsz(w))) return 2;
            if (!pn) alg = PSA_ALG_RSA_PKCS1V15_SIGN_RAW;
            else { if (hash_nach_name(w, pn, &ha)) return 2; alg = PSA_ALG_RSA_PKCS1V15_SIGN(ha); }
        } else if (flags & 0x8) {   /* BCRYPT_PAD_PSS: { pszAlgId, cbSalt } */
            if (!pad || !wl(w, pad, (uint64_t)hsz(w) * 2)) return 2;
            uint64_t pn = hsz(w) == 8 ? *(uint64_t*)pad : *(uint32_t*)pad;
            if (hash_nach_name(w, pn, &ha)) return 2;
            alg = PSA_ALG_RSA_PSS_ANY_SALT(ha);
        } else return 2;
        psa_set_key_type(&at, PSA_KEY_TYPE_RSA_PUBLIC_KEY);
    } else if (k->alg == AL_ECDSA) {
        alg = PSA_ALG_ECDSA_ANY;   /* Signatur r||s (feste Laenge), wie bei PSA */
        (void)hash_nach_laenge;
        psa_set_key_type(&at, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
        psa_set_key_bits(&at, (size_t)k->ec_bits);
    } else return 2;
    psa_set_key_usage_flags(&at, PSA_KEY_USAGE_VERIFY_HASH);
    psa_set_key_algorithm(&at, alg);
    if (psa_import_key(&at, k->der, k->derl, &id) != PSA_SUCCESS) return 2;
    psa_status_t st = psa_verify_hash(id, alg, h, hl, s, sl);
    psa_destroy_key(id);
    return st == PSA_SUCCESS ? 0 : (st == PSA_ERROR_INVALID_SIGNATURE ? 1 : 1);
}
static uint64_t f_BCryptVerifySignature(struct w_proz* w, struct interrupt_frame* f) {   /* (hKey, pad, pbHash, cbHash, pbSig, cbSig, flags) */
    struct cng* k = hol(P1, O_KEY); if (!k) return ST_INV_HANDLE;
    uint32_t hl = (uint32_t)P4, sl = (uint32_t)P6;
    if (!wl(w, P3, hl) || !wl(w, P5, sl)) return ST_INV_PARAM;
    int r = verifizieren(w, k, P2, (const uint8_t*)P3, hl, (const uint8_t*)P5, sl, (uint32_t)P7);
    return r == 0 ? ST_OK : r == 1 ? ST_BAD_SIG : ST_NOT_SUPP;
}

/* ─── NCrypt (nur der Pruefpfad fuer oeffentliche Schluessel) ─── */
static uint64_t f_NCryptOpenStorageProvider(struct w_proz* w, struct interrupt_frame* f) {   /* (phProv, name, flags) */
    if (!wl(w, P1, hsz(w))) return NTE_BAD_DATA;
    struct cng* c; uint64_t h = neu(O_PROV, &c); if (!h) return NTE_NO_MEM;
    puth(w, P1, h); return 0;
}
static uint64_t f_NCryptImportKey(struct w_proz* w, struct interrupt_frame* f) {   /* (hProv, hImp, type, params, phKey, pb, cb, flags) */
    char t[40]; if (!hol(P1, O_PROV)) return NTE_BAD_DATA;
    if (P2) return NTE_NOT_SUPP;
    if (w_wstr(w, P3, t, sizeof t) < 0) return NTE_BAD_DATA;
    if (strcmp(t, "RSAPUBLICBLOB") && strcmp(t, "ECCPUBLICBLOB")) return NTE_NOT_SUPP;
    uint64_t h = 0; uint64_t st = schluessel_import(w, P6, (uint32_t)P7, P5, &h, 1);
    if (st) return st;
    puth(w, P5, h); return 0;
}
static uint64_t f_NCryptVerifySignature(struct w_proz* w, struct interrupt_frame* f) {
    struct cng* k = hol(P1, O_KEY); if (!k) return NTE_BAD_DATA;
    uint32_t hl = (uint32_t)P4, sl = (uint32_t)P6;
    if (!wl(w, P3, hl) || !wl(w, P5, sl)) return NTE_BAD_DATA;
    int r = verifizieren(w, k, P2, (const uint8_t*)P3, hl, (const uint8_t*)P5, sl, (uint32_t)P7);
    return r == 0 ? 0 : r == 1 ? NTE_BAD_SIG : NTE_NOT_SUPP;
}
static uint64_t f_NCryptGetProperty(struct w_proz* w, struct interrupt_frame* f) {   /* (h, name, out, cb, pcb, flags) */
    char n[40]; struct cng* c = hol(P1, O_KEY); if (!c) return NTE_BAD_DATA;
    if (w_wstr(w, P2, n, sizeof n) < 0 || !wl(w, P5, 4)) return NTE_BAD_DATA;
    if (!strcmp(n, "Length")) {
        *(uint32_t*)P5 = 4; if (!P3) return 0; if ((uint32_t)P4 < 4 || !wl(w, P3, 4)) return 0x80090028u; *(uint32_t*)P3 = (uint32_t)c->bits; return 0;
    }
    const char* v = 0;
    if (!strcmp(n, "Algorithm Group")) v = c->alg == AL_RSA ? "RSA" : "ECDSA";
    else if (!strcmp(n, "Algorithm Name")) v = c->alg == AL_RSA ? "RSA" : c->ec_bits == 256 ? "ECDSA_P256" : c->ec_bits == 384 ? "ECDSA_P384" : "ECDSA_P521";
    else if (!strcmp(n, "ECCCurveName") && c->alg == AL_ECDSA) v = c->ec_bits == 256 ? "nistP256" : c->ec_bits == 384 ? "nistP384" : "nistP521";
    if (!v) return NTE_NOT_SUPP;
    uint32_t l = (uint32_t)(strlen(v) + 1) * 2; *(uint32_t*)P5 = l;
    if (!P3) return 0; if ((uint32_t)P4 < l || !wl(w, P3, l)) return 0x80090028u;
    for (uint32_t i = 0; i * 2 < l; i++) ((uint16_t*)P3)[i] = (uint16_t)(unsigned char)v[i];
    return 0;
}
static uint64_t f_NCryptFreeObject(struct w_proz* w, struct interrupt_frame* f) { (void)w; if (hol(P1, 0)) frei(P1); return 0; }
static uint64_t f_NCryptDeleteKey(struct w_proz* w, struct interrupt_frame* f) { (void)w; if (hol(P1, O_KEY)) frei(P1); return 0; }

const struct w_api w_api_cng[] = {
    A(BCryptOpenAlgorithmProvider), A(BCryptCloseAlgorithmProvider), A(BCryptGetProperty),
    A(BCryptCreateHash), A(BCryptHashData), A(BCryptFinishHash), A(BCryptDestroyHash), A(BCryptHash),
    A(BCryptImportKeyPair), A(BCryptDestroyKey), A(BCryptExportKey), A(BCryptGenerateKeyPair), A(BCryptFinalizeKeyPair), A(BCryptVerifySignature),
    A(NCryptOpenStorageProvider), A(NCryptImportKey), A(NCryptVerifySignature), A(NCryptGetProperty), A(NCryptFreeObject), A(NCryptDeleteKey),
};
const int w_api_cng_n = (int)(sizeof w_api_cng / sizeof w_api_cng[0]);
