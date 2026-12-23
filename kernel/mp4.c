/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - MP4-Leser. Siehe mp4.h. */
#ifdef H264_HOST
#include <stdlib.h>
#include <string.h>
#define M_ALLOC(n) calloc(1, (n))
#define M_FREE(p)  free(p)
#else
#include "heap.h"
#include "string.h"
static void* m_calloc(unsigned long n) { void* p = kmalloc(n); if (p) memset(p, 0, n); return p; }
#define M_ALLOC(n) m_calloc(n)
#define M_FREE(p)  kfree(p)
#endif
#include "mp4.h"

static const char* const fehler_text[] = {
    "", "Datei nicht lesbar", "Kein MP4-Container (moov fehlt)", "Beschaedigte Tabellen im MP4",
    "Zu wenig Arbeitsspeicher", "Fragmentiertes MP4 ohne Bilddaten (moof)", "Keine Videospur (H.264) gefunden",
    "Beschaedigtes WebM/Matroska", "Keine unterstuetzte Videospur im WebM (VP9, AV1 oder H.264 noetig)",
};
const char* mp4_fehlertext(int rc) { return (rc > 0 && rc < 9) ? fehler_text[rc] : ""; }

#define SL(s, i) ((s)->fest ? (i) % (s)->kap : (i))
static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint32_t be16(const uint8_t* p) { return ((uint32_t)p[0] << 8) | p[1]; }
static uint64_t be64(const uint8_t* p) { return ((uint64_t)be32(p) << 32) | be32(p + 4); }

/* naechstes Kind-Box in [p, e): liefert Typ, Inhalt und Groesse; 0 = Ende */
static int box_next(const uint8_t** p, const uint8_t* e, uint32_t* type, const uint8_t** body, uint32_t* blen) {
    const uint8_t* q = *p;
    if (e - q < 8) return 0;
    uint64_t sz = be32(q); *type = be32(q + 4);
    uint32_t hdr = 8;
    if (sz == 1) { if (e - q < 16) return 0; sz = be64(q + 8); hdr = 16; }
    else if (sz == 0) sz = (uint64_t)(e - q);
    if (sz < hdr || sz > (uint64_t)(e - q)) return 0;
    *body = q + hdr; *blen = (uint32_t)(sz - hdr);
    *p = q + sz;
    return 1;
}
#define T(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

static void spur_frei(struct mp4_spur* s) {
    M_FREE(s->konfig); M_FREE(s->groesse); M_FREE(s->pos); M_FREE(s->dts); M_FREE(s->cto); M_FREE(s->sync);
    memset(s, 0, sizeof *s);
}
void mp4_schliessen(struct mp4* m) { if (m->webm) webm_schliessen(m); spur_frei(&m->video); spur_frei(&m->audio); }

/* Beschreibung eines Tracks beim Parsen */
struct trk {
    int typ; uint32_t zeitbasis; uint64_t dauer; uint32_t id, def_dur, def_size, def_flags;
    uint32_t format; int w, h, kanaele, rate, objtyp;
    uint8_t* konfig; int konfig_len;
    const uint8_t *stts, *ctts, *stsc, *stsz, *stco, *stss; uint32_t stts_l, ctts_l, stsc_l, stsz_l, stco_l, stss_l; int co64, ctts_ver;
};

static int esds_lesen(const uint8_t* b, uint32_t n, struct trk* t) {
    if (n < 4) return 0;
    const uint8_t* p = b + 4; const uint8_t* e = b + n;
    while (p < e) {   /* Descriptor-Schleife (verschachtelt, flach abgesucht) */
        int tag = *p++;
        uint32_t len = 0; int k = 0;
        while (p < e && k < 4) { uint8_t c = *p++; len = (len << 7) | (c & 0x7F); k++; if (!(c & 0x80)) break; }
        if (tag == 0x03) { p += 3; if (p > e) return 0; continue; }
        if (tag == 0x04) { if (p + 13 > e) return 0; t->objtyp = p[0]; p += 13; continue; }
        if (tag == 0x05) {
            if (len == 0 || p + len > e) return 0;
            t->konfig = (uint8_t*)M_ALLOC(len); if (!t->konfig) return 0;
            memcpy(t->konfig, p, len); t->konfig_len = (int)len;
            return 1;
        }
        p += len;
    }
    return 0;
}

