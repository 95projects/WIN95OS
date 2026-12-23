/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_TPM_H
#define VMPC_TPM_H
/*
 * vmpc_tpm.h - virtuelles TPM 2.0 (TCG PC Client Platform TPM Profile, FIFO-Schnittstelle "TIS" im Speicher bei 0xFED40000).
 *
 * Umfang: Registerschnittstelle mit 5 Ebenen (Localities), Befehlsverarbeitung, Startup/Shutdown/SelfTest/GetTestResult, GetCapability
 * (Eigenschaften, Algorithmen, Befehle, PCR-Auswahl, Handles), GetRandom/StirRandom, PCR_Read/Extend/Event/Reset (Baenke SHA-1 und
 * SHA-256, 24 PCRs), Hash, ReadClock, Clear/ClearControl/HierarchyControl/HierarchyChangeAuth/DictionaryAttack* (nehmen Eingaben an).
 * NICHT enthalten (Befehlscode -> TPM_RC_COMMAND_CODE): Schluesselerzeugung (CreatePrimary/Create/Load), Signieren/Verschluesseln,
 * Sitzungen mit Pruefung (Kennwortsitzungen werden angenommen, Autorisierungswerte nicht geprueft), NV-Indizes, Policy-Befehle,
 * ECC/RSA/AES. Es gibt kein Messprotokoll (TCG2-Protokoll/Ereignisprotokoll) und keinen dauerhaften Speicher: Seeds, Zaehler und
 * Kennwoerter gehen beim Beenden des Programms verloren.
 */
#include "vmcrypto.h"


#define VM_TPM_BASIS 0xFED40000u
#define VM_TPM_GROESSE 0x5000u
#define TPM_BUF 4096

static inline void tp_w16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void tp_w32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static inline void tp_w64(uint8_t* p, uint64_t v) { tp_w32(p, (uint32_t)(v >> 32)); tp_w32(p + 4, (uint32_t)v); }
static inline uint16_t tp_r16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
static inline uint32_t tp_r32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

/* Antwortcodes */
#define TPM_RC_SUCCESS 0u
#define TPM_RC_INITIALIZE 0x100u
#define TPM_RC_FAILURE 0x101u
#define TPM_RC_BAD_TAG 0x1Eu
#define TPM_RC_COMMAND_SIZE 0x142u
#define TPM_RC_COMMAND_CODE 0x143u
#define TPM_RC_AUTHSIZE 0x144u
#define TPM_RC_SEQUENCE 0x103u
#define TPM_RC_VALUE 0x084u          /* RC_FMT1 + 4 */
#define TPM_RC_HANDLE 0x08Bu         /* RC_FMT1 + 0xB */
#define TPM_RC_SIZE 0x095u           /* RC_FMT1 + 0x15 */
#define TPM_RC_HASH 0x083u           /* RC_FMT1 + 3 */
#define TPM_RC_P 0x040u
#define TPM_RC_1 0x100u              /* Parameter-/Handle-Nummer (Bit 8..11) */

static void vm_tpm_zufall(vm_tpm* t, uint8_t* o, uint32_t n) {
    while (n) {
        uint8_t blk[40]; __builtin_memcpy(blk, t->rng, 32); t->rng_zaehler++; tp_w64(blk + 32, t->rng_zaehler);
        uint8_t h[32]; vc_hash(2, blk, 40, h);
        uint32_t m = n > 32 ? 32 : n; __builtin_memcpy(o, h, m); o += m; n -= m;
        uint8_t nb[33]; __builtin_memcpy(nb, t->rng, 32); nb[32] = 0x52; vc_hash(2, nb, 33, t->rng);   /* Zustand weiterschalten */
    }
}
static void vm_tpm_reset(vm_pc* pc, uint64_t tsc) {
    vm_tpm* t = &pc->tpm; uint8_t save[32]; __builtin_memcpy(save, t->rng, 32); uint64_t rz = t->rng_zaehler; uint32_t rst = t->reset_zaehler;
    __builtin_memset(t, 0, sizeof *t);
    uint8_t s[56]; __builtin_memcpy(s, pc->tpm_seed, 32); __builtin_memcpy(s + 32, save, 24); tp_w64(s + 32, tsc ^ rz);
    vc_hash(2, s, 56, t->rng); t->rng_zaehler = rz;
    t->reset_zaehler = rst + 1;
    t->lok = -1; t->zustand = 0;
    for (int i = 17; i <= 22; i++) { __builtin_memset(t->pcr1[i], 0xFF, 20); __builtin_memset(t->pcr2[i], 0xFF, 32); }
    t->pcr_zaehler = 1;
}

