/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "swcache.h"
#include "heap.h"
#include "string.h"

struct swc_cache { int belegt, kennung; char name[160]; struct swc_eintrag* kopf; struct swc_eintrag* ende; uint32_t bytes; };
static struct swc_cache C[SWC_MAX_CACHES];
static int naechste_kennung = 1;
static uint32_t gesamt_bytes = 0;

static char* dup(const char* s) { if (!s) s = ""; size_t n = strlen(s); char* d = (char*)kmalloc(n + 1); if (d) memcpy(d, s, n + 1); return d; }
static uint32_t eintrag_groesse(const struct swc_eintrag* e) {
    return (uint32_t)(sizeof *e + strlen(e->url) + strlen(e->methode) + strlen(e->anfragekopf) + strlen(e->statustext) + strlen(e->kopf) + strlen(e->typ) + strlen(e->antwort_url) + 7 + e->laenge);
}
static void eintrag_frei(struct swc_eintrag* e) {
    kfree(e->url); kfree(e->methode); kfree(e->anfragekopf); kfree(e->statustext); kfree(e->kopf); kfree(e->typ); kfree(e->antwort_url); kfree(e->koerper); kfree(e);
}
static struct swc_cache* von_kennung(int k) { if (k <= 0) return 0; for (int i = 0; i < SWC_MAX_CACHES; i++) if (C[i].belegt && C[i].kennung == k) return &C[i]; return 0; }
int swc_kennung(const char* name) { for (int i = 0; i < SWC_MAX_CACHES; i++) if (C[i].belegt && !strcmp(C[i].name, name)) return C[i].kennung; return 0; }
int swc_oeffnen(const char* name) {
    int k = swc_kennung(name); if (k) return k;
    if (strlen(name) >= sizeof C[0].name) return 0;
    for (int i = 0; i < SWC_MAX_CACHES; i++) if (!C[i].belegt) {
        memset(&C[i], 0, sizeof C[i]); C[i].belegt = 1; C[i].kennung = naechste_kennung++; strcpy(C[i].name, name); return C[i].kennung;
    }
    return 0;
}
static void cache_leeren(struct swc_cache* c) {
    struct swc_eintrag* e = c->kopf;
    while (e) { struct swc_eintrag* n = e->next; gesamt_bytes -= eintrag_groesse(e); eintrag_frei(e); e = n; }
    c->kopf = c->ende = 0; c->bytes = 0;
}
int swc_loeschen(const char* name) {
    for (int i = 0; i < SWC_MAX_CACHES; i++) if (C[i].belegt && !strcmp(C[i].name, name)) { cache_leeren(&C[i]); memset(&C[i], 0, sizeof C[i]); return 1; }
    return 0;
}
int swc_name(int index, char* out, int max) {
    /* Anlegereihenfolge = aufsteigende Kennung */
    int letzte = 0;
    for (int n = 0; n <= index; n++) {
        int best = 0x7FFFFFFF; int bi = -1;
        for (int i = 0; i < SWC_MAX_CACHES; i++) if (C[i].belegt && C[i].kennung > letzte && C[i].kennung < best) { best = C[i].kennung; bi = i; }
        if (bi < 0) return 0;
        letzte = best;
        if (n == index) { int l = (int)strlen(C[bi].name); if (l >= max) l = max - 1; memcpy(out, C[bi].name, (size_t)l); out[l] = 0; return 1; }
    }
    return 0;
}
static int url_ohne_query(const char* u, int* len) { int n = 0; while (u[n] && u[n] != '?' && u[n] != '#') n++; *len = n; return n; }
static int url_gleich(const char* a, const char* b, int ohne_query) {
    int la = 0, lb = 0;
    if (ohne_query) { url_ohne_query(a, &la); url_ohne_query(b, &lb); return la == lb && !memcmp(a, b, (size_t)la); }
    while (a[la] && a[la] != '#') la++; while (b[lb] && b[lb] != '#') lb++;
    return la == lb && !memcmp(a, b, (size_t)la);
}
static char kl(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int ci_gleich_n(const char* a, const char* b, int n) { for (int i = 0; i < n; i++) if (kl(a[i]) != kl(b[i])) return 0; return 1; }
/* Wert der Kopfzeile "name" in kopf (Zeilen "Name: Wert\n"), in out; 1 = gefunden */
static int kopf_wert(const char* kopf, const char* name, char* out, int max) {
    int nl = (int)strlen(name);
    for (const char* p = kopf; *p; ) {
        const char* e = p; while (*e && *e != '\n') e++;
        if ((int)(e - p) > nl && p[nl] == ':' && ci_gleich_n(p, name, nl)) {
            const char* v = p + nl + 1; while (v < e && (*v == ' ' || *v == '\t')) v++;
            const char* ve = e; while (ve > v && (ve[-1] == ' ' || ve[-1] == '\r' || ve[-1] == '\t')) ve--;
            int l = (int)(ve - v); if (l >= max) l = max - 1; memcpy(out, v, (size_t)l); out[l] = 0; return 1;
        }
        p = *e ? e + 1 : e;
    }
    out[0] = 0; return 0;
}
static int vary_passt(const struct swc_eintrag* e, const char* anfragekopf) {
    char vary[300]; if (!kopf_wert(e->kopf, "vary", vary, sizeof vary)) return 1;
    for (const char* p = vary; *p; ) {
        while (*p == ' ' || *p == ',') p++;
        const char* q = p; while (*q && *q != ',' && *q != ' ') q++;
        int l = (int)(q - p); if (!l) break;
        if (l == 1 && *p == '*') return 0;
        char nm[64]; if (l > 63) l = 63; memcpy(nm, p, (size_t)l); nm[l] = 0;
        char a[300], b[300]; kopf_wert(e->anfragekopf, nm, a, sizeof a); kopf_wert(anfragekopf, nm, b, sizeof b);
        if (strcmp(a, b)) return 0;
        p = q;
    }
    return 1;
}
static int eintrag_trifft(const struct swc_eintrag* e, const char* url, const char* methode, const char* anfragekopf, int ohne_query, int ohne_methode, int ohne_vary) {
    if (!ohne_methode && strcmp(e->methode, methode)) return 0;
    if (!url_gleich(e->url, url, ohne_query)) return 0;
    if (!ohne_vary && !vary_passt(e, anfragekopf ? anfragekopf : "")) return 0;
    return 1;
}
int swc_ablegen(int kennung, const char* url, const char* methode, const char* anfragekopf, int status, const char* statustext, const char* kopf,
                const void* koerper, uint32_t laenge, const char* typ, const char* antwort_url) {
    struct swc_cache* c = von_kennung(kennung); if (!c) return 0;
    if (laenge > SWC_EINTRAG_MAX) return 0;
    struct swc_eintrag* e = (struct swc_eintrag*)kmalloc(sizeof *e); if (!e) return 0;
    memset(e, 0, sizeof *e);
    e->url = dup(url); e->methode = dup(methode); e->anfragekopf = dup(anfragekopf); e->statustext = dup(statustext); e->kopf = dup(kopf); e->typ = dup(typ); e->antwort_url = dup(antwort_url);
    e->status = status; e->laenge = laenge; e->koerper = (uint8_t*)kmalloc(laenge ? laenge : 1);
    if (!e->url || !e->methode || !e->anfragekopf || !e->statustext || !e->kopf || !e->typ || !e->antwort_url || !e->koerper) { eintrag_frei(e); return 0; }
    if (laenge) memcpy(e->koerper, koerper, laenge);
    uint32_t sz = eintrag_groesse(e);
    /* gleiche Anfrage ersetzen (an der alten Stelle der Reihenfolge entfaellt: neuer Eintrag kommt ans Ende, wie bei Browsern ueblich) */
    struct swc_eintrag *prev = 0, *x = c->kopf;
    while (x) {
        if (!strcmp(x->methode, methode) && url_gleich(x->url, url, 0) && vary_passt(x, anfragekopf)) {
            struct swc_eintrag* n = x->next; uint32_t xs = eintrag_groesse(x);
            if (prev) prev->next = n; else c->kopf = n;
            if (c->ende == x) c->ende = prev;
            gesamt_bytes -= xs; c->bytes -= xs; eintrag_frei(x); x = n; continue;
        }
        prev = x; x = x->next;
    }
    if (gesamt_bytes + sz > SWC_GESAMT_MAX) { eintrag_frei(e); return 0; }
    if (c->ende) c->ende->next = e; else c->kopf = e; c->ende = e;
    gesamt_bytes += sz; c->bytes += sz;
    return 1;
}
struct swc_eintrag* swc_suchen(int kennung, const char* url, const char* methode, const char* anfragekopf, int ohne_query, int ohne_methode, int ohne_vary) {
    if (kennung > 0) {
        struct swc_cache* c = von_kennung(kennung); if (!c) return 0;
        for (struct swc_eintrag* e = c->kopf; e; e = e->next) if (eintrag_trifft(e, url, methode, anfragekopf, ohne_query, ohne_methode, ohne_vary)) return e;
        return 0;
    }
    int letzte = 0;
    for (;;) {
        int best = 0x7FFFFFFF; struct swc_cache* bc = 0;
        for (int i = 0; i < SWC_MAX_CACHES; i++) if (C[i].belegt && C[i].kennung > letzte && C[i].kennung < best) { best = C[i].kennung; bc = &C[i]; }
        if (!bc) return 0;
        letzte = best;
        for (struct swc_eintrag* e = bc->kopf; e; e = e->next) if (eintrag_trifft(e, url, methode, anfragekopf, ohne_query, ohne_methode, ohne_vary)) return e;
    }
}
int swc_eintrag_loeschen(int kennung, const char* url, const char* methode, int ohne_query, int ohne_methode) {
    struct swc_cache* c = von_kennung(kennung); if (!c) return 0;
    int n = 0; struct swc_eintrag *prev = 0, *x = c->kopf;
    while (x) {
        if ((ohne_methode || !strcmp(x->methode, methode)) && url_gleich(x->url, url, ohne_query)) {
            struct swc_eintrag* nx = x->next; uint32_t xs = eintrag_groesse(x);
            if (prev) prev->next = nx; else c->kopf = nx;
            if (c->ende == x) c->ende = prev;
            gesamt_bytes -= xs; c->bytes -= xs; eintrag_frei(x); x = nx; n++; continue;
        }
        prev = x; x = x->next;
    }
    return n;
}
int swc_kennung_nach(int letzte) {
    int best = 0x7FFFFFFF;
    for (int i = 0; i < SWC_MAX_CACHES; i++) if (C[i].belegt && C[i].kennung > letzte && C[i].kennung < best) best = C[i].kennung;
    return best == 0x7FFFFFFF ? 0 : best;
}
int swc_trifft(const struct swc_eintrag* e, const char* url, const char* methode, const char* anfragekopf, int ohne_query, int ohne_methode, int ohne_vary) {
    return eintrag_trifft(e, url, methode, anfragekopf, ohne_query, ohne_methode, ohne_vary);
}
struct swc_eintrag* swc_erster(int kennung) { struct swc_cache* c = von_kennung(kennung); return c ? c->kopf : 0; }
uint32_t swc_gesamt(void) { return gesamt_bytes; }