static void trak_lesen(const uint8_t* b, uint32_t n, struct trk* t) {
    const uint8_t* p = b; uint32_t ty, bl; const uint8_t* bd;
    while (box_next(&p, b + n, &ty, &bd, &bl)) {
        if (ty == T('t', 'k', 'h', 'd') && bl >= 24) { t->id = bd[0] == 1 ? be32(bd + 20) : be32(bd + 12); continue; }
        if (ty != T('m', 'd', 'i', 'a')) continue;
        const uint8_t* p2 = bd; uint32_t ty2, bl2; const uint8_t* bd2;
        while (box_next(&p2, bd + bl, &ty2, &bd2, &bl2)) {
            if (ty2 == T('m', 'd', 'h', 'd') && bl2 >= 20) {
                if (bd2[0] == 1 && bl2 >= 32) { t->zeitbasis = be32(bd2 + 20); t->dauer = be64(bd2 + 24); }
                else { t->zeitbasis = be32(bd2 + 12); t->dauer = be32(bd2 + 16); }
            } else if (ty2 == T('h', 'd', 'l', 'r') && bl2 >= 12) {
                uint32_t h = be32(bd2 + 8);
                t->typ = (h == T('v', 'i', 'd', 'e')) ? 1 : (h == T('s', 'o', 'u', 'n')) ? 2 : 0;
            } else if (ty2 == T('m', 'i', 'n', 'f')) {
                const uint8_t* p3 = bd2; uint32_t ty3, bl3; const uint8_t* bd3;
                while (box_next(&p3, bd2 + bl2, &ty3, &bd3, &bl3)) {
                    if (ty3 != T('s', 't', 'b', 'l')) continue;
                    const uint8_t* p4 = bd3; uint32_t ty4, bl4; const uint8_t* bd4;
                    while (box_next(&p4, bd3 + bl3, &ty4, &bd4, &bl4)) {
                        if (ty4 == T('s', 't', 's', 'd') && bl4 >= 16) {
                            const uint8_t* e = bd4 + 8; uint32_t esz = be32(e);
                            if (esz < 16 || esz > bl4 - 8) continue;
                            t->format = be32(e + 4);
                            if (t->typ == 1 && esz >= 86) {
                                t->w = (int)be16(e + 32); t->h = (int)be16(e + 34);
                                const uint8_t* q = e + 86; uint32_t tq, bq; const uint8_t* bdq;
                                while (box_next(&q, e + esz, &tq, &bdq, &bq)) {
                                    if ((tq == T('a', 'v', 'c', 'C') || tq == T('a', 'v', '1', 'C')) && !t->konfig) {
                                        t->konfig = (uint8_t*)M_ALLOC(bq); if (t->konfig) { memcpy(t->konfig, bdq, bq); t->konfig_len = (int)bq; }
                                    }
                                }
                            } else if (t->typ == 2 && esz >= 36) {
                                t->kanaele = (int)be16(e + 24); t->rate = (int)be16(e + 32);
                                const uint8_t* q = e + 36; uint32_t tq, bq; const uint8_t* bdq;
                                while (box_next(&q, e + esz, &tq, &bdq, &bq)) if (tq == T('e', 's', 'd', 's')) esds_lesen(bdq, bq, t);
                            }
                        } else if (ty4 == T('s', 't', 't', 's')) { t->stts = bd4; t->stts_l = bl4; }
                        else if (ty4 == T('c', 't', 't', 's')) { t->ctts = bd4; t->ctts_l = bl4; t->ctts_ver = bd4[0]; }
                        else if (ty4 == T('s', 't', 's', 'c')) { t->stsc = bd4; t->stsc_l = bl4; }
                        else if (ty4 == T('s', 't', 's', 'z')) { t->stsz = bd4; t->stsz_l = bl4; }
                        else if (ty4 == T('s', 't', 'c', 'o')) { t->stco = bd4; t->stco_l = bl4; t->co64 = 0; }
                        else if (ty4 == T('c', 'o', '6', '4')) { t->stco = bd4; t->stco_l = bl4; t->co64 = 1; }
                        else if (ty4 == T('s', 't', 's', 's')) { t->stss = bd4; t->stss_l = bl4; }
                    }
                }
            }
        }
    }
}

