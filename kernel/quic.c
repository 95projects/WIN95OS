/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "quic.h"
#include "quic_tls.h"
#include "udp.h"
#include "heap.h"
#include "string.h"
#include "serial.h"
#include "timer.h"

/* Siehe quic.h. Alle Tabellen sind fest; E/A einer Verbindung laeuft unter c->sperre. Zeit in Ticks (10 ms). */

#define QS_MAX 14                 /* Stromplaetze je Verbindung */
#define PKT_MAX 1200              /* Datagrammgroesse (RFC 9000: Mindestgroesse, keine Pfad-MTU-Erkennung) */
#define MSS 1200u
#define RXQ_N 64
#define RXQ_GR 1504
#define SENT_MAX 320
#define SENT_KLEIN 24
#define STROM_FENSTER 131072u     /* Empfangsspeicher eines Anfragestroms = Fenster, das wir dem Server geben */
#define UNI_FENSTER 32768u
#define SEND_PUFFER 131072u
#define VERB_FENSTER 1048576u
#define CWND_MAX (768u * 1024u)
#define MIN_PTO 10
#define SRV_STROEME 64            /* Strome, die der Server je Verbindung oeffnen darf (kein MAX_STREAMS-Nachschub) */
#define DG_N 8                    /* Datagramm-Warteschlangen (WebTransport) */
#define DG_GR 1200

static uint64_t jetzt(void) { return timer_get_ticks(); }

/* ───────── Zahlen (RFC 9000 Abschnitt 16) ───────── */
static int vi_lesen(const uint8_t** p, const uint8_t* e, uint64_t* v) {
    if (*p >= e) return -1;
    uint8_t b = **p; int l = 1 << (b >> 6);
    if (e - *p < l) return -1;
    uint64_t x = b & 0x3f;
    for (int i = 1; i < l; i++) x = (x << 8) | (*p)[i];
    *p += l; *v = x; return 0;
}
static int vi_laenge(uint64_t v) { return v < 64 ? 1 : v < 16384 ? 2 : v < 1073741824ull ? 4 : 8; }
static uint8_t* vi_schreiben(uint8_t* p, uint64_t v) {
    int l = vi_laenge(v);
    if (l == 1) { *p++ = (uint8_t)v; }
    else if (l == 2) { *p++ = (uint8_t)(0x40 | (v >> 8)); *p++ = (uint8_t)v; }
    else if (l == 4) { *p++ = (uint8_t)(0x80 | (v >> 24)); *p++ = (uint8_t)(v >> 16); *p++ = (uint8_t)(v >> 8); *p++ = (uint8_t)v; }
    else { *p++ = (uint8_t)(0xc0 | (v >> 56)); for (int i = 6; i >= 0; i--) *p++ = (uint8_t)(v >> (8 * i)); }
    return p;
}

/* ───────── Neuordnung eingehender Daten (Ring, indiziert durch den Strom-Offset) ───────── */
struct qr {
    uint8_t* buf; uint32_t cap;
    uint64_t rd, cont;                       /* rd: naechstes zu lesendes Byte, cont: lueckenlos empfangen bis (ausschliesslich) */
    struct { uint64_t s, e; } rg[8]; int nrg; /* Teilstuecke jenseits von cont */
    int64_t fin_off;                          /* -1 = unbekannt */
};
static void qr_init(struct qr* r, uint8_t* buf, uint32_t cap) { memset(r, 0, sizeof *r); r->buf = buf; r->cap = cap; r->fin_off = -1; }
static void ring_schreiben(uint8_t* buf, uint32_t cap, uint64_t off, const uint8_t* d, uint32_t n) {
    uint32_t w = (uint32_t)(off % cap), k1 = cap - w; if (k1 > n) k1 = n;
    memcpy(buf + w, d, k1); if (n > k1) memcpy(buf, d + k1, n - k1);
}
static void ring_lesen(const uint8_t* buf, uint32_t cap, uint64_t off, uint8_t* d, uint32_t n) {
    uint32_t w = (uint32_t)(off % cap), k1 = cap - w; if (k1 > n) k1 = n;
    memcpy(d, buf + w, k1); if (n > k1) memcpy(d + k1, buf, n - k1);
}
/* 0 = ok, -1 = jenseits des Fensters, -2 = zu viele Luecken (nicht quittieren) */
static int qr_ein(struct qr* r, uint64_t off, const uint8_t* d, uint32_t n) {
    uint64_t end = off + n;
    if (end > r->rd + r->cap) return -1;
    if (n == 0 || end <= r->cont) return 0;
    if (off < r->cont) { uint32_t cut = (uint32_t)(r->cont - off); d += cut; n -= cut; off = r->cont; }
    if (off > r->cont) {
        int beruehrt = 0;
        for (int i = 0; i < r->nrg; i++) if (r->rg[i].s <= end && r->rg[i].e >= off) beruehrt = 1;
        if (!beruehrt && r->nrg >= 8) return -2;
    }
    ring_schreiben(r->buf, r->cap, off, d, n);
    if (off == r->cont) {
        r->cont = end;
        for (int again = 1; again; ) {
            again = 0;
            for (int i = 0; i < r->nrg; i++) if (r->rg[i].s <= r->cont) {
                if (r->rg[i].e > r->cont) r->cont = r->rg[i].e;
                r->rg[i] = r->rg[--r->nrg]; again = 1; break;
            }
        }
    } else {
        uint64_t s = off, e = end;
        for (int again = 1; again; ) {
            again = 0;
            for (int i = 0; i < r->nrg; i++) if (r->rg[i].s <= e && r->rg[i].e >= s) {
                if (r->rg[i].s < s) s = r->rg[i].s;
                if (r->rg[i].e > e) e = r->rg[i].e;
                r->rg[i] = r->rg[--r->nrg]; again = 1; break;
            }
        }
        r->rg[r->nrg].s = s; r->rg[r->nrg].e = e; r->nrg++;
    }
    return 0;
}
static uint32_t qr_les(struct qr* r, uint8_t* out, uint32_t max) {
    uint64_t av = r->cont - r->rd; uint32_t k = av < max ? (uint32_t)av : max;
    if (k) { ring_lesen(r->buf, r->cap, r->rd, out, k); r->rd += k; }
    return k;
}

/* ───────── Zustand ───────── */
struct qfr { uint8_t t, fin; uint32_t len; uint64_t a, b; };   /* t: 1 CRYPTO(a=off) 2 STREAM(a=id,b=off) 3 MAX_DATA 4 MAX_STREAM_DATA(a=id) 5 STOP_SENDING(a=id) 6 RESET_STREAM(a=id) */
struct qsent { uint8_t used, eliciting, infl, nfr; uint16_t size; uint64_t pn, zeit; struct qfr fr[6]; };
struct qar { uint64_t lo, hi; };

struct qsp {
    uint64_t next_pn; int64_t largest_acked; uint64_t largest_recv; int have_recv;
    struct qar ar[16]; int nar; int ack_pend;
    uint8_t* cs; uint32_t cs_n; uint32_t cs_sent; uint64_t cs_rt_s, cs_rt_e;   /* CRYPTO-Sendedaten (komplett gehalten) */
    struct qr crx; uint8_t* crx_buf;
    struct qsent* sent; int sent_cap;
    uint64_t t_last_el; int verworfen;
    int offen_el;                                                              /* ausstehende ack-eliciting Pakete */
};

struct qstream {
    int belegt, art;                 /* art: 0 Anfrage (bidi), 1 eigener Uni-Strom, 2 Uni-Strom des Servers */
    uint64_t id;
    uint8_t* sb; uint64_t swr, ssent, sbase; int sfin_wr, sfin_sent;
    uint64_t rt_s, rt_e;
    uint64_t peer_max;               /* Sendegrenze (Offset) */
    struct qr rr; uint8_t* rbuf; uint64_t radv; uint32_t rfenster;
    uint64_t rmax;                   /* hoechster empfangener Offset */
    int reset, need_msd, need_stop, need_reset, fin_gelesen, zu_loeschen;
    uint32_t stop_code;
};

