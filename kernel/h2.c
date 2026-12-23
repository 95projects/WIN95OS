/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "h2.h"
#include "heap.h"
#include "string.h"
#include "serial.h"
#include "timer.h"
#include "task.h"
#include "h3.h"

/* Siehe h2.h. Alle Verbindungs-/Stromzustaende liegen in festen Tabellen; E/A einer Verbindung laeuft unter v->sperre. */

#define H2_V_MAX 8
#define H2_S_MAX 32
#define H2_MAX_RAHMEN 16384          /* unser SETTINGS_MAX_FRAME_SIZE (Vorgabewert) */
#define H2_STROM_FENSTER 131072u     /* SETTINGS_INITIAL_WINDOW_SIZE = Groesse des Stromspeichers */
#define H2_VERB_FENSTER 1048576u
#define H2_KOPF_MAX 24576            /* Kopf der Antwort als Text */
#define H2_HB_MAX 65536              /* Kopfblock der Antwort (HEADERS + CONTINUATION) */
#define H2_LEERLAUF_TICKS 3000       /* 30 s unbenutzte Verbindung wird geschlossen */
#define H2_WARTE_TICKS 500           /* 5 s ohne Fortschritt beim Senden */

/* ───────── HPACK ───────── */
#include "h2_tabellen.inc"

/* QPACK (h3.c) benutzt dieselbe Huffman-Tabelle */
int h2_huffman(const uint8_t* p, uint32_t n, uint8_t* aus, uint32_t cap);
static int16_t g_hk[600][2];         /* Huffman-Baum: Kinder; Blatt: g_hs >= 0 */
static int16_t g_hs[600];
static int g_hn = 0;
static void huff_bauen(void) {
    if (g_hn) return;
    g_hn = 1; g_hk[0][0] = g_hk[0][1] = -1; g_hs[0] = -1;
    for (int s = 0; s < 257; s++) {
        int k = 0;
        for (int b = h2_huff_len[s] - 1; b >= 0; b--) {
            int bit = (h2_huff_code[s] >> b) & 1;
            if (g_hk[k][bit] < 0) { g_hk[g_hn][0] = g_hk[g_hn][1] = -1; g_hs[g_hn] = -1; g_hk[k][bit] = (int16_t)g_hn++; }
            k = g_hk[k][bit];
        }
        g_hs[k] = (int16_t)s;
    }
}
/* Rueckgabe: Laenge oder -1 */
static int huff_dekodieren(const uint8_t* p, uint32_t n, uint8_t* aus, uint32_t cap) {
    huff_bauen();
    uint32_t o = 0; int k = 0;
    for (uint32_t i = 0; i < n; i++)
        for (int b = 7; b >= 0; b--) {
            k = g_hk[k][(p[i] >> b) & 1];
            if (k < 0) return -1;
            if (g_hs[k] >= 0) {
                if (g_hs[k] == 256) return -1;
                if (o >= cap) return -1;
                aus[o++] = (uint8_t)g_hs[k]; k = 0;
            }
        }
    return (int)o;
}

int h2_huffman(const uint8_t* p, uint32_t n, uint8_t* aus, uint32_t cap) { return huff_dekodieren(p, n, aus, cap); }

struct h2_dyn {
    int n; uint32_t groesse, max;
    uint16_t off[170], nl[170], vl[170];   /* aeltester Eintrag zuerst */
    uint32_t arena_len;
    uint8_t arena[4096 + 64];
};

struct h2_verb;
struct h2_strom {
    int belegt, v; uint32_t id;
    int status; int kopf_fertig, ende, reset, lokal_zu;
    char* kopf; uint32_t kopf_len, kopf_pos;
    uint8_t* ring; uint32_t rpos, rlen;
    int32_t sende_fenster; uint32_t upd;     /* upd: gelesen, aber noch nicht per WINDOW_UPDATE zurueckgemeldet */
};

struct h2_verb {
    int belegt; volatile int sperre; tls_handle th; struct netdev* dev; char host[128]; uint16_t port;
    int tot, goaway; uint64_t zuletzt;
    uint32_t naechste_id; int nstroeme;
    int32_t sende_fenster; uint32_t peer_max_rahmen, peer_max_strome; int32_t peer_start_fenster; uint32_t recv_upd;
    /* Empfangszustand */
    int rs; uint8_t fh[9]; uint32_t fh_n, fl; uint8_t ftyp, fflags; uint32_t fsid; uint8_t* pl; uint32_t pl_n;
    uint8_t* hb; uint32_t hb_len; uint32_t hb_sid; int hb_ende, cont, hb_zu_gross;
    uint8_t* sb;   /* Sendepuffer (Rahmen) */
    uint8_t* qb;   /* Anfragekopfblock */
    struct h2_dyn dyn;
    uint8_t dn[1024]; uint8_t* dv;   /* entpackter Name/Wert */
    uint32_t gesamt_strome;
};
static struct h2_verb g_v[H2_V_MAX];
static struct h2_strom g_s[H2_S_MAX];
static int g_stat_gesamt = 0;