static int spur_bauen(struct trk* t, struct mp4_spur* s) {
    if (!t->stsz || !t->stco || !t->stsc || !t->stts || t->stsz_l < 12 || t->stco_l < 8 || t->stsc_l < 8 || t->stts_l < 8) return 3;
    uint32_t n = be32(t->stsz + 8), fix = be32(t->stsz + 4);
    if (fix == 0 && t->stsz_l < 12 + (uint64_t)n * 4) return 3;
    if (n == 0 || n > 4000000) return 3;
    s->n = n; s->typ = t->typ; s->zeitbasis = t->zeitbasis ? t->zeitbasis : 1000;
    s->groesse = (uint32_t*)M_ALLOC((size_t)n * 4); s->pos = (uint32_t*)M_ALLOC((size_t)n * 4);
    s->dts = (uint32_t*)M_ALLOC((size_t)n * 4); s->cto = (int32_t*)M_ALLOC((size_t)n * 4); s->sync = (uint8_t*)M_ALLOC(n);
    if (!s->groesse || !s->pos || !s->dts || !s->cto || !s->sync) return 4;
    for (uint32_t i = 0; i < n; i++) s->groesse[i] = fix ? fix : be32(t->stsz + 12 + (size_t)i * 4);
    /* Positionen: Chunks x stsc */
    uint32_t nch = be32(t->stco + 4), nsc = be32(t->stsc + 4);
    if (t->stco_l < 8 + (uint64_t)nch * (t->co64 ? 8 : 4) || t->stsc_l < 8 + (uint64_t)nsc * 12) return 3;
    uint32_t idx = 0;
    for (uint32_t c = 0; c < nch && idx < n; c++) {
        uint32_t spc = 0;
        for (uint32_t k = 0; k < nsc; k++) { if (be32(t->stsc + 8 + k * 12) <= c + 1) spc = be32(t->stsc + 8 + k * 12 + 4); else break; }
        uint64_t off = t->co64 ? be64(t->stco + 8 + (size_t)c * 8) : be32(t->stco + 8 + (size_t)c * 4);
        for (uint32_t j = 0; j < spc && idx < n; j++) {
            if (off > 0xFFFFFFFFull) return 3;
            s->pos[idx] = (uint32_t)off; off += s->groesse[idx]; idx++;
        }
    }
    if (idx < n) return 3;
    /* dts */
    uint32_t nst = be32(t->stts + 4), i = 0; uint64_t d = 0;
    if (t->stts_l < 8 + (uint64_t)nst * 8) return 3;
    for (uint32_t k = 0; k < nst && i < n; k++) {
        uint32_t cnt = be32(t->stts + 8 + k * 8), del = be32(t->stts + 12 + k * 8);
        for (uint32_t j = 0; j < cnt && i < n; j++) { s->dts[i++] = (uint32_t)d; d += del; }
    }
    while (i < n) s->dts[i++] = (uint32_t)d;
    if (t->ctts && t->ctts_l >= 8) {
        uint32_t nc = be32(t->ctts + 4); i = 0;
        if (t->ctts_l >= 8 + (uint64_t)nc * 8) for (uint32_t k = 0; k < nc && i < n; k++) {
            uint32_t cnt = be32(t->ctts + 8 + k * 8); int32_t off = (int32_t)be32(t->ctts + 12 + k * 8);
            for (uint32_t j = 0; j < cnt && i < n; j++) s->cto[i++] = off;
        }
    }
    if (t->stss && t->stss_l >= 8) {
        uint32_t ns = be32(t->stss + 4);
        if (t->stss_l >= 8 + (uint64_t)ns * 4) for (uint32_t k = 0; k < ns; k++) { uint32_t v = be32(t->stss + 8 + k * 4); if (v >= 1 && v <= n) s->sync[v - 1] = 1; }
    } else for (i = 0; i < n; i++) s->sync[i] = 1;
    s->dauer_ms = (uint32_t)((d * 1000u) / s->zeitbasis);
    s->breite = t->w; s->hoehe = t->h; s->kanaele = t->kanaele; s->abtastrate = t->rate; s->objekttyp = t->objtyp;
    s->konfig = t->konfig; s->konfig_len = t->konfig_len; t->konfig = 0;
    s->vorhanden = 1; s->codec = s->typ == 1 ? (t->format == T('a', 'v', '0', '1') ? MP4_C_AV1 : MP4_C_H264) : MP4_C_AAC;
    return 0;
}


/* ---- Fragmentiertes MP4 ---- */
int mp4_spur_add(struct mp4_spur* s, uint32_t gr, uint32_t pos, uint32_t dts, int32_t cto, uint8_t sync) {
    if (s->fest && s->n - s->erste >= s->kap) return 4;     /* Live: Ringtabelle voll (der Player liest gleichzeitig) */
    if (!s->fest && s->n >= s->kap) {
        uint32_t nk = s->kap ? s->kap * 2 : 1024;
        if (nk > 4000000) return 4;
        uint32_t* g = (uint32_t*)M_ALLOC((size_t)nk * 4); uint32_t* p = (uint32_t*)M_ALLOC((size_t)nk * 4);
        uint32_t* d = (uint32_t*)M_ALLOC((size_t)nk * 4); int32_t* c = (int32_t*)M_ALLOC((size_t)nk * 4); uint8_t* y = (uint8_t*)M_ALLOC(nk);
        if (!g || !p || !d || !c || !y) { M_FREE(g); M_FREE(p); M_FREE(d); M_FREE(c); M_FREE(y); return 4; }
        if (s->n) { memcpy(g, s->groesse, (size_t)s->n * 4); memcpy(p, s->pos, (size_t)s->n * 4); memcpy(d, s->dts, (size_t)s->n * 4); memcpy(c, s->cto, (size_t)s->n * 4); memcpy(y, s->sync, s->n); }
        M_FREE(s->groesse); M_FREE(s->pos); M_FREE(s->dts); M_FREE(s->cto); M_FREE(s->sync);
        s->groesse = g; s->pos = p; s->dts = d; s->cto = c; s->sync = y; s->kap = nk;
    }
    { uint32_t k = SL(s, s->n); s->groesse[k] = gr; s->pos[k] = pos; s->dts[k] = dts; s->cto[k] = cto; s->sync[k] = sync; }
    __sync_synchronize();
    s->n++;
    return 0;
}

