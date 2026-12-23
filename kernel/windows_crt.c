/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: msvcrt/UCRT-Teilmenge (C-Laufzeit fuer Konsolenprogramme), eigene Umsetzung. Siehe windows_abi.h. */
#include "windows_abi.h"
#include "userspace.h"
#include "task.h"
#include "vfs.h"
#include "timer.h"
#include "rtc.h"
#include "console.h"
#include "serial.h"
#include "heap.h"
#include "string.h"

extern uint64_t rtc_epoch(void);

static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }

/* ───── Zeichen- und Speicherfunktionen ───── */
static int slen(struct w_proz* w, uint64_t p) { int n = 0; while (w_uok(w, p + (uint64_t)n, 1) && ((const char*)p)[n]) n++; return n; }
static int wlen(struct w_proz* w, uint64_t p) { int n = 0; while (w_uok(w, p + (uint64_t)n * 2, 2) && ((const uint16_t*)p)[n]) n++; return n; }
static uint64_t c_strlen(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)slen(w, P1); }
static uint64_t c_strnlen(struct w_proz* w, struct interrupt_frame* f) { int n = slen(w, P1); return (uint64_t)((uint64_t)n < P2 ? n : (int)P2); }
static uint64_t c_wcslen(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)wlen(w, P1); }
static uint64_t c_memcpy(struct w_proz* w, struct interrupt_frame* f) { if (P3 && wl(w, P1, P3) && wl(w, P2, P3)) memmove((void*)P1, (void*)P2, P3); return P1; }
static uint64_t c_memset(struct w_proz* w, struct interrupt_frame* f) { if (P3 && wl(w, P1, P3)) memset((void*)P1, (int)P2, P3); return P1; }
static uint64_t c_memcmp(struct w_proz* w, struct interrupt_frame* f) { if (!P3 || !wl(w, P1, P3) || !wl(w, P2, P3)) return 0; return (uint64_t)(int64_t)memcmp((void*)P1, (void*)P2, P3); }
static uint64_t c_memchr(struct w_proz* w, struct interrupt_frame* f) { if (!P3 || !wl(w, P1, P3)) return 0; for (uint64_t i = 0; i < P3; i++) if (((uint8_t*)P1)[i] == (uint8_t)P2) return P1 + i; return 0; }
static uint64_t c_strcpy(struct w_proz* w, struct interrupt_frame* f) { int n = slen(w, P2); if (wl(w, P1, (uint64_t)n + 1) && wl(w, P2, (uint64_t)n + 1)) memmove((void*)P1, (void*)P2, (size_t)n + 1); return P1; }
static uint64_t c_strncpy(struct w_proz* w, struct interrupt_frame* f) {
    if (!P3 || !wl(w, P1, P3)) return P1;
    int n = slen(w, P2); uint64_t k = (uint64_t)n < P3 ? (uint64_t)n : P3;
    if (!wl(w, P2, k)) return P1;
    memmove((void*)P1, (void*)P2, k); if (k < P3) memset((void*)(P1 + k), 0, P3 - k); return P1;
}
static uint64_t c_strcat(struct w_proz* w, struct interrupt_frame* f) { int a = slen(w, P1), b = slen(w, P2); if (wl(w, P1, (uint64_t)(a + b + 1)) && wl(w, P2, (uint64_t)b + 1)) memmove((void*)(P1 + (uint64_t)a), (void*)P2, (size_t)b + 1); return P1; }
static uint64_t c_strncat(struct w_proz* w, struct interrupt_frame* f) {
    int a = slen(w, P1), b = slen(w, P2); if ((uint64_t)b > P3) b = (int)P3;
    if (wl(w, P1, (uint64_t)(a + b + 1)) && wl(w, P2, (uint64_t)b)) { memmove((void*)(P1 + (uint64_t)a), (void*)P2, (size_t)b); ((char*)P1)[a + b] = 0; }
    return P1;
}
static int cmpn(struct w_proz* w, uint64_t a, uint64_t b, uint64_t n, int ci) {
    for (uint64_t i = 0; i < n; i++) {
        if (!w_uok(w, a + i, 1) || !w_uok(w, b + i, 1)) return 0;
        int x = ((const uint8_t*)a)[i], y = ((const uint8_t*)b)[i];
        if (ci) { if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; }
        if (x != y) return x - y;
        if (!x) return 0;
    }
    return 0;
}
static uint64_t c_strcmp(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)(int64_t)cmpn(w, P1, P2, (uint64_t)-1 >> 1, 0); }
static uint64_t c_strncmp(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)(int64_t)cmpn(w, P1, P2, P3, 0); }
static uint64_t c_stricmp(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)(int64_t)cmpn(w, P1, P2, (uint64_t)-1 >> 1, 1); }
static uint64_t c_strnicmp(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)(int64_t)cmpn(w, P1, P2, P3, 1); }
static uint64_t c_strchr(struct w_proz* w, struct interrupt_frame* f) {
    int n = slen(w, P1);
    for (int i = 0; i <= n; i++) if (((const char*)P1)[i] == (char)P2) return P1 + (uint64_t)i;
    return 0;
}
static uint64_t c_strrchr(struct w_proz* w, struct interrupt_frame* f) {
    int n = slen(w, P1);
    for (int i = n; i >= 0; i--) if (((const char*)P1)[i] == (char)P2) return P1 + (uint64_t)i;
    return 0;
}
static uint64_t c_strstr(struct w_proz* w, struct interrupt_frame* f) {
    int n = slen(w, P1), m = slen(w, P2);
    if (m == 0) return P1;
    for (int i = 0; i + m <= n; i++) if (!memcmp((void*)(P1 + (uint64_t)i), (void*)P2, (size_t)m)) return P1 + (uint64_t)i;
    return 0;
}
static uint64_t c_strdup(struct w_proz* w, struct interrupt_frame* f) { int n = slen(w, P1); uint64_t p = w_alloc(w, (uint64_t)n + 1, 0); if (p) memcpy((void*)p, (void*)P1, (size_t)n + 1); return p; }
static uint64_t c_wcscpy(struct w_proz* w, struct interrupt_frame* f) { int n = wlen(w, P2); if (wl(w, P1, (uint64_t)(n + 1) * 2)) memmove((void*)P1, (void*)P2, ((size_t)n + 1) * 2); return P1; }
static uint64_t c_wcscmp(struct w_proz* w, struct interrupt_frame* f) {
    for (uint64_t i = 0;; i++) { if (!w_uok(w, P1 + i * 2, 2) || !w_uok(w, P2 + i * 2, 2)) return 0; int x = ((uint16_t*)P1)[i], y = ((uint16_t*)P2)[i]; if (x != y) return (uint64_t)(int64_t)(x - y); if (!x) return 0; }
}
static uint64_t c_wcschr(struct w_proz* w, struct interrupt_frame* f) { int n = wlen(w, P1); for (int i = 0; i <= n; i++) if (((uint16_t*)P1)[i] == (uint16_t)P2) return P1 + (uint64_t)i * 2; return 0; }
static uint64_t c_toupper(struct w_proz* w, struct interrupt_frame* f) { (void)w; int c = (int)P1; return (uint64_t)(c >= 'a' && c <= 'z' ? c - 32 : c); }
static uint64_t c_tolower(struct w_proz* w, struct interrupt_frame* f) { (void)w; int c = (int)P1; return (uint64_t)(c >= 'A' && c <= 'Z' ? c + 32 : c); }
static uint64_t c_isalpha(struct w_proz* w, struct interrupt_frame* f) { (void)w; int c = (int)P1; return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static uint64_t c_isdigit(struct w_proz* w, struct interrupt_frame* f) { (void)w; int c = (int)P1; return c >= '0' && c <= '9'; }
static uint64_t c_isalnum(struct w_proz* w, struct interrupt_frame* f) { return c_isalpha(w, f) || c_isdigit(w, f); }
static uint64_t c_isspace(struct w_proz* w, struct interrupt_frame* f) { (void)w; int c = (int)P1; return c == ' ' || (c >= 9 && c <= 13); }
static uint64_t c_isupper(struct w_proz* w, struct interrupt_frame* f) { (void)w; int c = (int)P1; return c >= 'A' && c <= 'Z'; }
static uint64_t c_islower(struct w_proz* w, struct interrupt_frame* f) { (void)w; int c = (int)P1; return c >= 'a' && c <= 'z'; }
static uint64_t c_isprint(struct w_proz* w, struct interrupt_frame* f) { (void)w; int c = (int)P1; return c >= 32 && c < 127; }
static uint64_t c_ispunct(struct w_proz* w, struct interrupt_frame* f) { int c = (int)P1; return c > 32 && c < 127 && !c_isalnum(w, f); }
static uint64_t c_isxdigit(struct w_proz* w, struct interrupt_frame* f) { (void)w; int c = (int)P1; return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static uint64_t c_iscntrl(struct w_proz* w, struct interrupt_frame* f) { (void)w; int c = (int)P1; return c >= 0 && (c < 32 || c == 127); }
void w_crt_ctype_init(struct w_proz* w) {
    uint64_t t = w_alloc(w, 257 * 2, 1); if (!t) return;
    uint16_t* v = (uint16_t*)t;   /* Index -1 ... 255 */
    for (int c = 0; c < 256; c++) {
        uint16_t x = 0;
        if (c >= 'A' && c <= 'Z') x |= 0x1 | 0x100; if (c >= 'a' && c <= 'z') x |= 0x2 | 0x100;
        if (c >= '0' && c <= '9') x |= 0x4; if (c == ' ' || (c >= 9 && c <= 13)) x |= 0x8;
        if (c > 32 && c < 127 && !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) x |= 0x10;
        if (c < 32 || c == 127) x |= 0x20; if (c == ' ') x |= 0x40 | 0x8 * 0;
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) x |= 0x80;
        v[c + 1] = x;
    }
    w->ctype_tab = t + 2;
}
static uint64_t c_pctype_func(struct w_proz* w, struct interrupt_frame* f) { (void)f; return w->ctype_tab; }
static uint64_t c_p_pctype(struct w_proz* w, struct interrupt_frame* f) { (void)f; uint64_t p = w_alloc(w, 8, 0); if (p) *(uint64_t*)p = w->ctype_tab; return p; }

/* ───── Zahlen ───── */
static uint64_t strto(struct w_proz* w, uint64_t s, uint64_t endp, int base, int vorz, int bits) {
    char t[80]; int n = w_str(w, s, t, sizeof t); if (n < 0) return 0;
    int i = 0; while (t[i] == ' ' || (t[i] >= 9 && t[i] <= 13)) i++;
    int neg = 0; if (t[i] == '-' || t[i] == '+') { neg = t[i] == '-'; i++; }
    if ((base == 0 || base == 16) && t[i] == '0' && (t[i + 1] == 'x' || t[i + 1] == 'X')) { i += 2; base = 16; }
    else if (base == 0 && t[i] == '0') base = 8;
    else if (base == 0) base = 10;
    uint64_t v = 0; int any = 0;
    for (;; i++) {
        int d = t[i] >= '0' && t[i] <= '9' ? t[i] - '0' : t[i] >= 'a' && t[i] <= 'z' ? t[i] - 'a' + 10 : t[i] >= 'A' && t[i] <= 'Z' ? t[i] - 'A' + 10 : 99;
        if (d >= base) break;
        v = v * (uint64_t)base + (uint64_t)d; any = 1;
    }
    if (endp && wl(w, endp, 8)) *(uint64_t*)endp = s + (uint64_t)(any ? i : 0);
    (void)vorz; (void)bits;
    return neg ? (uint64_t)(-(int64_t)v) : v;
}
static uint64_t c_strtol(struct w_proz* w, struct interrupt_frame* f) { uint64_t v = strto(w, P1, P2, (int)P3, 1, 32); return (uint64_t)(int64_t)(int32_t)v; }
static uint64_t c_strtoul(struct w_proz* w, struct interrupt_frame* f) { return (uint32_t)strto(w, P1, P2, (int)P3, 0, 32); }
static uint64_t c_strtoll(struct w_proz* w, struct interrupt_frame* f) { return strto(w, P1, P2, (int)P3, 1, 64); }
static uint64_t c_atoi(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)(int64_t)(int32_t)strto(w, P1, 0, 10, 1, 32); }
static uint64_t c_atoll(struct w_proz* w, struct interrupt_frame* f) { return strto(w, P1, 0, 10, 1, 64); }
static uint64_t c_abs(struct w_proz* w, struct interrupt_frame* f) { (void)w; int32_t v = (int32_t)P1; return (uint32_t)(v < 0 ? -v : v); }
static uint64_t c_llabs(struct w_proz* w, struct interrupt_frame* f) { (void)w; int64_t v = (int64_t)P1; return (uint64_t)(v < 0 ? -v : v); }
static uint64_t c_rand(struct w_proz* w, struct interrupt_frame* f) { (void)f; w->rand_state = w->rand_state * 214013ULL + 2531011ULL; return (w->rand_state >> 16) & 0x7FFF; }
static uint64_t c_srand(struct w_proz* w, struct interrupt_frame* f) { w->rand_state = (uint32_t)P1; return 0; }