/* ---- Befehle ---- */
typedef struct { uint8_t* o; uint32_t n; } tp_ausg;
static void tp_p8(tp_ausg* a, uint8_t v) { a->o[a->n++] = v; }
static void tp_p16(tp_ausg* a, uint16_t v) { tp_w16(a->o + a->n, v); a->n += 2; }
static void tp_p32(tp_ausg* a, uint32_t v) { tp_w32(a->o + a->n, v); a->n += 4; }
static void tp_pb(tp_ausg* a, const void* d, uint32_t n) { __builtin_memcpy(a->o + a->n, d, n); a->n += n; }

static int tp_hashlen(uint16_t alg) { return alg == 4 ? 20 : alg == 0xB ? 32 : alg == 0xC ? 48 : alg == 0xD ? 64 : 0; }
static int tp_hashnr(uint16_t alg) { return alg == 4 ? 1 : alg == 0xB ? 2 : alg == 0xC ? 3 : alg == 0xD ? 4 : 0; }

/* TPM_CAP_TPM_PROPERTIES (TPM_PT_*) */
static int tp_bekannt(uint32_t cc);
static int tp_eigenschaft(uint32_t p, uint32_t* v) {
    switch (p) {
    case 0x100: *v = 0x322E3000; return 1;                 /* FAMILY_INDICATOR "2.0" */
    case 0x101: *v = 0; return 1;                          /* LEVEL */
    case 0x102: *v = 138; return 1;                        /* REVISION 1.38 */
    case 0x103: *v = 1; return 1; case 0x104: *v = 2022; return 1;       /* DAY_OF_YEAR, YEAR */
    case 0x105: *v = 0x57393520; return 1;                 /* MANUFACTURER "W95 " */
    case 0x106: *v = 0x56544D20; return 1;                 /* VENDOR_STRING_1 "VTM " */
    case 0x107: case 0x108: case 0x109: case 0x10A: *v = 0; return 1;
    case 0x10B: *v = 0x00010000; return 1; case 0x10C: *v = 0; return 1; /* FIRMWARE_VERSION */
    case 0x10D: *v = TPM_BUF; return 1;                    /* INPUT_BUFFER */
    case 0x10E: *v = 3; return 1; case 0x10F: *v = 7; return 1; case 0x110: *v = 3; return 1;   /* HR_TRANSIENT_MIN, HR_PERSISTENT_MIN, HR_LOADED_MIN */
    case 0x111: *v = 3; return 1;                          /* ACTIVE_SESSIONS_MAX */
    case 0x112: *v = 24; return 1; case 0x113: *v = 3; return 1; case 0x114: *v = 255; return 1;   /* PCR_COUNT, PCR_SELECT_MIN, CONTEXT_GAP_MAX */
    case 0x116: *v = 8; return 1; case 0x117: *v = 64; return 1;                                /* NV_COUNTERS_MAX, NV_INDEX_MAX */
    case 0x118: *v = 3; return 1; case 0x119: *v = 0; return 1; case 0x11A: *v = 0xB; return 1;  /* MEMORY, CLOCK_UPDATE, CONTEXT_HASH */
    case 0x11B: *v = 6; return 1; case 0x11C: *v = 128; return 1; case 0x11D: *v = 0; return 1;  /* CONTEXT_SYM, CONTEXT_SYM_SIZE, ORDERLY_COUNT */
    case 0x11E: *v = TPM_BUF; return 1; case 0x11F: *v = TPM_BUF; return 1; case 0x120: *v = 48; return 1;
    case 0x121: *v = 1024; return 1; case 0x122: *v = 512; return 1;
    case 0x123: *v = 1; return 1; case 0x124: *v = 0; return 1; case 0x125: *v = 138; return 1; /* PS_* */
    case 0x126: *v = 1; return 1; case 0x127: *v = 2022; return 1; case 0x128: *v = 0; return 1;
    case 0x129: case 0x12A: { uint32_t c = 0; for (uint32_t k = 0x11F; k < 0x1A0; k++) c += tp_bekannt(k); *v = c; return 1; }   /* TOTAL_COMMANDS, LIBRARY_COMMANDS */
    case 0x12B: *v = 0; return 1; case 0x12C: *v = 1024; return 1; case 0x12D: *v = 0; return 1; case 0x12E: *v = 1024; return 1;
    case 0x200: *v = 0; return 1; case 0x201: *v = 0xF; return 1; case 0x202: *v = 0; return 1; case 0x203: *v = 0; return 1;
    case 0x204: *v = 3; return 1; case 0x205: *v = 0; return 1; case 0x206: *v = 64; return 1; case 0x207: *v = 3; return 1;
    case 0x208: *v = 0; return 1; case 0x209: *v = 7; return 1; case 0x20A: *v = 0; return 1; case 0x20B: *v = 8; return 1;
    case 0x20C: *v = 0; return 1; case 0x20D: *v = 0; return 1; case 0x20E: *v = 0; return 1; case 0x20F: *v = 32; return 1;
    case 0x210: *v = 7200; return 1; case 0x211: *v = 86400; return 1; case 0x212: *v = 0; return 1; case 0x213: case 0x214: *v = 0; return 1;
    }
    return 0;
}
/* tatsaechlich verarbeitete Befehle */
static int tp_bekannt(uint32_t cc) {
    switch (cc) {
    case 0x144: case 0x145: case 0x143: case 0x142: case 0x17C: case 0x17B: case 0x146: case 0x17A: case 0x17E: case 0x182: case 0x13C: case 0x13D:
    case 0x17D: case 0x181: case 0x126: case 0x127: case 0x121: case 0x129: case 0x139: case 0x13A: case 0x12E: case 0x183:
        return 1;
    }
    return 0;
}

