/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_SB_H
#define VMPC_SB_H
/*
 * vmpc_sb.h - Secure Boot der eigenen UEFI-Firmware.
 *
 *  - Schluesseldatenbanken PK, KEK (Standard-Variablen-GUID) sowie db, dbx (Image-Security-Database-GUID) als Signaturlisten (ESL)
 *  - SetupMode / SecureBoot / AuditMode / DeployedMode (nur lesbar), SignatureSupport
 *  - beglaubigte Schreibzugriffe (EFI_VARIABLE_AUTHENTICATION_2, PKCS#7): PK im Setup-Modus mit eigener Signatur, KEK mit PK,
 *    db/dbx mit KEK oder PK; Anhaengen (APPEND_WRITE) und Loeschen des PK
 *  - Pruefung beim Laden von Programmen: dbx (Hash, Zertifikat, Zertifikats-Hash) -> db (Programm-Hash oder Signaturkette)
 *  - Schluesseldatei des Benutzers ("W95SBK01"-Buendel) wird beim ersten Start eingetragen, solange noch kein PK vorhanden ist
 * Grenzen: kein Zeitstempelvergleich (Ruecksetzschutz), keine Pruefung der Zertifikatsgueltigkeitsdauer, nur RSA (bis 4096 Bit),
 * Hashes SHA-256 in db/dbx; Zertifikate von Microsoft sind nicht eingebaut und muessen als Schluesseldatei bereitgestellt werden.
 */
#include "vmcrypto.h"

#define E_SECURITY EFI_ERR(26)
GUID(G_IMGSEC, 0xd719b2cbu, 0x3d3a, 0x4596, 0xa3, 0xbc, 0xda, 0xd0, 0x0e, 0x67, 0x65, 0x6f);
GUID(G_CERT_X509, 0xa5c059a1u, 0x94e4, 0x4aa7, 0x87, 0xb5, 0xab, 0x15, 0x5c, 0x2b, 0xf0, 0x72);
GUID(G_CERT_SHA256, 0xc1c41626u, 0x504c, 0x4092, 0xac, 0xa9, 0x41, 0xf9, 0x36, 0x93, 0x43, 0x28);
GUID(G_CERT_X509_SHA256, 0x3bd2a492u, 0x96c0, 0x4079, 0xb4, 0x20, 0xfc, 0xf9, 0x8e, 0xf1, 0x03, 0xed);
GUID(G_CERT_PKCS7, 0x4aafd29du, 0x68df, 0x49ee, 0x8a, 0xa9, 0x34, 0x7d, 0x37, 0x56, 0x65, 0xa7);

#define SB_ATTR_NV 1u
#define SB_ATTR_APPEND 0x40u
#define SB_ATTR_AUTH 0x20u

/* ---- Variablen lesen ---- */
static int sb_var(vm_uefi* u, const char* name, const uint8_t* g, const uint8_t** d, uint32_t* n) {
    uint16_t w[24]; fw_ascii_ucs(name, w); uint32_t o;
    if (!fw_var_suche(u, w, fw_ucs_len(w), g, &o)) return 0;
    uint32_t nl, dl; __builtin_memcpy(&nl, u->vars + o, 4); __builtin_memcpy(&dl, u->vars + o + 4, 4);
    *d = u->vars + o + 28 + 2 * nl; *n = dl; return 1;
}
static int sb_name_ist(const uint16_t* nm, int nl, const char* s) {
    int i = 0; for (; s[i]; i++) if (i >= nl || nm[i] != (uint16_t)(uint8_t)s[i]) return 0;
    return i == nl;
}