/* ───── Speicher ───── */
static uint64_t c_malloc(struct w_proz* w, struct interrupt_frame* f) { return w_alloc(w, P1, 0); }
static uint64_t c_calloc(struct w_proz* w, struct interrupt_frame* f) { if (P2 && P1 > (1ULL << 36) / P2) return 0; return w_alloc(w, P1 * P2, 1); }
static uint64_t c_realloc(struct w_proz* w, struct interrupt_frame* f) { return w_realloc(w, P1, P2, 0); }
static uint64_t c_free(struct w_proz* w, struct interrupt_frame* f) { w_frei(w, P1); return 0; }
static uint64_t c_msize(struct w_proz* w, struct interrupt_frame* f) { return w_groesse(w, P1); }
static uint64_t c_aligned_malloc(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t al = P2 < 16 ? 16 : P2;
    uint64_t p = w_alloc(w, P1 + al + 16, 0); if (!p) return 0;
    uint64_t a = (p + 16 + al - 1) & ~(al - 1); ((uint64_t*)a)[-1] = p; return a;
}
static uint64_t c_aligned_free(struct w_proz* w, struct interrupt_frame* f) { if (P1) w_frei(w, ((uint64_t*)P1)[-1]); return 0; }

/* ───── printf ───── */
struct pf { char* o; int max; int n; };
static void pf_c(struct pf* p, char c) { if (p->n + 1 < p->max) p->o[p->n] = c; p->n++; }
static void pf_s(struct pf* p, const char* s, int n) { for (int i = 0; i < n; i++) pf_c(p, s[i]); }
static void pf_pad(struct pf* p, char c, int n) { for (int i = 0; i < n; i++) pf_c(p, c); }

/* Zerlegung einer Zahl (double) in Dezimalziffern: exakt (Grosszahl-Arithmetik nach IEEE 754) */
static void dbl_zerlegen(uint64_t bits, char* ip, int* nip, char* fp, int* nfp, int need) {
    int ex = (int)((bits >> 52) & 0x7FF); uint64_t fr = bits & 0xFFFFFFFFFFFFFULL, m; int e;
    if (ex == 0) { m = fr; e = -1074; } else { m = fr | (1ULL << 52); e = ex - 1075; }
    *nip = 0; *nfp = 0;
    if (m == 0) { ip[(*nip)++] = '0'; return; }
    if (e >= 0) {
        uint32_t L[40]; int nl = 0; memset(L, 0, sizeof L);
        uint64_t mm = m; L[0] = (uint32_t)mm; L[1] = (uint32_t)(mm >> 32); nl = 2;
        for (int s = 0; s < e; s++) { uint32_t c = 0; for (int i = 0; i < nl; i++) { uint32_t nc = L[i] >> 31; L[i] = (L[i] << 1) | c; c = nc; } if (c && nl < 38) L[nl++] = c; }
        char rev[330]; int rn = 0;
        while (nl > 0 && rn < 320) {
            uint64_t rest = 0;
            for (int i = nl - 1; i >= 0; i--) { uint64_t cur = (rest << 32) | L[i]; L[i] = (uint32_t)(cur / 1000000000ULL); rest = cur % 1000000000ULL; }
            while (nl > 0 && L[nl - 1] == 0) nl--;
            for (int k = 0; k < 9; k++) { rev[rn++] = (char)('0' + rest % 10); rest /= 10; if (nl == 0 && rest == 0) break; }
        }
        while (rn > 1 && rev[rn - 1] == '0') rn--;
        for (int i = rn - 1; i >= 0; i--) ip[(*nip)++] = rev[i];
        return;
    }
    int k = -e;
    uint64_t ipart = k >= 64 ? 0 : m >> k;
    { char r[24]; int rn = 0; if (!ipart) r[rn++] = '0'; while (ipart) { r[rn++] = (char)('0' + ipart % 10); ipart /= 10; } while (rn) ip[(*nip)++] = r[--rn]; }
    /* Bruchteil: Zaehler n (k+4 Bit), jeweils *10 und Bits ab k abspalten */
    uint32_t N[40]; memset(N, 0, sizeof N);
    uint64_t frac = k >= 64 ? m : (m & ((1ULL << k) - 1));
    N[0] = (uint32_t)frac; N[1] = (uint32_t)(frac >> 32);
    int nl = (k + 4) / 32 + 2; if (nl > 38) nl = 38;
    for (int d = 0; d < need; d++) {
        uint32_t c = 0;
        for (int i = 0; i < nl; i++) { uint64_t cur = (uint64_t)N[i] * 10 + c; N[i] = (uint32_t)cur; c = (uint32_t)(cur >> 32); }
        unsigned dig = 0;
        for (int bb = 0; bb < 4; bb++) { int pos = k + bb; if ((pos >> 5) < nl && ((N[pos >> 5] >> (pos & 31)) & 1)) dig |= 1u << bb; }
        fp[(*nfp)++] = (char)('0' + dig);
        { int wi = k >> 5, bi = k & 31; if (wi < nl) N[wi] &= bi ? ((1u << bi) - 1) : 0u; for (int i = wi + 1; i < nl; i++) N[i] = 0; }
        int rest = 0; for (int i = 0; i < nl; i++) if (N[i]) rest = 1;
        if (!rest) break;
    }
}
/* Ziffernfolge runden (Rundung auf die naechste, bei Gleichstand nach oben) */
static int dig_runden(char* d, int nd, int stellen) {   /* rundet auf 'stellen' Stellen, liefert 1 bei Uebertrag ueber die erste Stelle */
    if (stellen >= nd) return 0;
    int auf = d[stellen] >= '5';
    for (int i = stellen; i < nd; i++) d[i] = '0';
    if (!auf) return 0;
    for (int i = stellen - 1; i >= 0; i--) { if (d[i] == '9') d[i] = '0'; else { d[i]++; return 0; } }
    return 1;
}
/* Gleitkommazahl als Text (ohne Vorzeichen). conv: f e g (klein) ; gross = E/G */
static int dbl_text(char* out, int cap, uint64_t bits, char conv, int prec, int alt, int gross) {
    int ex = (int)((bits >> 52) & 0x7FF); uint64_t fr = bits & 0xFFFFFFFFFFFFFULL; int n = 0;
    if (ex == 0x7FF) { const char* s = fr ? (gross ? "NAN" : "nan") : (gross ? "INF" : "inf"); while (*s) out[n++] = *s++; out[n] = 0; return n; }
    static char ip[340], fp[1200]; int nip, nfp;
    if (prec < 0) prec = 6;
    if (prec > 100) prec = 100;
    char lc = conv; if (lc >= 'A' && lc <= 'Z') lc = (char)(lc + 32);
    int need = (lc == 'f') ? prec + 2 : prec + 340; if (need > 1150) need = 1150;
    dbl_zerlegen(bits, ip, &nip, fp, &nfp, need);
    for (int i = nfp; i < need && i < 1150; i++) fp[i] = '0';
    int nz = (nip == 1 && ip[0] == '0');
    if (lc == 'g') {
        int P = prec == 0 ? 1 : prec;
        /* wissenschaftlicher Exponent nach Rundung auf P Stellen bestimmen */
        static char sg[1500]; int ns = 0, X;
        if (!nz) { for (int i = 0; i < nip; i++) sg[ns++] = ip[i]; X = nip - 1; for (int i = 0; i < need; i++) sg[ns++] = fp[i]; }
        else { int z = 0; while (z < need && fp[z] == '0') z++; X = z >= need ? 0 : -(z + 1); for (int i = z; i < need; i++) sg[ns++] = fp[i]; if (z >= need) { sg[ns++] = '0'; } }
        int up = dig_runden(sg, ns, P); if (up) X++;
        if (X < -4 || X >= P) { lc = 'e'; prec = P - 1; }
        else { lc = 'f'; prec = P - 1 - X; }
        int strip = !alt;
        int len = dbl_text(out, cap, bits, lc, prec, alt, gross);
        if (strip) {
            int epos = -1; for (int i = 0; i < len; i++) if (out[i] == 'e' || out[i] == 'E') epos = i;
            int end = epos >= 0 ? epos : len; int dot = -1; for (int i = 0; i < end; i++) if (out[i] == '.') dot = i;
            if (dot >= 0) { int e2 = end; while (e2 > dot + 1 && out[e2 - 1] == '0') e2--; if (e2 == dot + 1) e2 = dot; if (epos >= 0) { memmove(out + e2, out + epos, (size_t)(len - epos) + 1); len = e2 + (len - epos); } else { out[e2] = 0; len = e2; } }
        }
        return len;
    }
    if (lc == 'f') {
        static char all[1500]; int na = 0;
        for (int i = 0; i < nip; i++) all[na++] = ip[i];
        for (int i = 0; i < prec + 1; i++) all[na++] = i < nfp || 1 ? fp[i] : '0';
        all[na] = 0;
        int ipl = nip;
        int up = dig_runden(all, na, ipl + prec);
        char tmp[1500]; int tn = 0;
        if (up) tmp[tn++] = '1';
        for (int i = 0; i < ipl; i++) tmp[tn++] = all[i];
        if (prec > 0 || alt) tmp[tn++] = '.';
        for (int i = 0; i < prec; i++) tmp[tn++] = all[ipl + i];
        if (tn >= cap) tn = cap - 1;
        memcpy(out, tmp, (size_t)tn); out[tn] = 0; return tn;
    }
    /* 'e' */
    {
        static char sg[1500]; int ns = 0, X;
        if (!nz) { for (int i = 0; i < nip; i++) sg[ns++] = ip[i]; X = nip - 1; for (int i = 0; i < need; i++) sg[ns++] = fp[i]; }
        else { int z = 0; while (z < need && fp[z] == '0') z++; if (z >= need) { X = 0; sg[ns++] = '0'; for (int i = 0; i < prec + 2; i++) sg[ns++] = '0'; } else { X = -(z + 1); for (int i = z; i < need; i++) sg[ns++] = fp[i]; } }
        int up = dig_runden(sg, ns, prec + 1);
        if (up) { X++; memmove(sg + 1, sg, (size_t)ns); sg[0] = '1'; ns++; }
        out[n++] = sg[0];
        if (prec > 0 || alt) out[n++] = '.';
        for (int i = 0; i < prec; i++) out[n++] = sg[1 + i];
        out[n++] = gross ? 'E' : 'e'; out[n++] = X < 0 ? '-' : '+';
        int ax = X < 0 ? -X : X;
        if (ax >= 100) out[n++] = (char)('0' + ax / 100);
        out[n++] = (char)('0' + (ax / 10) % 10); out[n++] = (char)('0' + ax % 10);
        out[n] = 0; return n;
    }
}

