/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: CRYPT32-Zertifikatsfunktionen (Nov 2026).
 *
 * Programme mit eigener TLS-Umsetzung (Steam, viele Spiele-Starter, Qt/OpenSSL-Programme mit "Windows-Speicher") fragen
 * Windows nur noch: "ist diese Kette vertrauenswuerdig?" -- CertCreateCertificateContext, ein Speicher fuer die
 * Zwischenzertifikate (CertOpenStore + CertAddCertificateContextToStore), dann CertGetCertificateChain und die
 * Fehlerbits in TrustStatus. Vorher meldeten diese Funktionen nur Fehler -> Steam: "needs to be online".
 *
 * Die Pruefung selbst macht tls_kette_pruefen() (tls.c, mbedTLS) gegen dieselbe Vertrauensbasis wie der Browser.
 * Alle Strukturen liegen im Speicher des Programms und werden fuer 32 Bit (PE32) und x64 im jeweiligen Layout geschrieben
 * (Layout-Beschreibung als Zeichenkette, siehe lay()). Sperrlisten (CRL/OCSP) gibt es nicht: wird eine Sperrpruefung
 * verlangt, steht in der Kette ehrlich "Sperrstatus unbekannt, offline" (wie bei Windows ohne Netz zur Sperrliste).
 */
#include "windows_abi.h"
#include "tls.h"
#include "vfs.h"
#include "heap.h"
#include "serial.h"
#include "string.h"
#include "psa/crypto.h"

#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return p && w_uok(w, p, n); }

#define E_INVALIDARG   0x80070057u
#define CRYPT_E_ASN1   0x8009310Bu
#define CRYPT_E_NOTFND 0x80092004u
#define C_MAGIC 0x43353957u   /* "W95C" Kopf vor jedem Zertifikatskontext */
#define S_MAGIC 0x53353957u   /* "W95S" Speicher */
#define K_MAGIC 0x4B353957u   /* "W95K" Kette */
#define S_MAX 256   /* Systemspeicher "ROOT" traegt die ganze Vertrauensbasis (rund 150 Wurzeln) */

/* ─── Layout: 'd' = DWORD, 'p' = Zeiger (4/8 Byte), 'A' = auf Zeigergroesse ausrichten (Anfang/Ende einer Unterstruktur
 * mit Zeigern). offs[] bekommt die Lage jedes d/p in Reihenfolge; Rueckgabe = Groesse (auf Zeigergroesse aufgerundet). */
static int lay(const char* fmt, int ps, int* offs) {
    int o = 0, k = 0;
    for (; *fmt; fmt++) {
        if (*fmt == 'd') { o = (o + 3) & ~3; offs[k++] = o; o += 4; }
        else if (*fmt == 'p') { o = (o + ps - 1) & ~(ps - 1); offs[k++] = o; o += ps; }
        else if (*fmt == 'A') o = (o + ps - 1) & ~(ps - 1);
    }
    return (o + ps - 1) & ~(ps - 1);
}
static void put32(uint64_t b, int off, uint32_t v) { *(uint32_t*)(b + (uint64_t)off) = v; }
static void putp(int ps, uint64_t b, int off, uint64_t v) { if (ps == 4) *(uint32_t*)(b + (uint64_t)off) = (uint32_t)v; else *(uint64_t*)(b + (uint64_t)off) = v; }
static uint64_t getp(int ps, uint64_t b, int off) { return ps == 4 ? *(uint32_t*)(b + (uint64_t)off) : *(uint64_t*)(b + (uint64_t)off); }

/* CERT_CONTEXT, CERT_INFO, CERT_CHAIN_ELEMENT, CERT_SIMPLE_CHAIN, CERT_CHAIN_CONTEXT */
static const char* L_CTX   = "dpdpp";
static const char* L_INFO  = "d" "AdpA" "ApdpA" "AdpA" "dd" "dd" "AdpA" "ApdpA" "AdpdA" "AdpdA" "AdpdA" "dp";
static const char* L_ELEM  = "dpddpppp";
static const char* L_SIMPLE= "ddddppdd";
static const char* L_CHAIN = "ddddpdpddddddd";