static int frag_traf(struct mp4* m, const uint8_t* b, uint32_t n, uint64_t moof_pos) {
    const uint8_t* p = b; uint32_t ty, bl; const uint8_t* bd;
    uint32_t id = 0, dd = 0, ds = 0, df = 0, tf = 0; uint64_t base = moof_pos; int have_dd = 0, have_ds = 0, have_df = 0;
    int ti = -1; uint64_t cur = 0; int have_cur = 0;
    m->frag_pos_cur = 0;
    while (box_next(&p, b + n, &ty, &bd, &bl)) {
        if (ty == T('t', 'f', 'h', 'd') && bl >= 8) {
            tf = be32(bd) & 0xFFFFFF; id = be32(bd + 4);
            const uint8_t* q = bd + 8; const uint8_t* e = bd + bl;
            if (tf & 1) { if (e - q < 8) return 3; base = be64(q); q += 8; }
            if (tf & 2) { if (e - q < 4) return 3; q += 4; }
            if (tf & 8)  { if (e - q < 4) return 3; dd = be32(q); q += 4; have_dd = 1; }
            if (tf & 0x10) { if (e - q < 4) return 3; ds = be32(q); q += 4; have_ds = 1; }
            if (tf & 0x20) { if (e - q < 4) return 3; df = be32(q); q += 4; have_df = 1; }
            ti = (m->trk_id[0] == id && m->video.vorhanden) ? 0 : (m->trk_id[1] == id && m->audio.vorhanden) ? 1 : -1;
            if (ti >= 0) {
                if (!have_dd) dd = m->def_dur[ti];
                if (!have_ds) ds = m->def_size[ti];
                if (!have_df) df = m->def_flags[ti];
            }
        } else if (ty == T('t', 'f', 'd', 't') && bl >= 8 && ti >= 0) {
            cur = bd[0] == 1 ? (bl >= 12 ? be64(bd + 4) : 0) : be32(bd + 4); have_cur = 1;
            { const struct mp4_spur* sp0 = ti ? &m->audio : &m->video; uint32_t ts0 = m->tsz[ti] ? m->tsz[ti] : sp0->zeitbasis;
              if (ts0 && ts0 != sp0->zeitbasis) cur = cur * sp0->zeitbasis / ts0; }
        } else if (ty == T('t', 'r', 'u', 'n') && bl >= 8 && ti >= 0) {
            struct mp4_spur* s = ti ? &m->audio : &m->video;
            if (have_cur) { m->base_dts[ti] = cur; have_cur = 0; }
            uint32_t fl = be32(bd) & 0xFFFFFF, cnt = be32(bd + 4);
            const uint8_t* q = bd + 8; const uint8_t* e = bd + bl;
            int64_t doff = 0; uint32_t first = 0; int has_first = 0;
            if (fl & 1) { if (e - q < 4) return 3; doff = (int32_t)be32(q); q += 4; }
            if (fl & 4) { if (e - q < 4) return 3; first = be32(q); q += 4; has_first = 1; }
            uint64_t pos = (fl & 1) ? (uint64_t)((int64_t)base + doff) : (m->frag_pos_cur ? m->frag_pos_cur : base);
            uint32_t per = ((fl & 0x100) ? 4 : 0) + ((fl & 0x200) ? 4 : 0) + ((fl & 0x400) ? 4 : 0) + ((fl & 0x800) ? 4 : 0);
            if ((uint64_t)(e - q) < (uint64_t)cnt * per) return 3;
            for (uint32_t i = 0; i < cnt; i++) {
                uint32_t d = dd, sz = ds, f = df; int32_t co = 0;
                if (fl & 0x100) { d = be32(q); q += 4; }
                if (fl & 0x200) { sz = be32(q); q += 4; }
                if (fl & 0x400) { f = be32(q); q += 4; } else if (i == 0 && has_first) f = first;
                if (fl & 0x800) { co = (int32_t)be32(q); q += 4; }
                if (!m->live && pos > 0xFFFFFFFFull) return 3;     /* Live: Positionen laufen modulo 2^32 (Ringpuffer, siehe mse.c) */
                { uint32_t ts0 = m->tsz[ti] ? m->tsz[ti] : s->zeitbasis;
                  if (ts0 && ts0 != s->zeitbasis) { d = (uint32_t)((uint64_t)d * s->zeitbasis / ts0); co = (int32_t)((int64_t)co * (int64_t)s->zeitbasis / (int64_t)ts0); } }
                int r = mp4_spur_add(s, sz, (uint32_t)pos, (uint32_t)m->base_dts[ti], co, (f & 0x10000) ? 0 : 1);
                if (r) return r;
                pos += sz; m->base_dts[ti] += d;
            }
            m->frag_pos_cur = pos;
            s->dauer_ms = (uint32_t)((m->base_dts[ti] * 1000u) / s->zeitbasis);
        }
    }
    return 0;
}