/* Argumentliste: x64 8 Byte je Argument; 32-Bit-Programme (b32) liegen dicht gepackt auf ihrem Stapel bzw. in ihrer va_list:
 * int/Zeiger 4 Byte, double und long long 8 Byte (vorher wurde auch dort in 8er-Schritten gelesen). */
struct va { struct w_proz* w; uint64_t pos; int bad; int b32; };
static uint64_t va_lies(struct va* a, int n) {
    if (!w_uok(a->w, a->pos, (uint64_t)n)) { a->bad = 1; return 0; }
    uint64_t v = n == 4 ? *(const uint32_t*)a->pos : *(const uint64_t*)a->pos; a->pos += (uint64_t)n; return v;
}
static uint64_t va_n(struct va* a) { return va_lies(a, a->b32 ? 4 : 8); }      /* int, Zeiger, size_t */
static uint64_t va_n64(struct va* a) { return va_lies(a, 8); }                  /* double, long long, intmax_t */

static void fmt_core(struct pf* p, struct w_proz* w, const char* fmt, struct va* ap) {
    for (const char* s = fmt; *s; s++) {
        if (*s != '%') { pf_c(p, *s); continue; }
        s++;
        if (*s == '%') { pf_c(p, '%'); continue; }
        int links = 0, plus = 0, space = 0, alt = 0, nul = 0;
        for (;; s++) { if (*s == '-') links = 1; else if (*s == '+') plus = 1; else if (*s == ' ') space = 1; else if (*s == '#') alt = 1; else if (*s == '0') nul = 1; else break; }
        int breite = 0, prec = -1;
        if (*s == '*') { breite = (int)va_n(ap); if (breite < 0) { links = 1; breite = -breite; } s++; } else while (*s >= '0' && *s <= '9') breite = breite * 10 + (*s++ - '0');
        if (*s == '.') { s++; prec = 0; if (*s == '*') { prec = (int)va_n(ap); s++; } else while (*s >= '0' && *s <= '9') prec = prec * 10 + (*s++ - '0'); }
        int lang = 0, wide = 0;   /* lang: 1 = 64 Bit, -1 = h, -2 = hh */
        for (;;) {
            if (*s == 'h') { s++; if (*s == 'h') { s++; lang = -2; } else lang = -1; }
            else if (*s == 'l') { s++; if (*s == 'l') { s++; lang = 1; } else wide = 1; }
            else if (*s == 'I') { s++; if (s[0] == '6' && s[1] == '4') { s += 2; lang = 1; } else if (s[0] == '3' && s[1] == '2') { s += 2; lang = 0; } else lang = 2; }
            else if (*s == 'j') { s++; lang = 1; }
            else if (*s == 'z' || *s == 't') { s++; lang = 2; }
            else if (*s == 'L') { s++; }
            else if (*s == 'w') { s++; wide = 1; }
            else break;
        }
        char c = *s; if (!c) break;
        char tmp[1600]; int tn = 0; char vz = 0; const char* pre = ""; int prelen = 0;
        switch (c) {
            case 'd': case 'i': {
                if (lang == 2) lang = ap->b32 ? 0 : 1;
                uint64_t v = lang == 1 ? va_n64(ap) : va_n(ap); int64_t sv = lang == 1 ? (int64_t)v : lang == -1 ? (int16_t)v : lang == -2 ? (int8_t)v : (int32_t)v;
                uint64_t u = sv < 0 ? (uint64_t)(-sv) : (uint64_t)sv; vz = sv < 0 ? '-' : plus ? '+' : space ? ' ' : 0;
                char r[24]; int rn = 0; if (u == 0 && prec != 0) r[rn++] = '0'; while (u) { r[rn++] = (char)('0' + u % 10); u /= 10; }
                while (prec > rn && prec > 0) { tmp[tn++] = '0'; prec--; if (tn > 1500) break; }
                while (rn) tmp[tn++] = r[--rn];
                break; }
            case 'u': case 'x': case 'X': case 'o': {
                if (lang == 2) lang = ap->b32 ? 0 : 1;
                uint64_t v = lang == 1 ? va_n64(ap) : va_n(ap); v = lang == 1 ? v : lang == -1 ? (uint16_t)v : lang == -2 ? (uint8_t)v : (uint32_t)v;
                int base = c == 'u' ? 10 : c == 'o' ? 8 : 16; const char* dg = c == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
                char r[24]; int rn = 0; if (v == 0 && prec != 0) r[rn++] = '0'; uint64_t u = v; while (u) { r[rn++] = dg[u % (uint64_t)base]; u /= (uint64_t)base; }
                if (alt && v) { if (base == 16) { pre = c == 'X' ? "0X" : "0x"; prelen = 2; } else if (base == 8) { if (!(rn && r[rn - 1] == '0')) r[rn++] = '0'; } }
                while (prec > rn && prec > 0) { tmp[tn++] = '0'; prec--; if (tn > 1500) break; }
                while (rn) tmp[tn++] = r[--rn];
                break; }
            case 'p': {
                uint64_t v = va_n(ap); for (int i = ap->b32 ? 7 : 15; i >= 0; i--) tmp[tn++] = "0123456789ABCDEF"[(v >> (i * 4)) & 15];
                break; }
            case 'c': case 'C': { uint64_t v = va_n(ap); tmp[tn++] = (char)v; break; }
            case 's': case 'S': {
                uint64_t v = va_n(ap); int wd = (c == 'S') ? !wide : wide;
                if (!v) { const char* nl = "(null)"; while (*nl) tmp[tn++] = *nl++; }
                else if (wd) { int n = wlen(w, v); if (prec >= 0 && n > prec) n = prec; if (n > 1500) n = 1500; for (int i = 0; i < n; i++) { uint16_t ch = ((uint16_t*)v)[i]; tmp[tn++] = ch < 256 ? (char)ch : '?'; } }
                else { int n = slen(w, v); if (prec >= 0 && n > prec) n = prec; if (n > 1500) n = 1500; memcpy(tmp, (void*)v, (size_t)n); tn = n; }
                prec = -1; nul = 0;
                break; }
            case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
                uint64_t bits = va_n64(ap);
                vz = (bits >> 63) ? '-' : plus ? '+' : space ? ' ' : 0;
                tn = dbl_text(tmp, sizeof tmp, bits & 0x7FFFFFFFFFFFFFFFULL, (c == 'a' || c == 'A') ? 'e' : c, prec, alt, c == 'E' || c == 'G' || c == 'F' || c == 'A');
                prec = -1;
                if (((bits >> 52) & 0x7FF) == 0x7FF) nul = 0;
                break; }
            case 'n': (void)va_n(ap); break;
            default: pf_c(p, '%'); pf_c(p, c); continue;
        }
        int gesamt = tn + (vz ? 1 : 0) + prelen;
        if (!links && !nul) pf_pad(p, ' ', breite - gesamt);
        if (vz) pf_c(p, vz);
        if (prelen) pf_s(p, pre, prelen);
        if (!links && nul) pf_pad(p, '0', breite - gesamt);
        pf_s(p, tmp, tn);
        if (links) pf_pad(p, ' ', breite - gesamt);
        if (ap->bad) return;
    }
}