struct qc {
    int belegt; volatile int sperre; int tot, verbunden;
    struct netdev* dev; uint8_t ip[4]; uint16_t port;
    uint8_t dcid[20]; int dcid_len; uint8_t scid[8]; uint8_t odcid[8]; int dcid_gesetzt;
    struct qk rx[3], tx[3];
    struct qtls* tls; int tls_fertig_behandelt;
    struct qsp sp[3];
    uint64_t p_max_data, p_max_sd_bidi, p_max_sd_uni, p_max_bidi, p_max_uni; uint32_t p_max_ack_delay;
    uint64_t sent_data;
    uint64_t recv_data, recv_adv, recv_consumed; int need_max_data;
    uint32_t cwnd, ssthresh, inflight; uint64_t recovery_start;
    uint32_t srtt, rttvar; int have_rtt; int pto_count; int probe;
    struct qstream st[QS_MAX]; uint64_t n_bidi, n_uni; int rr_pos;
    uint8_t (*rxq)[RXQ_GR]; uint16_t* rxl; volatile uint32_t rxk, rxs;       /* SPSC-Ring: rxk = Schreibposition, rxs = Leseposition */
    int pr_pend; uint8_t pr_data[8];
    uint64_t zuletzt, letzter_empfang;
    int fehler;
    int close_gesendet;
    uint64_t srv_seen_uni, srv_seen_bidi;                                       /* schon einmal angelegte Server-Strome (Bit = Index) */
    uint64_t p_max_sd_bil; uint32_t p_max_dg;                                   /* WebTransport: Limit fuer vom Server geoeffnete Bidi-Strome, max. Datagrammgroesse des Servers */
    uint8_t dgr[DG_N][DG_GR]; uint16_t dgrl[DG_N]; volatile uint32_t dgrk, dgrs;  /* empfangene DATAGRAM-Rahmen (Ring) */
    uint8_t dgs[DG_N][DG_GR]; uint16_t dgsl[DG_N]; uint32_t dgsk, dgss;          /* zu sendende DATAGRAM-Rahmen (Ring) */
};
static struct qc g_c[QUIC_V_MAX];
static uint16_t g_lport = 0;
static int g_fehler = 0;
int quic_fehler(void) { return g_fehler; }

static void sp_nehmen_i(struct qc* c) { while (__sync_lock_test_and_set(&c->sperre, 1)) netdev_poll_alle(); }
void quic_sperre_nehmen(int q) { sp_nehmen_i(&g_c[q]); }
int  quic_sperre_versuch(int q) { return !__sync_lock_test_and_set(&g_c[q].sperre, 1); }
void quic_sperre_frei(int q) { __sync_lock_release(&g_c[q].sperre); }
int  quic_tot(int q) { return q < 0 || q >= QUIC_V_MAX || !g_c[q].belegt || g_c[q].tot; }
int  quic_belegt(int q) { return q >= 0 && q < QUIC_V_MAX && g_c[q].belegt; }
uint64_t quic_zuletzt(int q) { return g_c[q].zuletzt; }
void quic_adresse(int q, uint8_t ip[4], uint16_t* port) { memcpy(ip, g_c[q].ip, 4); *port = g_c[q].port; }
struct netdev* quic_dev(int q) { return g_c[q].dev; }

/* ───────── Empfangene Paketnummern ───────── */
static int ar_hat(struct qsp* s, uint64_t pn) { for (int i = 0; i < s->nar; i++) if (pn >= s->ar[i].lo && pn <= s->ar[i].hi) return 1; return 0; }
static void ar_add(struct qsp* s, uint64_t pn) {
    int i;
    for (i = 0; i < s->nar; i++) {
        if (pn >= s->ar[i].lo && pn <= s->ar[i].hi) return;
        if (pn == s->ar[i].hi + 1) { s->ar[i].hi = pn; goto norm; }
        if (pn + 1 == s->ar[i].lo) { s->ar[i].lo = pn; goto norm; }
        if (pn > s->ar[i].hi) break;
    }
    if (s->nar >= 16) { if (i >= 16) return; s->nar = 15; }
    for (int k = s->nar; k > i; k--) s->ar[k] = s->ar[k - 1];
    s->ar[i].lo = s->ar[i].hi = pn; s->nar++;
norm:
    for (int k = 0; k + 1 < s->nar; ) {
        if (s->ar[k].lo <= s->ar[k + 1].hi + 1) {
            if (s->ar[k + 1].lo < s->ar[k].lo) s->ar[k].lo = s->ar[k + 1].lo;
            for (int m = k + 1; m + 1 < s->nar; m++) s->ar[m] = s->ar[m + 1];
            s->nar--;
        } else k++;
    }
}

/* ───────── Hilfen ───────── */
static void quic_senden_dg(struct qc* c, const uint8_t* d, uint32_t n) { udp_senden(c->dev, c->ip, c->port, g_lport, d, (uint16_t)n); }

static struct qstream* strom_id(struct qc* c, uint64_t id) {
    for (int i = 0; i < QS_MAX; i++) if (c->st[i].belegt && c->st[i].id == id) return &c->st[i];
    return 0;
}
static void strom_speicher_frei(struct qstream* s) {
    if (s->sb) kfree(s->sb); if (s->rbuf) kfree(s->rbuf);
    s->sb = 0; s->rbuf = 0;
}
static struct qstream* strom_neu(struct qc* c, uint64_t id, int art) {
    for (int i = 0; i < QS_MAX; i++) if (!c->st[i].belegt) {
        struct qstream* s = &c->st[i]; memset(s, 0, sizeof *s);
        s->id = id; s->art = art;
        s->rfenster = art == 2 ? UNI_FENSTER : STROM_FENSTER;
        if (art != 2) { s->sb = (uint8_t*)kmalloc(SEND_PUFFER); if (!s->sb) { memset(s, 0, sizeof *s); return 0; } }
        if (art != 1) { s->rbuf = (uint8_t*)kmalloc(s->rfenster); if (!s->rbuf) { strom_speicher_frei(s); memset(s, 0, sizeof *s); return 0; } qr_init(&s->rr, s->rbuf, s->rfenster); s->radv = s->rfenster; }
        s->peer_max = art == 0 ? c->p_max_sd_bidi : art == 1 ? c->p_max_sd_uni : art == 3 ? c->p_max_sd_bil : 0;
        s->belegt = 1;
        return s;
    }
    return 0;
}

/* ───────── Verlust und Neuuebertragung ───────── */
static void bereich_merken(uint64_t* s, uint64_t* e, uint64_t a, uint64_t b) {
    if (*e <= *s) { *s = a; *e = b; return; }
    if (a < *s) *s = a;
    if (b > *e) *e = b;
}
static void frames_neu_einplanen(struct qc* c, struct qsp* sp, struct qsent* r) {
    for (int i = 0; i < r->nfr; i++) {
        struct qfr* f = &r->fr[i];
        switch (f->t) {
        case 1: bereich_merken(&sp->cs_rt_s, &sp->cs_rt_e, f->a, f->a + f->len); break;
        case 2: { struct qstream* s = strom_id(c, f->a); if (!s) break;
                  if (f->len) bereich_merken(&s->rt_s, &s->rt_e, f->b, f->b + f->len);
                  if (f->fin) s->sfin_sent = 0; break; }
        case 3: c->need_max_data = 1; break;
        case 4: { struct qstream* s = strom_id(c, f->a); if (s) s->need_msd = 1; break; }
        case 5: { struct qstream* s = strom_id(c, f->a); if (s) s->need_stop = 1; break; }
        case 6: { struct qstream* s = strom_id(c, f->a); if (s) s->need_reset = 1; break; }
        }
    }
}
static void sent_frei(struct qc* c, struct qsp* sp, struct qsent* r, int als_verloren) {
    if (r->infl) { if (c->inflight >= r->size) c->inflight -= r->size; else c->inflight = 0; r->infl = 0; }
    if (r->eliciting && sp->offen_el > 0) sp->offen_el--;
    if (als_verloren) frames_neu_einplanen(c, sp, r);
    r->used = 0;
}
static void space_verwerfen(struct qc* c, int si) {
    struct qsp* sp = &c->sp[si];
    if (sp->verworfen) return;
    for (int i = 0; i < sp->sent_cap; i++) if (sp->sent[i].used) sent_frei(c, sp, &sp->sent[i], 0);
    sp->verworfen = 1; sp->ack_pend = 0; sp->offen_el = 0;
    qk_freigeben(&c->rx[si]); qk_freigeben(&c->tx[si]);
}
static void stau_verlust(struct qc* c, uint64_t zeit_gesendet) {
    if (zeit_gesendet < c->recovery_start) return;
    c->recovery_start = jetzt();
    c->ssthresh = c->cwnd / 2; if (c->ssthresh < 2 * MSS) c->ssthresh = 2 * MSS;
    c->cwnd = c->ssthresh;
}
static uint32_t pto_dauer(struct qc* c) {
    uint32_t v = 4 * c->rttvar; if (v < 1) v = 1;
    uint32_t p = c->srtt + v + 3;
    if (p < MIN_PTO) p = MIN_PTO;
    return p;
}
static void verluste_suchen(struct qc* c, struct qsp* sp, uint64_t groesstes_acked) {
    uint64_t jz = jetzt();
    uint32_t verz = c->srtt + c->srtt / 8; if (verz < 2) verz = 2;
    for (int i = 0; i < sp->sent_cap; i++) {
        struct qsent* r = &sp->sent[i];
        if (!r->used || r->pn >= groesstes_acked) continue;
        if (groesstes_acked - r->pn >= 3 || jz - r->zeit >= verz) {
            uint64_t z = r->zeit; int el = r->eliciting;
            sent_frei(c, sp, r, 1);
            if (el) stau_verlust(c, z);
        }
    }
}