/* ---- Signaturlisten ---- */
static uint32_t sb_l32(const uint8_t* p) { return vc_le32(p); }
/* Signaturlisten pruefen: lueckenlos und stimmig */
static int sb_esl_ok(const uint8_t* e, uint32_t len) {
    uint32_t o = 0;
    while (o < len) {
        if (len - o < 28) return 0;
        uint32_t sz = sb_l32(e + o + 16), hs = sb_l32(e + o + 20), ss = sb_l32(e + o + 24);
        if (sz < 28 || sz > len - o || hs > sz - 28 || ss < 16) return 0;
        if ((sz - 28 - hs) % ss) return 0;
        o += sz;
    }
    return 1;
}
typedef int (*sb_fn)(void* ctx, const uint8_t* typ, const uint8_t* dat, uint32_t n);   /* dat: Daten ohne Eigentuemer-GUID; Rueckgabe != 0 beendet */
static int sb_esl_fuer(const uint8_t* e, uint32_t len, sb_fn f, void* ctx) {
    uint32_t o = 0;
    while (o + 28 <= len) {
        uint32_t sz = sb_l32(e + o + 16), hs = sb_l32(e + o + 20), ss = sb_l32(e + o + 24);
        if (sz < 28 || sz > len - o || ss < 16 || hs > sz - 28) return 0;
        for (uint32_t p = o + 28 + hs; p + ss <= o + sz; p += ss) { int r = f(ctx, e + o, e + p + 16, ss - 16); if (r) return r; }
        o += sz;
    }
    return 0;
}
typedef struct { vc_zert* z; int n, max; } sb_zctx;
static int sb_cb_zert(void* c, const uint8_t* typ, const uint8_t* d, uint32_t n) {
    sb_zctx* x = (sb_zctx*)c; if (!vm_guid_gl(typ, G_CERT_X509) || x->n >= x->max) return 0;
    x->z[x->n].der = d; x->z[x->n].len = n; x->n++; return 0;
}
static void sb_zerte(vm_uefi* u, const char* name, const uint8_t* g, sb_zctx* x) {
    const uint8_t* d; uint32_t n; if (sb_var(u, name, g, &d, &n)) sb_esl_fuer(d, n, sb_cb_zert, x);
}
typedef struct { const uint8_t* h; } sb_hctx;
static int sb_cb_hash(void* c, const uint8_t* typ, const uint8_t* d, uint32_t n) {
    return vm_guid_gl(typ, G_CERT_SHA256) && n >= 32 && !__builtin_memcmp(d, ((sb_hctx*)c)->h, 32);
}
static int sb_hash_in(vm_uefi* u, const char* name, const uint8_t* g, const uint8_t* h32) {
    const uint8_t* d; uint32_t n; sb_hctx c = { h32 };
    return sb_var(u, name, g, &d, &n) && sb_esl_fuer(d, n, sb_cb_hash, &c);
}
typedef struct { const uint8_t* der; uint32_t len; uint8_t tbs[32]; } sb_wctx;
static int sb_cb_widerruf(void* c, const uint8_t* typ, const uint8_t* d, uint32_t n) {
    sb_wctx* x = (sb_wctx*)c;
    if (vm_guid_gl(typ, G_CERT_X509)) return n == x->len && !__builtin_memcmp(d, x->der, n);
    if (vm_guid_gl(typ, G_CERT_X509_SHA256)) return n >= 32 && !__builtin_memcmp(d, x->tbs, 32);
    return 0;
}
static int sb_widerrufen(vm_uefi* u, const uint8_t* der, uint32_t len) {
    const uint8_t* d; uint32_t n; if (!sb_var(u, "dbx", G_IMGSEC, &d, &n)) return 0;
    static vc_x509 x; sb_wctx c; c.der = der; c.len = len; __builtin_memset(c.tbs, 0, 32);
    if (vc_x509_lesen(&x, der, len)) vc_hash(2, x.tbs.p, x.tbs.n, c.tbs);
    return sb_esl_fuer(d, n, sb_cb_widerruf, &c);
}

/* ---- Zustandsvariablen ---- */
static void sb_var_flucht(vm_uefi* u, const char* name, uint8_t v) {
    uint16_t w[24]; fw_ascii_ucs(name, w); fw_var_setzen(u, w, fw_ucs_len(w), G_GLOBALVAR, 6, &v, 1);
}
static void fw_sb_status(vm_uefi* u) {
    const uint8_t* d; uint32_t n; int pk = sb_var(u, "PK", G_GLOBALVAR, &d, &n) && n > 0;
    u->sb_an = pk;
    sb_var_flucht(u, "SetupMode", pk ? 0 : 1); sb_var_flucht(u, "SecureBoot", pk ? 1 : 0);
    sb_var_flucht(u, "AuditMode", 0); sb_var_flucht(u, "DeployedMode", 0);
    uint8_t ss[32]; __builtin_memcpy(ss, G_CERT_SHA256, 16); __builtin_memcpy(ss + 16, G_CERT_X509, 16);
    uint16_t w[24]; fw_ascii_ucs("SignatureSupport", w); fw_var_setzen(u, w, fw_ucs_len(w), G_GLOBALVAR, 6, ss, 32);
}