static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void sp_nehmen(struct h2_verb* c) { while (__sync_lock_test_and_set(&c->sperre, 1)) netdev_poll_alle(); }
static int  sp_versuch(struct h2_verb* c) { return !__sync_lock_test_and_set(&c->sperre, 1); }
static void sp_frei(struct h2_verb* c) { __sync_lock_release(&c->sperre); }

static void dyn_leeren(struct h2_dyn* d) { d->n = 0; d->groesse = 0; d->arena_len = 0; }
static void dyn_aeltesten_entfernen(struct h2_dyn* d) {
    if (d->n <= 0) return;
    uint32_t schnitt = d->nl[0] + d->vl[0];
    d->groesse -= (uint32_t)d->nl[0] + d->vl[0] + 32;
    memmove(d->arena, d->arena + schnitt, d->arena_len - schnitt); d->arena_len -= schnitt;
    for (int i = 1; i < d->n; i++) { d->off[i - 1] = (uint16_t)(d->off[i] - schnitt); d->nl[i - 1] = d->nl[i]; d->vl[i - 1] = d->vl[i]; }
    d->n--;
}
static void dyn_einfuegen(struct h2_dyn* d, const uint8_t* nm, uint32_t nl, const uint8_t* v, uint32_t vl) {
    uint32_t e = nl + vl + 32;
    if (e > d->max) { dyn_leeren(d); return; }
    while (d->n > 0 && d->groesse + e > d->max) dyn_aeltesten_entfernen(d);
    if (d->n >= 168 || d->arena_len + nl + vl > sizeof d->arena) { dyn_leeren(d); return; }
    d->off[d->n] = (uint16_t)d->arena_len; d->nl[d->n] = (uint16_t)nl; d->vl[d->n] = (uint16_t)vl;
    memcpy(d->arena + d->arena_len, nm, nl); memcpy(d->arena + d->arena_len + nl, v, vl);
    d->arena_len += nl + vl; d->groesse += e; d->n++;
}
static void dyn_grenze(struct h2_dyn* d, uint32_t max) { d->max = max; while (d->n > 0 && d->groesse > d->max) dyn_aeltesten_entfernen(d); }

static int hp_int(const uint8_t** p, const uint8_t* e, int bits, uint32_t* out) {
    if (*p >= e) return -1;
    uint32_t mask = (1u << bits) - 1, v = **p & mask; (*p)++;
    if (v < mask) { *out = v; return 0; }
    uint32_t m = 0;
    for (;;) {
        if (*p >= e) return -1;
        uint8_t b = **p; (*p)++;
        v += (uint32_t)(b & 0x7f) << m; m += 7;
        if (!(b & 0x80)) break;
        if (m > 28) return -1;
    }
    *out = v; return 0;
}
/* String lesen: Huffman oder roh, nach buf (cap); *len = Laenge. -1 Fehler */
static int hp_string(const uint8_t** p, const uint8_t* e, uint8_t* buf, uint32_t cap, uint32_t* len) {
    if (*p >= e) return -1;
    int huff = (**p & 0x80) != 0; uint32_t n;
    if (hp_int(p, e, 7, &n) < 0 || n > (uint32_t)(e - *p)) return -1;
    if (huff) { int r = huff_dekodieren(*p, n, buf, cap); if (r < 0) return -1; *len = (uint32_t)r; }
    else { if (n > cap) return -1; memcpy(buf, *p, n); *len = n; }
    *p += n; return 0;
}

static void st_kopf_an(struct h2_strom* st, const char* s, uint32_t n) {
    if (!st->kopf || st->kopf_len + n >= H2_KOPF_MAX - 4) return;
    memcpy(st->kopf + st->kopf_len, s, n); st->kopf_len += n;
}
static void feld(struct h2_verb* c, struct h2_strom* st, const uint8_t* nm, uint32_t nl, const uint8_t* v, uint32_t vl) {
    (void)c;
    if (!st) return;
    if (nl == 7 && !memcmp(nm, ":status", 7)) {
        int s = 0; for (uint32_t i = 0; i < vl && i < 3; i++) s = s * 10 + (v[i] - '0');
        st->status = s; st->kopf_len = 0;
        st_kopf_an(st, "HTTP/1.1 ", 9); st_kopf_an(st, (const char*)v, vl > 3 ? 3 : vl); st_kopf_an(st, " \r\n", 3);
        return;
    }
    if (nl == 0 || nm[0] == ':' || st->status == 0) return;
    if ((nl == 10 && !memcmp(nm, "connection", 10)) || (nl == 10 && !memcmp(nm, "keep-alive", 10)) || (nl == 17 && !memcmp(nm, "transfer-encoding", 17)) ||
        (nl == 16 && !memcmp(nm, "proxy-connection", 16)) || (nl == 7 && !memcmp(nm, "upgrade", 7))) return;
    st_kopf_an(st, (const char*)nm, nl); st_kopf_an(st, ": ", 2);
    for (uint32_t i = 0; i < vl; i++) { char ch = (char)v[i]; if (ch == '\r' || ch == '\n') ch = ' '; st_kopf_an(st, &ch, 1); }
    st_kopf_an(st, "\r\n", 2);
}