static uint32_t tp_pcr_auswahl(const uint8_t* in, uint32_t n, uint32_t* pos, uint16_t alg[4], uint8_t sel[4][4], int* cnt) {
    if (*pos + 4 > n) return TPM_RC_COMMAND_SIZE;
    uint32_t c = tp_r32(in + *pos); *pos += 4; if (c > 4) return TPM_RC_VALUE; *cnt = (int)c;
    for (uint32_t i = 0; i < c; i++) {
        if (*pos + 3 > n) return TPM_RC_COMMAND_SIZE;
        alg[i] = tp_r16(in + *pos); uint8_t sz = in[*pos + 2]; *pos += 3; if (sz > 4 || *pos + sz > n) return TPM_RC_VALUE;
        for (int j = 0; j < 4; j++) sel[i][j] = j < sz ? in[*pos + j] : 0;
        *pos += sz;
    }
    return 0;
}
/* PCR-Zugriff: bank 0 = SHA-1, 1 = SHA-256 */
static uint8_t* tp_pcr(vm_tpm* t, uint16_t alg, uint32_t i) { if (i >= 24) return 0; return alg == 4 ? t->pcr1[i] : alg == 0xB ? t->pcr2[i] : 0; }

/* Eine Befehls-Sitzungsstruktur zerlegen: Handles (nh), dann bei Tag 0x8002 Berechtigungsbereich; liefert Anfang der Parameter. */
static uint32_t tp_sitzungen(const uint8_t* in, uint32_t n, uint32_t tag, uint32_t nh, uint32_t* ppos, uint32_t* nauth, uint8_t* attrs) {
    uint32_t pos = 10 + 4 * nh; *nauth = 0;
    if (pos > n) return TPM_RC_COMMAND_SIZE;
    if (tag == 0x8002) {
        if (pos + 4 > n) return TPM_RC_COMMAND_SIZE;
        uint32_t al = tp_r32(in + pos); pos += 4; if (al > n - pos) return TPM_RC_AUTHSIZE;
        uint32_t e = pos + al, p = pos;
        while (p < e) {
            if (p + 3 > e) return TPM_RC_AUTHSIZE;
            p += 4; if (p > e) return TPM_RC_AUTHSIZE;                                /* Sitzungshandle */
            uint16_t nl = tp_r16(in + p); p += 2; if (p + nl + 1 + 2 > e) return TPM_RC_AUTHSIZE;
            p += nl; if (*nauth < 3) attrs[*nauth] = in[p]; p++;
            uint16_t hl = tp_r16(in + p); p += 2; if (p + hl > e) return TPM_RC_AUTHSIZE; p += hl;
            (*nauth)++;
        }
        pos = e;
    }
    *ppos = pos; return 0;
}