/* ---- Epochen (Aufloesungswechsel) ---- */
int mp4_ep_neu(struct mp4_spur* s, uint32_t ab, int w, int h, const uint8_t* k, int kl) {
    if (kl <= 0 || kl > MP4_KONFIG_MAX) return 2;
    while (s->ep_erste + 1 < s->ep_zaehler && s->ep[(s->ep_erste + 1) % MP4_EP_MAX].ab <= s->erste) s->ep_erste++;   /* ueberholte Epochen vorn */
    if (s->ep_zaehler - s->ep_erste >= MP4_EP_MAX) return 2;      /* 16 verschiedene Aufloesungen im Puffer: mehr nicht */
    struct mp4_epoche* e = &s->ep[s->ep_zaehler % MP4_EP_MAX];
    e->ab = ab; e->id = s->ep_zaehler; e->breite = w; e->hoehe = h; e->konfig_len = kl; memcpy(e->konfig, k, (size_t)kl);
    __sync_synchronize();
    s->ep_zaehler++;
    return 0;
}
const struct mp4_epoche* mp4_epoche(const struct mp4_spur* s, uint32_t idx) {
    if (s->ep_zaehler == s->ep_erste) return 0;
    for (uint32_t i = s->ep_zaehler; i > s->ep_erste; i--) {
        const struct mp4_epoche* e = &s->ep[(i - 1) % MP4_EP_MAX];
        if (e->ab <= idx) return e;
    }
    return &s->ep[s->ep_erste % MP4_EP_MAX];
}

/* Neues Init-Segment (moov) mitten im Strom: Spur-ID, Zeitbasis, Standardwerte und - bei Video - die Konfiguration
 * (neue Aufloesung) uebernehmen. Gilt ab dem naechsten Sample. */
static int init_aktualisieren(struct mp4* m, const uint8_t* moov, uint32_t moov_len) {
    struct trk* tr = (struct trk*)M_ALLOC(sizeof(struct trk) * 8); int nt = 0, rc = 0;
    if (!tr) return 4;
    uint32_t trex[8][4]; int nex = 0;
    const uint8_t* p = moov; uint32_t ty, bl; const uint8_t* bd;
    while (box_next(&p, moov + moov_len, &ty, &bd, &bl)) {
        if (ty == T('m', 'v', 'e', 'x')) {
            const uint8_t* q = bd; uint32_t t3, b3; const uint8_t* d3;
            while (box_next(&q, bd + bl, &t3, &d3, &b3))
                if (t3 == T('t', 'r', 'e', 'x') && b3 >= 24 && nex < 8) { trex[nex][0] = be32(d3 + 4); trex[nex][1] = be32(d3 + 12); trex[nex][2] = be32(d3 + 16); trex[nex][3] = be32(d3 + 20); nex++; }
        }
        if (ty == T('t', 'r', 'a', 'k') && nt < 8) { trak_lesen(bd, bl, &tr[nt]); nt++; }
    }
    for (int i = 0; i < nt && !rc; i++) {
        int ti = -1;
        if (tr[i].typ == 1 && m->video.vorhanden && (tr[i].format == T('a', 'v', 'c', '1') || tr[i].format == T('a', 'v', 'c', '3'))) ti = 0;
        else if (tr[i].typ == 2 && m->audio.vorhanden && tr[i].format == T('m', 'p', '4', 'a')) ti = 1;
        if (ti < 0) continue;
        m->trk_id[ti] = tr[i].id; m->tsz[ti] = tr[i].zeitbasis ? tr[i].zeitbasis : 1000;
        for (int k = 0; k < nex; k++) if (trex[k][0] == tr[i].id) { m->def_dur[ti] = trex[k][1]; m->def_size[ti] = trex[k][2]; m->def_flags[ti] = trex[k][3]; }
        if (ti == 0 && tr[i].konfig && m->video.fest) {
            struct mp4_spur* s = &m->video;
            const struct mp4_epoche* c = s->ep_zaehler > s->ep_erste ? &s->ep[(s->ep_zaehler - 1) % MP4_EP_MAX] : 0;
            int gleich = c && c->breite == tr[i].w && c->hoehe == tr[i].h && c->konfig_len == tr[i].konfig_len && !memcmp(c->konfig, tr[i].konfig, (size_t)tr[i].konfig_len);
            if (!gleich) { rc = mp4_ep_neu(s, s->n, tr[i].w, tr[i].h, tr[i].konfig, tr[i].konfig_len); if (!rc) { s->breite = tr[i].w; s->hoehe = tr[i].h; } }
        }
    }
    for (int i = 0; i < nt; i++) M_FREE(tr[i].konfig);
    M_FREE(tr);
    return rc;
}