/* Kopfblock entschluesseln; st darf 0 sein (Zustand der Tabelle muss trotzdem nachgefuehrt werden). 0 = ok, -1 = Verdichtungsfehler */
static int hp_block(struct h2_verb* c, struct h2_strom* st, const uint8_t* p, uint32_t n) {
    const uint8_t* e = p + n;
    while (p < e) {
        uint8_t b = *p; uint32_t idx = 0, nl = 0, vl = 0; const uint8_t* nm = 0; const uint8_t* val = 0; int einfuegen = 0;
        if (b & 0x80) {   /* indiziert */
            if (hp_int(&p, e, 7, &idx) < 0 || idx == 0) return -1;
            if (idx <= 61) { nm = (const uint8_t*)h2_static[idx].n; nl = (uint32_t)strlen(h2_static[idx].n); val = (const uint8_t*)h2_static[idx].v; vl = (uint32_t)strlen(h2_static[idx].v); }
            else { uint32_t k = idx - 62; if ((int)k >= c->dyn.n) return -1; int ei = c->dyn.n - 1 - (int)k; nm = c->dyn.arena + c->dyn.off[ei]; nl = c->dyn.nl[ei]; val = nm + nl; vl = c->dyn.vl[ei]; }
            feld(c, st, nm, nl, val, vl);
            continue;
        }
        if ((b & 0xe0) == 0x20) {   /* Groesse der dynamischen Tabelle */
            uint32_t m; if (hp_int(&p, e, 5, &m) < 0 || m > 4096) return -1;
            dyn_grenze(&c->dyn, m); continue;
        }
        int bits = (b & 0x40) ? 6 : 4; einfuegen = (b & 0x40) != 0;
        if (hp_int(&p, e, bits, &idx) < 0) return -1;
        uint8_t dname[sizeof c->dn];
        if (idx == 0) { if (hp_string(&p, e, c->dn, sizeof c->dn, &nl) < 0) return -1; nm = c->dn; }
        else if (idx <= 61) { nl = (uint32_t)strlen(h2_static[idx].n); memcpy(dname, h2_static[idx].n, nl); nm = dname; }
        else { uint32_t k = idx - 62; if ((int)k >= c->dyn.n) return -1; int ei = c->dyn.n - 1 - (int)k; nl = c->dyn.nl[ei]; if (nl > sizeof dname) return -1; memcpy(dname, c->dyn.arena + c->dyn.off[ei], nl); nm = dname; }
        if (hp_string(&p, e, c->dv, 16384, &vl) < 0) return -1;
        val = c->dv;
        feld(c, st, nm, nl, val, vl);
        if (einfuegen) dyn_einfuegen(&c->dyn, nm, nl, val, vl);
    }
    return 0;
}

/* ───────── Rahmen senden (Sperre gehalten) ───────── */
static void tot_setzen(struct h2_verb* c) {
    c->tot = 1;
    for (int i = 0; i < H2_S_MAX; i++) if (g_s[i].belegt && g_s[i].v == (int)(c - g_v) && !g_s[i].ende) { g_s[i].ende = 1; g_s[i].reset = 1; }
}
static int sende_rahmen(struct h2_verb* c, uint8_t typ, uint8_t flags, uint32_t sid, const void* pl, uint32_t n) {
    if (c->tot) return -1;
    uint8_t* b = c->sb;
    b[0] = (uint8_t)(n >> 16); b[1] = (uint8_t)(n >> 8); b[2] = (uint8_t)n; b[3] = typ; b[4] = flags;
    b[5] = (uint8_t)(sid >> 24); b[6] = (uint8_t)(sid >> 16); b[7] = (uint8_t)(sid >> 8); b[8] = (uint8_t)sid;
    if (n) memcpy(b + 9, pl, n);
    if (tls_senden(c->th, b, (uint16_t)(n + 9), 300) != (int)(n + 9)) { tot_setzen(c); return -1; }
    return 0;
}
static void sende_wfenster(struct h2_verb* c, uint32_t sid, uint32_t inc) {
    uint8_t d[4] = { (uint8_t)(inc >> 24), (uint8_t)(inc >> 16), (uint8_t)(inc >> 8), (uint8_t)inc };
    sende_rahmen(c, 8, 0, sid, d, 4);
}
static void sende_goaway(struct h2_verb* c, uint32_t code) {
    uint8_t d[8] = { 0, 0, 0, 0, (uint8_t)(code >> 24), (uint8_t)(code >> 16), (uint8_t)(code >> 8), (uint8_t)code };
    sende_rahmen(c, 7, 0, 0, d, 8);
}
static void verbindungsfehler(struct h2_verb* c, uint32_t code) { sende_goaway(c, code); tot_setzen(c); }