static void vm_tpm_befehl(vm_pc* pc) {
    vm_tpm* t = &pc->tpm; const uint8_t* in = t->in; uint32_t n = t->in_n;
    tp_ausg a = { t->out + 10, 0 };
    uint32_t rc = TPM_RC_SUCCESS; uint16_t rtag = 0x8001;
    uint32_t tag = tp_r16(in), cc = tp_r32(in + 6);
    uint32_t pos, nauth = 0; uint8_t at[3] = { 1, 1, 1 };
    if (n < 10 || tp_r32(in + 2) != n) { rc = TPM_RC_COMMAND_SIZE; goto ende; }
    if (tag != 0x8001 && tag != 0x8002) { rc = TPM_RC_BAD_TAG; goto ende; }
    if (!t->gestartet && cc != 0x144) { rc = TPM_RC_INITIALIZE; goto ende; }
    switch (cc) {
    case 0x144: {                                                            /* Startup */
        if (n != 12) { rc = TPM_RC_COMMAND_SIZE; break; }
        if (t->gestartet) { rc = TPM_RC_INITIALIZE; break; }
        uint16_t ty = tp_r16(in + 10); if (ty > 1) { rc = TPM_RC_VALUE | TPM_RC_P | TPM_RC_1; break; }
        t->gestartet = 1; break; }
    case 0x145: t->gestartet = 0; t->heruntergefahren = 1; break;            /* Shutdown */
    case 0x143: break;                                                       /* SelfTest */
    case 0x142: tp_p32(&a, 0); break;                                        /* IncrementalSelfTest: leere toDoList */
    case 0x17C: tp_p16(&a, 0); tp_p32(&a, 0); break;                        /* GetTestResult: leere Daten, testResult TPM_RC_SUCCESS (u32 = 2x u16) */
    case 0x17B: {                                                            /* GetRandom */
        if (n != 12) { rc = TPM_RC_COMMAND_SIZE; break; }
        uint16_t w = tp_r16(in + 10); if (w > 48) w = 48;
        tp_p16(&a, w); vm_tpm_zufall(t, a.o + a.n, w); a.n += w; break; }
    case 0x146: {                                                            /* StirRandom */
        if (n < 12) { rc = TPM_RC_COMMAND_SIZE; break; }
        uint16_t l = tp_r16(in + 10); if (12u + l != n) { rc = TPM_RC_COMMAND_SIZE; break; }
        uint8_t b[96]; __builtin_memcpy(b, t->rng, 32); uint32_t m = l > 64 ? 64 : l; __builtin_memcpy(b + 32, in + 12, m); vc_hash(2, b, 32 + m, t->rng); break; }
    case 0x17A: {                                                            /* GetCapability */
        if (n != 22) { rc = TPM_RC_COMMAND_SIZE; break; }
        uint32_t cap = tp_r32(in + 10), prop = tp_r32(in + 14), cnt = tp_r32(in + 18), got = 0; uint8_t more = 0;
        uint32_t moreat = a.n; tp_p8(&a, 0); tp_p32(&a, cap);
        if (cap == 6) {                                                      /* TPM_PROPERTIES */
            uint32_t cpos = a.n; tp_p32(&a, 0);
            for (uint32_t p = prop; p < 0x215; p++) { uint32_t v; if (!tp_eigenschaft(p, &v)) continue; if (got >= cnt || got >= 64) { more = 1; break; } tp_p32(&a, p); tp_p32(&a, v); got++; }
            tp_w32(a.o + cpos, got);
        } else if (cap == 0) {                                               /* ALGORITHMS: nur Hash-Verfahren und NULL */
            static const struct { uint16_t id; uint32_t at; } al[] = { { 4, 4 }, { 0xB, 4 }, { 0xC, 4 }, { 0xD, 4 }, { 0x10, 0 } };
            uint32_t cpos = a.n; tp_p32(&a, 0);
            for (int i = 0; i < 5; i++) { if (al[i].id < prop) continue; if (got >= cnt) { more = 1; break; } tp_p16(&a, al[i].id); tp_p32(&a, al[i].at); got++; }
            tp_w32(a.o + cpos, got);
        } else if (cap == 2) {                                               /* COMMANDS: Befehlscode + Attribute (Bits 0-15 Code, 24-26 Handles) */
            uint32_t cpos = a.n; tp_p32(&a, 0);
            for (uint32_t c = prop & 0xFFFF; c < 0x1A0; c++) { if (c < 0x11F || !tp_bekannt(c)) continue; if (got >= cnt) { more = 1; break; } tp_p32(&a, c | (1u << 25)); got++; }
            tp_w32(a.o + cpos, got);
        } else if (cap == 5) {                                               /* PCRS */
            tp_p32(&a, 2); tp_p16(&a, 4); tp_p8(&a, 3); tp_p8(&a, 0xFF); tp_p8(&a, 0xFF); tp_p8(&a, 0xFF);
            tp_p16(&a, 0xB); tp_p8(&a, 3); tp_p8(&a, 0xFF); tp_p8(&a, 0xFF); tp_p8(&a, 0xFF);
        } else if (cap == 1) {                                               /* HANDLES */
            uint32_t cpos = a.n; tp_p32(&a, 0);
            if ((prop >> 24) == 0x40) { static const uint32_t ph[] = { 0x40000001, 0x40000007, 0x40000009, 0x4000000A, 0x4000000B, 0x4000000C };
                for (int i = 0; i < 6; i++) { if (ph[i] < prop) continue; if (got >= cnt) { more = 1; break; } tp_p32(&a, ph[i]); got++; } }
            tp_w32(a.o + cpos, got);
        } else if (cap == 3 || cap == 4 || cap == 7 || cap == 8 || cap == 9 || cap == 10 || cap == 11) {     /* nicht vorhanden: leere Liste */
            tp_p32(&a, 0);
        } else { rc = TPM_RC_VALUE | TPM_RC_P | TPM_RC_1; break; }
        a.o[moreat] = more; break; }
    case 0x17E: {                                                            /* PCR_Read */
        uint32_t p = 10; uint16_t alg[4]; uint8_t sel[4][4]; int c; uint32_t r = tp_pcr_auswahl(in, n, &p, alg, sel, &c);
        if (r) { rc = r; break; }
        tp_p32(&a, t->pcr_zaehler); tp_p32(&a, (uint32_t)c);
        for (int i = 0; i < c; i++) { tp_p16(&a, alg[i]); tp_p8(&a, 3); for (int j = 0; j < 3; j++) tp_p8(&a, sel[i][j]); }
        uint32_t dpos = a.n; tp_p32(&a, 0); uint32_t dn = 0;
        for (int i = 0; i < c; i++) for (uint32_t k = 0; k < 24; k++) if (sel[i][k / 8] & (1u << (k % 8))) { uint8_t* v = tp_pcr(t, alg[i], k); if (!v) continue; int l = tp_hashlen(alg[i]); tp_p16(&a, (uint16_t)l); tp_pb(&a, v, (uint32_t)l); dn++; }
        tp_w32(a.o + dpos, dn); break; }
    case 0x182: case 0x13C: {                                                /* PCR_Extend / PCR_Event */
        if (n < 14) { rc = TPM_RC_COMMAND_SIZE; break; }
        uint32_t h = tp_r32(in + 10), r = tp_sitzungen(in, n, tag, 1, &pos, &nauth, at); if (r) { rc = r; break; }
        if (h > 23) { rc = TPM_RC_HANDLE; break; }
        if (cc == 0x182) {                                                    /* TPML_DIGEST_VALUES */
            if (pos + 4 > n) { rc = TPM_RC_COMMAND_SIZE; break; }
            uint32_t c = tp_r32(in + pos); pos += 4; uint32_t save = pos;
            for (int pass = 0; pass < 2; pass++) {                           /* erst pruefen, dann ausfuehren */
                pos = save;
                for (uint32_t i = 0; i < c; i++) {
                    if (pos + 2 > n) { rc = TPM_RC_COMMAND_SIZE; break; }
                    uint16_t alg = tp_r16(in + pos); pos += 2; int l = tp_hashlen(alg);
                    if (!l) { rc = TPM_RC_HASH; break; }
                    if (pos + (uint32_t)l > n) { rc = TPM_RC_COMMAND_SIZE; break; }
                    uint8_t* v = tp_pcr(t, alg, h);
                    if (v && pass) { uint8_t buf[128]; __builtin_memcpy(buf, v, (size_t)l); __builtin_memcpy(buf + l, in + pos, (size_t)l); vc_hash(tp_hashnr(alg), buf, (size_t)(2 * l), v); }
                    pos += (uint32_t)l;
                }
                if (rc) break;
            }
            if (rc) break;
            t->pcr_zaehler++;
        } else {                                                              /* TPM2B_EVENT -> Digest je Bank */
            if (pos + 2 > n) { rc = TPM_RC_COMMAND_SIZE; break; }
            uint16_t el = tp_r16(in + pos); pos += 2; if (pos + el > n) { rc = TPM_RC_COMMAND_SIZE; break; }
            static const uint16_t algs[2] = { 4, 0xB };
            tp_p32(&a, 2);
            for (int i = 0; i < 2; i++) {
                int l = tp_hashlen(algs[i]); uint8_t d[64]; vc_hash(tp_hashnr(algs[i]), in + pos, el, d);
                tp_p16(&a, algs[i]); tp_pb(&a, d, (uint32_t)l);
                uint8_t* v = tp_pcr(t, algs[i], h);
                if (v) { uint8_t buf[128]; __builtin_memcpy(buf, v, (size_t)l); __builtin_memcpy(buf + l, d, (size_t)l); vc_hash(tp_hashnr(algs[i]), buf, (size_t)(2 * l), v); }
            }
            t->pcr_zaehler++;
        }
        break; }
    case 0x13D: {                                                            /* PCR_Reset */
        if (n < 14) { rc = TPM_RC_COMMAND_SIZE; break; }
        uint32_t h = tp_r32(in + 10), r = tp_sitzungen(in, n, tag, 1, &pos, &nauth, at); if (r) { rc = r; break; }
        if (h != 16 && h != 23) { rc = TPM_RC_VALUE; break; }
        __builtin_memset(t->pcr1[h], 0, 20); __builtin_memset(t->pcr2[h], 0, 32); t->pcr_zaehler++; break; }
    case 0x17D: {                                                            /* Hash: data, hashAlg, hierarchy */
        if (n < 20) { rc = TPM_RC_COMMAND_SIZE; break; }
        uint16_t dl = tp_r16(in + 10); if (12u + dl + 6 != n) { rc = TPM_RC_COMMAND_SIZE; break; }
        uint16_t alg = tp_r16(in + 12 + dl); int l = tp_hashlen(alg); if (!l) { rc = TPM_RC_HASH | TPM_RC_P | 0x200; break; }
        uint8_t d[64]; vc_hash(tp_hashnr(alg), in + 12, dl, d);
        tp_p16(&a, (uint16_t)l); tp_pb(&a, d, (uint32_t)l);
        tp_p16(&a, 0x8024); tp_p32(&a, 0x40000007); tp_p16(&a, 0);           /* leeres Hash-Ticket (NULL-Hierarchie) */
        break; }
    case 0x181: {                                                            /* ReadClock */
        t->takt_ms = pc->cpu.tsc / 100000u; tp_w64(a.o + a.n, t->takt_ms); a.n += 8; tp_w64(a.o + a.n, t->takt_ms); a.n += 8;
        tp_p32(&a, t->reset_zaehler - 1); tp_p32(&a, 0); tp_p8(&a, 1); break; }
    case 0x126: case 0x127: case 0x121: case 0x129: case 0x139: case 0x13A: case 0x12E: case 0x183: {
        /* Clear, ClearControl, HierarchyControl, HierarchyChangeAuth, DictionaryAttack*, SetPrimaryPolicy, PCR_SetAuthValue: Eingaben werden angenommen */
        if (n < 14) { rc = TPM_RC_COMMAND_SIZE; break; }
        uint32_t r = tp_sitzungen(in, n, tag, 1, &pos, &nauth, at); if (r) rc = r; break; }
    default: rc = TPM_RC_COMMAND_CODE; break;
    }
ende:
    if (rc == TPM_RC_SUCCESS && (tag == 0x8002) && nauth) {                    /* Antwort mit Sitzungen */
        uint32_t params = a.n;
        rtag = 0x8002;
        /* Format: Handle-Bereich (hier keiner) | parameterSize | Parameter | Berechtigungsantworten */
        __builtin_memmove(a.o + 4, a.o, params); tp_w32(a.o, params); a.n += 4;
        for (uint32_t i = 0; i < nauth && i < 3; i++) { tp_p16(&a, 0); tp_p8(&a, at[i] & 1 ? 1 : 0); tp_p16(&a, 0); }
    }
    if (rc != TPM_RC_SUCCESS) { a.n = 0; rtag = 0x8001; }
    tp_w16(t->out, rc == TPM_RC_SUCCESS ? rtag : 0x8001); tp_w32(t->out + 2, 10 + a.n); tp_w32(t->out + 6, rc);
    t->out_n = 10 + a.n;
}