/* ─── kleine DER-Hilfen (nur fuer CERT_INFO) ─── */
static int der_kopf(const uint8_t* p, uint32_t n, uint32_t* kl, uint32_t* il) {   /* Kopflaenge, Inhaltslaenge */
    if (n < 2) return -1;
    uint32_t l = p[1], k = 2;
    if (l & 0x80) { int m = l & 0x7F; if (m < 1 || m > 3 || n < 2u + (uint32_t)m) return -1; l = 0; for (int i = 0; i < m; i++) l = (l << 8) | p[2 + i]; k += (uint32_t)m; }
    if (k + l > n) return -1;
    *kl = k; *il = l; return 0;
}
/* Element i (0..) einer SEQUENCE: Anfang + Gesamtlaenge */
static int der_teil(const uint8_t* seq, uint32_t n, int i, const uint8_t** ep, uint32_t* el) {
    uint32_t k, l; if (der_kopf(seq, n, &k, &l)) return -1;
    const uint8_t* p = seq + k; uint32_t rest = l;
    for (int j = 0; ; j++) {
        uint32_t k2, l2; if (!rest || der_kopf(p, rest, &k2, &l2)) return -1;
        if (j == i) { *ep = p; *el = k2 + l2; return 0; }
        p += k2 + l2; rest -= k2 + l2;
    }
}
static int tag_zahl(const uint8_t* p, int n) { int v = 0; for (int i = 0; i < n; i++) v = v * 10 + (p[i] - '0'); return v; }
static uint64_t zeit_filetime(const uint8_t* t, uint32_t tl) {   /* UTCTime/GeneralizedTime -> FILETIME (100 ns seit 1601) */
    uint32_t k, l; if (der_kopf(t, tl, &k, &l)) return 0;
    const uint8_t* s = t + k; int jahr, i = 0;
    if (t[0] == 0x17 && l >= 12) { jahr = tag_zahl(s, 2); jahr += jahr < 50 ? 2000 : 1900; i = 2; }
    else if (t[0] == 0x18 && l >= 14) { jahr = tag_zahl(s, 4); i = 4; }
    else return 0;
    int mon = tag_zahl(s + i, 2), tag = tag_zahl(s + i + 2, 2), h = tag_zahl(s + i + 4, 2), mi = tag_zahl(s + i + 6, 2), se = tag_zahl(s + i + 8, 2);
    static const int vor[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    if (mon < 1 || mon > 12) return 0;
    int64_t tage = 0;
    for (int y = 1601; y < jahr; y++) tage += 365 + ((y % 4 == 0 && y % 100) || y % 400 == 0);
    tage += vor[mon - 1] + (tag - 1) + (mon > 2 && ((jahr % 4 == 0 && jahr % 100) || jahr % 400 == 0));
    return (uint64_t)(((tage * 24 + h) * 60 + mi) * 60 + se) * 10000000ULL;
}

/* ─── Zertifikatskontext: [Kopf 16: Magic, Ref, Groesse][CERT_CONTEXT][CERT_INFO][DER][Seriennummer LE][OID-Texte] ─── */
static int oid_text(const uint8_t* o, uint32_t ol, char* aus, int max) {   /* DER-OBJECT IDENTIFIER -> "1.2.840..." */
    uint32_t k, l; if (der_kopf(o, ol, &k, &l) || o[0] != 6 || !l) { aus[0] = 0; return 0; }
    const uint8_t* p = o + k; int n = 0; uint32_t v = 0; int erst = 1;
    char z[12];
    for (uint32_t i = 0; i < l; i++) {
        v = (v << 7) | (p[i] & 0x7F);
        if (p[i] & 0x80) continue;
        uint32_t a[2]; int m = 1;
        if (erst) { a[0] = v < 80 ? v / 40 : 2; a[1] = v < 80 ? v % 40 : v - 80; m = 2; erst = 0; } else a[0] = v;
        for (int j = 0; j < m; j++) {
            int zl = 0; uint32_t x = a[j]; do { z[zl++] = (char)('0' + x % 10); x /= 10; } while (x);
            if (n && n < max - 1) aus[n++] = '.';
            while (zl && n < max - 1) aus[n++] = z[--zl];
        }
        v = 0;
    }
    aus[n] = 0; return n;
}

static uint64_t ktx_neu(struct w_proz* w, const uint8_t* der, uint32_t dl, uint64_t store) {
    int ps = w->pe32 ? 4 : 8, oc[8], oi[32];
    int sc = lay(L_CTX, ps, oc), si = lay(L_INFO, ps, oi);
    /* TBSCertificate zerlegen (Version [0] ist optional) */
    const uint8_t* tbs; uint32_t tl;
    if (der_teil(der, dl, 0, &tbs, &tl)) return 0;
    const uint8_t* e0; uint32_t e0l; if (der_teil(tbs, tl, 0, &e0, &e0l)) return 0;
    int basis = 0, version = 0;
    if (e0[0] == 0xA0) { basis = 1; uint32_t k, l; if (!der_kopf(e0, e0l, &k, &l) && l >= 3) version = e0[k + 2]; }
    const uint8_t *ser, *alg, *iss, *gilt, *sub, *spki; uint32_t serl, algl, issl, giltl, subl, spkil;
    if (der_teil(tbs, tl, basis + 0, &ser, &serl) || der_teil(tbs, tl, basis + 1, &alg, &algl) || der_teil(tbs, tl, basis + 2, &iss, &issl) ||
        der_teil(tbs, tl, basis + 3, &gilt, &giltl) || der_teil(tbs, tl, basis + 4, &sub, &subl) || der_teil(tbs, tl, basis + 5, &spki, &spkil)) return 0;
    uint32_t k, sl; if (der_kopf(ser, serl, &k, &sl)) return 0;
    const uint8_t *nb, *na; uint32_t nbl, nal;
    if (der_teil(gilt, giltl, 0, &nb, &nbl) || der_teil(gilt, giltl, 1, &na, &nal)) return 0;
    const uint8_t *salg, *spk; uint32_t salgl, spkl; if (der_teil(spki, spkil, 0, &salg, &salgl) || der_teil(spki, spkil, 1, &spk, &spkl)) return 0;
    const uint8_t *oid1, *oid2; uint32_t oid1l, oid2l;
    if (der_teil(alg, algl, 0, &oid1, &oid1l) || der_teil(salg, salgl, 0, &oid2, &oid2l)) return 0;
    char t1[64], t2[64]; int l1 = oid_text(oid1, oid1l, t1, sizeof t1), l2 = oid_text(oid2, oid2l, t2, sizeof t2);

    /* Erweiterungen ([3] am Ende des TBSCertificate): Anzahl und Platz fuer die OID-Texte */
    const uint8_t* xs = 0; uint32_t xsl = 0; int nx = 0; uint64_t xtext = 0; const uint8_t* xseq = 0; uint32_t xseql = 0;
    for (int i = basis + 6; i < basis + 9; i++) { const uint8_t* e; uint32_t el; if (der_teil(tbs, tl, i, &e, &el)) break; if (e[0] == 0xA3) { xs = e; xsl = el; break; } }
    if (xs && !der_teil(xs, xsl, 0, &xseq, &xseql) && xseq[0] == 0x30) {
        for (int i = 0; i < 64; i++) { const uint8_t *x, *xo; uint32_t xl, xol; if (der_teil(xseq, xseql, i, &x, &xl)) break; if (der_teil(x, xl, 0, &xo, &xol)) break; char tt[64]; int lt = oid_text(xo, xol, tt, sizeof tt); if (lt < 0) continue; nx++; xtext += (uint64_t)lt + 1; }
    }
    int xgr = ps == 4 ? 16 : 32;
    uint64_t xplatz = (uint64_t)nx * (uint64_t)xgr + xtext + 8;
    uint64_t gesamt = 16 + (uint64_t)sc + (uint64_t)si + dl + sl + (uint64_t)l1 + 1 + (uint64_t)l2 + 1 + 8 + xplatz;
    uint64_t b = w_alloc(w, gesamt, 1); if (!b) return 0;
    put32(b, 0, C_MAGIC); put32(b, 4, 1); put32(b, 8, (uint32_t)gesamt);
    uint64_t ctx = b + 16, info = ctx + (uint64_t)sc, enc = info + (uint64_t)si, sn = enc + dl, s1 = sn + sl, s2 = s1 + (uint64_t)l1 + 1;
    memcpy((void*)enc, der, dl);
    const uint8_t* sv = ser + k; for (uint32_t i = 0; i < sl; i++) ((uint8_t*)sn)[i] = sv[sl - 1 - i];   /* Windows: Seriennummer little-endian */
    memcpy((void*)s1, t1, (size_t)l1 + 1); memcpy((void*)s2, t2, (size_t)l2 + 1);
    put32(ctx, oc[0], 1); putp(ps, ctx, oc[1], enc); put32(ctx, oc[2], dl); putp(ps, ctx, oc[3], info); putp(ps, ctx, oc[4], store);   /* X509_ASN_ENCODING */
    uint64_t ab = enc - (uint64_t)(uintptr_t)der;   /* Versatz: Zeiger in die Kopie */
    put32(info, oi[0], (uint32_t)(version < 0 ? 0 : version));
    put32(info, oi[1], sl); putp(ps, info, oi[2], sn);
    putp(ps, info, oi[3], s1);
    { const uint8_t* par; uint32_t parl; if (!der_teil(alg, algl, 1, &par, &parl)) { put32(info, oi[4], parl); putp(ps, info, oi[5], (uint64_t)(uintptr_t)par + ab); } }
    put32(info, oi[6], issl); putp(ps, info, oi[7], (uint64_t)(uintptr_t)iss + ab);
    uint64_t f1 = zeit_filetime(nb, nbl), f2 = zeit_filetime(na, nal);
    put32(info, oi[8], (uint32_t)f1); put32(info, oi[9], (uint32_t)(f1 >> 32)); put32(info, oi[10], (uint32_t)f2); put32(info, oi[11], (uint32_t)(f2 >> 32));
    put32(info, oi[12], subl); putp(ps, info, oi[13], (uint64_t)(uintptr_t)sub + ab);
    putp(ps, info, oi[14], s2);
    { const uint8_t* par; uint32_t parl; if (!der_teil(salg, salgl, 1, &par, &parl)) { put32(info, oi[15], parl); putp(ps, info, oi[16], (uint64_t)(uintptr_t)par + ab); } }
    { uint32_t k2, l2b; if (!der_kopf(spk, spkl, &k2, &l2b) && l2b >= 1) { put32(info, oi[17], l2b - 1); putp(ps, info, oi[18], (uint64_t)(uintptr_t)(spk + k2 + 1) + ab); put32(info, oi[19], spk[k2]); } }
    if (nx) {   /* CERT_EXTENSION: pszObjId, fCritical, Value(cb, pb) */
        uint64_t xa = (s2 + (uint64_t)l2 + 1 + 7) & ~7ull, xt = xa + (uint64_t)nx * (uint64_t)xgr; int k2 = 0;
        for (int i = 0; i < 64 && k2 < nx; i++) {
            const uint8_t *x, *xo, *xc, *xv; uint32_t xl, xol, xcl, xvl; if (der_teil(xseq, xseql, i, &x, &xl)) break; if (der_teil(x, xl, 0, &xo, &xol)) break;
            char tt[64]; int lt = oid_text(xo, xol, tt, sizeof tt); if (lt < 0) continue;
            int krit = 0, vi = 1; if (!der_teil(x, xl, 1, &xc, &xcl) && xc[0] == 0x01) { krit = xcl >= 3 ? xc[2] != 0 : 0; vi = 2; }
            if (der_teil(x, xl, vi, &xv, &xvl) || xv[0] != 0x04) continue;
            uint32_t vk, vl; if (der_kopf(xv, xvl, &vk, &vl)) continue;
            uint64_t e = xa + (uint64_t)k2 * (uint64_t)xgr; memcpy((void*)xt, tt, (size_t)lt + 1);
            if (ps == 4) { *(uint32_t*)e = (uint32_t)xt; *(uint32_t*)(e + 4) = (uint32_t)krit; *(uint32_t*)(e + 8) = vl; *(uint32_t*)(e + 12) = (uint32_t)((uint64_t)(uintptr_t)(xv + vk) + ab); }
            else { *(uint64_t*)e = xt; *(uint32_t*)(e + 8) = (uint32_t)krit; *(uint32_t*)(e + 16) = vl; *(uint64_t*)(e + 24) = (uint64_t)(uintptr_t)(xv + vk) + ab; }
            if (!strcmp(tt, "2.5.29.14"))            xt += (uint64_t)lt + 1; k2++;
        }
        put32(info, oi[26], (uint32_t)k2); putp(ps, info, oi[27], xa);
    }
    return ctx;
}
static int ktx_ok(struct w_proz* w, uint64_t ctx) { return ctx > 16 && wl(w, ctx - 16, 16) && *(uint32_t*)(ctx - 16) == C_MAGIC; }
static void ktx_ref(struct w_proz* w, uint64_t ctx) { if (ktx_ok(w, ctx)) (*(uint32_t*)(ctx - 12))++; }
static void speicher_spaet_zu(struct w_proz* w, uint64_t h);
static void ktx_frei(struct w_proz* w, uint64_t ctx) {
    if (!ktx_ok(w, ctx)) return;
    uint32_t* r = (uint32_t*)(ctx - 12);
    if (*r > 1) {
        (*r)--;
        if (*r == 1) { int ps = w->pe32 ? 4 : 8, oc[8]; lay(L_CTX, ps, oc); uint64_t st = getp(ps, ctx, oc[4]); if (st) speicher_spaet_zu(w, st); }
        return;
    }
    *(uint32_t*)(ctx - 16) = 0; w_frei(w, ctx - 16);
}
static int ktx_der(struct w_proz* w, uint64_t ctx, const uint8_t** der, uint32_t* dl) {   /* auch fremd erzeugte CERT_CONTEXTs */
    int ps = w->pe32 ? 4 : 8, oc[8]; int sc = lay(L_CTX, ps, oc);
    if (!wl(w, ctx, (uint64_t)sc)) return -1;
    uint64_t p = getp(ps, ctx, oc[1]); uint32_t l = *(uint32_t*)(ctx + (uint64_t)oc[2]);
    if (!l || l > 65536 || !wl(w, p, l)) return -1;
    *der = (const uint8_t*)p; *dl = l; return 0;
}

/* ─── Speicher (HCERTSTORE): [Magic, Anzahl, Kontexte...] ─── */
struct speicher { uint32_t magic, anzahl; uint64_t ktx[S_MAX]; uint32_t spaet, zu; };
static struct speicher* sp(struct w_proz* w, uint64_t h) { return (wl(w, h, sizeof(struct speicher)) && ((struct speicher*)h)->magic == S_MAGIC) ? (struct speicher*)h : 0; }
static void speicher_weg(struct w_proz* w, uint64_t h, struct speicher* s) {
    uint32_t n = s->anzahl < S_MAX ? s->anzahl : S_MAX; s->anzahl = 0; s->magic = 0;
    for (uint32_t i = 0; i < n; i++) ktx_frei(w, s->ktx[i]);
    w_frei(w, h);
}
/* CERT_STORE_DEFER_CLOSE_UNTIL_LAST_FREE_FLAG: der Speicher bleibt nach CertCloseStore bestehen, solange ein Kontext
 * daraus noch ausserhalb gehalten wird (Go schliesst ihn vor CertGetCertificateChain und haelt nur das Endzertifikat). */
static void speicher_spaet_zu(struct w_proz* w, uint64_t h) {
    struct speicher* s = sp(w, h); if (!s || !s->zu) return;
    for (uint32_t i = 0; i < s->anzahl && i < S_MAX; i++) if (ktx_ok(w, s->ktx[i]) && *(uint32_t*)(s->ktx[i] - 12) > 1) return;
    speicher_weg(w, h, s);
}

/* Speicher anlegen. Systemspeicher "ROOT" enthaelt die Wurzeln der Vertrauensbasis (dieselben wie fuer den Browser und
 * CertGetCertificateChain) - vorher war er leer: Chromium (Electron, claude.exe) prueft Zertifikate selbst und nimmt die
 * Wurzeln aus dem Windows-Speicher ROOT dazu. Alle anderen ("CA", "MY", Speicheranbieter) beginnen leer. */
static uint64_t speicher_neu(struct w_proz* w, uint32_t flags, int wurzeln) {
    uint64_t h = w_alloc(w, sizeof(struct speicher), 1); if (!h) { w_fehler(w, 8); return 0; }
    struct speicher* s = (struct speicher*)h;
    s->magic = S_MAGIC;
    s->spaet = (flags & 4) != 0;   /* CERT_STORE_DEFER_CLOSE_UNTIL_LAST_FREE_FLAG */
    if (wurzeln) { const uint8_t* d; uint32_t l; for (int i = 0; s->anzahl < S_MAX && tls_wurzel(i, &d, &l) == 0; i++) { uint64_t c = ktx_neu(w, d, l, h); if (c) s->ktx[s->anzahl++] = c; } }
    return h;
}
static int ist_root(struct w_proz* w, uint64_t name, int wide) {
    char n[32]; if (!name || (wide ? w_wstr(w, name, n, sizeof n) : w_str(w, name, n, sizeof n)) < 0) return 0;
    return w_gleich_i(n, "ROOT") || w_gleich_i(n, "AuthRoot");
}
static uint64_t f_CertOpenStore(struct w_proz* w, struct interrupt_frame* f) {   /* (Anbieter, Kodierung, hProv, Flags, pvPara) */
    uint64_t anb = P1; uint32_t fl = (uint32_t)P4;
    int sys = anb == 9 || anb == 10 || anb == 12 || anb == 13;   /* CERT_STORE_PROV_SYSTEM_A/_W, SYSTEM_REGISTRY_A/_W */
    int root = sys && !(fl & 0x80000000u) && ist_root(w, P5, anb == 10 || anb == 13);   /* nicht CERT_SYSTEM_STORE_RELOCATE_FLAG */
    return speicher_neu(w, fl, root);
}
static uint64_t f_CertOpenSystemStoreW(struct w_proz* w, struct interrupt_frame* f) { return speicher_neu(w, 0, ist_root(w, P2, 1)); }   /* (hProv, Name) */
static uint64_t f_CertOpenSystemStoreA(struct w_proz* w, struct interrupt_frame* f) { return speicher_neu(w, 0, ist_root(w, P2, 0)); }
static uint64_t f_CertCloseStore(struct w_proz* w, struct interrupt_frame* f) {
    struct speicher* s = sp(w, P1); if (!s) return 1;
    if (s->spaet) { s->zu = 1; speicher_spaet_zu(w, P1); return 1; }
    speicher_weg(w, P1, s); return 1;
}
static uint64_t f_CertCreateCertificateContext(struct w_proz* w, struct interrupt_frame* f) {   /* (Kodierung, pb, cb) */
    uint32_t cb = (uint32_t)P3;
    if (!cb || cb > 65536 || !wl(w, P2, cb)) { w_fehler(w, E_INVALIDARG); return 0; }
    uint64_t c = ktx_neu(w, (const uint8_t*)P2, cb, 0);
    if (!c) w_fehler(w, CRYPT_E_ASN1);
    return c;
}
static uint64_t f_CertDuplicateCertificateContext(struct w_proz* w, struct interrupt_frame* f) { ktx_ref(w, P1); return P1; }
static uint64_t f_CertFreeCertificateContext(struct w_proz* w, struct interrupt_frame* f) { if (P1) ktx_frei(w, P1); return 1; }
static uint64_t f_CertAddCertificateContextToStore(struct w_proz* w, struct interrupt_frame* f) {   /* (Speicher, Kontext, Art, ppNeu) */
    int ps = w->pe32 ? 4 : 8;
    struct speicher* s = sp(w, P1); const uint8_t* der; uint32_t dl;
    if (!s || ktx_der(w, P2, &der, &dl)) { w_fehler(w, E_INVALIDARG); return 0; }
    uint64_t c = 0;
    for (uint32_t i = 0; i < s->anzahl; i++) {   /* schon drin (gleiche Kodierung)? CERT_STORE_ADD_NEW (1) -> Fehler, sonst vorhandenen nehmen */
        const uint8_t* d2; uint32_t l2;
        if (!ktx_der(w, s->ktx[i], &d2, &l2) && l2 == dl && !memcmp(d2, der, dl)) {
            if ((uint32_t)P3 == 1) { w_fehler(w, 0x80092005u); return 0; }   /* CRYPT_E_EXISTS */
            c = s->ktx[i]; break;
        }
    }
    if (!c) {
        if (s->anzahl >= S_MAX) { w_fehler(w, 8); return 0; }
        c = ktx_neu(w, der, dl, P1); if (!c) { w_fehler(w, CRYPT_E_ASN1); return 0; }
        s->ktx[s->anzahl++] = c;
    }
    if (P4 && wl(w, P4, (uint64_t)ps)) { ktx_ref(w, c); putp(ps, P4, 0, c); }
    return 1;
}
static uint64_t f_CertAddEncodedCertificateToStore(struct w_proz* w, struct interrupt_frame* f) {   /* (Speicher, Kodierung, pb, cb, Art, ppNeu) */
    uint32_t cb = (uint32_t)P4; int ps = w->pe32 ? 4 : 8;
    struct speicher* s = sp(w, P1);
    if (!s || !cb || cb > 65536 || !wl(w, P3, cb)) { w_fehler(w, E_INVALIDARG); return 0; }
    if (s->anzahl >= S_MAX) { w_fehler(w, 8); return 0; }
    uint64_t c = ktx_neu(w, (const uint8_t*)P3, cb, P1); if (!c) { w_fehler(w, CRYPT_E_ASN1); return 0; }
    s->ktx[s->anzahl++] = c;
    if (P6 && wl(w, P6, (uint64_t)ps)) { ktx_ref(w, c); putp(ps, P6, 0, c); }
    return 1;
}
/* Die eingebetteten Wurzeln tragen keine Zweckeinschraenkung: wie Windows ohne EKU-Eigenschaft/-Erweiterung -> nicht gefunden
 * (Python, Chromium lesen das als "alle Verwendungszwecke"). */
static uint64_t f_CertGetEnhancedKeyUsage(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, CRYPT_E_NOTFND); return 0; }
static uint64_t f_CertEnumCertificatesInStore(struct w_proz* w, struct interrupt_frame* f) {   /* (Speicher, vorheriger) */
    struct speicher* s = sp(w, P1); if (!s) { w_fehler(w, E_INVALIDARG); return 0; }
    uint32_t i = 0;
    if (P2) { while (i < s->anzahl && s->ktx[i] != P2) i++; i++; ktx_frei(w, P2); }
    if (i >= s->anzahl) { w_fehler(w, CRYPT_E_NOTFND); return 0; }
    ktx_ref(w, s->ktx[i]); return s->ktx[i];
}