/* ───────── ACK empfangen ───────── */
static int ack_verarbeiten(struct qc* c, int si, const uint8_t** pp, const uint8_t* e, int mit_ecn) {
    struct qsp* sp = &c->sp[si];
    uint64_t largest, delay, cnt, first;
    if (vi_lesen(pp, e, &largest) < 0 || vi_lesen(pp, e, &delay) < 0 || vi_lesen(pp, e, &cnt) < 0 || vi_lesen(pp, e, &first) < 0) return -1;
    if (cnt > 64 || first > largest) return -1;
    uint64_t hi = largest, lo = largest - first;
    uint32_t neu_acked_bytes = 0; uint64_t groesstes_neu = 0; int hat_neu = 0; uint64_t t_gr = 0; int el_gr = 0;
    for (uint64_t k = 0; ; k++) {
        for (int i = 0; i < sp->sent_cap; i++) {
            struct qsent* r = &sp->sent[i];
            if (!r->used || r->pn < lo || r->pn > hi) continue;
            if (!hat_neu || r->pn >= groesstes_neu) { groesstes_neu = r->pn; t_gr = r->zeit; el_gr = r->eliciting; }
            hat_neu = 1;
            if (r->infl) neu_acked_bytes += r->size;
            sent_frei(c, sp, r, 0);
        }
        if (k >= cnt) break;
        uint64_t gap, len;
        if (vi_lesen(pp, e, &gap) < 0 || vi_lesen(pp, e, &len) < 0) return -1;
        if (lo < gap + 2) break;
        hi = lo - gap - 2;
        if (hi < len) break;
        lo = hi - len;
    }
    if (mit_ecn) { uint64_t x; for (int i = 0; i < 3; i++) if (vi_lesen(pp, e, &x) < 0) return -1; }
    if (hat_neu) {
        if ((int64_t)largest > sp->largest_acked) sp->largest_acked = (int64_t)largest;
        if (el_gr && (int64_t)groesstes_neu == (int64_t)largest) {   /* RTT-Probe */
            uint32_t probe = (uint32_t)(jetzt() - t_gr); if (probe < 1) probe = 1;
            if (!c->have_rtt) { c->srtt = probe; c->rttvar = probe / 2; c->have_rtt = 1; }
            else { uint32_t d = c->srtt > probe ? c->srtt - probe : probe - c->srtt; c->rttvar = (3 * c->rttvar + d) / 4; c->srtt = (7 * c->srtt + probe) / 8; if (!c->srtt) c->srtt = 1; }
        }
        c->pto_count = 0;
        if (neu_acked_bytes && t_gr >= c->recovery_start) {   /* Wachstum nur ausserhalb der Erholung */
            if (c->cwnd < c->ssthresh) c->cwnd += neu_acked_bytes;
            else c->cwnd += (uint32_t)((uint64_t)MSS * neu_acked_bytes / c->cwnd);
            if (c->cwnd > CWND_MAX) c->cwnd = CWND_MAX;
        }
        verluste_suchen(c, sp, (uint64_t)sp->largest_acked);
    }
    return 0;
}

/* ───────── Transportparameter ───────── */
static uint32_t tp_bauen(struct qc* c, uint8_t* o) {
    uint8_t* p = o;
#define TPV(id, v) do { p = vi_schreiben(p, (id)); p = vi_schreiben(p, (uint64_t)vi_laenge(v)); p = vi_schreiben(p, (v)); } while (0)
    TPV(0x01, 30000);                    /* max_idle_timeout (ms) */
    TPV(0x03, 1400);                     /* max_udp_payload_size */
    TPV(0x04, VERB_FENSTER);             /* initial_max_data */
    TPV(0x05, STROM_FENSTER);            /* initial_max_stream_data_bidi_local (von uns geoeffnete Strome) */
    TPV(0x06, STROM_FENSTER);            /* ..._bidi_remote */
    TPV(0x07, UNI_FENSTER);              /* ..._uni */
    TPV(0x08, SRV_STROEME);                       /* initial_max_streams_bidi: nur WebTransport-Sitzungen bekommen vom Server geoeffnete Strome */
    TPV(0x09, SRV_STROEME);                     /* initial_max_streams_uni */
    TPV(0x20, 1200);                     /* max_datagram_frame_size (RFC 9221; WebTransport) */
    TPV(0x0e, 2);                        /* active_connection_id_limit */
    p = vi_schreiben(p, 0x0f); p = vi_schreiben(p, 8); memcpy(p, c->scid, 8); p += 8;   /* initial_source_connection_id */
#undef TPV
    return (uint32_t)(p - o);
}
static int tp_lesen(struct qc* c, const uint8_t* d, uint32_t n) {
    const uint8_t* p = d; const uint8_t* e = d + n; int odcid_ok = 0, iscid_ok = 0;
    c->p_max_ack_delay = 25;
    while (p < e) {
        uint64_t id, l;
        if (vi_lesen(&p, e, &id) < 0 || vi_lesen(&p, e, &l) < 0 || l > (uint64_t)(e - p)) return -1;
        const uint8_t* v = p; const uint8_t* ve = p + l; uint64_t x = 0;
        switch (id) {
        case 0x00: if ((int)l == 8 && !memcmp(v, c->odcid, 8)) odcid_ok = 1; break;
        case 0x0f: if ((int)l == c->dcid_len && !memcmp(v, c->dcid, l)) iscid_ok = 1; break;
        case 0x04: if (vi_lesen(&v, ve, &x) == 0) c->p_max_data = x; break;
        case 0x05: if (vi_lesen(&v, ve, &x) == 0) c->p_max_sd_bil = x; break;    /* "bidi_local" des Servers = Grenze fuer vom Server geoeffnete Bidi-Strome */
        case 0x20: if (vi_lesen(&v, ve, &x) == 0) c->p_max_dg = (uint32_t)(x > 0xffffu ? 0xffffu : x); break;
        case 0x06: if (vi_lesen(&v, ve, &x) == 0) c->p_max_sd_bidi = x; break;   /* "bidi_remote" aus Sicht des Servers = unsere Strome */
        case 0x07: if (vi_lesen(&v, ve, &x) == 0) c->p_max_sd_uni = x; break;
        case 0x08: if (vi_lesen(&v, ve, &x) == 0) c->p_max_bidi = x; break;
        case 0x09: if (vi_lesen(&v, ve, &x) == 0) c->p_max_uni = x; break;
        case 0x0b: if (vi_lesen(&v, ve, &x) == 0) c->p_max_ack_delay = (uint32_t)x; break;
        default: break;
        }
        p += l;
    }
    return (odcid_ok && iscid_ok) ? 0 : -1;
}

/* ───────── Frames empfangen ───────── */
static void fehler_setzen(struct qc* c, int code) { if (!c->fehler) c->fehler = code; c->tot = 1; }

static void tls_ereignisse(struct qc* c) {
    struct qtls* t = c->tls; if (!t) return;
    if (t->fehler) { fehler_setzen(c, t->fehler); return; }
    if (t->hs_bereit && !c->rx[1].ok) { qk_setzen(&c->rx[1], t->s_hs); qk_setzen(&c->tx[1], t->c_hs); }
    if (t->fertig && !c->tls_fertig_behandelt) {
        c->tls_fertig_behandelt = 1;
        if (tp_lesen(c, t->peer_tp, t->peer_tp_len) < 0) { fehler_setzen(c, 102); return; }
        qk_setzen(&c->rx[2], t->s_ap); qk_setzen(&c->tx[2], t->c_ap);
        struct qsp* h = &c->sp[1];
        if (h->cs_n + t->cfin_len <= 65536 && h->cs) { memcpy(h->cs + h->cs_n, t->cfin, t->cfin_len); h->cs_n += t->cfin_len; }
        c->verbunden = 1;
    }
}