/* ───────── Rahmen empfangen ───────── */
static struct h2_strom* strom_finden(struct h2_verb* c, uint32_t id) {
    int vi = (int)(c - g_v);
    for (int i = 0; i < H2_S_MAX; i++) if (g_s[i].belegt && g_s[i].v == vi && g_s[i].id == id) return &g_s[i];
    return 0;
}
static void kopfblock_fertig(struct h2_verb* c) {
    struct h2_strom* st = strom_finden(c, c->hb_sid);
    struct h2_strom* sink = (st && !st->kopf_fertig) ? st : 0;
    if (hp_block(c, sink, c->hb, c->hb_len) < 0) { verbindungsfehler(c, 9); return; }   /* COMPRESSION_ERROR */
    if (sink) {
        if (sink->status >= 200 || (sink->status == 0 && c->hb_ende)) {
            if (sink->status == 0) { sink->kopf_len = 0; st_kopf_an(sink, "HTTP/1.1 502 \r\n", 15); sink->status = 502; }
            st_kopf_an(sink, "\r\n", 2); sink->kopf_fertig = 1;
        } else { sink->kopf_len = 0; sink->status = 0; }   /* 1xx: Zwischenantwort verwerfen */
    }
    if (st && c->hb_ende) st->ende = 1;
}
static void rahmen(struct h2_verb* c, uint8_t typ, uint8_t flags, uint32_t sid, const uint8_t* p, uint32_t n) {
    if (c->cont && typ != 9) { verbindungsfehler(c, 1); return; }
    switch (typ) {
    case 0: {   /* DATA */
        uint32_t voll = n; uint32_t pad = 0;
        if (flags & 8) { if (n < 1) { verbindungsfehler(c, 1); return; } pad = p[0]; p++; n--; if (pad > n) { verbindungsfehler(c, 1); return; } n -= pad; }
        c->recv_upd += voll;
        if (c->recv_upd >= H2_VERB_FENSTER / 4) { sende_wfenster(c, 0, c->recv_upd); c->recv_upd = 0; }
        struct h2_strom* st = sid ? strom_finden(c, sid) : 0;
        if (!st) { if (!sid) verbindungsfehler(c, 1); return; }
        if (st->rlen + n > H2_STROM_FENSTER) { verbindungsfehler(c, 3); return; }   /* FLOW_CONTROL_ERROR */
        { uint32_t w = (st->rpos + st->rlen) % H2_STROM_FENSTER, k1 = H2_STROM_FENSTER - w; if (k1 > n) k1 = n;
          memcpy(st->ring + w, p, k1); if (n > k1) memcpy(st->ring, p + k1, n - k1); }
        st->rlen += n;
        if (pad) st->upd += pad;
        if (flags & 1) st->ende = 1;
        return;
    }
    case 1: {   /* HEADERS */
        if (!sid) { verbindungsfehler(c, 1); return; }
        uint32_t pad = 0;
        if (flags & 8) { if (n < 1) { verbindungsfehler(c, 1); return; } pad = p[0]; p++; n--; }
        if (flags & 0x20) { if (n < 5) { verbindungsfehler(c, 1); return; } p += 5; n -= 5; }
        if (pad > n) { verbindungsfehler(c, 1); return; }
        n -= pad;
        c->hb_len = 0; c->hb_zu_gross = 0; c->hb_sid = sid; c->hb_ende = (flags & 1) != 0;
        if (n > H2_HB_MAX) { verbindungsfehler(c, 9); return; }
        memcpy(c->hb, p, n); c->hb_len = n;
        if (flags & 4) kopfblock_fertig(c); else c->cont = 1;
        return;
    }
    case 9:   /* CONTINUATION */
        if (!c->cont || sid != c->hb_sid) { verbindungsfehler(c, 1); return; }
        if (c->hb_len + n > H2_HB_MAX) { verbindungsfehler(c, 9); return; }
        memcpy(c->hb + c->hb_len, p, n); c->hb_len += n;
        if (flags & 4) { c->cont = 0; kopfblock_fertig(c); }
        return;
    case 2: return;   /* PRIORITY */
    case 3: {   /* RST_STREAM */
        struct h2_strom* st = strom_finden(c, sid);
        if (st && n >= 4) { uint32_t code = be32(p); if (code) { char z[40] = "[h2] RST_STREAM Code "; int l = 21; z[l++] = (char)('0' + code % 10); z[l++] = '\n'; z[l] = 0; serial_debug_print(z); } st->ende = 1; if (code != 0) st->reset = 1; }
        return;
    }
    case 4: {   /* SETTINGS */
        if (flags & 1) return;   /* ACK */
        for (uint32_t i = 0; i + 6 <= n; i += 6) {
            uint32_t id = ((uint32_t)p[i] << 8) | p[i + 1], v = be32(p + i + 2);
            if (id == 3) c->peer_max_strome = v;
            else if (id == 4) {
                if (v > 0x7fffffffu) { verbindungsfehler(c, 3); return; }
                int32_t delta = (int32_t)v - c->peer_start_fenster; c->peer_start_fenster = (int32_t)v;
                for (int k = 0; k < H2_S_MAX; k++) if (g_s[k].belegt && g_s[k].v == (int)(c - g_v)) g_s[k].sende_fenster += delta;
            } else if (id == 5) { if (v < 16384 || v > 16777215) { verbindungsfehler(c, 1); return; } c->peer_max_rahmen = v > H2_MAX_RAHMEN ? H2_MAX_RAHMEN : v; }
        }
        sende_rahmen(c, 4, 1, 0, 0, 0);
        return;
    }
    case 5: verbindungsfehler(c, 1); return;   /* PUSH_PROMISE: abgeschaltet */
    case 6: if (!(flags & 1) && n == 8) sende_rahmen(c, 6, 1, 0, p, 8); return;
    case 7: {   /* GOAWAY */
        c->goaway = 1;
        if (n >= 8) { char z[40] = "[h2] GOAWAY Code "; int l = 17; z[l++] = (char)('0' + (p[7] % 10)); z[l++] = '\n'; z[l] = 0; serial_debug_print(z); }
        if (n >= 8) { uint32_t letzte = be32(p) & 0x7fffffffu; int vi = (int)(c - g_v);
            for (int k = 0; k < H2_S_MAX; k++) if (g_s[k].belegt && g_s[k].v == vi && g_s[k].id > letzte) { g_s[k].ende = 1; g_s[k].reset = 1; } }
        return;
    }
    case 8: {   /* WINDOW_UPDATE */
        if (n < 4) { verbindungsfehler(c, 6); return; }
        uint32_t inc = be32(p) & 0x7fffffffu;
        if (!sid) c->sende_fenster += (int32_t)inc;
        else { struct h2_strom* st = strom_finden(c, sid); if (st) st->sende_fenster += (int32_t)inc; }
        return;
    }
    default: return;   /* unbekannte Typen werden ignoriert */
    }
}