/* Sammelspeicher (CERT_STORE_PROV_COLLECTION): die Kontexte des Geschwisterspeichers werden uebernommen (Stand beim
 * Hinzufuegen). Chromium sammelt so die Speicher "ROOT", "CA" usw. verschiedener Orte in einem Speicher. */
static uint64_t f_CertAddStoreToCollection(struct w_proz* w, struct interrupt_frame* f) {   /* (Sammlung, Geschwister, Flags, Prioritaet) */
    struct speicher* c = sp(w, P1); struct speicher* g = sp(w, P2);
    if (!c || !g) { w_fehler(w, E_INVALIDARG); return 0; }
    for (uint32_t i = 0; i < g->anzahl && i < S_MAX; i++) {
        const uint8_t* d; uint32_t l; if (ktx_der(w, g->ktx[i], &d, &l)) continue;
        int da = 0;
        for (uint32_t j = 0; j < c->anzahl && !da; j++) { const uint8_t* d2; uint32_t l2; if (!ktx_der(w, c->ktx[j], &d2, &l2) && l2 == l && !memcmp(d2, d, l)) da = 1; }
        if (da || c->anzahl >= S_MAX) continue;
        ktx_ref(w, g->ktx[i]); c->ktx[c->anzahl++] = g->ktx[i];
    }
    return 1;
}
/* Aussteller und Inhaber (DER-Namen) eines Zertifikats */
static int namen(const uint8_t* der, uint32_t dl, const uint8_t** iss, uint32_t* issl, const uint8_t** sub, uint32_t* subl) {
    const uint8_t* tbs; uint32_t tl; if (der_teil(der, dl, 0, &tbs, &tl)) return -1;
    const uint8_t* e0; uint32_t e0l; if (der_teil(tbs, tl, 0, &e0, &e0l)) return -1;
    int b = e0[0] == 0xA0;
    return (der_teil(tbs, tl, b + 2, iss, issl) || der_teil(tbs, tl, b + 4, sub, subl)) ? -1 : 0;
}
static uint64_t f_CertFindCertificateInStore(struct w_proz* w, struct interrupt_frame* f) {   /* (Speicher, Kodierung, Flags, Art, Para, vorheriger) */
    int ps = w->pe32 ? 4 : 8;
    struct speicher* s = sp(w, P1); uint32_t art = (uint32_t)P4; uint64_t para = P5, vor = P6;
    if (!s) { if (vor) ktx_frei(w, vor); w_fehler(w, E_INVALIDARG); return 0; }
    const uint8_t* such = 0; uint32_t suchl = 0;
    if (art == 0x10000u || art == 0x200000u || art == 0x20007u || art == 0x20004u) {   /* SHA1_HASH, SHA256_HASH, SUBJECT_NAME, ISSUER_NAME: BLOB */
        if (!wl(w, para, (uint64_t)ps * 2)) { if (vor) ktx_frei(w, vor); w_fehler(w, E_INVALIDARG); return 0; }
        suchl = *(uint32_t*)para; such = (const uint8_t*)getp(ps, para, ps);
        if (suchl && !wl(w, (uint64_t)(uintptr_t)such, suchl)) { if (vor) ktx_frei(w, vor); w_fehler(w, E_INVALIDARG); return 0; }
    } else if (art == 0xD0000u) {   /* EXISTING: gleiche Kodierung wie der uebergebene Kontext */
        if (ktx_der(w, para, &such, &suchl)) { if (vor) ktx_frei(w, vor); w_fehler(w, E_INVALIDARG); return 0; }
    } else if (art == 0xB0000u) {   /* SUBJECT_CERT: Para = CERT_INFO mit Aussteller und Seriennummer (little-endian) */
        int oi[32]; int si = lay(L_INFO, ps, oi);
        if (!wl(w, para, (uint64_t)si)) { if (vor) ktx_frei(w, vor); w_fehler(w, E_INVALIDARG); return 0; }
    } else if (art != 0) { if (vor) ktx_frei(w, vor); w_fehler(w, CRYPT_E_NOTFND); return 0; }   /* andere Suchen gibt es noch nicht */
    uint32_t i = 0;
    if (vor) { while (i < s->anzahl && s->ktx[i] != vor) i++; i++; ktx_frei(w, vor); }
    for (; i < s->anzahl && i < S_MAX; i++) {
        const uint8_t* d; uint32_t l; if (ktx_der(w, s->ktx[i], &d, &l)) continue;
        int ok = 0;
        if (art == 0) ok = 1;
        else if (art == 0xD0000u) ok = l == suchl && !memcmp(d, such, l);
        else if (art == 0x10000u) { uint8_t h[20]; size_t hl = 0; ok = psa_hash_compute(PSA_ALG_SHA_1, d, l, h, 20, &hl) == PSA_SUCCESS && suchl == 20 && !memcmp(h, such, 20); }
        else if (art == 0x200000u) { uint8_t h[32]; size_t hl = 0; ok = psa_hash_compute(PSA_ALG_SHA_256, d, l, h, 32, &hl) == PSA_SUCCESS && suchl == 32 && !memcmp(h, such, 32); }
        else if (art == 0xB0000u) {
            int oi[32]; lay(L_INFO, ps, oi);
            uint32_t sl = *(uint32_t*)(para + (uint64_t)oi[1]), il = *(uint32_t*)(para + (uint64_t)oi[6]);
            const uint8_t* sn = (const uint8_t*)getp(ps, para, oi[2]); const uint8_t* in = (const uint8_t*)getp(ps, para, oi[7]);
            const uint8_t *is, *su; uint32_t isl, sul;
            if (sl && il && wl(w, (uint64_t)(uintptr_t)sn, sl) && wl(w, (uint64_t)(uintptr_t)in, il) && !namen(d, l, &is, &isl, &su, &sul) && isl == il && !memcmp(is, in, il)) {
                const uint8_t *tbs, *e0, *ser; uint32_t tl, e0l, serl, k, slen;
                if (!der_teil(d, l, 0, &tbs, &tl) && !der_teil(tbs, tl, 0, &e0, &e0l) && !der_teil(tbs, tl, e0[0] == 0xA0, &ser, &serl) && !der_kopf(ser, serl, &k, &slen) && slen == sl) {
                    ok = 1; for (uint32_t q = 0; q < sl; q++) if (ser[k + q] != sn[sl - 1 - q]) { ok = 0; break; }
                }
            }
        }
        else { const uint8_t *is, *su; uint32_t isl, sul; if (!namen(d, l, &is, &isl, &su, &sul)) { const uint8_t* n = art == 0x20007u ? su : is; uint32_t nl = art == 0x20007u ? sul : isl; ok = nl == suchl && !memcmp(n, such, nl); } }
        if (ok) { ktx_ref(w, s->ktx[i]); return s->ktx[i]; }
    }
    w_fehler(w, CRYPT_E_NOTFND); return 0;
}