static void stream_frame(struct qc* c, uint64_t id, uint64_t off, const uint8_t* d, uint32_t n, int fin, int* nicht_quittieren) {
    struct qstream* s = strom_id(c, id);
    if (!s) {
        if ((id & 3) == 3) {   /* Uni-Strom des Servers: anlegen */
            if (id / 4 >= SRV_STROEME || (c->srv_seen_uni >> (id / 4) & 1)) return;
            s = strom_neu(c, id, 2); if (!s) return;
            c->srv_seen_uni |= 1ull << (id / 4);
        } else if ((id & 3) == 1) {   /* Bidi-Strom des Servers (WebTransport): anlegen */
            if (id / 4 >= SRV_STROEME || (c->srv_seen_bidi >> (id / 4) & 1)) return;
            s = strom_neu(c, id, 3); if (!s) return;
            c->srv_seen_bidi |= 1ull << (id / 4);
        } else return;   /* unbekannt/bereits freigegeben */
    }
    if (s->art == 1) return;
    if (s->reset) return;
    int r = qr_ein(&s->rr, off, d, n);
    if (r == -1) { fehler_setzen(c, 102); return; }
    if (r == -2) { *nicht_quittieren = 1; return; }
    if (off + n > s->rmax) { c->recv_data += off + n - s->rmax; s->rmax = off + n; }
    if (fin) s->rr.fin_off = (int64_t)(off + n);
}

static int frames_verarbeiten(struct qc* c, int si, const uint8_t* p, uint32_t n, int* eliciting, int* nicht_quittieren) {
    const uint8_t* e = p + n; struct qsp* sp = &c->sp[si];
    while (p < e) {
        uint64_t t;
        if (vi_lesen(&p, e, &t) < 0) return -1;
        if (t == 0) continue;                        /* PADDING */
        if (t != 2 && t != 3) *eliciting = 1;
        switch (t) {
        case 1: break;                               /* PING */
        case 2: case 3: if (ack_verarbeiten(c, si, &p, e, t == 3) < 0) return -1; break;
        case 4: { uint64_t id, ec, fs; if (vi_lesen(&p, e, &id) < 0 || vi_lesen(&p, e, &ec) < 0 || vi_lesen(&p, e, &fs) < 0) return -1;
                  struct qstream* s = strom_id(c, id); if (s) { s->reset = 1; s->rr.fin_off = (int64_t)fs; } break; }   /* RESET_STREAM */
        case 5: { uint64_t id, ec; if (vi_lesen(&p, e, &id) < 0 || vi_lesen(&p, e, &ec) < 0) return -1; break; }       /* STOP_SENDING: unsere Anfrageseite ist nach dem Senden fertig */
        case 6: { uint64_t off, l; if (vi_lesen(&p, e, &off) < 0 || vi_lesen(&p, e, &l) < 0 || l > (uint64_t)(e - p)) return -1;
                  if (si < 2) { if (qr_ein(&sp->crx, off, p, (uint32_t)l) < 0) { fehler_setzen(c, 102); return -1; } } p += l; break; }
        case 7: { uint64_t l; if (vi_lesen(&p, e, &l) < 0 || l > (uint64_t)(e - p)) return -1; p += l; break; }       /* NEW_TOKEN */
        case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f: {
            uint64_t id, off = 0, l;
            if (vi_lesen(&p, e, &id) < 0) return -1;
            if ((t & 4) && vi_lesen(&p, e, &off) < 0) return -1;
            if (t & 2) { if (vi_lesen(&p, e, &l) < 0 || l > (uint64_t)(e - p)) return -1; } else l = (uint64_t)(e - p);
            stream_frame(c, id, off, p, (uint32_t)l, (int)(t & 1), nicht_quittieren);
            p += l; break; }
        case 0x10: { uint64_t v; if (vi_lesen(&p, e, &v) < 0) return -1; if (v > c->p_max_data) c->p_max_data = v; break; }
        case 0x11: { uint64_t id, v; if (vi_lesen(&p, e, &id) < 0 || vi_lesen(&p, e, &v) < 0) return -1;
                     struct qstream* s = strom_id(c, id); if (s && v > s->peer_max) s->peer_max = v; break; }
        case 0x12: { uint64_t v; if (vi_lesen(&p, e, &v) < 0) return -1; if (v > c->p_max_bidi) c->p_max_bidi = v; break; }
        case 0x13: { uint64_t v; if (vi_lesen(&p, e, &v) < 0) return -1; if (v > c->p_max_uni) c->p_max_uni = v; break; }
        case 0x14: case 0x16: case 0x17: { uint64_t v; if (vi_lesen(&p, e, &v) < 0) return -1; break; }
        case 0x15: { uint64_t a, b; if (vi_lesen(&p, e, &a) < 0 || vi_lesen(&p, e, &b) < 0) return -1; break; }
        case 0x18: { uint64_t sq, rp, l; if (vi_lesen(&p, e, &sq) < 0 || vi_lesen(&p, e, &rp) < 0 || p >= e) return -1; l = *p++; if (l + 16 > (uint64_t)(e - p)) return -1; p += l + 16; break; }
        case 0x19: { uint64_t v; if (vi_lesen(&p, e, &v) < 0) return -1; break; }
        case 0x1a: if (e - p < 8) return -1; memcpy(c->pr_data, p, 8); c->pr_pend = 1; p += 8; break;
        case 0x1b: if (e - p < 8) return -1; p += 8; break;
        case 0x1c: case 0x1d: { uint64_t ec, ft = 0, l; if (vi_lesen(&p, e, &ec) < 0) return -1; if (t == 0x1c && vi_lesen(&p, e, &ft) < 0) return -1;
                                if (vi_lesen(&p, e, &l) < 0 || l > (uint64_t)(e - p)) return -1; p += l;
                                { char z[64] = "[quic] CONNECTION_CLOSE Code "; int k = 29; char tz[12]; int tn = 0; uint64_t v = ec; do { tz[tn++] = (char)('0' + v % 10); v /= 10; } while (v && tn < 11); while (tn) z[k++] = tz[--tn]; z[k++] = '\n'; z[k] = 0; serial_debug_print(z); }
                                c->tot = 1; break; }
        case 0x1e: break;                            /* HANDSHAKE_DONE */
        case 0x30: case 0x31: {                      /* DATAGRAM (RFC 9221) */
            uint64_t l; if (t == 0x31) { if (vi_lesen(&p, e, &l) < 0 || l > (uint64_t)(e - p)) return -1; } else l = (uint64_t)(e - p);
            if (l <= DG_GR && c->dgrk - c->dgrs < DG_N) { uint32_t k = c->dgrk % DG_N; memcpy(c->dgr[k], p, l); c->dgrl[k] = (uint16_t)l; c->dgrk++; }
            p += l; break; }
        default: return -1;
        }
    }
    return 0;
}