/* FILE-Zuordnung: 1 stdin, 2 stdout, 3 stderr, 16+i fopen-Datei, 0 ungueltig */
#define W_FD_FILE 64   /* erste Dateikennung der FILE*-Dateien des Kerns, siehe c_fileno */
static int stream_von(struct w_proz* w, uint64_t fp) {
    if (!w->iob) return 0;
    for (int i = 0; i < 3; i++) if (fp == w->iob + (uint64_t)i * W_IOB_GR(w)) return i + 1;
    for (int i = 0; i < 16; i++) if (w->crtf[i] && w->crtf[i] == fp) return 16 + i;
    return 0;
}
static int schreiben(struct w_proz* w, int st, const char* b, int n) {
    if (st == 2) { w_tty(w, b, n); return n; }
    if (st == 3) { w_tty_err(w, b, n); return n; }
    if (st >= 16) {
        struct w_h* h = &w->h[w->crtf_h[st - 16]];
        if (h->typ != WH_DATEI) return -1;
        if (h->angehaengt) vfs_seek(h->fd, 0, VFS_SEEK_END);
        int r = vfs_write(h->fd, b, (size_t)n); return r;
    }
    return -1;
}
static int ausgeben(struct w_proz* w, int st, const char* fmt, uint64_t ap) {
    char* buf = kmalloc(16384); if (!buf) return -1;
    struct pf p = { buf, 16384, 0 }; struct va a = { w, ap, 0, w->pe32 };
    fmt_core(&p, w, fmt, &a);
    int n = p.n < 16383 ? p.n : 16383;
    int r = schreiben(w, st, buf, n);
    kfree(buf);
    return r < 0 ? -1 : p.n;
}
/* Sammelstelle der Argumente: die vier Register in den Schattenbereich des Aufrufers schreiben, dann liegen alle Argumente hintereinander */
static uint64_t variadisch_x64(struct interrupt_frame* f, int fest) {
    uint64_t* sh = (uint64_t*)(f->rsp + 8);
    sh[0] = f->rcx; sh[1] = f->rdx; sh[2] = f->r8; sh[3] = f->r9;
    return (uint64_t)(sh + fest);
}
/* 32 Bit: die Argumente liegen gepackt auf dem Programmstapel (windows32_syscall merkt sich die Stelle in w->arg32) */
#define variadisch(f, fest) (w->pe32 ? w->arg32 + 4ULL * (uint64_t)(fest) : variadisch_x64(f, fest))
static uint64_t c_printf(struct w_proz* w, struct interrupt_frame* f) {
    char fmt[1024]; if (w_str(w, P1, fmt, sizeof fmt) < 0) return (uint64_t)-1;
    if (!w->pe32 && !w_uok(w, f->rsp + 8, 32)) return (uint64_t)-1;
    return (uint64_t)(int64_t)ausgeben(w, 2, fmt, variadisch(f, 1));
}
static uint64_t c_fprintf(struct w_proz* w, struct interrupt_frame* f) {
    char fmt[1024]; if (w_str(w, P2, fmt, sizeof fmt) < 0) return (uint64_t)-1;
    int st = stream_von(w, P1); if (!st) return (uint64_t)-1;
    if (!w->pe32 && !w_uok(w, f->rsp + 8, 32)) return (uint64_t)-1;
    return (uint64_t)(int64_t)ausgeben(w, st, fmt, variadisch(f, 2));
}
static uint64_t c_vprintf(struct w_proz* w, struct interrupt_frame* f) { char fmt[1024]; if (w_str(w, P1, fmt, sizeof fmt) < 0) return (uint64_t)-1; return (uint64_t)(int64_t)ausgeben(w, 2, fmt, P2); }
static uint64_t c_vfprintf(struct w_proz* w, struct interrupt_frame* f) { char fmt[1024]; if (w_str(w, P2, fmt, sizeof fmt) < 0) return (uint64_t)-1; int st = stream_von(w, P1); if (!st) return (uint64_t)-1; return (uint64_t)(int64_t)ausgeben(w, st, fmt, P3); }
static int in_puffer(struct w_proz* w, uint64_t buf, uint64_t cap, const char* fmt, uint64_t ap) {
    char* tmp = kmalloc(16384); if (!tmp) return -1;
    struct pf p = { tmp, 16384, 0 }; struct va a = { w, ap, 0, w->pe32 };
    fmt_core(&p, w, fmt, &a);
    int total = p.n;
    /* geprueft wird nur der Teil, der wirklich geschrieben wird: sprintf() der UCRT uebergibt als Laenge SIZE_MAX (vorher schlug die
     * Pruefung dann fehl und der Puffer blieb leer - CPython zeigte "[Errno  ]" ohne Zahl) */
    if (cap > 0) {
        uint64_t k = (uint64_t)total < cap - 1 ? (uint64_t)total : cap - 1; if (k > 16383) k = 16383;
        if (wl(w, buf, k + 1)) { memcpy((void*)buf, tmp, k); ((char*)buf)[k] = 0; }
    }
    kfree(tmp); return total;
}
static uint64_t c_sprintf(struct w_proz* w, struct interrupt_frame* f) {
    char fmt[1024]; if (w_str(w, P2, fmt, sizeof fmt) < 0) return (uint64_t)-1;
    if (!w->pe32 && !w_uok(w, f->rsp + 8, 32)) return (uint64_t)-1;
    return (uint64_t)(int64_t)in_puffer(w, P1, 16384, fmt, variadisch(f, 2));
}
static uint64_t c_snprintf(struct w_proz* w, struct interrupt_frame* f) {
    char fmt[1024]; if (w_str(w, P3, fmt, sizeof fmt) < 0) return (uint64_t)-1;
    if (!w->pe32 && !w_uok(w, f->rsp + 8, 32)) return (uint64_t)-1;
    return (uint64_t)(int64_t)in_puffer(w, P1, P2, fmt, variadisch(f, 3));
}
static uint64_t c_vsprintf(struct w_proz* w, struct interrupt_frame* f) { char fmt[1024]; if (w_str(w, P2, fmt, sizeof fmt) < 0) return (uint64_t)-1; return (uint64_t)(int64_t)in_puffer(w, P1, 16384, fmt, P3); }
static uint64_t c_vsnprintf(struct w_proz* w, struct interrupt_frame* f) { char fmt[1024]; if (w_str(w, P3, fmt, sizeof fmt) < 0) return (uint64_t)-1; return (uint64_t)(int64_t)in_puffer(w, P1, P2, fmt, P4); }
/* UCRT: __stdio_common_vfprintf(options, FILE*, fmt, locale, va_list) ; __stdio_common_vsprintf(options, buf, len, fmt, locale, va_list) */
/* Das erste Argument (options) ist 64 Bit breit: in 32-Bit-Programmen belegt es ZWEI Stapelplaetze, alle weiteren
 * Argumente ruecken um einen Platz nach hinten (vorher las z. B. CPython 32 Bit Puffer und Laenge verschoben -> -1). */
static uint64_t arg_nr(struct interrupt_frame* f, int i) {
    switch (i) { case 1: return f->rcx; case 2: return f->rdx; case 3: return f->r8; case 4: return f->r9; default: return *(uint64_t*)(f->rsp + 8ULL * (uint64_t)i); }
}
#define PO(n) arg_nr(f, (n) + (w->pe32 ? 1 : 0))
static uint64_t c_stdio_vfprintf(struct w_proz* w, struct interrupt_frame* f) { char fmt[1024]; if (w_str(w, PO(3), fmt, sizeof fmt) < 0) return (uint64_t)-1; int st = stream_von(w, PO(2)); if (!st) return (uint64_t)-1; return (uint64_t)(int64_t)ausgeben(w, st, fmt, PO(5)); }
static uint64_t c_stdio_vsprintf(struct w_proz* w, struct interrupt_frame* f) {
    char fmt[1024]; if (w_str(w, PO(4), fmt, sizeof fmt) < 0) return (uint64_t)-1;
    uint64_t n = PO(3); if (w->pe32 && n == 0xFFFFFFFFu) n = (uint64_t)-1;
    return (uint64_t)(int64_t)in_puffer(w, PO(2), n, fmt, PO(6));
}

static uint64_t c_puts(struct w_proz* w, struct interrupt_frame* f) { char b[2048]; int n = w_str(w, P1, b, sizeof b - 1); if (n < 0) return (uint64_t)-1; b[n++] = '\n'; w_tty(w, b, n); return 1; }
static uint64_t c_putchar(struct w_proz* w, struct interrupt_frame* f) { char c = (char)P1; w_tty(w, &c, 1); return (uint8_t)c; }
static uint64_t c_fputs(struct w_proz* w, struct interrupt_frame* f) { char b[2048]; int n = w_str(w, P1, b, sizeof b); int st = stream_von(w, P2); if (n < 0 || !st) return (uint64_t)-1; return schreiben(w, st, b, n) < 0 ? (uint64_t)-1 : 1; }
static uint64_t c_fputc(struct w_proz* w, struct interrupt_frame* f) { char c = (char)P1; int st = stream_von(w, P2); if (!st) return (uint64_t)-1; return schreiben(w, st, &c, 1) < 0 ? (uint64_t)-1 : (uint8_t)c; }
static uint64_t c_fwrite(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t n = P2 * P3; int st = stream_von(w, P4); if (!st || !wl(w, P1, n)) return 0;
    uint64_t done = 0; while (done < n) { int k = (int)(n - done > 4000 ? 4000 : n - done); int r = schreiben(w, st, (const char*)P1 + done, k); if (r <= 0) break; done += (uint64_t)r; }
    return P2 ? done / P2 : 0;
}