int mp4_weitere_fragmente(struct mp4* m, uint64_t groesse) {
    if (m->webm) return webm_weitere(m, groesse, 0xFFFFFFFFu);
    uint32_t vor = m->video.n + m->audio.n;
    uint64_t pos = m->frag_pos;
    while (pos + 8 <= groesse) {
        uint8_t h[16];
        if (m->lese(m->ctx, pos, h, 8)) return -1;
        uint64_t sz = be32(h); uint32_t ty = be32(h + 4); uint32_t hdr = 8;
        if (sz == 1) { if (pos + 16 > groesse || m->lese(m->ctx, pos + 8, h + 8, 8)) break; sz = be64(h + 8); hdr = 16; }
        else if (sz == 0) sz = groesse - pos;
        if (sz < hdr) return -3;
        if (pos + sz > groesse) break;          /* noch nicht vollstaendig da */
        if (ty == T('m', 'o', 'o', 'f')) {
            /* das Fragment zaehlt erst, wenn auch die folgende mdat-Box ganz da ist */
            if (pos + sz + 8 > groesse) break;
            { uint8_t h2[16]; if (m->lese(m->ctx, pos + sz, h2, 8)) return -1;
              uint64_t s2 = be32(h2); uint32_t t2b = be32(h2 + 4);
              if (s2 == 1) { if (pos + sz + 16 > groesse || m->lese(m->ctx, pos + sz + 8, h2 + 8, 8)) break; s2 = be64(h2 + 8); }
              else if (s2 == 0) s2 = groesse - (pos + sz);
              if (t2b == T('m', 'd', 'a', 't') && pos + sz + s2 > groesse) break; }
            if (sz > 32u * 1024 * 1024) return -4;
            uint8_t* buf = (uint8_t*)M_ALLOC((size_t)sz);
            if (!buf) return -4;
            if (m->lese(m->ctx, pos, buf, (uint32_t)sz)) { M_FREE(buf); return -1; }
            const uint8_t* p = buf + hdr; uint32_t t2, bl; const uint8_t* bd; int rc = 0;
            m->frag_pos_cur = 0;
            while (!rc && box_next(&p, buf + sz, &t2, &bd, &bl)) if (t2 == T('t', 'r', 'a', 'f')) rc = frag_traf(m, bd, bl, pos);
            M_FREE(buf);
            if (rc) return -rc;
        }
        else if (ty == T('m', 'o', 'o', 'v') && m->live && m->fragmentiert) {
            /* neues Init-Segment (andere Aufloesung/Darstellung): Konfiguration nachfuehren */
            if (sz > 4u * 1024 * 1024) return -4;
            uint8_t* buf = (uint8_t*)M_ALLOC((size_t)sz + 8);
            if (!buf) return -4;
            if (m->lese(m->ctx, pos, buf, (uint32_t)sz)) { M_FREE(buf); return -1; }
            int rc = init_aktualisieren(m, buf + hdr, (uint32_t)(sz - hdr));
            M_FREE(buf);
            if (rc) return -rc;
        }
        pos += sz;
        m->frag_pos = pos;
    }
    m->dauer_ms = m->video.vorhanden ? m->video.dauer_ms : m->audio.dauer_ms;
    return (int)((m->video.n + m->audio.n) - vor);
}

int mp4_spur_reservieren(struct mp4_spur* s, uint32_t cap) {
    s->groesse = (uint32_t*)M_ALLOC((size_t)cap * 4); s->pos = (uint32_t*)M_ALLOC((size_t)cap * 4);
    s->dts = (uint32_t*)M_ALLOC((size_t)cap * 4); s->cto = (int32_t*)M_ALLOC((size_t)cap * 4); s->sync = (uint8_t*)M_ALLOC(cap);
    if (!s->groesse || !s->pos || !s->dts || !s->cto || !s->sync) return 4;
    s->kap = cap; s->fest = 1;
    return 0;
}
static void spur_meta(struct trk* t, struct mp4_spur* s) {
    s->typ = t->typ; s->zeitbasis = t->zeitbasis ? t->zeitbasis : 1000;
    s->breite = t->w; s->hoehe = t->h; s->kanaele = t->kanaele; s->abtastrate = t->rate; s->objekttyp = t->objtyp;
    s->konfig = t->konfig; s->konfig_len = t->konfig_len; t->konfig = 0;
    s->vorhanden = 1; s->codec = s->typ == 1 ? (t->format == T('a', 'v', '0', '1') ? MP4_C_AV1 : MP4_C_H264) : MP4_C_AAC;
}
static int trk_ohne_samples(const struct trk* t) {
    return !t->stsz || t->stsz_l < 12 || be32(t->stsz + 8) == 0;
}