/* Ein Datagramm (evtl. mehrere zusammengefasste Pakete) */
static void datagramm_verarbeiten(struct qc* c, uint8_t* d, uint32_t n) {
    uint32_t pos = 0;
    uint8_t* klar = (uint8_t*)kmalloc(1504);
    if (!klar) return;
    while (pos < n && !c->tot) {
        uint8_t* pk = d + pos; uint32_t rest = n - pos;
        uint8_t b0 = pk[0]; int si; uint32_t pn_off, pkt_len; const uint8_t* scp = 0; uint32_t scl = 0;
        if (b0 & 0x80) {   /* langer Kopf */
            if (rest < 7) break;
            uint32_t ver = ((uint32_t)pk[1] << 24) | ((uint32_t)pk[2] << 16) | ((uint32_t)pk[3] << 8) | pk[4];
            if (ver == 0) { fehler_setzen(c, 101); break; }
            if (ver != 1) break;
            uint32_t dl = pk[5]; if (6 + dl + 1 > rest) break;
            uint32_t sl = pk[6 + dl]; if (7 + dl + sl > rest) break;
            const uint8_t* sc = pk + 7 + dl;
            int typ = (b0 >> 4) & 3;
            uint32_t q = 7 + dl + sl;
            if (typ == 3) { fehler_setzen(c, 101); break; }   /* Retry: nicht unterstuetzt */
            if (typ == 1) { break; }                          /* 0-RTT: gibt es fuer Clients nicht */
            if (typ == 0) { const uint8_t* pp = pk + q; uint64_t tl; if (vi_lesen(&pp, pk + rest, &tl) < 0 || tl > (uint64_t)(pk + rest - pp)) break; pp += tl; q = (uint32_t)(pp - pk); }
            { const uint8_t* pp = pk + q; uint64_t l; if (vi_lesen(&pp, pk + rest, &l) < 0 || l > (uint64_t)(pk + rest - pp)) break; pn_off = (uint32_t)(pp - pk); pkt_len = pn_off + (uint32_t)l; }
            si = typ == 0 ? 0 : 1;
            if (c->sp[si].verworfen || !c->rx[si].ok) { pos += pkt_len; continue; }
            scp = sc; scl = sl;
        } else {          /* kurzer Kopf */
            si = 2; pn_off = 1 + 8; pkt_len = rest;
            if (rest < pn_off + 4 + 16 || !c->rx[2].ok) break;
        }
        if (pkt_len < pn_off + 4 + 16 || pkt_len > rest) break;
        struct qsp* sp = &c->sp[si];
        uint8_t mask[5]; qk_hp_maske(&c->rx[si], pk + pn_off + 4, mask);
        uint8_t b = (uint8_t)(pk[0] ^ (mask[0] & ((pk[0] & 0x80) ? 0x0f : 0x1f)));
        uint32_t pnl = (b & 3) + 1;
        uint8_t hdr[64]; if (pn_off + pnl > sizeof hdr) { pos += pkt_len; continue; }
        memcpy(hdr, pk, pn_off); hdr[0] = b;
        uint64_t trunc = 0;
        for (uint32_t i = 0; i < pnl; i++) { hdr[pn_off + i] = (uint8_t)(pk[pn_off + i] ^ mask[1 + i]); trunc = (trunc << 8) | hdr[pn_off + i]; }
        /* volle Paketnummer rekonstruieren (RFC 9000 Anhang A.3) */
        uint64_t erw = sp->have_recv ? sp->largest_recv + 1 : 0, win = 1ull << (pnl * 8), hwin = win / 2, mask_pn = win - 1;
        uint64_t cand = (erw & ~mask_pn) | trunc;
        if (cand + hwin <= erw && cand < (1ull << 62) - win) cand += win; else if (cand > erw + hwin && cand >= win) cand -= win;
        uint64_t pn = cand;
        uint32_t cl = pkt_len - pn_off - pnl;
        if (qk_oeffnen(&c->rx[si], pn, hdr, pn_off + pnl, pk + pn_off + pnl, cl, klar) != 0) { pos += pkt_len; continue; }   /* nicht entschluesselbar: verwerfen */
        uint32_t kl = cl - 16;
        if (scp && !c->dcid_gesetzt && scl <= 20 && scl > 0) { memcpy(c->dcid, scp, scl); c->dcid_len = (int)scl; c->dcid_gesetzt = 1; }
        c->letzter_empfang = jetzt();
        if (!sp->have_recv || pn > sp->largest_recv) { sp->largest_recv = pn; sp->have_recv = 1; }
        if (!ar_hat(sp, pn)) {
            int el = 0, nq = 0;
            if (frames_verarbeiten(c, si, klar, kl, &el, &nq) < 0) { if (!c->fehler) fehler_setzen(c, 102); break; }
            if (!nq) { ar_add(sp, pn); if (el) sp->ack_pend = 1; }
            /* CRYPTO-Daten an TLS */
            if (si < 2 && c->tls) {
                uint8_t cb[2048];
                for (;;) {
                    uint32_t k = qr_les(&sp->crx, cb, sizeof cb); if (!k) break;
                    if (qtls_eingabe(c->tls, si == 0 ? 0 : 2, cb, k) < 0) { fehler_setzen(c, c->tls->fehler ? c->tls->fehler : 102); break; }
                    tls_ereignisse(c);
                }
            }
        }
        pos += pkt_len;
        if (si == 2 && !(b0 & 0x80)) break;
    }
    kfree(klar);
}

/* ───────── Pakete senden ───────── */
static int sent_platz(struct qsp* sp) { for (int i = 0; i < sp->sent_cap; i++) if (!sp->sent[i].used) return i; return -1; }

static int ack_schreiben(struct qsp* sp, uint8_t* p, uint32_t max) {
    if (!sp->nar || max < 48) return 0;
    uint8_t* o = p; uint8_t* ende = p + max;
    *o++ = 2; o = vi_schreiben(o, sp->ar[0].hi); o = vi_schreiben(o, 0);
    int cnt = sp->nar - 1;
    /* so viele Bereiche wie passen */
    int fit = 0; { uint32_t rest = (uint32_t)(ende - o) - 16; fit = (int)(rest / 16); if (fit < cnt) cnt = fit; }
    o = vi_schreiben(o, (uint64_t)cnt); o = vi_schreiben(o, sp->ar[0].hi - sp->ar[0].lo);
    for (int i = 1; i <= cnt; i++) { o = vi_schreiben(o, sp->ar[i - 1].lo - sp->ar[i].hi - 2); o = vi_schreiben(o, sp->ar[i].hi - sp->ar[i].lo); }
    return (int)(o - p);
}

static void fr_add(struct qsent* r, uint8_t t, uint64_t a, uint64_t b, uint32_t len, int fin) {
    if (r->nfr >= 6) return;
    struct qfr* f = &r->fr[r->nfr++]; f->t = t; f->a = a; f->b = b; f->len = len; f->fin = (uint8_t)fin;
}

static uint32_t basis_berechnen(struct qc* c, struct qstream* s);