/* ─── Kette ─── */
#define K_GLIEDER 10
struct kette_sammler { struct w_proz* w; int n; uint64_t ktx[K_GLIEDER]; uint32_t fl[K_GLIEDER]; int selbst[K_GLIEDER]; int tiefe[K_GLIEDER]; };
static void glied_neu(void* p, int tiefe, const uint8_t* der, uint32_t len, uint32_t flags, int selbst) {
    struct kette_sammler* k = (struct kette_sammler*)p;
    if (k->n >= K_GLIEDER) return;
    uint64_t c = ktx_neu(k->w, der, len, 0); if (!c) return;
    k->ktx[k->n] = c; k->fl[k->n] = flags; k->selbst[k->n] = selbst; k->tiefe[k->n] = tiefe; k->n++;
}
static uint32_t win_fehlerbits(uint32_t mb, int oben, int selbst) {   /* MBEDTLS_X509_BADCERT_* -> CERT_TRUST_* */
    uint32_t e = 0;
    if (mb & (0x01 | 0x200)) e |= 0x00000001u;                          /* NOT_TIME_VALID */
    if (mb & 0x02) e |= 0x00000004u;                                     /* REVOKED */
    if (mb & (0x100 | 0x4000 | 0x8000 | 0x10000)) e |= 0x00000008u;     /* NOT_SIGNATURE_VALID (auch: Verfahren unbekannt/zu schwach) */
    if (mb & (0x800 | 0x1000 | 0x2000)) e |= 0x00000010u;               /* NOT_VALID_FOR_USAGE */
    if (mb & 0x08) e |= oben && selbst ? 0x00000020u : 0x00010000u;      /* UNTRUSTED_ROOT bzw. PARTIAL_CHAIN */
    return e;
}

static uint64_t f_CertGetCertificateChain(struct w_proz* w, struct interrupt_frame* f) {
    /* (hEngine, pCertContext, pTime, hAdditionalStore, pChainPara, dwFlags, pvReserved, ppChainContext) */
    int ps = w->pe32 ? 4 : 8;
    uint64_t pp = P8; uint32_t flags = (uint32_t)P6;
    if (!wl(w, pp, (uint64_t)ps)) { w_fehler(w, E_INVALIDARG); return 0; }
    putp(ps, pp, 0, 0);
    const uint8_t* der[17]; uint32_t len[17]; int n = 0;
    if (ktx_der(w, P2, &der[0], &len[0])) { w_fehler(w, E_INVALIDARG); return 0; }
    n = 1;
    struct speicher* zs[2] = { sp(w, P4), 0 };
    { int oc[8]; lay(L_CTX, ps, oc); uint64_t eigener = getp(ps, P2, oc[4]); if (eigener && eigener != P4) zs[1] = sp(w, eigener); }   /* auch der Speicher des Zertifikats */
    for (int z = 0; z < 2; z++) if (zs[z]) for (uint32_t i = 0; i < zs[z]->anzahl && n < 17; i++) if (!ktx_der(w, zs[z]->ktx[i], &der[n], &len[n])) n++;

    struct kette_sammler k; memset(&k, 0, sizeof k); k.w = w;
    uint32_t mb = 0;
    if (tls_kette_pruefen(der, len, n, 0, glied_neu, &k, &mb) != 0 || !k.n) { w_fehler(w, CRYPT_E_ASN1); return 0; }

    /* Glieder kommen von oben (Wurzel) nach unten; Windows ordnet Endzertifikat zuerst */
    int oe[8], os[8], ok[16];
    int se = lay(L_ELEM, ps, oe), ss = lay(L_SIMPLE, ps, os), sk = lay(L_CHAIN, ps, ok);
    uint64_t gesamt = 16 + (uint64_t)sk + (uint64_t)ps + (uint64_t)ss + (uint64_t)ps * (uint64_t)k.n + (uint64_t)se * (uint64_t)k.n;
    uint64_t b = w_alloc(w, gesamt, 1);
    if (!b) { for (int i = 0; i < k.n; i++) ktx_frei(w, k.ktx[i]); w_fehler(w, 8); return 0; }
    put32(b, 0, K_MAGIC); put32(b, 4, (uint32_t)k.n);
    uint64_t kc = b + 16, rgc = kc + (uint64_t)sk, sc = rgc + (uint64_t)ps, rge = sc + (uint64_t)ss, el0 = rge + (uint64_t)ps * (uint64_t)k.n;
    int sperr = (flags & 0x70000000u) != 0;   /* CERT_CHAIN_REVOCATION_CHECK_* verlangt */
    uint32_t err_all = 0, info_all = 0x100;   /* HAS_PREFERRED_ISSUER */
    for (int j = 0; j < k.n; j++) {
        int q = k.n - 1 - j;                      /* j = 0: Endzertifikat */
        uint64_t e = el0 + (uint64_t)se * (uint64_t)j;
        int oben = (j == k.n - 1);
        uint32_t err = win_fehlerbits(k.fl[q], oben, k.selbst[q]);
        int pruefen = (flags & 0x20000000u) || ((flags & 0x40000000u) && !oben) || ((flags & 0x10000000u) && j == 0);
        if (sperr && pruefen) err |= 0x00000040u | 0x01000000u;   /* REVOCATION_STATUS_UNKNOWN | OFFLINE_REVOCATION: keine Sperrlisten */
        uint32_t info = oben && k.selbst[q] ? (0x8u | 0x4u | 0x100u) : (0x2u | 0x100u);
        put32(e, oe[0], (uint32_t)se); putp(ps, e, oe[1], k.ktx[q]); put32(e, oe[2], err); put32(e, oe[3], info);
        putp(ps, rge, j * ps, e);
        err_all |= err;
    }
    if (k.n == 1 && !k.selbst[0]) err_all |= 0x10000u;   /* nur das Endzertifikat, kein Aussteller gefunden */
    if (mb & 0x08) { if (!(err_all & (0x20u | 0x10000u))) err_all |= 0x10000u; }
    put32(sc, os[0], (uint32_t)ss); put32(sc, os[1], err_all); put32(sc, os[2], info_all); put32(sc, os[3], (uint32_t)k.n); putp(ps, sc, os[4], rge);
    putp(ps, rgc, 0, sc);
    put32(kc, ok[0], (uint32_t)sk); put32(kc, ok[1], err_all); put32(kc, ok[2], info_all); put32(kc, ok[3], 1); putp(ps, kc, ok[4], rgc);
    putp(ps, pp, 0, kc);
    { char hx[24]; static const char* z = "0123456789ABCDEF"; for (int q2 = 0; q2 < 8; q2++) hx[q2] = z[(err_all >> (28 - 4 * q2)) & 15]; hx[8] = 0;
      serial_debug_print(err_all ? "[windows] CertGetCertificateChain: Kette mit Fehlern, Bits " : "[windows] CertGetCertificateChain: Kette vertrauenswuerdig"); if (err_all) serial_debug_print(hx); serial_debug_print("\n"); }
    return 1;
}
static uint64_t f_CertFreeCertificateChain(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t kc = P1; if (!kc || !wl(w, kc - 16, 16) || *(uint32_t*)(kc - 16) != K_MAGIC) return 0;
    int ps = w->pe32 ? 4 : 8, oe[8], os[8], ok[16];
    lay(L_ELEM, ps, oe); lay(L_SIMPLE, ps, os); lay(L_CHAIN, ps, ok);
    uint64_t rgc = getp(ps, kc, ok[4]), sc = getp(ps, rgc, 0), rge = getp(ps, sc, os[4]);
    uint32_t n = *(uint32_t*)(kc - 12);
    for (uint32_t j = 0; j < n && j < K_GLIEDER; j++) { uint64_t e = getp(ps, rge, (int)j * ps); ktx_frei(w, getp(ps, e, oe[1])); }
    *(uint32_t*)(kc - 16) = 0; w_frei(w, kc - 16);
    return 0;
}
static uint64_t f_CertDuplicateCertificateChain(struct w_proz* w, struct interrupt_frame* f) { (void)w; return P1; }   /* Kette wird nie geteilt freigegeben: gleicher Zeiger */

/* CertVerifyCertificateChainPolicy(pszPolicyOID, pChainContext, pPolicyPara, pPolicyStatus) -- BASE (1) und SSL (4) */
static uint64_t f_CertVerifyCertificateChainPolicy(struct w_proz* w, struct interrupt_frame* f) {
    int ps = w->pe32 ? 4 : 8, ok[16], os[8], oe[8];
    lay(L_CHAIN, ps, ok); lay(L_SIMPLE, ps, os); lay(L_ELEM, ps, oe);
    uint64_t kc = P2, para = P3, st = P4;
    if (!wl(w, kc, 16) || !wl(w, st, 12)) { w_fehler(w, E_INVALIDARG); return 0; }
    uint32_t pol = (uint32_t)P1, err = *(uint32_t*)(kc + (uint64_t)ok[1]);
    uint32_t pflags = 0, checks = 0; char name[256]; name[0] = 0;
    if (wl(w, para, 12)) {
        pflags = *(uint32_t*)(para + 4);
        uint64_t ex = getp(ps, para, 8);
        if (pol == 4 && wl(w, ex, (uint64_t)(ps == 4 ? 16 : 24))) {
            checks = *(uint32_t*)(ex + 8);
            uint64_t wn = getp(ps, ex, ps == 4 ? 12 : 16);
            if (wn) w_wstr(w, wn, name, sizeof name);
        }
    }
    /* ignorierbare Bits nach Wunsch des Aufrufers */
    if (pflags & 0x0F00u || checks & 0x80u) err &= ~(0x40u | 0x01000000u);   /* Sperrstatus unbekannt */
    if (pflags & 0x10u || checks & 0x100u) err &= ~(0x20u | 0x10000u);      /* unbekannte Stelle erlaubt */
    if (pflags & 0x1u || checks & 0x2000u) err &= ~0x1u;                      /* Zeit */
    uint32_t code = 0;
    if (err & 0x8u) code = 0x80096004u;            /* TRUST_E_CERT_SIGNATURE */
    else if (err & 0x20u) code = 0x800B0109u;      /* CERT_E_UNTRUSTEDROOT */
    else if (err & 0x10000u) code = 0x800B010Au;   /* CERT_E_CHAINING */
    else if (err & 0x1u) code = 0x800B0101u;       /* CERT_E_EXPIRED */
    else if (err & 0x4u) code = 0x80092010u;       /* CRYPT_E_REVOKED */
    else if (err & 0x10u) code = 0x800B0110u;      /* CERT_E_WRONG_USAGE */
    else if (err & 0x40u) code = 0x80092013u;      /* CRYPT_E_REVOCATION_OFFLINE */
    if (!code && pol == 4 && name[0] && !(checks & 0x1000u)) {   /* Servername pruefen (gegen das Endzertifikat) */
        uint64_t rgc = getp(ps, kc, ok[4]), sc = getp(ps, rgc, 0), rge = getp(ps, sc, os[4]), e0 = getp(ps, rge, 0);
        const uint8_t* der[1]; uint32_t len[1]; uint32_t mb = 0;
        if (!ktx_der(w, getp(ps, e0, oe[1]), &der[0], &len[0]) && tls_kette_pruefen(der, len, 1, name, 0, 0, &mb) == 0 && (mb & 0x04)) code = 0x800B010Fu;   /* CERT_E_CN_NO_MATCH */
    }
    *(uint32_t*)(st + 4) = code;
    *(int32_t*)(st + 8) = code ? 0 : -1;
    if (wl(w, st, 16)) *(int32_t*)(st + 12) = code ? 0 : -1;
    return 1;
}