static int oeffnen_intern(struct mp4* m, mp4_lese_fn lese, void* ctx, uint64_t groesse, int live);
int mp4_oeffnen(struct mp4* m, mp4_lese_fn lese, void* ctx, uint64_t groesse) { return oeffnen_intern(m, lese, ctx, groesse, 0); }
int mp4_oeffnen_live(struct mp4* m, mp4_lese_fn lese, void* ctx, uint64_t groesse) { return oeffnen_intern(m, lese, ctx, groesse, 1); }
static int oeffnen_intern(struct mp4* m, mp4_lese_fn lese, void* ctx, uint64_t groesse, int live) {
    memset(m, 0, sizeof *m); m->lese = lese; m->ctx = ctx; m->live = live;
    { uint8_t k[4]; if (groesse >= 4 && !lese(ctx, 0, k, 4) && k[0] == 0x1A && k[1] == 0x45 && k[2] == 0xDF && k[3] == 0xA3) return webm_oeffnen(m, lese, ctx, groesse, live); }
    uint64_t pos = 0; uint8_t* moov = 0; uint32_t moov_len = 0; int rc = 2; uint64_t moov_ende = 0;
    while (pos + 8 <= groesse) {
        uint8_t h[16];
        if (lese(ctx, pos, h, 8)) return 1;
        uint64_t sz = be32(h); uint32_t ty = be32(h + 4); uint32_t hdr = 8;
        if (sz == 1) { if (lese(ctx, pos + 8, h + 8, 8)) return 1; sz = be64(h + 8); hdr = 16; }
        else if (sz == 0) sz = groesse - pos;
        if (sz < hdr || pos + sz > groesse) { if (ty == T('m', 'o', 'o', 'v')) return 3; break; }
        if (ty == T('m', 'o', 'o', 'v')) {
            if (sz - hdr > 64u * 1024 * 1024) return 4;
            moov_ende = pos + sz;
            moov_len = (uint32_t)(sz - hdr); moov = (uint8_t*)M_ALLOC(moov_len + 8);
            if (!moov) return 4;
            if (lese(ctx, pos + hdr, moov, moov_len)) { M_FREE(moov); return 1; }
            break;
        }
        pos += sz;
    }
    if (!moov) return 2;
    struct trk* tr = (struct trk*)M_ALLOC(sizeof(struct trk) * 8); int nt = 0;
    if (!tr) { M_FREE(moov); return 4; }
    uint32_t trex[8][4]; int nex = 0;
    const uint8_t* p = moov; uint32_t ty, bl; const uint8_t* bd;
    while (box_next(&p, moov + moov_len, &ty, &bd, &bl)) {
        if (ty == T('m', 'v', 'e', 'x')) {
            m->fragmentiert = 1;
            const uint8_t* q = bd; uint32_t t3, b3; const uint8_t* d3;
            while (box_next(&q, bd + bl, &t3, &d3, &b3))
                if (t3 == T('t', 'r', 'e', 'x') && b3 >= 24 && nex < 8) { trex[nex][0] = be32(d3 + 4); trex[nex][1] = be32(d3 + 12); trex[nex][2] = be32(d3 + 16); trex[nex][3] = be32(d3 + 20); nex++; }
        }
        if (ty == T('t', 'r', 'a', 'k') && nt < 8) { trak_lesen(bd, bl, &tr[nt]); nt++; }
    }
    int vi = -1, ai = -1;
    for (int i = 0; i < nt; i++) {
        if (tr[i].typ == 1 && vi < 0 && (tr[i].format == T('a', 'v', 'c', '1') || tr[i].format == T('a', 'v', 'c', '3') || tr[i].format == T('a', 'v', '0', '1'))) vi = i;
        if (tr[i].typ == 2 && ai < 0 && tr[i].format == T('m', 'p', '4', 'a')) ai = i;
    }
    rc = 0;
    if (vi < 0 && !(live && ai >= 0)) rc = 6;
    else {
        int fv = vi >= 0 && m->fragmentiert && trk_ohne_samples(&tr[vi]);
        int fa = ai >= 0 && m->fragmentiert && trk_ohne_samples(&tr[ai]);
        if (vi >= 0) {
            if (fv) {
                spur_meta(&tr[vi], &m->video); m->trk_id[0] = tr[vi].id; m->tsz[0] = tr[vi].zeitbasis;
                if (live) {
                    rc = mp4_spur_reservieren(&m->video, MP4_LIVE_VIDEO_MAX);
                    if (!rc && m->video.konfig_len > 0 && m->video.konfig_len <= MP4_KONFIG_MAX) {
                        struct mp4_spur* sv = &m->video; struct mp4_epoche* e = &sv->ep[0];
                        e->ab = 0; e->id = 0; e->breite = sv->breite; e->hoehe = sv->hoehe; e->konfig_len = sv->konfig_len; memcpy(e->konfig, sv->konfig, (size_t)sv->konfig_len);
                        sv->ep_erste = 0; sv->ep_zaehler = 1;
                    }
                }
            }
            else rc = spur_bauen(&tr[vi], &m->video);
        }
        if (!rc && ai >= 0) {
            if (fa) { spur_meta(&tr[ai], &m->audio); m->audio.codec = MP4_C_AAC; m->trk_id[1] = tr[ai].id; m->tsz[1] = tr[ai].zeitbasis; if (live) rc = mp4_spur_reservieren(&m->audio, MP4_LIVE_AUDIO_MAX); }
            else if (vi >= 0 && !fv) { int r2 = spur_bauen(&tr[ai], &m->audio); if (r2) spur_frei(&m->audio); }
            else if (vi < 0) rc = spur_bauen(&tr[ai], &m->audio);
        }
        if (!rc && (fv || fa)) {
            for (int k = 0; k < nex; k++) for (int j = 0; j < 2; j++)
                if (trex[k][0] == m->trk_id[j] && m->trk_id[j]) { m->def_dur[j] = trex[k][1]; m->def_size[j] = trex[k][2]; m->def_flags[j] = trex[k][3]; }
            m->frag_pos = moov_ende;
            int n = mp4_weitere_fragmente(m, groesse);
            if (n < 0) rc = -n;
        }
    }
    for (int i = 0; i < nt; i++) M_FREE(tr[i].konfig);
    M_FREE(tr); M_FREE(moov);
    if (rc) { mp4_schliessen(m); return rc; }
    m->dauer_ms = m->video.vorhanden ? m->video.dauer_ms : m->audio.dauer_ms;
    return 0;
}