/* Eingabe */
static int* pb_zeiger(struct w_proz* w, int st) {
    if (st >= 1 && st <= 3) return w->iob ? (int*)(w->iob + (uint64_t)(st - 1) * W_IOB_GR(w) + W_IOB_PB(w)) : 0;
    if (st >= 16) return w->crtf[st - 16] ? (int*)(w->crtf[st - 16] + W_IOB_PB(w)) : 0;
    return 0;
}
static int zeichen_lesen(struct w_proz* w, int st) {
    { int* pb = pb_zeiger(w, st); if (pb && *pb) { int c = *pb - 1; *pb = 0; return c; } }
    if (st == 1) {
        char c; if (w_tty_lesen(w, &c, 1, 0) <= 0) return -1;
        if (c == '\r' && w->fpos < w->flen && w->fertig[w->fpos] == '\n') { w->fpos++; if (w->fpos >= w->flen) w->fpos = w->flen = 0; c = '\n'; }
        return (uint8_t)c;
    }
    if (st >= 16) {
        struct w_h* h = &w->h[w->crtf_h[st - 16]]; if (h->typ != WH_DATEI) return -1;
        uint8_t c; if (vfs_read(h->fd, &c, 1) != 1) return -1; return c;
    }
    return -1;
}
static uint64_t c_fgetc(struct w_proz* w, struct interrupt_frame* f) { int st = stream_von(w, P1); if (!st) return (uint64_t)-1; int c = zeichen_lesen(w, st); if (c < 0 && st >= 16) *(int*)(P1 + 0x2C) = 1; return (uint64_t)(int64_t)c; }
static uint64_t c_ungetc(struct w_proz* w, struct interrupt_frame* f) {
    int st = stream_von(w, P2); int* pb = st ? pb_zeiger(w, st) : 0; int c = (int)P1;
    if (!pb || c == -1 || *pb) return (uint64_t)-1;
    *pb = (c & 0xFF) + 1; if (st >= 16) *(int*)(P2 + 0x2C) = 0; return (uint64_t)(c & 0xFF);
}
static uint64_t c_getchar(struct w_proz* w, struct interrupt_frame* f) { (void)f; return (uint64_t)(int64_t)zeichen_lesen(w, 1); }
static uint64_t c_fgets(struct w_proz* w, struct interrupt_frame* f) {
    int st = stream_von(w, P3); int n = (int)P2; if (!st || n <= 0 || !wl(w, P1, (uint64_t)n)) return 0;
    char* b = (char*)P1; int i = 0;
    while (i < n - 1) { int c = zeichen_lesen(w, st); if (c < 0) { if (st >= 16) *(int*)(P3 + 0x2C) = 1; break; } b[i++] = (char)c; if (c == '\n') break; }
    b[i] = 0; return i ? P1 : 0;
}
static uint64_t c_fread(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t n = P2 * P3; int st = stream_von(w, P4); if (!st || !wl(w, P1, n)) return 0;
    uint64_t done = 0;
    if (st >= 16) { struct w_h* h = &w->h[w->crtf_h[st - 16]]; while (done < n) { uint64_t k = n - done > 16384 ? 16384 : n - done; int r = vfs_read(h->fd, (char*)P1 + done, (size_t)k); if (r <= 0) break; done += (uint64_t)r; if ((uint64_t)r < k) break; } if (done < n) *(int*)(P4 + 0x2C) = 1; }
    else if (st == 1) { while (done < n) { int c = zeichen_lesen(w, 1); if (c < 0) break; ((uint8_t*)P1)[done++] = (uint8_t)c; if (c == '\n') break; } }
    return P2 ? done / P2 : 0;
}
static uint64_t c_fflush(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t fopen_kern(struct w_proz* w, const char* n, const char* m);
static uint64_t c_fopen(struct w_proz* w, struct interrupt_frame* f) {
    char n[300], m[16]; if (w_str(w, P1, n, sizeof n) < 0 || w_str(w, P2, m, sizeof m) < 0) return 0;
    return fopen_kern(w, n, m);
}
static uint64_t c_wfopen(struct w_proz* w, struct interrupt_frame* f) {
    char n[300], m[16]; if (w_wstr(w, P1, n, sizeof n) < 0 || w_wstr(w, P2, m, sizeof m) < 0) return 0;
    return fopen_kern(w, n, m);
}
static void w_errno_setzen(struct w_proz* w, int e);
static uint64_t fopen_kern(struct w_proz* w, const char* n, const char* m) {
    uint32_t acc = 0, dispo = 3; int plus = 0, app = 0;
    for (int i = 0; m[i]; i++) if (m[i] == '+') plus = 1;
    if (m[0] == 'r') { acc = 0x80000000u | (plus ? 0x40000000u : 0); dispo = 3; }
    else if (m[0] == 'w') { acc = 0x40000000u | (plus ? 0x80000000u : 0); dispo = 2; }
    else if (m[0] == 'a') { acc = 0x40000000u | (plus ? 0x80000000u : 0); dispo = 4; app = 1; }
    else return 0;
    int slot = -1; for (int i = 0; i < 16; i++) if (!w->crtf[i]) { slot = i; break; }
    if (slot < 0) return 0;
    uint32_t err = 0; int hi = w_datei_oeffnen(w, n, acc, dispo, &err);
    if (hi < 0) {   /* errno wie die CRT: Programme unterscheiden "fehlt" (ENOENT) von anderen Fehlern (CPython: FileNotFoundError) */
        w_fehler(w, err);
        w_errno_setzen(w, (err == 2 || err == 3) ? 2 : err == 5 ? 13 : err == 80 ? 17 : err == 32 ? 13 : 22);
        return 0;
    }
    if (w->h[hi].typ != WH_DATEI) { w_datei_schliessen(w, hi); return 0; }
    uint64_t fp = w_alloc(w, 0x30, 1); if (!fp) { w_datei_schliessen(w, hi); return 0; }
    w->crtf[slot] = fp; w->crtf_h[slot] = hi; w->h[hi].angehaengt = app;
    if (app && w->h[hi].fd >= 0) vfs_seek(w->h[hi].fd, 0, VFS_SEEK_END);
    return fp;
}
/* _fdopen der Hilfs-DLL (ucrt2.c): FILE* zu einem vorhandenen Handle (die Hilfs-DLL kennt die Zuordnung Kennung -> Handle) */
static uint64_t c_w95_fdopen_h(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_DATEI) { w_errno_setzen(w, 9); return 0; }
    int hi = (int)(h - w->h);
    int slot = -1; for (int i = 0; i < 16; i++) if (!w->crtf[i]) { slot = i; break; }
    if (slot < 0) { w_errno_setzen(w, 24); return 0; }
    uint64_t fp = w_alloc(w, 0x30, 1); if (!fp) return 0;
    char m[8]; if (w_str(w, P2, m, sizeof m) < 0) m[0] = 'r';
    w->crtf[slot] = fp; w->crtf_h[slot] = hi; h->angehaengt = m[0] == 'a';
    return fp;
}
/* __p__acmdln & Co.: Adresse der Datenvariablen (wird bei Bedarf angelegt und gefuellt, windows_abi.c) */
static uint64_t c_pacmdln(struct w_proz* w, struct interrupt_frame* f) { (void)f; return w_api_adresse(w, "_acmdln"); }
static uint64_t c_pwcmdln(struct w_proz* w, struct interrupt_frame* f) { (void)f; return w_api_adresse(w, "_wcmdln"); }
static uint64_t c_ppgmptr(struct w_proz* w, struct interrupt_frame* f) { (void)f; return w_api_adresse(w, "_pgmptr"); }
static uint64_t c_perror(struct w_proz* w, struct interrupt_frame* f) {   /* "<Text>: Fehler <errno>" auf stderr */
    char b[300]; int n = 0; if (P1 && w_str(w, P1, b, 200) > 0) { while (b[n]) n++; b[n++] = ':'; b[n++] = ' '; }
    int e = w->errno_adr ? *(int32_t*)w->errno_adr : 0;
    const char* t = "Fehler "; while (*t) b[n++] = *t++;
    char z[12]; int k = 0; if (e < 0) e = -e; do { z[k++] = (char)('0' + e % 10); e /= 10; } while (e && k < 11); while (k) b[n++] = z[--k];
    b[n++] = '\n'; schreiben(w, 3, b, n); return 0;
}
static uint64_t c_clearerr(struct w_proz* w, struct interrupt_frame* f) { int st = stream_von(w, P1); if (st >= 16) *(int*)(P1 + 0x2C) = 0; return 0; }
static uint64_t c_AreFileApisANSI(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static void w_errno_setzen(struct w_proz* w, int e) { if (!w->errno_adr) w->errno_adr = w_alloc(w, 8, 1); if (w->errno_adr) *(int32_t*)w->errno_adr = e; }
/* stat-Familie: _stat64/_wstat64/_fstat64 (56 Byte, Zeiten 64 Bit) und msvcrt-_stati64/_fstati64 (32 Bit: Zeiten 32 Bit, 48 Byte) */
static int64_t fat_zeit_unix(uint16_t d, uint16_t t) {
    int j = 1980 + (d >> 9), mo = (d >> 5) & 15, ta = d & 31;
    if (mo < 1 || mo > 12 || ta < 1) return 0;
    static const int vor[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int64_t tage = 0; for (int y = 1970; y < j; y++) tage += 365 + ((y % 4 == 0 && y % 100) || y % 400 == 0);
    tage += vor[mo - 1] + ta - 1 + (mo > 2 && ((j % 4 == 0 && j % 100) || j % 400 == 0));
    return ((tage * 24 + (t >> 11)) * 60 + ((t >> 5) & 63)) * 60 + (t & 31) * 2;
}
static void stat_fuellen(struct w_proz* w, uint64_t buf, int zeit32, uint32_t modus, uint64_t groesse, int64_t zeit) {
    (void)w;
    uint8_t* b = (uint8_t*)buf; memset(b, 0, zeit32 ? 48 : 56);
    *(uint32_t*)b = 2; *(uint16_t*)(b + 6) = (uint16_t)modus; *(int16_t*)(b + 8) = 1; *(uint32_t*)(b + 16) = 2;
    *(uint64_t*)(b + 24) = groesse;
    if (zeit32) { for (int i = 0; i < 3; i++) *(int32_t*)(b + 32 + i * 4) = (int32_t)zeit; }
    else { for (int i = 0; i < 3; i++) *(int64_t*)(b + 32 + i * 8) = zeit; }
}
static uint64_t stat_kern(struct w_proz* w, const char* n, uint64_t buf, int zeit32) {
    if (!wl(w, buf, zeit32 ? 48 : 56)) { w_errno_setzen(w, 22); return (uint64_t)-1; }
    char hp[300]; if (w_pfad(w, n, hp, sizeof hp, 0) != 0) { w_errno_setzen(w, 2); return (uint64_t)-1; }
    struct vfs_dirent e; memset(&e, 0, sizeof e);
    if (hp[3] == 0) { stat_fuellen(w, buf, zeit32, 0x4000 | 0555, 0, 0); return 0; }   /* Laufwerkswurzel */
    if (vfs_stat(hp, &e) != 0) { w_errno_setzen(w, 2); return (uint64_t)-1; }
    stat_fuellen(w, buf, zeit32, (e.attributes & 0x10) ? (0x4000 | 0555) : (0x8000 | ((e.attributes & 1) ? 0444 : 0666)), e.groesse ? e.groesse : e.size, fat_zeit_unix(e.date, e.time));
    return 0;
}
/* _fullpath(buf, pfad, max) / _wfullpath: voller Windows-Pfad; buf 0 -> neu angelegt (free) */
static uint64_t fullpath_kern(struct w_proz* w, const char* n, uint64_t buf, uint64_t max, int wide) {
    char hp[300], vol[300]; if (w_pfad(w, n, hp, sizeof hp, vol) < 0) { w_errno_setzen(w, 2); return 0; }
    uint64_t l = strlen(vol), gr = (l + 1) * (wide ? 2 : 1);
    if (!buf) { buf = w_alloc(w, gr, 1); if (!buf) { w_errno_setzen(w, 12); return 0; } }
    else if (max < l + 1 || !wl(w, buf, gr)) { w_errno_setzen(w, 34); return 0; }   /* ERANGE */
    if (wide) w_a2w(vol, -1, (uint16_t*)buf, (int)l + 1); else memcpy((void*)buf, vol, l + 1);
    return buf;
}
static uint64_t c_fullpath(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P2, n, sizeof n) < 0) return 0; return fullpath_kern(w, n, P1, P3, 0); }
static uint64_t c_wfullpath(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P2, n, sizeof n) < 0) return 0; return fullpath_kern(w, n, P1, P3, 1); }
static uint64_t c_stat64(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return (uint64_t)-1; return stat_kern(w, n, P2, 0); }
static uint64_t c_wstat64(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return (uint64_t)-1; return stat_kern(w, n, P2, 0); }
static uint64_t c_stati64(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return (uint64_t)-1; return stat_kern(w, n, P2, w->pe32); }
static uint64_t fstat_kern(struct w_proz* w, int fd, uint64_t buf, int zeit32) {
    if (!wl(w, buf, zeit32 ? 48 : 56)) { w_errno_setzen(w, 22); return (uint64_t)-1; }
    if (fd >= 0 && fd < 3) { stat_fuellen(w, buf, zeit32, 0x2000 | 0666, 0, 0); return 0; }   /* Konsole: Zeichengeraet */
    if (fd >= W_FD_FILE && fd < W_FD_FILE + 16 && w->crtf[fd - W_FD_FILE]) {
        struct w_h* h = &w->h[w->crtf_h[fd - W_FD_FILE]];
        int pos = vfs_tell(h->fd); vfs_seek(h->fd, 0, VFS_SEEK_END); int64_t g = vfs_tell(h->fd); vfs_seek(h->fd, pos, VFS_SEEK_SET);
        stat_fuellen(w, buf, zeit32, 0x8000 | 0666, (uint64_t)(g < 0 ? 0 : g), 0); return 0;
    }
    w_errno_setzen(w, 9); return (uint64_t)-1;   /* EBADF */
}
static uint64_t c_fstat64(struct w_proz* w, struct interrupt_frame* f) { return fstat_kern(w, (int)P1, P2, 0); }
static uint64_t c_fstati64(struct w_proz* w, struct interrupt_frame* f) { return fstat_kern(w, (int)P1, P2, w->pe32); }
static uint64_t c_fclose(struct w_proz* w, struct interrupt_frame* f) {
    int st = stream_von(w, P1); if (st < 16) return st ? 0 : (uint64_t)-1;
    w_datei_schliessen(w, w->crtf_h[st - 16]); w->crtf[st - 16] = 0; w_frei(w, P1); return 0;
}
static uint64_t c_fseek(struct w_proz* w, struct interrupt_frame* f) {
    int st = stream_von(w, P1); if (st < 16) return (uint64_t)-1;
    struct w_h* h = &w->h[w->crtf_h[st - 16]]; int m = (int)P3;
    *(int*)(P1 + 0x2C) = 0;
    return vfs_seek(h->fd, (int32_t)P2, m == 0 ? VFS_SEEK_SET : m == 1 ? VFS_SEEK_CUR : VFS_SEEK_END) < 0 ? (uint64_t)-1 : 0;
}
static uint64_t c_ftell(struct w_proz* w, struct interrupt_frame* f) { int st = stream_von(w, P1); if (st < 16) return (uint64_t)-1; return (uint64_t)(int64_t)vfs_tell(w->h[w->crtf_h[st - 16]].fd); }
static uint64_t c_rewind(struct w_proz* w, struct interrupt_frame* f) { int st = stream_von(w, P1); if (st >= 16) { vfs_seek(w->h[w->crtf_h[st - 16]].fd, 0, VFS_SEEK_SET); *(int*)(P1 + 0x2C) = 0; } return 0; }
static uint64_t c_feof(struct w_proz* w, struct interrupt_frame* f) { int st = stream_von(w, P1); if (!st) return 0; return st >= 16 ? (uint64_t)*(int*)(P1 + 0x2C) : 0; }
static uint64_t c_ferror(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
/* Dateikennungen: 0-2 Konsole, 3-63 vergibt die Hilfs-DLL (_open, _open_osfhandle), 64-79 sind die FILE*-Dateien des Kerns
 * (fopen). Die Hilfs-DLL fragt fuer 64-79 ueber __w95_fd_handle nach dem Handle - so passen fileno(fopen(...)) und
 * _get_osfhandle/_fstat zusammen (vorher: getrennte Bereiche, CPython: "can't open file ... [Errno 9]"). */
static uint64_t c_fileno(struct w_proz* w, struct interrupt_frame* f) { int st = stream_von(w, P1); return st >= 1 && st <= 3 ? (uint64_t)(st - 1) : st >= 16 ? (uint64_t)(W_FD_FILE + st - 16) : (uint64_t)-1; }
static uint64_t c_w95_fd_handle(struct w_proz* w, struct interrupt_frame* f) {
    int fd = (int)P1 - W_FD_FILE;
    if (fd < 0 || fd >= 16 || !w->crtf[fd]) return (uint64_t)-1;
    return w_h_wert(w->crtf_h[fd]);
}
static uint64_t c_remove(struct w_proz* w, struct interrupt_frame* f) { char n[300], hp[300]; if (w_str(w, P1, n, sizeof n) < 0 || w_pfad(w, n, hp, sizeof hp, 0) != 0) return (uint64_t)-1; return vfs_delete(hp) < 0 ? (uint64_t)-1 : 0; }
static uint64_t c_iob_func(struct w_proz* w, struct interrupt_frame* f) { (void)f; return w->iob; }
static uint64_t c_acrt_iob_func(struct w_proz* w, struct interrupt_frame* f) { return w->iob + (P1 & 3) * W_IOB_GR(w); }

/* Konsole ohne Zeilenpuffer */
static uint64_t c_getch(struct w_proz* w, struct interrupt_frame* f) { (void)f; char c; if (w_tty_lesen(w, &c, 1, 1) <= 0) return (uint64_t)-1; return (uint8_t)c; }
static uint64_t c_kbhit(struct w_proz* w, struct interrupt_frame* f) { (void)f; return w_tty_bereit(w) ? 1 : 0; }
static uint64_t c_putch(struct w_proz* w, struct interrupt_frame* f) { char c = (char)P1; w_tty(w, &c, 1); return (uint8_t)c; }

/* ───── Start, Ende ───── */
/* 32-Bit-Prozesse (PE32): Zeiger sind 4 Byte, Rueckruf-Listen sind 4-Byte-Tabellen und die
   Sprungleisten muessen 32-Bit-Maschinencode sein (der x64-Code von w_thunk_liste laeuft dort nicht). */
static uint64_t w32_thunk_liste(struct w_proz* w, const uint64_t* fns, int n, int mit_abbruch, int exit_modus, int code) {
    if (w->thunk_next + 512 + (uint64_t)n * 16 > w->thunk_ende) {
        uint64_t a = w_varreserve(w, 256 * 1024);
        if (!a) return 0;
        /* PE32: w_varreserve bildet sofort als Daten (NX) ab - die Sprungleisten muessen ausfuehrbar sein */
        for (uint64_t v = a; v < a + 256 * 1024; v += 4096) userspace_protect_page(w->pml4, v, PAGE_USER | PAGE_WRITABLE);
        w->thunk_next = a; w->thunk_ende = a + 256 * 1024;
    }
    uint8_t* st = (uint8_t*)w->thunk_next; uint8_t* p = st;
    uint8_t* sprung[96]; int ns = 0;
    for (int i = 0; i < n; i++) {
        if (!fns[i]) continue;
        *p++ = 0xB8; uint32_t a = (uint32_t)fns[i]; memcpy(p, &a, 4); p += 4; *p++ = 0xFF; *p++ = 0xD0;   /* mov eax,fn / call eax */
        if (mit_abbruch && ns < 96) { *p++ = 0x85; *p++ = 0xC0; *p++ = 0x0F; *p++ = 0x85; memset(p, 0, 4); p += 4; sprung[ns++] = p; }   /* test eax,eax / jnz ende */
    }
    uint8_t* ende;
    if (exit_modus) {
        ende = p;
        extern int w_idx_exitprocess;
        *p++ = 0x68; memcpy(p, &code, 4); p += 4;                       /* push code */
        *p++ = 0x6A; *p++ = 0x00;                                        /* push 0 (Ruecksprungadresse) */
        *p++ = 0xB8; uint32_t ix = (uint32_t)w_idx_exitprocess; memcpy(p, &ix, 4); p += 4; *p++ = 0xCD; *p++ = 0x80; *p++ = 0xCC;
    } else {
        if (mit_abbruch) { *p++ = 0x31; *p++ = 0xC0; }                   /* xor eax,eax */
        ende = p;
        *p++ = 0xC3;                                                     /* ret (cdecl) */
    }
    for (int i = 0; i < ns; i++) { int32_t rel = (int32_t)(ende - sprung[i]); memcpy(sprung[i] - 4, &rel, 4); }
    w->thunk_next = ((uint64_t)p + 15) & ~15ULL;
    return (uint64_t)st;
}
static uint64_t thunk_liste(struct w_proz* w, const uint64_t* fns, int n, int mit_abbruch, int exit_modus, int code) {
    return w->pe32 ? w32_thunk_liste(w, fns, n, mit_abbruch, exit_modus, code) : w_thunk_liste(w, fns, n, mit_abbruch, exit_modus, code);
}
static uint64_t c_getmainargs(struct w_proz* w, struct interrupt_frame* f) {
    if (wl(w, P1, 4)) *(int32_t*)P1 = (int32_t)w->crt_argc;
    if (w->pe32) {
        if (wl(w, P2, 4)) *(uint32_t*)P2 = (uint32_t)w->crt_argv;
        if (wl(w, P3, 4)) *(uint32_t*)P3 = (uint32_t)w->crt_env;
        return 0;
    }
    if (wl(w, P2, 8)) *(uint64_t*)P2 = w->crt_argv;
    if (wl(w, P3, 8)) *(uint64_t*)P3 = w->crt_env;
    return 0;
}
static uint64_t c_initterm(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t a = P1, e = P2;
    uint64_t zg = w->pe32 ? 4 : 8;
    if (e <= a || e - a > zg * 8192 || !wl(w, a, e - a)) return 0;
    static uint64_t fns[8192]; int n = 0; for (uint64_t p = a; p + zg <= e; p += zg) fns[n++] = w->pe32 ? *(uint32_t*)p : *(uint64_t*)p;
    uint64_t t = thunk_liste(w, fns, n, 0, 0, 0); if (!t) return 0;
    f->rip = t; return 0;
}
static uint64_t c_initterm_e(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t a = P1, e = P2;
    uint64_t zg = w->pe32 ? 4 : 8;
    if (e <= a || e - a > zg * 8192 || !wl(w, a, e - a)) return 0;
    static uint64_t fns[8192]; int n = 0; for (uint64_t p = a; p + zg <= e; p += zg) fns[n++] = w->pe32 ? *(uint32_t*)p : *(uint64_t*)p;
    uint64_t t = thunk_liste(w, fns, n, 1, 0, 0); if (!t) return 0;
    f->rip = t; return 0;
}
static uint64_t c_atexit(struct w_proz* w, struct interrupt_frame* f) { if (w->n_atexit >= 64) return (uint64_t)-1; w->atexit_fn[w->n_atexit++] = P1; return 0; }
static uint64_t c_reg_onexit(struct w_proz* w, struct interrupt_frame* f) { if (w->n_atexit >= 64) return (uint64_t)-1; w->atexit_fn[w->n_atexit++] = P2; return 0; }
static uint64_t c_onexit(struct w_proz* w, struct interrupt_frame* f) { if (w->n_atexit >= 64) return 0; w->atexit_fn[w->n_atexit++] = P1; return P1; }
static uint64_t c_exit(struct w_proz* w, struct interrupt_frame* f) {
    int code = (int)P1;
    if (w->n_atexit > 0) {
        uint64_t fns[64]; int n = 0; for (int i = w->n_atexit - 1; i >= 0; i--) fns[n++] = w->atexit_fn[i];
        w->n_atexit = 0;
        uint64_t t = thunk_liste(w, fns, n, 0, 1, code);
        if (t) { f->rip = t; return 0; }
    }
    w_ende(w, code); return 0;
}
static uint64_t c_quickexit(struct w_proz* w, struct interrupt_frame* f) { w_ende(w, (int)P1); return 0; }
static uint64_t c_abort(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_tty(w, "\nabnormal program termination\n", 30); w_ende(w, 3); return 0; }
static uint64_t c_amsg_exit(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_tty(w, "\nruntime error\n", 15); w_ende(w, 255); return 0; }
static uint64_t c_Nop0(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t c_Nop1(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t c_p_fmode(struct w_proz* w, struct interrupt_frame* f) { (void)f; uint64_t a = 0; for (int i = 0; i < w->ndn; i++) if (!strcmp(w->dn[i], "_fmode")) a = w->da[i]; if (!a) { a = w_alloc(w, 8, 1); } return a; }
static uint64_t c_p_commode(struct w_proz* w, struct interrupt_frame* f) { (void)f; uint64_t a = 0; for (int i = 0; i < w->ndn; i++) if (!strcmp(w->dn[i], "_commode")) a = w->da[i]; if (!a) { a = w_alloc(w, 8, 1); } return a; }
static uint64_t c_errno(struct w_proz* w, struct interrupt_frame* f) { (void)f; if (!w->errno_adr) w->errno_adr = w_alloc(w, 8, 1); return w->errno_adr; }
static uint64_t c_pargc(struct w_proz* w, struct interrupt_frame* f) { (void)f; uint64_t p = w_alloc(w, 8, 1); if (p) *(int32_t*)p = (int32_t)w->crt_argc; return p; }
static uint64_t c_pargv(struct w_proz* w, struct interrupt_frame* f) { (void)f; uint64_t p = w_alloc(w, 8, 1); if (p) *(uint64_t*)p = w->crt_argv; return p; }
static uint64_t c_penviron(struct w_proz* w, struct interrupt_frame* f) { (void)f; uint64_t p = w_alloc(w, 8, 1); if (p) *(uint64_t*)p = w->crt_env; return p; }
/* Breitzeichen-argv/environ (wmain-Programme, UCRT): aus den schmalen Feldern abgeleitet (Zeichen 0..255 -> UTF-16) */
uint64_t w_breit_feld(struct w_proz* w, uint64_t schmal) {
    int zg = w->pe32 ? 4 : 8, n = 0;
    if (!schmal) return 0;
    while (n < 4096) { uint64_t s = zg == 4 ? ((uint32_t*)schmal)[n] : ((uint64_t*)schmal)[n]; if (!s) break; n++; }
    uint64_t arr = w_alloc(w, (uint64_t)zg * (uint64_t)(n + 1), 1); if (!arr) return 0;
    for (int i = 0; i < n; i++) {
        uint64_t s = zg == 4 ? ((uint32_t*)schmal)[i] : ((uint64_t*)schmal)[i];
        int l = 0; while (((const char*)s)[l]) l++;
        uint64_t d = w_alloc(w, (uint64_t)(l + 1) * 2, 1); if (!d) return 0;
        for (int k = 0; k < l; k++) ((uint16_t*)d)[k] = (uint8_t)((const char*)s)[k];
        if (zg == 4) ((uint32_t*)arr)[i] = (uint32_t)d; else ((uint64_t*)arr)[i] = d;
    }
    return arr;
}
static uint64_t c_pwargv(struct w_proz* w, struct interrupt_frame* f) { (void)f; if (!w->crt_wargv) w->crt_wargv = w_breit_feld(w, w->crt_argv); uint64_t p = w_alloc(w, 8, 1); if (p) *(uint64_t*)p = w->crt_wargv; return p; }
static uint64_t c_pwenviron(struct w_proz* w, struct interrupt_frame* f) { (void)f; if (!w->crt_wenv) w->crt_wenv = w_breit_feld(w, w->crt_env); uint64_t p = w_alloc(w, 8, 1); if (p) *(uint64_t*)p = w->crt_wenv; return p; }
static uint64_t c_wenv_initial(struct w_proz* w, struct interrupt_frame* f) { (void)f; if (!w->crt_wenv) w->crt_wenv = w_breit_feld(w, w->crt_env); return w->crt_wenv; }
/* __stdio_common_vfwprintf(Optionen, FILE*, wformat, locale, va_list): Format auf schmal bringen; in der Breitzeichen-Fassung
 * bedeutet %s eine Breitzeichen-Zeichenkette und %S eine schmale (umgekehrt wie bei printf) */
static uint64_t c_stdio_vfwprintf(struct w_proz* w, struct interrupt_frame* f) {
    char fmt[1024]; int o = 0; uint64_t q = P3;
    if (!wl(w, q, 2)) return (uint64_t)-1;
    for (int i = 0; o < 1000; i++) {
        if (!wl(w, q + (uint64_t)i * 2, 2)) return (uint64_t)-1;
        uint16_t c = ((const uint16_t*)q)[i]; if (!c) break;
        fmt[o++] = c < 128 ? (char)c : '?';
        if (c == '%') {   /* Spezifikation bis zum Umwandlungszeichen kopieren, s/S/c/C ohne eigene Laengenangabe tauschen */
            int laenge = 0;
            for (;;) {
                if (!wl(w, q + (uint64_t)(i + 1) * 2, 2)) return (uint64_t)-1;
                uint16_t d = ((const uint16_t*)q)[i + 1]; if (!d || o > 1000) break;
                if (d == 'h' || d == 'l' || d == 'w') laenge = 1;
                if ((d == 's' || d == 'c') && !laenge) { fmt[o++] = 'l'; fmt[o++] = (char)d; i++; break; }
                if ((d == 'S' || d == 'C') && !laenge) { fmt[o++] = 'h'; fmt[o++] = (char)(d + 32); i++; break; }
                fmt[o++] = d < 128 ? (char)d : '?'; i++;
                if ((d >= 'a' && d <= 'z' && d != 'h' && d != 'l' && d != 'w' && d != 'z' && d != 'j' && d != 't') || (d >= 'A' && d <= 'Z' && d != 'I' && d != 'L') || d == '%') break;
            }
        }
    }
    fmt[o] = 0;
    int st = stream_von(w, P2); if (!st) return (uint64_t)-1;
    return (uint64_t)(int64_t)ausgeben(w, st, fmt, P5);
}
static uint64_t c_codepage(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1252; }
static uint64_t c_strerror(struct w_proz* w, struct interrupt_frame* f) { (void)f; uint64_t p = w_alloc(w, 16, 0); if (p) memcpy((void*)p, "Fehler", 7); return p; }
static uint64_t c_localeconv(struct w_proz* w, struct interrupt_frame* f) {
    /* "C"-Gebietsschema wie die UCRT: decimal_point ".", alle anderen Zeichenketten leer (nie NULL: MSVCP140 kopiert sie mit strlen+1),
     * Zahlenfelder CHAR_MAX, Breitzeichen-Felder (_W_*) am Ende der Struktur */
    (void)f; if (w->lconv_adr) return w->lconv_adr;
    uint64_t p = w_alloc(w, 160, 1); uint64_t pt = w_alloc(w, 16, 0); if (!p || !pt) return 0;
    memset((void*)pt, 0, 16); ((char*)pt)[0] = '.'; ((char*)pt)[2] = '.';   /* +0 ".", +1 "", +2 L".", +4 L"" */
    uint64_t* q = (uint64_t*)p; memset(q, 0, 160);
    q[0] = pt; for (int i = 1; i <= 9; i++) q[i] = pt + 1;
    for (int i = 0; i < 8; i++) ((uint8_t*)p)[80 + i] = 127;
    q[11] = pt + 2; for (int i = 12; i <= 18; i++) q[i] = pt + 4;
    w->lconv_adr = p; return p;
}
/* time(): in 32-Bit-msvcrt ist time_t 4 Byte gross (_time64 immer 8) */
static uint64_t c_time(struct w_proz* w, struct interrupt_frame* f) { uint64_t t = rtc_epoch(); if (P1 && wl(w, P1, w->pe32 ? 4 : 8)) { if (w->pe32) *(uint32_t*)P1 = (uint32_t)t; else *(uint64_t*)P1 = t; } return t; }
static uint64_t c_time64(struct w_proz* w, struct interrupt_frame* f) { uint64_t t = rtc_epoch(); if (P1 && wl(w, P1, 8)) *(uint64_t*)P1 = t; return t; }
static uint64_t c_clock(struct w_proz* w, struct interrupt_frame* f) { (void)f; return w_ticks_ms() - w->start_ticks * 10; }

#define C(n) { #n, c_##n, 0 }
#define CA(n, fn) { #n, fn, 0 }
#define D(n, sz) { #n, 0, sz }
const struct w_api w_api_crt[] = {
    /* Start und Ende */
    CA(__getmainargs, c_getmainargs), CA(_initterm, c_initterm), CA(_initterm_e, c_initterm_e), CA(__set_app_type, c_Nop0), CA(_set_app_type, c_Nop0), CA(__setusermatherr, c_Nop0),
    CA(_amsg_exit, c_amsg_exit), CA(_cexit, c_Nop0), CA(_c_exit, c_Nop0), C(exit), CA(_exit, c_quickexit), CA(_Exit, c_quickexit), CA(quick_exit, c_quickexit), C(abort), C(atexit), CA(_onexit, c_onexit), CA(_initialize_onexit_table, c_Nop0), CA(_register_onexit_function, c_reg_onexit), CA(_execute_onexit_table, c_Nop0), CA(_register_thread_local_exe_atexit_callback, c_Nop0), CA(_crt_atexit, c_atexit),
    CA(__p__fmode, c_p_fmode), CA(__p__commode, c_p_commode), CA(_errno, c_errno), CA(__p___argc, c_pargc), CA(__p___argv, c_pargv), CA(__p__environ, c_penviron),
    CA(__p___wargv, c_pwargv), CA(__p__wenviron, c_pwenviron), CA(_get_initial_wide_environment, c_wenv_initial), CA(_configure_wide_argv, c_Nop0), CA(_initialize_wide_environment, c_Nop0),
    CA(__lconv_init, c_Nop0), C(perror), CA(__p__acmdln, c_pacmdln), CA(__p__wcmdln, c_pwcmdln), CA(__p__pgmptr, c_ppgmptr), D(_wcmdln, 8),
    CA(__stdio_common_vfwprintf, c_stdio_vfwprintf), CA(_wfopen, c_wfopen), CA(__w95_fdopen_h, c_w95_fdopen_h), CA(__w95_fd_handle, c_w95_fd_handle), C(clearerr), C(AreFileApisANSI),
    CA(_fullpath, c_fullpath), CA(_wfullpath, c_wfullpath), CA(_stat64, c_stat64), CA(_wstat64, c_wstat64), CA(_stati64, c_stati64), CA(_fstat64, c_fstat64), CA(_fstati64, c_fstati64),
    D(__winitenv, 8), D(_wenviron, 8),
    CA(_set_fmode, c_Nop0), CA(_configure_narrow_argv, c_Nop0), CA(_initialize_narrow_environment, c_Nop0), CA(_get_initial_narrow_environment, c_penviron), CA(_register_onexit_function, c_Nop0),
    CA(_seh_filter_exe, c_Nop0), CA(_set_new_mode, c_Nop0), CA(_controlfp_s, c_Nop0), CA(_fpreset, c_Nop0), CA(_set_invalid_parameter_handler, c_Nop0), CA(_set_abort_behavior, c_Nop0), CA(_lock, c_Nop0), CA(_unlock, c_Nop0),
    CA(_crt_debugger_hook, c_Nop0), CA(signal, c_Nop0), CA(_setmode, c_Nop0), CA(setvbuf, c_Nop0), CA(setbuf, c_Nop0), CA(_cwait, c_Nop0),
    CA(___lc_codepage_func, c_codepage), CA(___mb_cur_max_func, c_Nop1), CA(__mb_cur_max_dummy, c_Nop1), CA(localeconv, c_localeconv), CA(strerror, c_strerror),
    CA(__pctype_func, c_pctype_func), CA(__p__pctype, c_p_pctype),
    D(_fmode, 8), D(_commode, 8), D(_iob, 0xC0), D(__mb_cur_max, 8), D(_tzname, 16), D(__argc, 8), D(__argv, 8), D(__initenv, 8), D(_environ, 8), D(_acmdln, 8), D(_pgmptr, 8),
    /* Speicher, Zeichenketten */
    C(malloc), C(calloc), C(realloc), C(free), CA(_msize, c_msize), CA(_aligned_malloc, c_aligned_malloc), CA(_aligned_free, c_aligned_free),
    C(memcpy), CA(memmove, c_memcpy), C(memset), C(memcmp), C(memchr), C(strlen), C(strnlen), C(strcpy), C(strncpy), C(strcat), C(strncat), C(strcmp), C(strncmp), CA(_stricmp, c_stricmp), CA(_strnicmp, c_strnicmp),
    CA(strcasecmp, c_stricmp), CA(strncasecmp, c_strnicmp), CA(stricmp, c_stricmp), C(strchr), C(strrchr), C(strstr), CA(_strdup, c_strdup), CA(strdup, c_strdup),
    C(wcslen), CA(wcscpy, c_wcscpy), C(wcscmp), C(wcschr),
    CA(strtol, c_strtol), CA(strtoul, c_strtoul), CA(strtoll, c_strtoll), CA(strtoull, c_strtoll), CA(_strtoi64, c_strtoll), CA(_strtoui64, c_strtoll), CA(atoi, c_atoi), CA(atol, c_atoi), CA(atoll, c_atoll), CA(_atoi64, c_atoll),
    C(abs), CA(labs, c_abs), CA(llabs, c_llabs), CA(_abs64, c_llabs), C(rand), C(srand), C(toupper), C(tolower), CA(_toupper, c_toupper), CA(_tolower, c_tolower),
    C(isalpha), C(isdigit), C(isalnum), C(isspace), C(isupper), C(islower), C(isprint), C(ispunct), C(isxdigit), C(iscntrl),
    /* Ein-/Ausgabe */
    C(printf), C(fprintf), C(sprintf), C(snprintf), CA(_snprintf, c_snprintf), C(vprintf), C(vfprintf), C(vsprintf), C(vsnprintf), CA(_vsnprintf, c_vsnprintf),
    CA(__stdio_common_vfprintf, c_stdio_vfprintf), CA(__stdio_common_vsprintf, c_stdio_vsprintf), CA(__acrt_iob_func, c_acrt_iob_func), CA(__iob_func, c_iob_func),
    C(puts), C(putchar), C(fputs), C(fputc), CA(putc, c_fputc), C(fwrite), C(fgetc), CA(getc, c_fgetc), C(ungetc), CA(_lock_file, c_Nop0), CA(_unlock_file, c_Nop0), C(getchar), C(fgets), C(fread), C(fflush), C(fopen), C(fclose), C(fseek), C(ftell), C(rewind), C(feof), C(ferror), CA(_fileno, c_fileno), C(remove),
    CA(_getch, c_getch), CA(_getche, c_getch), CA(getch, c_getch), CA(_kbhit, c_kbhit), CA(_putch, c_putch),
    C(time), CA(_time64, c_time64), C(clock),
};
const int w_api_crt_n = (int)(sizeof w_api_crt / sizeof w_api_crt[0]);