/* Verfuegbare Rahmen lesen und verteilen (Sperre gehalten). */
static void pumpen(struct h2_verb* c) {
    for (int runde = 0; runde < 96 && !c->tot; runde++) {
        if (c->rs == 0) {
            int n = tls_lesen(c->th, c->fh + c->fh_n, (uint16_t)(9 - c->fh_n));
            if (n == 0) return;
            if (n < 0) { tot_setzen(c); return; }
            c->fh_n += (uint32_t)n; if (c->fh_n < 9) continue;
            c->fl = ((uint32_t)c->fh[0] << 16) | ((uint32_t)c->fh[1] << 8) | c->fh[2];
            c->ftyp = c->fh[3]; c->fflags = c->fh[4]; c->fsid = be32(c->fh + 5) & 0x7fffffffu;
            if (c->fl > H2_MAX_RAHMEN) { verbindungsfehler(c, 6); return; }   /* FRAME_SIZE_ERROR */
            c->pl_n = 0; c->rs = 1;
        }
        if (c->rs == 1) {
            if (c->pl_n < c->fl) {
                int n = tls_lesen(c->th, c->pl + c->pl_n, (uint16_t)(c->fl - c->pl_n));
                if (n == 0) return;
                if (n < 0) { tot_setzen(c); return; }
                c->pl_n += (uint32_t)n;
            }
            if (c->pl_n < c->fl) continue;
            rahmen(c, c->ftyp, c->fflags, c->fsid, c->pl, c->fl);
            c->rs = 0; c->fh_n = 0;
        }
    }
}