/* Baut ein Paket fuer Raum si nach out (hoechstens maxlen Byte, mit Auffuellung auf pad_total). Rueckgabe: Laenge, 0 = nichts zu senden. */
static uint32_t paket_bauen(struct qc* c, int si, uint8_t* out, uint32_t maxlen, uint32_t pad_total, int el_erlaubt) {
    struct qsp* sp = &c->sp[si];
    uint32_t hdr_max = si == 2 ? 1 + (uint32_t)c->dcid_len + 4 : 1 + 4 + 1 + (uint32_t)c->dcid_len + 1 + 8 + (si == 0 ? 1 : 0) + 2 + 4;
    if (maxlen < hdr_max + 16 + 24) return 0;
    uint32_t budget = maxlen - hdr_max - 16;
    uint8_t* pl = (uint8_t*)kmalloc(1400); if (!pl) return 0;
    uint32_t p = 0;
    int ri = sent_platz(sp); if (ri < 0) el_erlaubt = 0;
    struct qsent* rec = 0; struct qsent tmp; memset(&tmp, 0, sizeof tmp);
    rec = &tmp;
    int el = 0;
    /* ACK */
    if (sp->ack_pend && sp->nar) { int k = ack_schreiben(sp, pl + p, budget - p); if (k > 0) { p += (uint32_t)k; sp->ack_pend = 0; } }
    /* CRYPTO */
    if (el_erlaubt && si < 2 && sp->cs) {
        for (int pass = 0; pass < 2; pass++) {
            uint64_t off, len;
            if (pass == 0 && sp->cs_rt_e > sp->cs_rt_s) { off = sp->cs_rt_s; len = sp->cs_rt_e - sp->cs_rt_s; }
            else if (pass == 1 && sp->cs_sent < sp->cs_n) { off = sp->cs_sent; len = sp->cs_n - sp->cs_sent; }
            else continue;
            if (budget - p < 24) break;
            uint32_t room = budget - p - 1 - (uint32_t)vi_laenge(off) - 2; if (len > room) len = room;
            if (!len) continue;
            uint8_t* o = pl + p; *o++ = 6; o = vi_schreiben(o, off);
            *o++ = (uint8_t)(0x40 | (len >> 8)); *o++ = (uint8_t)len;
            memcpy(o, sp->cs + off, len); o += len; p = (uint32_t)(o - pl);
            fr_add(rec, 1, off, 0, (uint32_t)len, 0); el = 1;
            if (pass == 0) { sp->cs_rt_s += len; if (sp->cs_rt_s >= sp->cs_rt_e) sp->cs_rt_s = sp->cs_rt_e = 0; } else sp->cs_sent += (uint32_t)len;
        }
    }
    if (si == 2 && c->tx[2].ok) {
        if (c->pr_pend && budget - p >= 9) { pl[p++] = 0x1b; memcpy(pl + p, c->pr_data, 8); p += 8; c->pr_pend = 0; el = 1; }
        if (el_erlaubt) {
            if (c->need_max_data && budget - p >= 9) {
                uint64_t lim = c->recv_consumed + VERB_FENSTER; if (lim > c->recv_adv) c->recv_adv = lim;
                pl[p++] = 0x10; p = (uint32_t)(vi_schreiben(pl + p, c->recv_adv) - pl); c->need_max_data = 0; fr_add(rec, 3, 0, 0, 0, 0); el = 1;
            }
            for (int i = 0; i < QS_MAX; i++) {
                struct qstream* s = &c->st[i]; if (!s->belegt) continue;
                if (s->need_msd && budget - p >= 20 && s->art != 1) {
                    uint64_t lim = s->rr.rd + s->rfenster; if (lim > s->radv) s->radv = lim;
                    uint8_t* o = pl + p; *o++ = 0x11; o = vi_schreiben(o, s->id); o = vi_schreiben(o, s->radv); p = (uint32_t)(o - pl);
                    s->need_msd = 0; fr_add(rec, 4, s->id, 0, 0, 0); el = 1;
                }
                if (s->need_stop && budget - p >= 20) {
                    uint8_t* o = pl + p; *o++ = 0x05; o = vi_schreiben(o, s->id); o = vi_schreiben(o, s->stop_code); p = (uint32_t)(o - pl);
                    s->need_stop = 0; fr_add(rec, 5, s->id, 0, 0, 0); el = 1;
                }
                if (s->need_reset && budget - p >= 30) {
                    uint8_t* o = pl + p; *o++ = 0x04; o = vi_schreiben(o, s->id); o = vi_schreiben(o, s->stop_code); o = vi_schreiben(o, s->ssent); p = (uint32_t)(o - pl);
                    s->need_reset = 0; fr_add(rec, 6, s->id, 0, 0, 0); el = 1;
                }
            }
            for (int i = 0; i < QS_MAX; i++) {
                struct qstream* s = &c->st[i];
                if (s->belegt && s->zu_loeschen && !s->need_stop && !s->need_reset) { s->belegt = 0; strom_speicher_frei(s); }
            }
            /* DATAGRAM (unzuverlaessig, keine Neuuebertragung) */
            while (c->dgsk != c->dgss) {
                uint32_t k = c->dgss % DG_N; uint32_t l = c->dgsl[k];
                if (budget - p < l + 4) break;
                pl[p++] = 0x31; p = (uint32_t)(vi_schreiben(pl + p, l) - pl); memcpy(pl + p, c->dgs[k], l); p += l; c->dgss++; el = 1;
            }
            /* STREAM-Daten */
            for (int k = 0; k < QS_MAX; k++) {
                struct qstream* s = &c->st[(c->rr_pos + k) % QS_MAX];
                if (!s->belegt || !s->sb || s->reset) continue;
                for (int pass = 0; pass < 2; pass++) {
                    if (rec->nfr >= 6 || budget - p < 30) break;
                    uint64_t off, len; int fin = 0;
                    if (pass == 0) { if (s->rt_e <= s->rt_s) continue; off = s->rt_s; len = s->rt_e - s->rt_s; }
                    else {
                        off = s->ssent; len = s->swr - s->ssent;
                        uint64_t cr = s->peer_max > off ? s->peer_max - off : 0; if (len > cr) len = cr;
                        uint64_t cc = c->p_max_data > c->sent_data ? c->p_max_data - c->sent_data : 0; if (len > cc) len = cc;
                    }
                    uint32_t room = budget - p - 1 - (uint32_t)vi_laenge(s->id) - (uint32_t)vi_laenge(off) - 2;
                    if (len > room) len = room;
                    if (pass == 1 && len == 0 && !(s->sfin_wr && !s->sfin_sent && s->ssent == s->swr)) continue;
                    if (pass == 0 && len == 0) continue;
                    if (s->sfin_wr && off + len == s->swr && (pass == 1 || s->sfin_sent)) fin = 1;
                    uint8_t* o = pl + p; *o++ = (uint8_t)(0x0e | (fin ? 1 : 0));
                    o = vi_schreiben(o, s->id); o = vi_schreiben(o, off);
                    *o++ = (uint8_t)(0x40 | (len >> 8)); *o++ = (uint8_t)len;
                    if (len) ring_lesen(s->sb, SEND_PUFFER, off, o, (uint32_t)len);
                    o += len; p = (uint32_t)(o - pl);
                    fr_add(rec, 2, s->id, off, (uint32_t)len, fin); el = 1;
                    if (fin) s->sfin_sent = 1;
                    if (pass == 0) { s->rt_s += len; if (s->rt_s >= s->rt_e) s->rt_s = s->rt_e = 0; }
                    else { s->ssent += len; c->sent_data += len; }
                }
            }
            c->rr_pos = (c->rr_pos + 1) % QS_MAX;
        }
    }
    if (el_erlaubt && c->probe > 0 && !el && budget - p >= 1) { pl[p++] = 1; el = 1; }
    if (p == 0) { kfree(pl); return 0; }
    /* Auffuellen (Initial-Datagramme) */
    uint32_t tot_ohne_pad;
    {
        uint32_t hl = si == 2 ? 1 + (uint32_t)c->dcid_len + 4 : 1 + 4 + 1 + (uint32_t)c->dcid_len + 1 + 8 + (si == 0 ? 1 : 0) + 2 + 4;
        tot_ohne_pad = hl + p + 16;
        if (pad_total > tot_ohne_pad) { uint32_t extra = pad_total - tot_ohne_pad; if (p + extra > budget) extra = budget - p; memset(pl + p, 0, extra); p += extra; }
    }
    /* Kopf */
    uint64_t pn = sp->next_pn++;
    uint8_t* o = out; uint32_t pn_off;
    if (si == 2) { *o++ = 0x43; memcpy(o, c->dcid, (size_t)c->dcid_len); o += c->dcid_len; }
    else {
        *o++ = (uint8_t)(0xc3 | (si == 1 ? 0x20 : 0));
        *o++ = 0; *o++ = 0; *o++ = 0; *o++ = 1;
        *o++ = (uint8_t)c->dcid_len; memcpy(o, c->dcid, (size_t)c->dcid_len); o += c->dcid_len;
        *o++ = 8; memcpy(o, c->scid, 8); o += 8;
        if (si == 0) *o++ = 0;   /* Token */
        uint32_t l = 4 + p + 16; *o++ = (uint8_t)(0x40 | (l >> 8)); *o++ = (uint8_t)l;
    }
    pn_off = (uint32_t)(o - out);
    o[0] = (uint8_t)(pn >> 24); o[1] = (uint8_t)(pn >> 16); o[2] = (uint8_t)(pn >> 8); o[3] = (uint8_t)pn; o += 4;
    uint32_t hl = (uint32_t)(o - out);
    if (qk_versiegeln(&c->tx[si], pn, out, hl, pl, p, out + hl) != 0) { kfree(pl); return 0; }
    uint32_t total = hl + p + 16;
    /* Kopfschutz */
    uint8_t mask[5]; qk_hp_maske(&c->tx[si], out + pn_off + 4, mask);
    out[0] ^= mask[0] & (si == 2 ? 0x1f : 0x0f);
    for (int i = 0; i < 4; i++) out[pn_off + i] ^= mask[1 + i];
    kfree(pl);
    if (el) {
        struct qsent* r = &sp->sent[ri];
        *r = tmp; r->used = 1; r->eliciting = 1; r->infl = 1; r->pn = pn; r->zeit = jetzt(); r->size = (uint16_t)total;
        c->inflight += total; sp->t_last_el = r->zeit; sp->offen_el++;
        if (c->probe > 0) c->probe--;
    }
    return total;
}

static int hat_arbeit(struct qc* c, int si) {
    struct qsp* sp = &c->sp[si];
    if (sp->ack_pend) return 1;
    if (si < 2) return sp->cs && (sp->cs_sent < sp->cs_n || sp->cs_rt_e > sp->cs_rt_s);
    if (c->need_max_data || c->pr_pend || c->dgsk != c->dgss) return 1;
    for (int i = 0; i < QS_MAX; i++) {
        struct qstream* s = &c->st[i]; if (!s->belegt) continue;
        if (s->need_msd || s->need_stop || s->need_reset) return 1;
        if (s->sb && !s->reset) {
            if (s->rt_e > s->rt_s) return 1;
            if (s->swr > s->ssent) return 1;
            if (s->sfin_wr && !s->sfin_sent) return 1;
        }
    }
    return 0;
}

static void senden_pass(struct qc* c) {
    uint8_t dg[1300], hs[1300];
    for (int runde = 0; runde < 12 && !c->tot; runde++) {
        int getan = 0;
        int dark = c->probe > 0 || c->inflight + MSS <= c->cwnd;
        /* Initial + Handshake */
        if ((!c->sp[0].verworfen && c->tx[0].ok && hat_arbeit(c, 0)) || (!c->sp[1].verworfen && c->tx[1].ok && hat_arbeit(c, 1))) {
            uint32_t hl = 0, il = 0;
            if (!c->sp[1].verworfen && c->tx[1].ok && hat_arbeit(c, 1)) hl = paket_bauen(c, 1, hs, PKT_MAX, 0, dark || c->sp[1].offen_el == 0);
            if (!c->sp[0].verworfen && c->tx[0].ok && hat_arbeit(c, 0)) il = paket_bauen(c, 0, dg, PKT_MAX - hl, PKT_MAX - hl, dark || c->sp[0].offen_el == 0);
            if (il + hl) {
                if (hl) memcpy(dg + il, hs, hl);
                quic_senden_dg(c, dg, il + hl); getan = 1;
                if (hl && !c->sp[0].verworfen && c->sp[1].next_pn > 0 && c->sp[1].cs_sent >= c->sp[1].cs_n && c->tls && c->tls->fertig) space_verwerfen(c, 0);   /* Initial-Schluessel nach dem ersten Handshake-Paket verwerfen */
            }
        }
        /* 1-RTT */
        if (c->tx[2].ok && hat_arbeit(c, 2)) {
            uint32_t n = paket_bauen(c, 2, dg, PKT_MAX, 0, dark);
            if (n) { quic_senden_dg(c, dg, n); getan = 1; }
        }
        if (!getan) break;
    }
}