/* ---- Programme pruefen ---- */
static uint64_t fw_sb_bild_pruefen(vm_uefi* u, const uint8_t* im, uint32_t sz) {
    if (!u->sb_an) return 0;
    if (!im) return E_SECURITY;
    uint8_t h256[32], hh[64]; const uint8_t* sg; uint32_t sl;
    if (!vc_pe_hash(im, sz, 2, hh, &sg, &sl)) return E_SECURITY;
    __builtin_memcpy(h256, hh, 32);
    if (sb_hash_in(u, "dbx", G_IMGSEC, h256)) return E_SECURITY;
    static vc_zert tz[VC_VERTRAUEN_MAX]; sb_zctx zc = { tz, 0, VC_VERTRAUEN_MAX };
    sb_zerte(u, "db", G_IMGSEC, &zc);
    uint32_t off = 0;
    while (sg && off + 8 <= sl) {
        uint32_t dl = vc_le32(sg + off); uint16_t typ = vc_le16(sg + off + 6);
        if (dl < 8 || dl > sl - off) break;
        if (typ == 2) {
            static vc_p7 p7;
            if (vc_p7_pruefen(sg + off + 8, dl - 8, 0, 0, tz, zc.n, &p7) && p7.digest_alg && p7.digest) {
                uint8_t ph[64];
                if (vc_pe_hash(im, sz, p7.digest_alg, ph, 0, 0) && p7.digest_len == (uint32_t)vc_hash_len(p7.digest_alg) && !__builtin_memcmp(ph, p7.digest, p7.digest_len)) {
                    int wid = 0;
                    for (int i = 0; i < p7.kette_n; i++) if (sb_widerrufen(u, p7.kette[i].der, p7.kette[i].len)) wid = 1;
                    if (wid) return E_SECURITY;
                    if (p7.vertraut) return 0;
                }
            }
        }
        off = (off + dl + 7) & ~7u;
    }
    if (sb_hash_in(u, "db", G_IMGSEC, h256)) return 0;
    return E_SECURITY;
}