/* ─── Signaturen (Authenticode, PKCS#7 SignedData): CryptQueryObject, CryptMsgGetParam, CertGetNameString ───
 * Programme lesen damit den Herausgeber einer signierten Datei (Rufus: "Akeo Consulting", sonst Warnung "inoffizielle
 * Version"; Installer zeigen den Herausgeber an). Wie unter Windows wird dabei nur gelesen und zerlegt, nicht geprueft
 * (das macht WinVerifyTrust). Die Nachricht (HCRYPTMSG) liegt im Speicher des Programms: [Magic, Groesse, DER-Laenge][DER]. */
#ifndef P9
#define P9 (*(uint64_t*)(f->rsp + 0x48))
#define P10 (*(uint64_t*)(f->rsp + 0x50))
#define P11 (*(uint64_t*)(f->rsp + 0x58))
#endif
#define M_MAGIC 0x4D353957u   /* "W95M" */
#define P7_MAX (4u << 20)
static const uint8_t OID_SIGNED[] = { 0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x07, 0x02 };   /* 1.2.840.113549.1.7.2 */

/* SignedData aus ContentInfo; liefert Kinder: zertifikate ([0], optional), signer (SET), inhalt (encapContentInfo) */
struct p7 { const uint8_t *sd; uint32_t sdl; const uint8_t *certs; uint32_t certsl; const uint8_t *signer; uint32_t signerl; const uint8_t *encap; uint32_t encapl; };
static int p7_zerlegen(const uint8_t* d, uint32_t n, struct p7* p) {
    memset(p, 0, sizeof *p);
    const uint8_t *oid, *a0; uint32_t oidl, a0l;
    if (n < 2 || d[0] != 0x30 || der_teil(d, n, 0, &oid, &oidl) || oidl != sizeof OID_SIGNED || memcmp(oid, OID_SIGNED, oidl)) return -1;
    if (der_teil(d, n, 1, &a0, &a0l) || a0[0] != 0xA0 || der_teil(a0, a0l, 0, &p->sd, &p->sdl) || p->sd[0] != 0x30) return -1;
    for (int i = 0; ; i++) {
        const uint8_t* e; uint32_t el; if (der_teil(p->sd, p->sdl, i, &e, &el)) break;
        if (i == 2) { p->encap = e; p->encapl = el; }
        else if (i > 2 && e[0] == 0xA0) { p->certs = e; p->certsl = el; }
        else if (i > 2 && e[0] == 0x31) { p->signer = e; p->signerl = el; }
    }
    return p->signer ? 0 : -1;
}
/* PE-Datei: Sicherheitsverzeichnis (Datenverzeichnis 4, Dateiversatz) -> WIN_CERTIFICATE -> PKCS#7 */
static uint8_t* pe_signatur_lesen(const char* hostpfad, uint32_t* n) {
    int fd = vfs_open(hostpfad); if (fd < 0) return 0;
    uint8_t k[1024]; uint8_t* aus = 0; *n = 0;
    if (vfs_read(fd, k, sizeof k) < 0x200 || k[0] != 'M' || k[1] != 'Z') goto ende;
    { uint32_t pe = *(uint32_t*)(k + 0x3C); if (pe > sizeof k - 0x100 || *(uint32_t*)(k + pe) != 0x4550) goto ende;
      uint16_t magic = *(uint16_t*)(k + pe + 24); uint32_t dd = pe + 24 + (magic == 0x20B ? 112 : 96);
      if (dd + 5 * 8 > sizeof k) goto ende;
      uint32_t off = *(uint32_t*)(k + dd + 4 * 8), gr = *(uint32_t*)(k + dd + 4 * 8 + 4);
      if (!off || gr < 8 || gr > P7_MAX || off > 0x7FFFFFF0u) goto ende;
      uint8_t wc[8]; if (vfs_seek(fd, (int32_t)off, 0) < 0 || vfs_read(fd, wc, 8) != 8) goto ende;
      uint32_t wl2 = *(uint32_t*)wc; uint16_t typ = *(uint16_t*)(wc + 6);
      if (typ != 2 || wl2 < 8 || wl2 > gr) goto ende;   /* WIN_CERT_TYPE_PKCS_SIGNED_DATA */
      aus = kmalloc(wl2 - 8); if (!aus) goto ende;
      if (vfs_read(fd, aus, wl2 - 8) != (int)(wl2 - 8)) { kfree(aus); aus = 0; goto ende; }
      uint32_t kl, il; if (der_kopf(aus, wl2 - 8, &kl, &il)) { kfree(aus); aus = 0; goto ende; }
      *n = kl + il; }
ende:
    vfs_close(fd); return aus;
}
static uint64_t msg_neu(struct w_proz* w, const uint8_t* d, uint32_t n) {
    uint64_t b = w_alloc(w, 16 + (uint64_t)n, 0); if (!b) return 0;
    put32(b, 0, M_MAGIC); put32(b, 4, 1); put32(b, 8, n); memcpy((void*)(b + 16), d, n);
    return b;
}
static int msg_hol(struct w_proz* w, uint64_t h, struct p7* p) {
    if (!wl(w, h, 16) || *(uint32_t*)h != M_MAGIC) return -1;
    uint32_t n = *(uint32_t*)(h + 8); if (!wl(w, h + 16, n)) return -1;
    return p7_zerlegen((const uint8_t*)(h + 16), n, p);
}
static uint64_t f_CryptQueryObject(struct w_proz* w, struct interrupt_frame* f) {
    /* (Objektart, Objekt, erwarteter Inhalt, erwartetes Format, Flags, pdwKodierung, pdwInhalt, pdwFormat, phStore, phMsg, ppvKontext) */
    uint32_t art = (uint32_t)P1, inhalt = (uint32_t)P3; int ps = w->pe32 ? 4 : 8;
    uint8_t* d = 0; uint32_t n = 0; int eigen = 0, typ = 0;
    if (art == 1) {   /* CERT_QUERY_OBJECT_FILE: eingebettete Signatur einer PE-Datei */
        char wp[300], hp[300]; if (w_wstr(w, P2, wp, sizeof wp) < 0 || w_pfad(w, wp, hp, sizeof hp, 0)) { w_fehler(w, 2); return 0; }
        if (!(inhalt & (1u << 10))) { w_fehler(w, 0x80092009u); return 0; }   /* nur CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED; sonst CRYPT_E_NO_MATCH */
        d = pe_signatur_lesen(hp, &n); eigen = 1; typ = 10;
        if (!d) { w_fehler(w, 0x80092009u); return 0; }
    } else if (art == 2) {   /* CERT_QUERY_OBJECT_BLOB: PKCS#7 direkt */
        if (!wl(w, P2, (uint64_t)ps * 2)) { w_fehler(w, E_INVALIDARG); return 0; }
        n = *(uint32_t*)P2; d = (uint8_t*)getp(ps, P2, ps);
        if (!n || n > P7_MAX || !wl(w, (uint64_t)(uintptr_t)d, n) || !(inhalt & ((1u << 8) | (1u << 1)))) { w_fehler(w, 0x80092009u); return 0; }
        typ = 8;
        struct p7 p0;
        if (!((inhalt & (1u << 8)) && !p7_zerlegen(d, n, &p0)) && (inhalt & (1u << 1)) && d[0] == 0x30) {   /* einzelnes X.509-Zertifikat (X509CertificateLoader) */
            uint64_t k = ktx_neu(w, d, n, 0);
            if (!k) { w_fehler(w, 0x80092009u); return 0; }
            uint64_t stc = 0;
            if (P9 && wl(w, P9, (uint64_t)ps)) { stc = speicher_neu(w, 0, 0); struct speicher* sc = sp(w, stc); if (sc) { ktx_ref(w, k); sc->ktx[sc->anzahl++] = k; } putp(ps, P9, 0, stc); }
            if (P10 && wl(w, P10, (uint64_t)ps)) putp(ps, P10, 0, 0);
            if (P6 && wl(w, P6, 4)) put32(P6, 0, 0x00000001u);   /* X509_ASN_ENCODING */
            if (P7 && wl(w, P7, 4)) put32(P7, 0, 1);              /* CERT_QUERY_CONTENT_CERT */
            if (P8 && wl(w, P8, 4)) put32(P8, 0, 1);
            if (P11 && wl(w, P11, (uint64_t)ps)) putp(ps, P11, 0, k);
            return 1;
        }
    } else { w_fehler(w, E_INVALIDARG); return 0; }
    struct p7 p; uint64_t st = 0, m = 0;
    if (p7_zerlegen(d, n, &p)) { if (eigen) kfree(d); w_fehler(w, 0x80092009u); return 0; }
    if (P9 && wl(w, P9, (uint64_t)ps)) {
        st = speicher_neu(w, 0, 0); struct speicher* s = sp(w, st);
        for (int i = 0; s && p.certs; i++) {
            const uint8_t* c; uint32_t cl; if (der_teil(p.certs, p.certsl, i, &c, &cl)) break;
            if (c[0] != 0x30 || s->anzahl >= S_MAX) continue;
            uint64_t k = ktx_neu(w, c, cl, st); if (k) s->ktx[s->anzahl++] = k;
        }
        putp(ps, P9, 0, st);
    }
    if (P10 && wl(w, P10, (uint64_t)ps)) { m = msg_neu(w, d, n); putp(ps, P10, 0, m); }
    if (eigen) kfree(d);
    if (P6 && wl(w, P6, 4)) put32(P6, 0, 0x00010001u);   /* X509_ASN_ENCODING | PKCS_7_ASN_ENCODING */
    if (P7 && wl(w, P7, 4)) put32(P7, 0, (uint32_t)typ);
    if (P8 && wl(w, P8, 4)) put32(P8, 0, 1);              /* CERT_QUERY_FORMAT_BINARY */
    if (P11 && wl(w, P11, (uint64_t)ps)) putp(ps, P11, 0, 0);
    return 1;
}
static uint64_t f_CryptMsgClose(struct w_proz* w, struct interrupt_frame* f) {
    if (P1 && wl(w, P1, 16) && *(uint32_t*)P1 == M_MAGIC) { *(uint32_t*)P1 = 0; w_frei(w, P1); }
    return 1;
}