/* ───────── Zeitgeber ───────── */
static void zeitgeber(struct qc* c) {
    uint64_t jz = jetzt();
    for (int si = 0; si < 3; si++) {
        struct qsp* sp = &c->sp[si];
        if (sp->verworfen || !c->tx[si].ok || sp->offen_el <= 0) continue;
        uint32_t d = pto_dauer(c) << (c->pto_count > 6 ? 6 : c->pto_count);
        if (jz < sp->t_last_el + d) continue;
        /* PTO: die aeltesten ausstehenden Pakete neu einplanen und Sonden senden */
        c->pto_count++;
        if (c->pto_count > 7) { fehler_setzen(c, 100); return; }
        for (int k = 0; k < 2; k++) {
            struct qsent* aelt = 0;
            for (int i = 0; i < sp->sent_cap; i++) if (sp->sent[i].used && sp->sent[i].eliciting && (!aelt || sp->sent[i].pn < aelt->pn)) aelt = &sp->sent[i];
            if (aelt) sent_frei(c, sp, aelt, 1);
        }
        c->probe = 2;
        sp->t_last_el = jz;
    }
}

/* ───────── Pumpen ───────── */
void quic_pumpen(int q) {
    struct qc* c = &g_c[q];
    if (!c->belegt || c->tot) return;
    uint8_t* d = (uint8_t*)kmalloc(RXQ_GR);
    if (d) {
        while (c->rxs != c->rxk && !c->tot) {
            uint32_t i = c->rxs % RXQ_N; uint32_t n = c->rxl[i];
            memcpy(d, c->rxq[i], n); c->rxs++;
            datagramm_verarbeiten(c, d, n);
        }
        kfree(d);
    }
    if (c->tot) return;
    /* Lesefortschritt der Strome in Fenster-Aktualisierungen umsetzen */
    if (c->tx[2].ok) {
        if (c->recv_consumed + VERB_FENSTER > c->recv_adv + VERB_FENSTER / 4) c->need_max_data = 1;
        for (int i = 0; i < QS_MAX; i++) { struct qstream* s = &c->st[i]; if (s->belegt && s->art != 1 && s->rr.rd + s->rfenster > s->radv + s->rfenster / 4 && !s->fin_gelesen) s->need_msd = 1; }
    }
    zeitgeber(c);
    senden_pass(c);
}

/* Handler fuer alle QUIC-Datagramme (ein lokaler Port fuer alle Verbindungen, Zuordnung ueber die Verbindungsnummer) */
static void udp_rx(const uint8_t quell_ip[4], uint16_t quell_port, const uint8_t* d, uint16_t n) {
    (void)quell_ip; (void)quell_port;
    if (n < 9 || n > RXQ_GR) return;
    const uint8_t* dc;
    if (d[0] & 0x80) { if (n < 6 + 8 || d[5] != 8) return; dc = d + 6; } else dc = d + 1;
    for (int i = 0; i < QUIC_V_MAX; i++) {
        struct qc* c = &g_c[i];
        if (!c->belegt || !c->rxq || memcmp(c->scid, dc, 8) != 0) continue;
        if (c->rxk - c->rxs >= RXQ_N) return;   /* voll: verwerfen, der Server uebertraegt */
        uint32_t k = c->rxk % RXQ_N; memcpy(c->rxq[k], d, n); c->rxl[k] = n; c->rxk++;
        return;
    }
}

/* ───────── Verbindung ───────── */
static void verb_speicher_frei(struct qc* c) {
    for (int i = 0; i < QS_MAX; i++) { strom_speicher_frei(&c->st[i]); c->st[i].belegt = 0; }
    for (int i = 0; i < 3; i++) {
        struct qsp* sp = &c->sp[i];
        if (sp->cs) kfree(sp->cs); if (sp->crx_buf) kfree(sp->crx_buf); if (sp->sent) kfree(sp->sent);
        sp->cs = 0; sp->crx_buf = 0; sp->sent = 0;
        qk_freigeben(&c->rx[i]); qk_freigeben(&c->tx[i]);
    }
    if (c->tls) { qtls_freigeben(c->tls); kfree(c->tls); c->tls = 0; }
    if (c->rxq) kfree(c->rxq); if (c->rxl) kfree(c->rxl);
    c->rxq = 0; c->rxl = 0;
}
static void verb_schliessen_i(struct qc* c) {
    if (!c->belegt) return;
    sp_nehmen_i(c);                    /* niemand darf mehr mitten im Pumpen sein */
    if (!c->belegt) { __sync_lock_release(&c->sperre); return; }
    if (!c->tot && c->tx[2].ok && c->dcid_len > 0) {   /* CONNECTION_CLOSE (Code 0), best effort */
        struct qsp* sp = &c->sp[2];
        uint8_t dg[96]; uint8_t* o = dg; *o++ = 0x43; memcpy(o, c->dcid, (size_t)c->dcid_len); o += c->dcid_len;
        uint32_t pn_off = (uint32_t)(o - dg); uint64_t pn = sp->next_pn++;
        o[0] = (uint8_t)(pn >> 24); o[1] = (uint8_t)(pn >> 16); o[2] = (uint8_t)(pn >> 8); o[3] = (uint8_t)pn; o += 4;
        uint32_t hl = (uint32_t)(o - dg);
        uint8_t kl[4] = { 0x1c, 0, 0, 0 };
        if (qk_versiegeln(&c->tx[2], pn, dg, hl, kl, 4, dg + hl) == 0) {
            uint8_t mask[5]; qk_hp_maske(&c->tx[2], dg + pn_off + 4, mask);
            dg[0] ^= mask[0] & 0x1f; for (int i = 0; i < 4; i++) dg[pn_off + i] ^= mask[1 + i];
            quic_senden_dg(c, dg, hl + 4 + 16);
        }
    }
    c->tot = 1;
    c->belegt = 0;
    verb_speicher_frei(c);
    __sync_lock_release(&c->sperre);
}
void quic_schliessen(int q) { if (q >= 0 && q < QUIC_V_MAX) verb_schliessen_i(&g_c[q]); }
void quic_alle_schliessen(void) { for (int i = 0; i < QUIC_V_MAX; i++) if (g_c[i].belegt) verb_schliessen_i(&g_c[i]); }