/* ---- TIS-Register ---- */
#define TIS_STS_VALID 0x80u
#define TIS_STS_READY 0x40u
#define TIS_STS_GO 0x20u
#define TIS_STS_AVAIL 0x10u
#define TIS_STS_EXPECT 0x08u
#define TIS_STS_SELFTEST 0x04u
#define TIS_STS_RETRY 0x02u

static uint32_t vm_tpm_sts(vm_tpm* t) {
    uint32_t s = TIS_STS_VALID | TIS_STS_SELFTEST;
    if (t->zustand == 1) s |= TIS_STS_READY;
    if (t->zustand == 2 && t->in_n < 10) s |= TIS_STS_EXPECT;
    if (t->zustand == 2 && t->in_n >= 10 && t->in_n < tp_r32(t->in + 2)) s |= TIS_STS_EXPECT;
    if (t->zustand == 4 && t->out_pos < t->out_n) s |= TIS_STS_AVAIL;
    s |= (uint32_t)64 << 8;                                                   /* burstCount */
    return s;
}
static void vm_tpm_idle(vm_tpm* t) { t->zustand = 0; t->in_n = 0; t->out_n = 0; t->out_pos = 0; }
static uint32_t vm_tpm_lesen(vm_pc* pc, uint32_t off, int sz) {
    vm_tpm* t = &pc->tpm; uint32_t lok = off >> 12, reg = off & 0xFFF, v = 0;
    if (lok > 4) return 0xFFFFFFFFu;
    uint32_t base = reg & ~3u;
    switch (base) {
    case 0x00: v = 0x80u | (t->lok == (int)lok ? 0x20u : 0) | (t->seized ? 0x10u : 0) | (t->pending ? 0x04u : 0) | 0x01u; break;
    case 0x08: v = t->int_en; break;
    case 0x0C: v = t->int_vec; break;
    case 0x10: v = t->int_sts; break;
    case 0x14: v = 0x30000600u; break;
    case 0x18: v = vm_tpm_sts(t); break;
    case 0x24: {                                                              /* Datenfifo */
        for (int i = 0; i < (sz > 4 ? 4 : sz); i++) {
            uint8_t b = 0; if (t->zustand == 4 && t->out_pos < t->out_n) b = t->out[t->out_pos++];
            v |= (uint32_t)b << (8 * i);
        }
        if (t->zustand == 4 && t->out_pos >= t->out_n) t->int_sts &= ~1u;
        return v; }
    case 0x30: v = 0x000000A1u | 0x30u; break;                                /* INTERFACE_ID: FIFO, Version 1.3 */
    case 0xF00: v = 0x00025739u; break;                                       /* DID 0x0002, VID 0x5739 */
    case 0xF04: v = 0x01; break;
    default: v = 0; break;
    }
    return v >> (8 * (reg & 3));
}
static void vm_tpm_schreiben(vm_pc* pc, uint32_t off, uint32_t v, int sz) {
    vm_tpm* t = &pc->tpm; uint32_t lok = off >> 12, reg = off & 0xFFF;
    if (lok > 4) return;
    if (reg == 0x00) {
        if (v & 0x20) { if (t->lok == (int)lok) { t->lok = -1; if (t->pending) { t->pending = 0; } } }          /* Ebene abgeben */
        if (v & 0x02) { if (t->lok < 0) { t->lok = (int)lok; } else if (t->lok != (int)lok) t->pending = 1; }     /* Ebene anfordern */
        if (v & 0x08) { if (t->lok >= 0 && t->lok != (int)lok && (int)lok > t->lok) { t->lok = (int)lok; t->seized = 1; } }
        if (v & 0x10) t->seized = 0;
        return;
    }
    switch (reg & ~3u) {
    case 0x08: t->int_en = v; return;
    case 0x0C: t->int_vec = (uint8_t)v; return;
    case 0x10: t->int_sts &= ~v; return;
    case 0x18: {
        if (v & TIS_STS_READY) { if (t->zustand != 1) { vm_tpm_idle(t); t->zustand = 1; } else t->zustand = 1; }
        if (v & 0x02u) { if (t->zustand == 4) t->out_pos = 0; }
        if ((v & TIS_STS_GO) && t->zustand == 2 && t->in_n >= 10 && t->in_n == tp_r32(t->in + 2)) {
            vm_tpm_befehl(pc); t->out_pos = 0; t->zustand = 4; t->int_sts |= 1u;
        }
        return; }
    case 0x24: {
        if (t->zustand == 1) { t->zustand = 2; t->in_n = 0; }
        if (t->zustand != 2) return;
        for (int i = 0; i < (sz > 4 ? 4 : sz); i++) {
            if (t->in_n >= TPM_BUF) break;
            if (t->in_n >= 10 && t->in_n >= tp_r32(t->in + 2)) break;           /* ueberzaehlige Bytes */
            t->in[t->in_n++] = (uint8_t)(v >> (8 * i));
        }
        return; }
    }
}
#endif