/* Ausgabe in einen Programmpuffer mit Zeigern in denselben Puffer (wie Windows): erst Groesse zaehlen, dann schreiben */
struct ausg { uint64_t b; uint32_t pos, max; int schreiben; };
static uint64_t ausg_platz(struct ausg* a, uint32_t n, uint32_t ausr) {
    a->pos = (a->pos + ausr - 1) & ~(ausr - 1);
    uint64_t r = a->b + a->pos; a->pos += n; return a->schreiben ? r : 0;
}
static uint64_t ausg_text(struct ausg* a, const char* s) { uint32_t l = (uint32_t)strlen(s) + 1; uint64_t r = ausg_platz(a, l, 1); if (r) memcpy((void*)r, s, l); return r; }
static uint64_t ausg_daten(struct ausg* a, const uint8_t* d, uint32_t n, int umgekehrt) {
    uint64_t r = ausg_platz(a, n, 1);
    if (r) { if (umgekehrt) for (uint32_t i = 0; i < n; i++) ((uint8_t*)r)[i] = d[n - 1 - i]; else memcpy((void*)r, d, n); }
    return r;
}
static void blob_setzen(struct ausg* a, int ps, uint64_t s, int o_cb, int o_pb, const uint8_t* d, uint32_t n, int umgekehrt) {
    uint64_t r = ausg_daten(a, d, n, umgekehrt);
    if (a->schreiben) { put32(s, o_cb, n); putp(ps, s, o_pb, r); }
}
static void alg_setzen(struct ausg* a, int ps, uint64_t s, int o_oid, int o_cb, int o_pb, const uint8_t* alg, uint32_t algl) {
    const uint8_t *oid, *par; uint32_t oidl, parl; char t[96] = "";
    if (!der_teil(alg, algl, 0, &oid, &oidl)) oid_text(oid, oidl, t, sizeof t);
    uint64_t r = ausg_text(a, t); if (a->schreiben) putp(ps, s, o_oid, r);
    if (!der_teil(alg, algl, 1, &par, &parl)) blob_setzen(a, ps, s, o_cb, o_pb, par, parl, 0);
}
/* CRYPT_ATTRIBUTES aus [0]/[1] IMPLICIT SET OF Attribute */
static void attr_setzen(struct ausg* a, int ps, uint64_t s, int o_n, int o_rg, const uint8_t* set, uint32_t setl) {
    int oa[4]; int ga = lay("pdp", ps, oa); int ob[2]; int gb = lay("dp", ps, ob);
    uint32_t n = 0; if (set) { const uint8_t* e; uint32_t el; while (!der_teil(set, setl, (int)n, &e, &el)) n++; }
    uint64_t rg = ausg_platz(a, n * (uint32_t)ga, (uint32_t)ps);
    if (a->schreiben) { put32(s, o_n, n); putp(ps, s, o_rg, n ? rg : 0); }
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *at, *oid, *werte; uint32_t atl, oidl, wertel; der_teil(set, setl, (int)i, &at, &atl);
        char t[96] = ""; if (!der_teil(at, atl, 0, &oid, &oidl)) oid_text(oid, oidl, t, sizeof t);
        uint64_t e = rg + i * (uint64_t)ga; uint64_t ot = ausg_text(a, t);
        uint32_t nw = 0; int hat = !der_teil(at, atl, 1, &werte, &wertel);
        if (hat) { const uint8_t* v; uint32_t vl; while (!der_teil(werte, wertel, (int)nw, &v, &vl)) nw++; }
        uint64_t wb = ausg_platz(a, nw * (uint32_t)gb, (uint32_t)ps);
        if (a->schreiben) { putp(ps, e, oa[0], ot); put32(e, oa[1], nw); putp(ps, e, oa[2], nw ? wb : 0); }
        for (uint32_t j = 0; j < nw; j++) { const uint8_t* v; uint32_t vl; der_teil(werte, wertel, (int)j, &v, &vl); blob_setzen(a, ps, wb + j * (uint64_t)gb, ob[0], ob[1], v, vl, 0); }
    }
}
static int signer_hol(const struct p7* p, uint32_t idx, const uint8_t** si, uint32_t* sil) { return der_teil(p->signer, p->signerl, (int)idx, si, sil); }
/* SignerInfo: Teile nach Art (Version, IssuerAndSerial, DigestAlg, [0], EncAlg, EncDigest, [1]) */
struct signer { const uint8_t *iss, *ser, *dalg, *auth, *ealg, *edig, *unauth; uint32_t issl, serl, dalgl, authl, ealgl, edigl, unauthl; uint32_t version; };
static int signer_zerlegen(const uint8_t* si, uint32_t sil, struct signer* s) {
    memset(s, 0, sizeof *s); int stufe = 0;
    for (int i = 0; ; i++) {
        const uint8_t* e; uint32_t el; if (der_teil(si, sil, i, &e, &el)) break;
        uint32_t k, l; der_kopf(e, el, &k, &l);
        if (i == 0) { if (e[0] == 0x02 && l) s->version = e[k + l - 1]; continue; }
        if (i == 1) { if (e[0] != 0x30 || der_teil(e, el, 0, &s->iss, &s->issl)) return -1;
                      const uint8_t* sn; uint32_t snl; if (der_teil(e, el, 1, &sn, &snl)) return -1; uint32_t k2, l2; der_kopf(sn, snl, &k2, &l2); s->ser = sn + k2; s->serl = l2; continue; }
        if (e[0] == 0xA0) { s->auth = e; s->authl = el; continue; }
        if (e[0] == 0xA1) { s->unauth = e; s->unauthl = el; continue; }
        if (e[0] == 0x30) { if (stufe == 0) { s->dalg = e; s->dalgl = el; } else { s->ealg = e; s->ealgl = el; } stufe++; continue; }
        if (e[0] == 0x04) { s->edig = e + k; s->edigl = l; }
    }
    return s->iss ? 0 : -1;
}
static void signer_schreiben(struct ausg* a, int ps, const struct signer* s, int nur_cert_info) {
    if (nur_cert_info) {   /* CERT_INFO mit Aussteller und Seriennummer */
        int oi[32]; int g = lay(L_INFO, ps, oi); uint64_t b = ausg_platz(a, (uint32_t)g, (uint32_t)ps);
        if (b) memset((void*)b, 0, (size_t)g);
        blob_setzen(a, ps, b, oi[1], oi[2], s->ser, s->serl, 1);
        blob_setzen(a, ps, b, oi[6], oi[7], s->iss, s->issl, 0);
        return;
    }
    int o[24]; int g = lay("d" "AdpA" "AdpA" "ApdpA" "ApdpA" "AdpA" "AdpA" "AdpA", ps, o);   /* CMSG_SIGNER_INFO */
    uint64_t b = ausg_platz(a, (uint32_t)g, (uint32_t)ps); if (b) { memset((void*)b, 0, (size_t)g); put32(b, o[0], s->version); }
    blob_setzen(a, ps, b, o[1], o[2], s->iss, s->issl, 0);
    blob_setzen(a, ps, b, o[3], o[4], s->ser, s->serl, 1);   /* Seriennummer little-endian */
    if (s->dalg) alg_setzen(a, ps, b, o[5], o[6], o[7], s->dalg, s->dalgl);
    if (s->ealg) alg_setzen(a, ps, b, o[8], o[9], o[10], s->ealg, s->ealgl);
    if (s->edig) blob_setzen(a, ps, b, o[11], o[12], s->edig, s->edigl, 0);
    attr_setzen(a, ps, b, o[13], o[14], s->auth, s->authl);
    attr_setzen(a, ps, b, o[15], o[16], s->unauth, s->unauthl);
}
static uint64_t f_CryptMsgGetParam(struct w_proz* w, struct interrupt_frame* f) {   /* (hMsg, Art, Index, pvData, pcbData) */
    int ps = w->pe32 ? 4 : 8; struct p7 p; uint32_t art = (uint32_t)P2, idx = (uint32_t)P3;
    if (msg_hol(w, P1, &p) || !wl(w, P5, 4)) { w_fehler(w, E_INVALIDARG); return 0; }
    uint32_t gr = *(uint32_t*)P5;
    uint8_t zahl[4]; const uint8_t* roh = 0; uint32_t rohl = 0; struct signer s; int signer_art = 0;
    switch (art) {
    case 1: put32((uint64_t)(uintptr_t)zahl, 0, 2); roh = zahl; rohl = 4; break;   /* CMSG_TYPE_PARAM: CMSG_SIGNED */
    case 5: case 11: {   /* CMSG_SIGNER_COUNT_PARAM, CMSG_CERT_COUNT_PARAM */
        const uint8_t* m = art == 5 ? p.signer : p.certs; uint32_t ml = art == 5 ? p.signerl : p.certsl, c = 0;
        const uint8_t* e; uint32_t el; while (m && !der_teil(m, ml, (int)c, &e, &el)) c++;
        put32((uint64_t)(uintptr_t)zahl, 0, c); roh = zahl; rohl = 4; break; }
    case 12: if (!p.certs || der_teil(p.certs, p.certsl, (int)idx, &roh, &rohl)) { w_fehler(w, 0x8009100Bu); return 0; } break;   /* CMSG_CERT_PARAM; sonst CRYPT_E_INVALID_INDEX */
    case 2: {   /* CMSG_CONTENT_PARAM: Inhalt von encapContentInfo ([0] EXPLICIT) */
        const uint8_t *a0, *c; uint32_t a0l, cl, k, l;
        if (!p.encap || der_teil(p.encap, p.encapl, 1, &a0, &a0l) || der_teil(a0, a0l, 0, &c, &cl)) { rohl = 0; roh = zahl; break; }
        if (c[0] == 0x04 && !der_kopf(c, cl, &k, &l)) { roh = c + k; rohl = l; } else { roh = c; rohl = cl; }
        break; }
    case 4: {   /* CMSG_INNER_CONTENT_TYPE_PARAM: OID als Text */
        static char t[96]; const uint8_t* o; uint32_t ol; t[0] = 0;
        if (p.encap && !der_teil(p.encap, p.encapl, 0, &o, &ol)) oid_text(o, ol, t, sizeof t);
        roh = (const uint8_t*)t; rohl = (uint32_t)strlen(t) + 1; break; }
    case 6: case 7: case 9: case 10: {   /* SIGNER_INFO, SIGNER_CERT_INFO, SIGNER_AUTH_ATTR, SIGNER_UNAUTH_ATTR */
        const uint8_t* si; uint32_t sil;
        if (signer_hol(&p, idx, &si, &sil) || signer_zerlegen(si, sil, &s)) { w_fehler(w, 0x8009100Bu); return 0; }
        signer_art = (int)art; break; }
    default: w_fehler(w, 0x8009100Cu); return 0;   /* CRYPT_E_INVALID_MSG_TYPE: andere Abfragen gibt es nicht */
    }
    if (!signer_art) {
        *(uint32_t*)P5 = rohl;
        if (!P4) return 1;
        if (gr < rohl) { w_fehler(w, 234); return 0; }   /* ERROR_MORE_DATA */
        if (!wl(w, P4, rohl)) { w_fehler(w, E_INVALIDARG); return 0; }
        memcpy((void*)P4, roh, rohl); return 1;
    }
    struct ausg a = { P4, 0, gr, 0 };
    for (int durch = 0; durch < 2; durch++) {
        a.pos = 0;
        if (signer_art == 9 || signer_art == 10) { int o[2]; int g = lay("dp", ps, o); uint64_t b = ausg_platz(&a, (uint32_t)g, (uint32_t)ps);
            if (signer_art == 9) attr_setzen(&a, ps, b, o[0], o[1], s.auth, s.authl); else attr_setzen(&a, ps, b, o[0], o[1], s.unauth, s.unauthl); }
        else signer_schreiben(&a, ps, &s, signer_art == 7);
        if (durch == 0) {
            *(uint32_t*)P5 = a.pos;
            if (!P4) return 1;
            if (gr < a.pos) { w_fehler(w, 234); return 0; }
            if (!wl(w, P4, a.pos)) { w_fehler(w, E_INVALIDARG); return 0; }
            memset((void*)P4, 0, a.pos); a.schreiben = 1;
        }
    }
    return 1;
}