/* ───────── Verbindungen ───────── */
static void verb_freigeben(struct h2_verb* c) {
    if (c->pl) kfree(c->pl); if (c->hb) kfree(c->hb); if (c->sb) kfree(c->sb); if (c->qb) kfree(c->qb); if (c->dv) kfree(c->dv);
    c->pl = c->hb = c->sb = c->qb = c->dv = 0;
}
static void verb_schliessen(struct h2_verb* c) {
    if (!c->belegt) return;
    tls_handle th = c->th;
    if (!c->tot) { sp_nehmen(c); sende_goaway(c, 0); sp_frei(c); }
    c->tot = 1;
    for (int i = 0; i < H2_S_MAX; i++) if (g_s[i].belegt && g_s[i].v == (int)(c - g_v)) { g_s[i].ende = 1; g_s[i].reset = 1; }
    c->belegt = 0;   /* zuerst freigeben: das Schliessen gibt anderen Tasks Gelegenheit */
    tls_schliessen(th, 100);
    verb_freigeben(c);
}
void h2_alle_schliessen(void) { h3_alle_schliessen(); for (int i = 0; i < H2_V_MAX; i++) if (g_v[i].belegt) verb_schliessen(&g_v[i]); }
void h2_aufraeumen(void) {
    h3_aufraeumen();
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < H2_V_MAX; i++) {
        struct h2_verb* c = &g_v[i];
        if (!c->belegt) continue;
        if (c->tot || ((c->goaway) && c->nstroeme == 0) || (c->nstroeme == 0 && jetzt - c->zuletzt >= H2_LEERLAUF_TICKS)) { if (c->nstroeme == 0) verb_schliessen(c); }
    }
}
int h2_verbindung_finden(struct netdev* dev, const char* host, uint16_t port) {
    h2_aufraeumen();
    { int q3 = h3_verbindung_finden(dev, host, port); if (q3 >= 0) return 100 + q3; }   /* HTTP/3-Verbindungen tragen die Nummern 100 + i */
    for (int i = 0; i < H2_V_MAX; i++) {
        struct h2_verb* c = &g_v[i];
        if (!c->belegt || c->tot || c->goaway || c->dev != dev || c->port != port || strcmp(c->host, host) != 0) continue;
        uint32_t grenze = c->peer_max_strome < H2_STROEME_JE_VERB ? c->peer_max_strome : H2_STROEME_JE_VERB;
        if ((uint32_t)c->nstroeme >= grenze) continue;
        if (c->naechste_id > 0x7ffffff0u) continue;   /* Stromnummern aufgebraucht: neue Verbindung */
        if (sp_versuch(c)) { pumpen(c); sp_frei(c); if (c->tot || c->goaway) continue; }   /* GOAWAY/Schliessen des Servers vor der Wiederverwendung erkennen */
        if (!tls_ist_offen(c->th)) { c->tot = 1; continue; }
        return i;
    }
    return -1;
}
int h2_verbindung_neu(struct netdev* dev, tls_handle th, const char* host, uint16_t port) {
    huff_bauen();
    int vi = -1;
    for (int i = 0; i < H2_V_MAX; i++) if (!g_v[i].belegt) { vi = i; break; }
    if (vi < 0) { h2_aufraeumen(); for (int i = 0; i < H2_V_MAX; i++) if (!g_v[i].belegt) { vi = i; break; } }
    if (vi < 0) { tls_schliessen(th, 100); return -1; }
    struct h2_verb* c = &g_v[vi];
    memset(c, 0, sizeof *c);
    c->pl = (uint8_t*)kmalloc(H2_MAX_RAHMEN + 16); c->hb = (uint8_t*)kmalloc(H2_HB_MAX); c->sb = (uint8_t*)kmalloc(H2_MAX_RAHMEN + 64);
    c->qb = (uint8_t*)kmalloc(H2_MAX_RAHMEN); c->dv = (uint8_t*)kmalloc(16384);
    if (!c->pl || !c->hb || !c->sb || !c->qb || !c->dv) { verb_freigeben(c); tls_schliessen(th, 100); return -1; }
    c->th = th; c->dev = dev; c->port = port;
    { int k = 0; while (host[k] && k < (int)sizeof c->host - 1) { c->host[k] = host[k]; k++; } c->host[k] = 0; }
    c->naechste_id = 1; c->sende_fenster = 65535; c->peer_start_fenster = 65535; c->peer_max_rahmen = 16384; c->peer_max_strome = 100;
    c->dyn.max = 4096; c->zuletzt = timer_get_ticks();
    tls_nb_setzen(th, 1);
    /* Vorspann + SETTINGS (Tabelle 4096, kein Push, Stromfenster 128 KB, Kopfliste 64 KB) + Verbindungsfenster auf 1 MB */
    static const char vor[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    uint32_t sw = H2_STROM_FENSTER;
    uint8_t set[24] = { 0, 1, 0, 0, 0x10, 0, 0, 2, 0, 0, 0, 0, 0, 4, (uint8_t)(sw >> 24), (uint8_t)(sw >> 16), (uint8_t)(sw >> 8), (uint8_t)sw, 0, 6, 0, 1, 0, 0 };
    c->sperre = 0; sp_nehmen(c);   /* erst sperren, dann sichtbar machen: keine andere Task darf vor dem Vorspann auf der Verbindung lesen/schreiben */
    c->belegt = 1;
    if (tls_senden(th, vor, 24, 300) != 24) { sp_frei(c); c->tot = 1; verb_schliessen(c); return -1; }
    sende_rahmen(c, 4, 0, 0, set, 24);
    sende_wfenster(c, 0, H2_VERB_FENSTER - 65535);
    sp_frei(c);
    if (c->tot) { verb_schliessen(c); return -1; }
    return vi;
}

/* ───────── Anfrage ───────── */
static int hp_roh(uint8_t* o, int p, int max, const char* n, int nl, const char* v, int vl) {
    if (p + 1 + 4 + nl + 4 + vl > max) return -1;
    o[p++] = 0x00;   /* Literal ohne Indizierung, neuer Name */
    if (nl < 127) o[p++] = (uint8_t)nl; else { o[p++] = 127; int r = nl - 127; while (r >= 128) { o[p++] = (uint8_t)(0x80 | (r & 127)); r >>= 7; } o[p++] = (uint8_t)r; }
    memcpy(o + p, n, nl); p += nl;
    if (vl < 127) o[p++] = (uint8_t)vl; else { o[p++] = 127; int r = vl - 127; while (r >= 128) { o[p++] = (uint8_t)(0x80 | (r & 127)); r >>= 7; } o[p++] = (uint8_t)r; }
    memcpy(o + p, v, vl); p += vl;
    return p;
}
static int gleich_ci(const char* a, int n, const char* klein) { int k = 0; while (klein[k]) { if (k >= n) return 0; char ch = a[k]; if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32); if (ch != klein[k]) return 0; k++; } return k == n; }