int quic_verbinden(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* host, uint32_t timeout_ticks) {
    g_fehler = 0;
    int vi = -1;
    for (int i = 0; i < QUIC_V_MAX; i++) if (!g_c[i].belegt) { vi = i; break; }
    if (vi < 0) { g_fehler = 102; return -1; }
    if (!g_lport) {
        uint8_t r[2]; qk_zufall(r, 2);
        g_lport = (uint16_t)(42000 + (((uint16_t)r[0] << 8 | r[1]) % 20000));
        if (!udp_port_registrieren(g_lport, udp_rx)) { g_lport = 0; g_fehler = 102; return -1; }
    }
    struct qc* c = &g_c[vi];
    memset(c, 0, sizeof *c);
    c->dev = dev; memcpy(c->ip, ip, 4); c->port = port;
    qk_zufall(c->scid, 8); qk_zufall(c->odcid, 8);
    memcpy(c->dcid, c->odcid, 8); c->dcid_len = 8;
    c->cwnd = 10 * MSS; c->ssthresh = 0xffffffffu; c->srtt = 25; c->rttvar = 12;
    c->p_max_data = 0; c->p_max_sd_bidi = 0; c->p_max_sd_uni = 0; c->p_max_bidi = 0; c->p_max_uni = 0;
    c->recv_adv = VERB_FENSTER;
    c->rxq = (uint8_t(*)[RXQ_GR])kmalloc((size_t)RXQ_N * RXQ_GR); c->rxl = (uint16_t*)kmalloc(RXQ_N * sizeof(uint16_t));
    c->tls = (struct qtls*)kmalloc(sizeof(struct qtls));
    for (int i = 0; i < 3; i++) {
        struct qsp* sp = &c->sp[i];
        sp->sent_cap = i == 2 ? SENT_MAX : SENT_KLEIN; sp->largest_acked = -1;
        sp->sent = (struct qsent*)kmalloc((size_t)sp->sent_cap * sizeof(struct qsent));
        if (sp->sent) memset(sp->sent, 0, (size_t)sp->sent_cap * sizeof(struct qsent));
        if (i < 2) { sp->cs = (uint8_t*)kmalloc(65536); sp->crx_buf = (uint8_t*)kmalloc(i == 0 ? 8192 : 32768); if (sp->crx_buf) qr_init(&sp->crx, sp->crx_buf, i == 0 ? 8192 : 32768); }
    }
    if (!c->rxq || !c->rxl || !c->tls || !c->sp[0].sent || !c->sp[1].sent || !c->sp[2].sent || !c->sp[0].cs || !c->sp[1].cs || !c->sp[0].crx_buf || !c->sp[1].crx_buf) {
        verb_speicher_frei(c); memset(c, 0, sizeof *c); g_fehler = QTLS_FEHLER_SPEICHER; return -1;
    }
    uint8_t tp[160]; uint32_t tpl = tp_bauen(c, tp);
    int chl = qtls_start(c->tls, host, tp, tpl, c->sp[0].cs, 4096);
    if (chl < 0) { g_fehler = c->tls->fehler ? c->tls->fehler : 102; verb_speicher_frei(c); memset(c, 0, sizeof *c); return -1; }
    c->sp[0].cs_n = (uint32_t)chl;
    qk_initial(&c->tx[0], &c->rx[0], c->odcid, 8);   /* Client schreibt mit "client in", liest mit "server in" */
    c->zuletzt = c->letzter_empfang = jetzt();
    c->belegt = 1;
    uint64_t start = jetzt();
    int ok = 0;
    for (;;) {
        sp_nehmen_i(c);
        quic_pumpen(vi);
        quic_sperre_frei(vi);
        if (c->tot) break;
        if (c->verbunden && c->tx[2].ok) { ok = 1; break; }
        if (jetzt() - start >= timeout_ticks) { c->fehler = 100; break; }
        netdev_poll_alle(); timer_lebenszeichen();
    }
    if (!ok) {
        g_fehler = c->fehler ? c->fehler : 102;
        c->tot = 1; c->belegt = 0; verb_speicher_frei(c); memset(c, 0, sizeof *c);
        return -1;
    }
    /* nach dem Handshake: Zustaende, die nur dafuer noetig waren, freigeben */
    if (c->tls) { qtls_freigeben(c->tls); }
    c->verbunden = 1;
    c->zuletzt = jetzt();
    return vi;
}

/* ───────── Stromschnittstelle ───────── */
int quic_strom_oeffnen(int q, int uni) {
    struct qc* c = &g_c[q];
    if (!c->belegt || c->tot || !c->verbunden) return -1;
    uint64_t idx = uni ? c->n_uni : c->n_bidi;
    if (idx >= (uni ? c->p_max_uni : c->p_max_bidi)) return -1;
    uint64_t id = idx * 4 + (uni ? 2 : 0);
    struct qstream* s = strom_neu(c, id, uni ? 1 : 0);
    if (!s) return -1;
    if (uni) c->n_uni++; else c->n_bidi++;
    c->zuletzt = jetzt();
    return (int)(s - c->st);
}
uint64_t quic_strom_id(int q, int s) { return g_c[q].st[s].id; }
static uint32_t basis_berechnen(struct qc* c, struct qstream* s) {
    uint64_t b = s->ssent;
    if (s->rt_e > s->rt_s && s->rt_s < b) b = s->rt_s;
    struct qsp* sp = &c->sp[2];
    for (int i = 0; i < sp->sent_cap; i++) {
        struct qsent* r = &sp->sent[i]; if (!r->used) continue;
        for (int k = 0; k < r->nfr; k++) if (r->fr[k].t == 2 && r->fr[k].a == s->id && r->fr[k].len && r->fr[k].b < b) b = r->fr[k].b;
    }
    if (b > s->sbase) s->sbase = b;
    return 0;
}
int quic_sende_frei(int q, int si) {
    struct qc* c = &g_c[q]; struct qstream* s = &c->st[si];
    if (!s->belegt || !s->sb) return 0;
    basis_berechnen(c, s);
    return (int)(SEND_PUFFER - (s->swr - s->sbase));
}
int quic_senden(int q, int si, const void* d, uint32_t n, int ende) {
    struct qc* c = &g_c[q]; struct qstream* s = &c->st[si];
    if (!s->belegt || !s->sb || c->tot || s->sfin_wr) return -1;
    int frei = quic_sende_frei(q, si);
    uint32_t k = (uint32_t)frei < n ? (uint32_t)frei : n;
    if (k) { ring_schreiben(s->sb, SEND_PUFFER, s->swr, (const uint8_t*)d, k); s->swr += k; }
    if (ende && k == n) s->sfin_wr = 1;
    c->zuletzt = jetzt();
    return (int)k;
}
int quic_strom_max(void) { return QS_MAX; }
int quic_strom_art(int q, int si) { struct qstream* s = &g_c[q].st[si]; return s->belegt && !s->zu_loeschen ? s->art : -1; }
int quic_senden_fertig(int q, int si) {
    struct qc* c = &g_c[q]; struct qstream* s = &c->st[si];
    if (!s->belegt || !s->sb) return 1;
    if (!s->sfin_wr || !s->sfin_sent || s->ssent != s->swr || s->rt_e > s->rt_s) return 0;
    struct qsp* sp = &c->sp[2];
    for (int i = 0; i < sp->sent_cap; i++) { struct qsent* r = &sp->sent[i]; if (!r->used) continue; for (int k = 0; k < r->nfr; k++) if (r->fr[k].t == 2 && r->fr[k].a == s->id) return 0; }
    return 1;
}
int quic_lesen(int q, int si, void* puf, uint32_t max, int* ende) {
    struct qc* c = &g_c[q]; struct qstream* s = &c->st[si];
    *ende = 0;
    if (!s->belegt || !s->rbuf) return -1;
    if (s->reset) return -1;
    uint32_t k = qr_les(&s->rr, (uint8_t*)puf, max);
    if (k) { c->recv_consumed += k; }
    if (s->rr.fin_off >= 0 && s->rr.rd == (uint64_t)s->rr.fin_off) { *ende = 1; s->fin_gelesen = 1; }
    if (!k && c->tot && !*ende) return -1;
    return (int)k;
}
void quic_strom_abbrechen(int q, int si, uint32_t code) {
    struct qc* c = &g_c[q]; struct qstream* s = &c->st[si];
    if (!s->belegt) return;
    s->stop_code = code;
    if ((s->art == 0 || s->art == 3) && !s->fin_gelesen) s->need_stop = 1;
    if (s->sb && !(s->sfin_wr && s->ssent == s->swr)) s->need_reset = 1;
}
void quic_strom_freigeben(int q, int si) {
    struct qc* c = &g_c[q]; struct qstream* s = &c->st[si];
    if (!s->belegt) return;
    if (s->need_stop || s->need_reset) { s->zu_loeschen = 1; return; }   /* erst nach dem Senden von STOP_SENDING/RESET_STREAM freigeben */
    s->belegt = 0;
    strom_speicher_frei(s);
}

/* ───────── Datagramme (RFC 9221), fuer WebTransport ───────── */
int quic_dg_max(int q) {   /* groesste Nutzlast, die gesendet werden kann; 0 = Server unterstuetzt keine Datagramme */
    struct qc* c = &g_c[q]; if (!c->belegt || !c->p_max_dg) return 0;
    uint32_t m = c->p_max_dg - 3; return (int)(m > 1100 ? 1100 : m);
}
int quic_dg_senden(int q, const void* d, uint32_t n) {   /* Sperre gehalten; 1 = eingereiht, 0 = Warteschlange voll, -1 = zu gross/nicht moeglich */
    struct qc* c = &g_c[q]; if (!c->belegt || c->tot || (int)n > quic_dg_max(q)) return -1;
    if (c->dgsk - c->dgss >= DG_N) return 0;
    uint32_t k = c->dgsk % DG_N; memcpy(c->dgs[k], d, n); c->dgsl[k] = (uint16_t)n; c->dgsk++; c->zuletzt = jetzt();
    return 1;
}
int quic_dg_empfangen(int q, void* puf, uint32_t max) {   /* Laenge, -1 = nichts da */
    struct qc* c = &g_c[q]; if (!c->belegt || c->dgrk == c->dgrs) return -1;
    uint32_t k = c->dgrs % DG_N; uint32_t l = c->dgrl[k]; if (l > max) l = max;
    memcpy(puf, c->dgr[k], l); c->dgrs++; return (int)l;
}