/* ─── Namen: CertGetNameStringA/W (Inhaber oder mit CERT_NAME_ISSUER_FLAG Aussteller) ─── */
static int name_attr(const uint8_t* name, uint32_t nl, const char* such_oid, char* aus, int max) {   /* erster Wert mit OID, UTF-8 */
    for (int i = 0; ; i++) {
        const uint8_t* rdn; uint32_t rl; if (der_teil(name, nl, i, &rdn, &rl)) return -1;
        for (int j = 0; ; j++) {
            const uint8_t *atv, *oid, *v; uint32_t al, ol, vl; if (der_teil(rdn, rl, j, &atv, &al)) break;
            if (der_teil(atv, al, 0, &oid, &ol) || der_teil(atv, al, 1, &v, &vl)) continue;
            char t[64]; oid_text(oid, ol, t, sizeof t); if (strcmp(t, such_oid)) continue;
            uint32_t k, l; if (der_kopf(v, vl, &k, &l)) continue;
            int n = 0;
            if (v[0] == 0x1E) {   /* BMPString (UTF-16BE) -> UTF-8 */
                for (uint32_t q = 0; q + 1 < l && n < max - 4; q += 2) { uint32_t c = ((uint32_t)v[k + q] << 8) | v[k + q + 1];
                    if (c < 0x80) aus[n++] = (char)c; else if (c < 0x800) { aus[n++] = (char)(0xC0 | (c >> 6)); aus[n++] = (char)(0x80 | (c & 63)); }
                    else { aus[n++] = (char)(0xE0 | (c >> 12)); aus[n++] = (char)(0x80 | ((c >> 6) & 63)); aus[n++] = (char)(0x80 | (c & 63)); } }
            } else if (v[0] == 0x14 || v[0] == 0x13 || v[0] == 0x16 || v[0] == 0x0C || v[0] == 0x1A) {   /* T61 (wie Latin-1), Printable, IA5, UTF8, Visible */
                for (uint32_t q = 0; q < l && n < max - 3; q++) { uint8_t c = v[k + q];
                    if (v[0] == 0x14 && c >= 0x80) { aus[n++] = (char)(0xC0 | (c >> 6)); aus[n++] = (char)(0x80 | (c & 63)); } else aus[n++] = (char)c; }
            } else continue;
            aus[n] = 0; return n;
        }
    }
}
static int name_rdn(const uint8_t* name, uint32_t nl, char* aus, int max) {   /* "CN=..., O=..., C=..." (letzter Teil zuerst, wie Windows) */
    static const struct { const char* oid; const char* k; } kurz[] = { { "2.5.4.3", "CN" }, { "2.5.4.10", "O" }, { "2.5.4.11", "OU" }, { "2.5.4.6", "C" },
        { "2.5.4.7", "L" }, { "2.5.4.8", "S" }, { "1.2.840.113549.1.9.1", "E" }, { "2.5.4.5", "SERIALNUMBER" } };
    int anz = 0; const uint8_t* rdns[32]; uint32_t rls[32];
    while (anz < 32 && !der_teil(name, nl, anz, &rdns[anz], &rls[anz])) anz++;
    int n = 0; aus[0] = 0;
    for (int i = anz - 1; i >= 0; i--) {
        const uint8_t *atv, *oid; uint32_t al, ol; if (der_teil(rdns[i], rls[i], 0, &atv, &al) || der_teil(atv, al, 0, &oid, &ol)) continue;
        char t[64]; oid_text(oid, ol, t, sizeof t); const char* k = t;
        for (unsigned q = 0; q < sizeof kurz / sizeof kurz[0]; q++) if (!strcmp(kurz[q].oid, t)) k = kurz[q].k;
        char wert[256]; if (rls[i] > 590) continue;
        { uint8_t h[600];   /* name_attr erwartet einen Namen: einzelnes RDN in eine Huelle legen */ uint32_t hl = 0; h[hl++] = 0x30; if (rls[i] < 128) h[hl++] = (uint8_t)rls[i]; else { h[hl++] = 0x82; h[hl++] = (uint8_t)(rls[i] >> 8); h[hl++] = (uint8_t)rls[i]; }
          memcpy(h + hl, rdns[i], rls[i]); hl += rls[i]; if (name_attr(h, hl, t, wert, sizeof wert) < 0) continue; }
        if (n && n < max - 2) { aus[n++] = ','; aus[n++] = ' '; }
        for (const char* c = k; *c && n < max - 1; c++) aus[n++] = *c;
        if (n < max - 1) aus[n++] = '=';
        for (const char* c = wert; *c && n < max - 1; c++) aus[n++] = *c;
        aus[n] = 0;
    }
    return n;
}
static uint64_t name_string(struct w_proz* w, struct interrupt_frame* f, int breit) {   /* (Kontext, Art, Flags, pvTypePara, psz, cch) */
    const uint8_t* der; uint32_t dl; char t[512] = ""; uint32_t art = (uint32_t)P2, fl = (uint32_t)P3;
    const uint8_t *iss, *sub; uint32_t issl, subl;
    if (!ktx_der(w, P1, &der, &dl) && !namen(der, dl, &iss, &issl, &sub, &subl)) {
        const uint8_t* nm = (fl & 1) ? iss : sub; uint32_t nml = (fl & 1) ? issl : subl;
        switch (art) {
        case 1: name_attr(nm, nml, "1.2.840.113549.1.9.1", t, sizeof t); break;                       /* CERT_NAME_EMAIL_TYPE */
        case 2: name_rdn(nm, nml, t, sizeof t); break;                                                   /* CERT_NAME_RDN_TYPE */
        case 3: { char oid[64]; if (P4 && w_str(w, P4, oid, sizeof oid) > 0) name_attr(nm, nml, oid, t, sizeof t); break; }   /* CERT_NAME_ATTR_TYPE */
        case 4: case 5: case 6: case 8:   /* SIMPLE_DISPLAY, FRIENDLY_DISPLAY, DNS, URL: CN, sonst OU, O, E-Mail */
            if (name_attr(nm, nml, "2.5.4.3", t, sizeof t) < 0 && name_attr(nm, nml, "2.5.4.11", t, sizeof t) < 0 &&
                name_attr(nm, nml, "2.5.4.10", t, sizeof t) < 0) name_attr(nm, nml, "1.2.840.113549.1.9.1", t, sizeof t);
            break;
        }
    }
    /* UTF-8 -> Ausgabe (W: UTF-16, A: Latin-1/Codepage 1252 fuer den Bereich bis 0xFF) */
    uint16_t u[512]; uint32_t n = 0;
    for (const uint8_t* c = (const uint8_t*)t; *c && n < 511; ) {
        uint32_t z = *c++;
        if (z >= 0xE0 && c[0] && c[1]) { z = ((z & 15) << 12) | ((c[0] & 63) << 6) | (c[1] & 63); c += 2; }
        else if (z >= 0xC0 && c[0]) { z = ((z & 31) << 6) | (c[0] & 63); c++; }
        u[n++] = (uint16_t)z;
    }
    uint32_t cch = (uint32_t)P6;
    if (!P5 || !cch) return n + 1;
    uint32_t m = n < cch - 1 ? n : cch - 1;
    if (!wl(w, P5, (uint64_t)cch * (breit ? 2 : 1))) return 0;
    for (uint32_t i = 0; i < m; i++) { if (breit) ((uint16_t*)P5)[i] = u[i]; else ((char*)P5)[i] = u[i] < 0x100 ? (char)u[i] : '?'; }
    if (breit) ((uint16_t*)P5)[m] = 0; else ((char*)P5)[m] = 0;
    return m + 1;
}
static uint64_t f_CertGetNameStringW(struct w_proz* w, struct interrupt_frame* f) { return name_string(w, f, 1); }
static uint64_t f_CertGetNameStringA(struct w_proz* w, struct interrupt_frame* f) { return name_string(w, f, 0); }

/* CryptHashCertificate: (hProv, Algid, Flags, pb, cb, pbHash, pcbHash) - SHA-1 (Vorgabe) und SHA-256 */
static uint64_t f_CryptHashCertificate(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t alg = (uint32_t)P2, cb = (uint32_t)P5; psa_algorithm_t a; uint32_t hl;
    if (alg == 0 || alg == 0x8004u) { a = PSA_ALG_SHA_1; hl = 20; } else if (alg == 0x800Cu) { a = PSA_ALG_SHA_256; hl = 32; }
    else { w_fehler(w, 0x80090008u); return 0; }   /* NTE_BAD_ALGID */
    if (!wl(w, P7, 4) || (cb && !wl(w, P4, cb))) { w_fehler(w, E_INVALIDARG); return 0; }
    uint32_t gr = *(uint32_t*)P7; *(uint32_t*)P7 = hl;
    if (!P6) return 1;
    if (gr < hl) { w_fehler(w, 234); return 0; }
    if (!wl(w, P6, hl)) { w_fehler(w, E_INVALIDARG); return 0; }
    uint8_t h[32]; size_t n = 0;
    if (psa_hash_compute(a, (const uint8_t*)P4, cb, h, sizeof h, &n) != PSA_SUCCESS) { w_fehler(w, 0x80090020u); return 0; }
    memcpy((void*)P6, h, hl); return 1;
}

/* Kleine CRYPT32-Bausteine fuer vsce-sign (.NET NativeAOT) */
static uint64_t f_CertFindExtension(struct w_proz* w, struct interrupt_frame* f) {   /* (OID-Text, Anzahl, CERT_EXTENSION*) -> Zeiger oder 0 */
    uint32_t n = (uint32_t)P2; int ps = w->pe32 ? 4 : 8; uint32_t gr = (uint32_t)(w->pe32 ? 16 : 32);
    char o[128]; if (!P1 || w_str(w, P1, o, sizeof o) < 0 || !P3 || n > 512 || !wl(w, P3, (uint64_t)n * gr)) { w_fehler(w, E_INVALIDARG); return 0; }
    for (uint32_t i = 0; i < n; i++) {
        uint64_t e = P3 + (uint64_t)i * gr; uint64_t pz = ps == 4 ? *(uint32_t*)e : *(uint64_t*)e; char q[128];
        if (pz && w_str(w, pz, q, sizeof q) >= 0 && !strcmp(q, o)) return e;
    }
    w_fehler(w, CRYPT_E_NOTFND); return 0;
}
static uint64_t f_CertCreateCertificateChainEngine(struct w_proz* w, struct interrupt_frame* f) {   /* (Konfiguration, *Engine): Ketten baut CertGetCertificateChain immer mit den eingebetteten Wurzeln */
    if (P2 && wl(w, P2, (uint64_t)(w->pe32 ? 4 : 8))) putp(w->pe32 ? 4 : 8, P2, 0, 0x7C45);
    return 1;
}
static uint64_t f_CertFreeCertificateChainEngine(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }

/* CertGetCertificateContextProperty: Schluesselkennung (20), SHA-1 (3) und SHA-256 (107) des Zertifikats. .NET sucht Unterzeichner
 * ueber CERT_KEY_IDENTIFIER_PROP_ID (SubjectKeyIdentifier-Erweiterung, sonst SHA-1 des oeffentlichen Schluessels). */
static uint64_t f_CertGetCertificateContextProperty(struct w_proz* w, struct interrupt_frame* f) {   /* (Kontext, Eigenschaft, pv, pcb) */
    uint32_t id = (uint32_t)P2; const uint8_t* der; uint32_t dl; uint8_t h[32]; const uint8_t* aus = 0; uint32_t al = 0; size_t hl = 0;
    if (ktx_der(w, P1, &der, &dl) || !P4 || !wl(w, P4, 4)) { w_fehler(w, E_INVALIDARG); return 0; }
    if (id == 3) { if (psa_hash_compute(PSA_ALG_SHA_1, der, dl, h, 20, &hl) == PSA_SUCCESS) { aus = h; al = 20; } }
    else if (id == 107) { if (psa_hash_compute(PSA_ALG_SHA_256, der, dl, h, 32, &hl) == PSA_SUCCESS) { aus = h; al = 32; } }
    else if (id == 20) {
        const uint8_t *tbs, *e0; uint32_t tl, e0l;
        if (!der_teil(der, dl, 0, &tbs, &tl) && !der_teil(tbs, tl, 0, &e0, &e0l)) {
            int basis = e0[0] == 0xA0 ? 1 : 0;
            const uint8_t* spki; uint32_t spkil;
            for (int i = basis + 6; i < basis + 9 && !aus; i++) {
                const uint8_t* e; uint32_t el; if (der_teil(tbs, tl, i, &e, &el)) break;
                const uint8_t* xseq; uint32_t xl; if (e[0] != 0xA3 || der_teil(e, el, 0, &xseq, &xl)) continue;
                for (int j = 0; j < 64 && !aus; j++) {
                    const uint8_t *x, *xo, *xv; uint32_t xxl, xol, xvl; if (der_teil(xseq, xl, j, &x, &xxl) || der_teil(x, xxl, 0, &xo, &xol)) break;
                    if (xol == 5 && xo[0] == 0x06 && xo[1] == 3 && xo[2] == 0x55 && xo[3] == 0x1D && xo[4] == 0x0E) {
                        int vi = 1; const uint8_t* xc; uint32_t xcl; if (!der_teil(x, xxl, 1, &xc, &xcl) && xc[0] == 0x01) vi = 2;
                        uint32_t vk, vl; const uint8_t* inn; uint32_t inl;
                        if (!der_teil(x, xxl, vi, &xv, &xvl) && !der_kopf(xv, xvl, &vk, &vl) && !der_teil(xv + vk, vl, 0, &inn, &inl)) {
                            uint32_t ik, il; if (!der_kopf(inn, inl, &ik, &il)) { aus = inn + ik; al = il; }
                        }
                    }
                }
            }
            if (!aus && !der_teil(tbs, tl, basis + 5, &spki, &spkil)) {
                const uint8_t* bk; uint32_t bkl;
                if (!der_teil(spki, spkil, 1, &bk, &bkl)) { uint32_t k2, l2; if (!der_kopf(bk, bkl, &k2, &l2) && l2 > 1 && psa_hash_compute(PSA_ALG_SHA_1, bk + k2 + 1, l2 - 1, h, 20, &hl) == PSA_SUCCESS) { aus = h; al = 20; } }
            }
        }
    }
    if (!aus) { w_fehler(w, CRYPT_E_NOTFND); return 0; }
    uint32_t cb = *(uint32_t*)P4;
    if (!P3) { *(uint32_t*)P4 = al; return 1; }
    if (cb < al) { *(uint32_t*)P4 = al; w_fehler(w, 234); return 0; }
    if (!wl(w, P3, al)) { w_fehler(w, E_INVALIDARG); return 0; }
    memcpy((void*)P3, aus, al); *(uint32_t*)P4 = al; return 1;
}
static uint64_t f_CertAddCertificateLinkToStore(struct w_proz* w, struct interrupt_frame* f) { return f_CertAddCertificateContextToStore(w, f); }
/* OID-Tabelle (Gruppen: 1 Hash, 2 Verschluesselung, 3 oeffentlicher Schluessel, 4 Signatur) */
static const struct { const char* oid; const char* name; uint32_t gruppe, wert; const char* cng; } g_oid[] = {
    {"1.3.14.3.2.26", "sha1", 1, 0x8004, "SHA1"}, {"2.16.840.1.101.3.4.2.1", "sha256", 1, 0x800C, "SHA256"},
    {"2.16.840.1.101.3.4.2.2", "sha384", 1, 0x800D, "SHA384"}, {"2.16.840.1.101.3.4.2.3", "sha512", 1, 0x800E, "SHA512"},
    {"1.2.840.113549.2.5", "md5", 1, 0x8003, "MD5"},
    {"1.2.840.113549.1.1.1", "RSA", 3, 0x2400, "RSA"}, {"1.2.840.10045.2.1", "ECC", 3, 0xAE06, "ECDSA"},
    {"1.2.840.113549.1.1.5", "sha1RSA", 4, 0x8004, "SHA1"}, {"1.2.840.113549.1.1.11", "sha256RSA", 4, 0x800C, "SHA256"},
    {"1.2.840.113549.1.1.12", "sha384RSA", 4, 0x800D, "SHA384"}, {"1.2.840.113549.1.1.13", "sha512RSA", 4, 0x800E, "SHA512"},
    {"1.2.840.113549.1.1.10", "RSASSA-PSS", 4, 0, "RSA"},
    {"1.2.840.10045.4.1", "sha1ECDSA", 4, 0x8004, "SHA1"}, {"1.2.840.10045.4.3.2", "sha256ECDSA", 4, 0x800C, "SHA256"},
    {"1.2.840.10045.4.3.3", "sha384ECDSA", 4, 0x800D, "SHA384"}, {"1.2.840.10045.4.3.4", "sha512ECDSA", 4, 0x800E, "SHA512"},
};
static int oid_gleich(const char* a, const char* b) { for (;; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; if (!x) return 1; } }
static uint64_t f_CryptFindOIDInfo(struct w_proz* w, struct interrupt_frame* f) {   /* (Schluesselart, Schluessel, Gruppe) -> CRYPT_OID_INFO* */
    uint32_t art = (uint32_t)P1, gr = (uint32_t)P3 & 0x0FFFFFFFu; char k[96]; uint32_t wert = 0; int n = (int)(sizeof g_oid / sizeof g_oid[0]), t = -1;
    if (art == 1 || art == 2 || art == 5) { if (!P2) goto nix; if (art == 1) { if (w_str(w, P2, k, sizeof k) < 0) goto nix; } else if (w_wstr(w, P2, k, sizeof k) < 0) goto nix; }
    else if (art == 3 || art == 4) { if (!P2 || !wl(w, P2, 4)) goto nix; wert = *(uint32_t*)P2; }
    else goto nix;
    for (int i = 0; i < n && t < 0; i++) {
        if (gr && g_oid[i].gruppe != gr) continue;
        if (art == 1 && oid_gleich(k, g_oid[i].oid)) t = i;
        else if (art == 2 && oid_gleich(k, g_oid[i].name)) t = i;
        else if ((art == 3 || art == 4) && wert && g_oid[i].wert == wert) t = i;
        else if (art == 5 && oid_gleich(k, g_oid[i].cng)) t = i;
    }
    if (t < 0) goto nix;
    { uint64_t b = w_alloc(w, 320, 0); if (!b) goto nix; memset((void*)b, 0, 320);
      uint8_t* p = (uint8_t*)b; int ps = w->pe32 ? 4 : 8; (void)ps;
      char* os = (char*)(p + 64); strcpy(os, g_oid[t].oid);
      uint16_t* nm = (uint16_t*)(p + 120); for (int i = 0; g_oid[t].name[i]; i++) nm[i] = (uint8_t)g_oid[t].name[i];
      uint16_t* cg = (uint16_t*)(p + 200); for (int i = 0; g_oid[t].cng[i]; i++) cg[i] = (uint8_t)g_oid[t].cng[i];
      *(uint32_t*)(p + 0) = 64; *(uint64_t*)(p + 8) = (uint64_t)(uintptr_t)os; *(uint64_t*)(p + 16) = (uint64_t)(uintptr_t)nm;
      *(uint32_t*)(p + 24) = g_oid[t].gruppe; *(uint32_t*)(p + 28) = g_oid[t].wert;
      *(uint64_t*)(p + 48) = (uint64_t)(uintptr_t)cg; return b; }
nix:
    w_fehler(w, CRYPT_E_NOTFND); return 0;
}
static uint64_t f_CertGetValidUsages(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, CRYPT_E_NOTFND); return 0; }
static uint64_t f_CertStrToNameW(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, E_INVALIDARG); return 0; }
static uint64_t f_CryptFormatObject(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, 50); return 0; }
static uint64_t f_CryptImportPublicKeyInfoEx2(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, 50); return 0; }

const struct w_api w_api_crypt[] = {
    A(CryptQueryObject), A(CryptMsgGetParam), A(CryptMsgClose), A(CertGetNameStringW), A(CertGetNameStringA), A(CryptHashCertificate),
    A(CertOpenStore), A(CertOpenSystemStoreW), A(CertOpenSystemStoreA), A(CertCloseStore),
    A(CertCreateCertificateContext), A(CertDuplicateCertificateContext), A(CertFreeCertificateContext),
    A(CertAddCertificateContextToStore), A(CertAddEncodedCertificateToStore), A(CertEnumCertificatesInStore), A(CertGetEnhancedKeyUsage), A(CertAddStoreToCollection), A(CertFindCertificateInStore),
    A(CertFindExtension), A(CertCreateCertificateChainEngine), A(CertFreeCertificateChainEngine), A(CertAddCertificateLinkToStore), A(CertGetCertificateContextProperty), A(CryptFindOIDInfo), A(CertGetValidUsages), A(CertStrToNameW), A(CryptFormatObject), A(CryptImportPublicKeyInfoEx2),
    A(CertGetCertificateChain), A(CertFreeCertificateChain), A(CertDuplicateCertificateChain), A(CertVerifyCertificateChainPolicy),
};
const int w_api_crypt_n = (int)(sizeof w_api_crypt / sizeof w_api_crypt[0]);