static int h2_strom_anfrage_i(int vi, const char* text, int len, const void* body, uint32_t body_len, uint8_t* q0) {
    if (vi < 0 || vi >= H2_V_MAX) return -1;
    struct h2_verb* c = &g_v[vi];
    if (!c->belegt || c->tot || c->goaway) return -1;
    /* Anfragezeile */
    int i = 0; const char* m = text; while (i < len && text[i] != ' ') i++;
    int ml = i; i++; const char* pf = text + i; int ps = i; while (i < len && text[i] != ' ') i++;
    int pl = i - ps;
    while (i + 1 < len && !(text[i] == '\r' && text[i + 1] == '\n')) i++;
    i += 2;
    if (ml <= 0 || pl <= 0 || i > len) return -1;
    /* Kopfzeilen -> Kopfblock */
    uint8_t* q = q0; int qn = 0; int max = H2_MAX_RAHMEN - 16;
    const char* host = 0; int hl = 0;
    {
      for (int a = i; a < len; ) {   /* Host suchen */
          int e = a; while (e + 1 < len && !(text[e] == '\r' && text[e + 1] == '\n')) e++;
          if (e == a) break;
          int d = a; while (d < e && text[d] != ':') d++;
          if (d < e && gleich_ci(text + a, d - a, "host")) { int vs = d + 1; while (vs < e && text[vs] == ' ') vs++; host = text + vs; hl = e - vs; break; }
          a = e + 2;
      } }
    if (!host) { host = c->host; hl = (int)strlen(c->host); }
    qn = hp_roh(q, qn, max, ":method", 7, m, ml); if (qn < 0) return -1;
    qn = hp_roh(q, qn, max, ":scheme", 7, "https", 5); if (qn < 0) return -1;
    qn = hp_roh(q, qn, max, ":authority", 10, host, hl); if (qn < 0) return -1;
    qn = hp_roh(q, qn, max, ":path", 5, pf, pl); if (qn < 0) return -1;
    for (int a = i; a < len; ) {
        int e = a; while (e + 1 < len && !(text[e] == '\r' && text[e + 1] == '\n')) e++;
        if (e == a) break;
        int d = a; while (d < e && text[d] != ':') d++;
        if (d < e) {
            int nl = d - a; int vs = d + 1; while (vs < e && text[vs] == ' ') vs++;
            if (!(gleich_ci(text + a, nl, "host") || gleich_ci(text + a, nl, "connection") || gleich_ci(text + a, nl, "keep-alive") || gleich_ci(text + a, nl, "transfer-encoding") ||
                  gleich_ci(text + a, nl, "proxy-connection") || gleich_ci(text + a, nl, "upgrade") || gleich_ci(text + a, nl, "te"))) {
                char nm[64]; if (nl > 63) nl = 63;
                for (int k = 0; k < nl; k++) { char ch = text[a + k]; nm[k] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch; }
                qn = hp_roh(q, qn, max, nm, nl, text + vs, e - vs); if (qn < 0) return -1;
            }
        }
        a = e + 2;
    }
    /* Strom anlegen */
    int si = -1;
    sp_nehmen(c);
    if (c->tot || c->goaway) { sp_frei(c); return -1; }
    for (int k = 0; k < H2_S_MAX; k++) if (!g_s[k].belegt) { si = k; break; }
    if (si < 0) { sp_frei(c); return -1; }
    struct h2_strom* st = &g_s[si];
    memset(st, 0, sizeof *st);
    st->kopf = (char*)kmalloc(H2_KOPF_MAX); st->ring = (uint8_t*)kmalloc(H2_STROM_FENSTER);
    if (!st->kopf || !st->ring) { if (st->kopf) kfree(st->kopf); if (st->ring) kfree(st->ring); memset(st, 0, sizeof *st); sp_frei(c); return -1; }
    st->v = vi; st->id = c->naechste_id; c->naechste_id += 2; st->sende_fenster = c->peer_start_fenster; st->belegt = 1;
    c->nstroeme++; c->gesamt_strome++; g_stat_gesamt++; c->zuletzt = timer_get_ticks();
    int hat_body = body && body_len > 0;
    if (sende_rahmen(c, 1, (uint8_t)(4 | (hat_body ? 0 : 1)), st->id, q, (uint32_t)qn) < 0) { sp_frei(c); h2_strom_fertig(si); return -1; }
    if (!hat_body) st->lokal_zu = 1;
    sp_frei(c);
    /* Koerper senden, innerhalb der Fenster des Servers */
    uint32_t off = 0; uint64_t fortschritt = timer_get_ticks();
    while (hat_body && off < body_len) {
        sp_nehmen(c);
        if (c->tot || st->reset) { serial_debug_print(c->tot ? "[h2] Senden: Verbindung tot\n" : "[h2] Senden: Strom zurueckgesetzt\n"); sp_frei(c); h2_strom_fertig(si); return -1; }
        int32_t frei = c->sende_fenster < st->sende_fenster ? c->sende_fenster : st->sende_fenster;
        if (frei <= 0) {
            pumpen(c); sp_frei(c);
            if (timer_get_ticks() - fortschritt >= H2_WARTE_TICKS) { serial_debug_print("[h2] Senden: Fenster blieb zu\n"); h2_strom_fertig(si); return -1; }
            netdev_poll_alle(); timer_lebenszeichen();
            continue;
        }
        uint32_t n = body_len - off; if (n > (uint32_t)frei) n = (uint32_t)frei; if (n > c->peer_max_rahmen) n = c->peer_max_rahmen;
        int ende = (off + n == body_len);
        int r = sende_rahmen(c, 0, (uint8_t)(ende ? 1 : 0), st->id, (const uint8_t*)body + off, n);
        if (r < 0) { { char z[80]; int l = 0; const char* m = "[h2] Senden: TLS-Fehler bei Byte "; while (*m) z[l++] = *m++; char t[12]; int tn = 0; uint32_t o = off; do { t[tn++] = (char)('0' + o % 10); o /= 10; } while (o); while (tn) z[l++] = t[--tn]; z[l++] = '\n'; z[l] = 0; serial_debug_print(z); } sp_frei(c); h2_strom_fertig(si); return -1; }
        c->sende_fenster -= (int32_t)n; st->sende_fenster -= (int32_t)n; off += n; fortschritt = timer_get_ticks();
        if (ende) st->lokal_zu = 1;
        sp_frei(c);
        netdev_poll_alle();
    }
    return si;
}
int h2_strom_anfrage(int vi, const char* text, int len, const void* body, uint32_t body_len) {
    if (vi >= 100) { int r3 = h3_strom_anfrage(vi - 100, text, len, body, body_len); return r3 < 0 ? r3 : 1000 + r3; }   /* HTTP/3-Strome: 1000 + i */
    uint8_t* q = (uint8_t*)kmalloc(H2_MAX_RAHMEN);   /* eigener Kopfblock-Puffer je Aufruf: mehrere Tasks bauen gleichzeitig */
    if (!q) return -1;
    int r = h2_strom_anfrage_i(vi, text, len, body, body_len, q);
    kfree(q);
    return r;
}