/* ---- beglaubigtes Schreiben ---- */
static uint8_t sb_puf[70000];                          /* Arbeitspuffer: signierte Daten, danach neuer Variableninhalt */
static uint64_t fw_sb_setvar(vm_uefi* u, const uint16_t* nm, int nl, const uint8_t* g, uint32_t at, const uint8_t* d, uint32_t dl, int* beh) {
    int glob = vm_guid_gl(g, G_GLOBALVAR), isec = vm_guid_gl(g, G_IMGSEC);
    int ist_pk = glob && sb_name_ist(nm, nl, "PK"), ist_kek = glob && sb_name_ist(nm, nl, "KEK");
    int ist_db = isec && (sb_name_ist(nm, nl, "db") || sb_name_ist(nm, nl, "dbx"));
    *beh = 0;
    if (glob && (sb_name_ist(nm, nl, "SecureBoot") || sb_name_ist(nm, nl, "SetupMode") || sb_name_ist(nm, nl, "AuditMode") ||
                 sb_name_ist(nm, nl, "DeployedMode") || sb_name_ist(nm, nl, "SignatureSupport"))) { *beh = 1; return E_WRITE_PROT; }
    if (!ist_pk && !ist_kek && !ist_db) return 0;
    *beh = 1;
    if (!(at & SB_ATTR_AUTH)) return E_INVALID;
    if (dl < 40) return E_SECURITY;
    uint32_t wl = vc_le32(d + 16);
    if (wl < 24 || wl > dl - 16 || vc_le16(d + 20) != 0x0200 || vc_le16(d + 22) != 0x0EF1 || __builtin_memcmp(d + 24, G_CERT_PKCS7, 16)) return E_SECURITY;
    if (d[7] || vc_le32(d + 8) || vc_le16(d + 12) || d[14] || d[15]) return E_SECURITY;       /* Pad1, Nanosekunde, Zeitzone, Sommerzeit, Pad2 */
    const uint8_t* p7 = d + 40; uint32_t p7l = wl - 24; const uint8_t* pay = d + 16 + wl; uint32_t pl = dl - 16 - wl;
    int anh = (at & SB_ATTR_APPEND) != 0;
    if (pl && !sb_esl_ok(pay, pl)) return E_INVALID;
    if (ist_pk && anh) return E_INVALID;
    const uint8_t* pkd; uint32_t pkn; int setup = !(sb_var(u, "PK", G_GLOBALVAR, &pkd, &pkn) && pkn > 0);
    static vc_zert tz[VC_VERTRAUEN_MAX]; sb_zctx zc = { tz, 0, VC_VERTRAUEN_MAX };
    int pruefen = 1;
    if (ist_pk) { if (setup) { if (pl) sb_esl_fuer(pay, pl, sb_cb_zert, &zc); else pruefen = 0; } else sb_zerte(u, "PK", G_GLOBALVAR, &zc); }
    else if (ist_kek) { if (setup) pruefen = 0; else sb_zerte(u, "PK", G_GLOBALVAR, &zc); }
    else { if (setup) pruefen = 0; else { sb_zerte(u, "PK", G_GLOBALVAR, &zc); sb_zerte(u, "KEK", G_GLOBALVAR, &zc); } }
    if (pruefen) {
        uint8_t* sd = sb_puf; uint32_t sn = 0;
        if (2u * (uint32_t)nl + 16 + 4 + 16 + pl > sizeof sb_puf) return E_NO_RES;
        __builtin_memcpy(sd, nm, 2u * (uint32_t)nl); sn = 2u * (uint32_t)nl;
        __builtin_memcpy(sd + sn, g, 16); sn += 16; __builtin_memcpy(sd + sn, &at, 4); sn += 4;
        __builtin_memcpy(sd + sn, d, 16); sn += 16; if (pl) __builtin_memcpy(sd + sn, pay, pl); sn += pl;
        static vc_p7 o;
        if (!vc_p7_pruefen(p7, p7l, sd, sn, tz, zc.n, &o) || !o.vertraut) return E_SECURITY;
    }
    /* uebernehmen */
    uint8_t* neu = sb_puf; uint32_t nn = 0; const uint8_t* od; uint32_t on;
    if (anh && sb_var(u, nm[0] == 'P' || nm[0] == 'K' ? (ist_pk ? "PK" : "KEK") : (sb_name_ist(nm, nl, "db") ? "db" : "dbx"), g, &od, &on)) {
        if (on + pl > sizeof sb_puf) return E_NO_RES; __builtin_memcpy(neu, od, on); nn = on;
    }
    if (nn + pl > sizeof sb_puf) return E_NO_RES;
    __builtin_memcpy(neu + nn, pay, pl); nn += pl;
    uint32_t sa = (at & ~(SB_ATTR_APPEND)) | SB_ATTR_NV;
    if (!nn) fw_var_setzen(u, nm, nl, g, 0, neu, 0);
    else if (!fw_var_setzen(u, nm, nl, g, sa, neu, nn)) return E_NO_RES;
    fw_sb_status(u);
    return EFI_OK;
}

/* ---- Schluesseldatei des Benutzers ("W95SBK01": Name[4], Laenge[4], Signaturliste) ---- */
static void fw_sb_buendel(vm_uefi* u, const uint8_t* b, uint32_t n) {
    const uint8_t* d; uint32_t dn;
    if (!b || n < 8 || __builtin_memcmp(b, "W95SBK01", 8)) return;
    if (sb_var(u, "PK", G_GLOBALVAR, &d, &dn) && dn > 0) return;           /* schon eingetragen: Schluessel nicht ueberschreiben */
    uint32_t o = 8;
    while (o + 8 <= n) {
        uint32_t l = vc_le32(b + o + 4); const uint8_t* nm = b + o; o += 8;
        if (l > n - o || !sb_esl_ok(b + o, l)) break;
        const char* nam = 0; const uint8_t* g = G_GLOBALVAR;
        if (!__builtin_memcmp(nm, "PK  ", 4)) nam = "PK"; else if (!__builtin_memcmp(nm, "KEK ", 4)) nam = "KEK";
        else if (!__builtin_memcmp(nm, "db  ", 4)) { nam = "db"; g = G_IMGSEC; } else if (!__builtin_memcmp(nm, "dbx ", 4)) { nam = "dbx"; g = G_IMGSEC; }
        if (nam && l) { uint16_t w[24]; fw_ascii_ucs(nam, w); fw_var_setzen(u, w, fw_ucs_len(w), g, 0x27, b + o, l); }
        o += l;
    }
}
#endif