uint32_t mp4_sample_groesse(const struct mp4_spur* s, uint32_t idx) { return s->groesse[SL(s, idx)]; }
int mp4_sample(struct mp4* m, struct mp4_spur* s, uint32_t idx, void* buf) {
    if (idx >= s->n || idx < s->erste) return 1;
    uint32_t k = SL(s, idx);
    return m->lese(m->ctx, s->pos[k], buf, s->groesse[k]);
}
uint32_t mp4_dts_ms(const struct mp4_spur* s, uint32_t idx) { return (uint32_t)(((uint64_t)s->dts[SL(s, idx)] * 1000u) / s->zeitbasis); }
uint32_t mp4_pts_ms(const struct mp4_spur* s, uint32_t idx) {
    uint32_t k = SL(s, idx);
    int64_t v = (int64_t)s->dts[k] + s->cto[k]; if (v < 0) v = 0;
    return (uint32_t)(((uint64_t)v * 1000u) / s->zeitbasis);
}
uint32_t mp4_suche_sync(const struct mp4_spur* s, uint32_t ms) {
    uint32_t best = s->erste;
    for (uint32_t i = s->erste; i < s->n; i++) { if (mp4_dts_ms(s, i) > ms) break; if (s->sync[SL(s, i)]) best = i; }
    return best;
}
uint32_t mp4_suche_zeit(const struct mp4_spur* s, uint32_t ms) {
    uint32_t lo = s->erste, hi = s->n;
    while (lo < hi) { uint32_t mid = lo + (hi - lo) / 2; if (mp4_dts_ms(s, mid) < ms) lo = mid + 1; else hi = mid; }
    return lo < s->n ? lo : (s->n > s->erste ? s->n - 1 : s->erste);
}

/* ---- remove() ---- */
uint32_t mp4_vorn_entfernen(struct mp4_spur* s, uint32_t bis_ms) {
    if (!s->fest || s->n == s->erste) return 0;
    uint32_t c = s->erste;
    while (c < s->n && mp4_dts_ms(s, c) < bis_ms) c++;       /* erstes Sample, das bleiben soll */
    if (c < s->n && s->typ == 1) { while (c > s->erste && !s->sync[SL(s, c)]) c--; }   /* Video: bei einem Sync-Sample beginnen */
    if (c <= s->erste) return 0;
    uint32_t n = c - s->erste;
    s->erste = c;
    __sync_synchronize();
    while (s->ep_erste + 1 < s->ep_zaehler && s->ep[(s->ep_erste + 1) % MP4_EP_MAX].ab <= s->erste) s->ep_erste++;
    return n;
}
uint32_t mp4_hinten_entfernen(struct mp4* m, struct mp4_spur* s, uint32_t ab_ms) {
    if (!s->fest || s->n == s->erste) return 0;
    uint32_t c = s->n;
    while (c > s->erste && mp4_dts_ms(s, c - 1) >= ab_ms) c--;
    if (c == s->n) return 0;
    uint32_t n = s->n - c;
    int ti = s == &m->audio ? 1 : 0;
    m->base_dts[ti] = (uint64_t)s->dts[SL(s, c)];      /* naechste Dekodierzeit = die des ersten entfernten Samples */
    s->dauer_ms = (uint32_t)((m->base_dts[ti] * 1000u) / s->zeitbasis);
    s->n = c;
    for (uint32_t i = s->ep_erste; i < s->ep_zaehler; i++) if (s->ep[i % MP4_EP_MAX].ab > c) s->ep[i % MP4_EP_MAX].ab = c;
    m->dauer_ms = m->video.vorhanden ? m->video.dauer_ms : m->audio.dauer_ms;
    return n;
}