int h2_lesen(int si, void* puf, uint16_t max) {
    if (si >= 1000) return h3_lesen(si - 1000, puf, max);
    if (si < 0 || si >= H2_S_MAX || !g_s[si].belegt) return -1;
    struct h2_strom* st = &g_s[si]; struct h2_verb* c = &g_v[st->v];
    if (sp_versuch(c)) { pumpen(c); sp_frei(c); }
    uint8_t* o = (uint8_t*)puf; uint16_t n = 0;
    if (st->kopf_fertig && st->kopf_pos < st->kopf_len) {
        uint32_t k = st->kopf_len - st->kopf_pos; if (k > max) k = max;
        memcpy(o, st->kopf + st->kopf_pos, k); st->kopf_pos += k; n = (uint16_t)k;
        return n;
    }
    if (st->kopf_fertig && st->rlen) {
        uint32_t k = st->rlen < max ? st->rlen : max;
        { uint32_t k1 = H2_STROM_FENSTER - st->rpos; if (k1 > k) k1 = k; memcpy(o, st->ring + st->rpos, k1); if (k > k1) memcpy(o + k1, st->ring, k - k1); }
        st->rpos = (st->rpos + k) % H2_STROM_FENSTER; st->rlen -= k; st->upd += k;
        if (st->upd >= 16384 && !st->ende && sp_versuch(c)) { sende_wfenster(c, st->id, st->upd); st->upd = 0; sp_frei(c); }
        return (int)k;
    }
    if (st->ende) return st->reset ? -1 : -2;
    if (c->tot) return -1;
    return 0;
}

void h2_strom_fertig(int si) {
    if (si >= 1000) { h3_strom_fertig(si - 1000); return; }
    if (si < 0 || si >= H2_S_MAX || !g_s[si].belegt) return;
    struct h2_strom* st = &g_s[si]; struct h2_verb* c = &g_v[st->v];
    int sauber = st->ende && st->rlen == 0 && st->kopf_pos >= st->kopf_len && st->lokal_zu;
    if (!sauber && !c->tot && c->belegt) {
        sp_nehmen(c);
        if (!c->tot) { uint8_t code[4] = { 0, 0, 0, 8 }; sende_rahmen(c, 3, 0, st->id, code, 4); }   /* RST_STREAM CANCEL */
        sp_frei(c);
    }
    if (st->kopf) kfree(st->kopf); if (st->ring) kfree(st->ring);
    st->kopf = 0; st->ring = 0; st->belegt = 0;
    if (c->nstroeme > 0) c->nstroeme--;
    c->zuletzt = timer_get_ticks();
}

int h2_statistik(int* verbindungen, int* stroeme, int* gesamt_stroeme) {
    int v = 0, s = 0;
    for (int i = 0; i < H2_V_MAX; i++) if (g_v[i].belegt) v++;
    for (int i = 0; i < H2_S_MAX; i++) if (g_s[i].belegt) s++;
    if (verbindungen) *verbindungen = v; if (stroeme) *stroeme = s; if (gesamt_stroeme) *gesamt_stroeme = g_stat_gesamt;
    return v;
}
