/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "audiodec.h"
#include "aac.h"
#include "mp4.h"
#include "opusdec.h"
#include <string.h>
#ifdef AUDIODEC_HOST
#include <stdlib.h>
#define AD_ALLOC(n) malloc(n)
#define AD_FREI(p) free(p)
#else
#include "heap.h"
#define AD_ALLOC(n) kmalloc(n)
#define AD_FREI(p) kfree(p)
#endif
#include "mpa.h"
#include "flac.h"

struct ad_aus { int16_t* p; uint32_t n, kap; int kan; int voll; uint32_t max; };   /* n = Werte (nicht Frames) */
static int ad_anhaengen(struct ad_aus* a, const int16_t* d, uint32_t werte) {
    if (a->n + werte > a->max) { a->voll = 1; return -1; }
    if (a->n + werte > a->kap) {
        uint32_t nk = a->kap ? a->kap : 65536; while (nk < a->n + werte) nk *= 2; if (nk > a->max) nk = a->max;
        int16_t* np = (int16_t*)AD_ALLOC((size_t)nk * 2u); if (!np) return -2;
        if (a->p) { memcpy(np, a->p, (size_t)a->n * 2u); AD_FREI(a->p); }
        a->p = np; a->kap = nk;
    }
    memcpy(a->p + a->n, d, (size_t)werte * 2u); a->n += werte; return 0;
}
void audiodec_frei(int16_t* p) { if (p) AD_FREI(p); }
static uint32_t le32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

/* ---- Opus: Pakete decodieren; vorlauf = Pre-Skip in Frames, gesamt = Gesamtlaenge (0 = unbekannt) ---- */
struct ad_opus { struct opusdec* od; int kan; int skip; int16_t* tmp; };
static int ad_opus_start(struct ad_opus* o, int kan, int skip) {
    o->od = opusdec_neu(kan); o->kan = kan; o->skip = skip; o->tmp = (int16_t*)AD_ALLOC(5760u * 2u * 2u);
    return (o->od && o->tmp) ? 0 : -1;
}
static void ad_opus_ende(struct ad_opus* o) { if (o->od) opusdec_frei(o->od); if (o->tmp) AD_FREI(o->tmp); o->od = 0; o->tmp = 0; }
static int ad_opus_paket(struct ad_opus* o, struct ad_aus* a, const uint8_t* d, int n) {
    int fr = opusdec_paket(o->od, d, n, o->tmp, 5760);
    if (fr <= 0) { memset(o->tmp, 0, 960u * (unsigned)o->kan * 2u); fr = 960; }
    int ab = 0; if (o->skip > 0) { ab = o->skip < fr ? o->skip : fr; o->skip -= ab; }
    if (fr - ab <= 0) return 0;
    return ad_anhaengen(a, o->tmp + ab * o->kan, (uint32_t)(fr - ab) * (uint32_t)o->kan);
}

static int ad_ogg(const uint8_t* d, size_t n, struct ad_aus* a, int* rate, const char** fe) {
    size_t p = 0; uint32_t serie = 0; int erste = 1; int paketnr = 0; struct ad_opus o; memset(&o, 0, sizeof o);
    uint8_t* pk = (uint8_t*)AD_ALLOC(65536); size_t pn = 0; int rc = 0; uint64_t letzte_gp = 0; int gp_da = 0, vorlauf = 0;
    if (!pk) { *fe = "zu wenig Arbeitsspeicher"; return -1; }
    while (p + 27 <= n) {
        if (memcmp(d + p, "OggS", 4) != 0) { p++; continue; }
        int segs = d[p + 26]; if (p + 27 + (size_t)segs > n) break;
        uint32_t ser = le32(d + p + 14);
        uint64_t gp = (uint64_t)le32(d + p + 6) | ((uint64_t)le32(d + p + 10) << 32);
        size_t dat = p + 27 + (size_t)segs, tot = 0; for (int i = 0; i < segs; i++) tot += d[p + 27 + (size_t)i];
        if (dat + tot > n) tot = n - dat;
        if (erste) { serie = ser; erste = 0; }
        if (ser != serie) { p = dat + tot; continue; }
        size_t q = dat;
        for (int i = 0; i < segs; i++) {
            size_t l = d[p + 27 + (size_t)i]; if (q + l > n) l = n - q;
            if (pn + l > 65536) { *fe = "Ogg-Paket zu gross"; rc = -1; goto ende; }
            memcpy(pk + pn, d + q, l); pn += l; q += l;
            if (d[p + 27 + (size_t)i] < 255) {   /* Paket vollstaendig */
                if (paketnr == 0) {
                    if (pn >= 19 && memcmp(pk, "OpusHead", 8) == 0) {
                        int kan = pk[9]; vorlauf = pk[10] | (pk[11] << 8);
                        if (pk[18] != 0 || kan < 1 || kan > 2) { *fe = "Opus mit mehr als 2 Kanaelen wird nicht unterstuetzt"; rc = -1; goto ende; }
                        if (ad_opus_start(&o, kan, vorlauf) != 0) { *fe = "zu wenig Arbeitsspeicher"; rc = -1; goto ende; }
                        a->kan = kan; *rate = 48000;
                    } else if (pn >= 7 && pk[0] == 1 && memcmp(pk + 1, "vorbis", 6) == 0) { *fe = "Ogg Vorbis wird nicht unterstuetzt"; rc = -1; goto ende; }
                    else { *fe = "Ogg-Inhalt wird nicht unterstuetzt (nur Opus)"; rc = -1; goto ende; }
                } else if (paketnr == 1) { /* OpusTags */ }
                else { int r = ad_opus_paket(&o, a, pk, (int)pn); if (r < 0) { rc = r; goto ende; } }
                paketnr++; pn = 0;
            }
        }
        if (gp != 0xFFFFFFFFFFFFFFFFull) { letzte_gp = gp; gp_da = 1; }
        p = dat + tot;
    }
    if (paketnr == 0) { *fe = "keine Ogg-Daten"; rc = -1; goto ende; }
    if (gp_da && a->kan) { uint64_t soll = letzte_gp > (uint64_t)vorlauf ? letzte_gp - (uint64_t)vorlauf : 0; if (soll * (uint64_t)a->kan < a->n) a->n = (uint32_t)(soll * (uint64_t)a->kan); }
ende:
    ad_opus_ende(&o); AD_FREI(pk);
    if (rc == -1 && a->voll) *fe = "Datei zu lang";
    return rc;
}

/* ---- MP4 / WebM ---- */
struct ad_mem { const uint8_t* d; size_t n; };
static int ad_lese(void* ctx, uint64_t pos, void* buf, uint32_t len) {
    struct ad_mem* m = (struct ad_mem*)ctx; if (pos + len > m->n) return -1; memcpy(buf, m->d + pos, len); return 0;
}
static int ad_container(const uint8_t* d, size_t n, int webm, struct ad_aus* a, int* rate, const char** fe) {
    struct mp4* m = (struct mp4*)AD_ALLOC(sizeof *m); struct ad_mem mem = { d, n }; int rc = -1; uint8_t* buf = 0; uint32_t cap = 0; int16_t* pcm = 0;
    struct aac* ac = 0; struct ad_opus o; memset(&o, 0, sizeof o);
    if (!m) { *fe = "zu wenig Arbeitsspeicher"; return -1; }
    memset(m, 0, sizeof *m);
    {   /* "live" erlaubt reine Tonspuren; mp4_oeffnen_live erkennt WebM selbst und liest dann alle Cluster */
        int r = mp4_oeffnen_live(m, ad_lese, &mem, n); if (r != 0) { *fe = mp4_fehlertext(r); AD_FREI(m); return -1; }
        if (!m->webm && m->fragmentiert) mp4_weitere_fragmente(m, n);
    }
    struct mp4_spur* s = &m->audio;
    if (!s->vorhanden || s->n == 0) { *fe = "keine Tonspur"; goto ende; }
    if (s->codec == MP4_C_OPUS) {
        int kan = s->kanaele > 1 ? 2 : 1, skip = (s->konfig && s->konfig_len >= 12) ? (s->konfig[10] | (s->konfig[11] << 8)) : 312;
        if (ad_opus_start(&o, kan, skip) != 0) { *fe = "zu wenig Arbeitsspeicher"; goto ende; }
        a->kan = kan; *rate = 48000;
    } else if (s->codec == MP4_C_AAC) {
        int ot = s->objekttyp; if (ot != 0x40 && ot != 0x66 && ot != 0x67 && ot != 0x68) { *fe = "Audioformat wird nicht unterstuetzt (kein AAC)"; goto ende; }
        ac = aac_neu(); if (!ac) { *fe = "zu wenig Arbeitsspeicher"; goto ende; }
        if (aac_konfig(ac, s->konfig, s->konfig_len)) { *fe = aac_fehlertext(ac); goto ende; }
        a->kan = aac_kanaele(ac); *rate = (int)aac_abtastrate(ac);
        pcm = (int16_t*)AD_ALLOC(1024u * 2u * 2u); if (!pcm) { *fe = "zu wenig Arbeitsspeicher"; goto ende; }
    } else { *fe = "Audioformat wird nicht unterstuetzt (nur AAC und Opus)"; goto ende; }
    for (uint32_t i = s->erste; i < s->n; i++) {
        uint32_t gr = mp4_sample_groesse(s, i);
        if (gr > cap) { uint8_t* nb = (uint8_t*)AD_ALLOC(gr + 16); if (!nb) { *fe = "zu wenig Arbeitsspeicher"; goto ende; } if (buf) AD_FREI(buf); buf = nb; cap = gr + 16; }
        if (mp4_sample(m, s, i, buf)) break;
        int r;
        if (ac) { int fr = aac_dekodieren(ac, buf, (int)gr, pcm); if (fr <= 0) { memset(pcm, 0, 1024u * (unsigned)a->kan * 2u); fr = 1024; } r = ad_anhaengen(a, pcm, (uint32_t)fr * (uint32_t)a->kan); }
        else r = ad_opus_paket(&o, a, buf, (int)gr);
        if (r < 0) { *fe = a->voll ? "Datei zu lang" : "zu wenig Arbeitsspeicher"; goto ende; }
    }
    rc = 0;
ende:
    ad_opus_ende(&o); if (ac) aac_frei(ac); if (pcm) AD_FREI(pcm); if (buf) AD_FREI(buf);
    if (webm) webm_schliessen(m); else mp4_schliessen(m);
    AD_FREI(m); return rc;
}

/* ---- ADTS ---- */
static int ad_adts(const uint8_t* d, size_t n, struct ad_aus* a, int* rate, const char** fe) {
    struct aac* ac = aac_neu(); int16_t* pcm = (int16_t*)AD_ALLOC(1024u * 2u * 2u); size_t p = 0; int konf = 0, rc = -1;
    if (!ac || !pcm) { *fe = "zu wenig Arbeitsspeicher"; goto ende; }
    while (p + 7 <= n) {
        if (d[p] != 0xFF || (d[p + 1] & 0xF6) != 0xF0) { p++; continue; }
        int prot = d[p + 1] & 1, prof = d[p + 2] >> 6, sfi = (d[p + 2] >> 2) & 15, cfg = ((d[p + 2] & 1) << 2) | (d[p + 3] >> 6);
        size_t fl = ((size_t)(d[p + 3] & 3) << 11) | ((size_t)d[p + 4] << 3) | (d[p + 5] >> 5), hl = prot ? 7 : 9;
        if (fl < hl || p + fl > n) break;
        if (!konf) {
            uint8_t asc[2]; int aot = prof + 1; asc[0] = (uint8_t)((aot << 3) | (sfi >> 1)); asc[1] = (uint8_t)(((sfi & 1) << 7) | (cfg << 3));
            if (aac_konfig(ac, asc, 2)) { *fe = aac_fehlertext(ac); goto ende; }
            a->kan = aac_kanaele(ac); *rate = (int)aac_abtastrate(ac); konf = 1;
        }
        int fr = aac_dekodieren(ac, d + p + hl, (int)(fl - hl), pcm); if (fr <= 0) { memset(pcm, 0, 1024u * (unsigned)a->kan * 2u); fr = 1024; }
        if (ad_anhaengen(a, pcm, (uint32_t)fr * (uint32_t)a->kan) < 0) { *fe = a->voll ? "Datei zu lang" : "zu wenig Arbeitsspeicher"; goto ende; }
        p += fl;
    }
    if (!konf) { *fe = "keine AAC-Daten"; goto ende; }
    rc = 0;
ende:
    if (ac) aac_frei(ac); if (pcm) AD_FREI(pcm); return rc;
}

static int ad_mp3_aus(void* c, const int16_t* p, uint32_t w) { return ad_anhaengen((struct ad_aus*)c, p, w); }
static int ad_mp3(const uint8_t* d, size_t n, struct ad_aus* a, int* rate, const char** fe) {
    int kan = 0; uint32_t abz = 0; int rc = mpa_alles(d, n, ad_mp3_aus, a, &kan, rate, &abz, fe);
    if (rc == -2) { *fe = a->voll ? "Datei zu lang" : "zu wenig Arbeitsspeicher"; return -1; }
    if (rc) return rc;
    a->kan = kan; { uint32_t w = abz * (uint32_t)kan; a->n = a->n > w ? a->n - w : 0; }
    return 0;
}

static int ad_flac_aus(void* c, const int16_t* p, uint32_t w) { return ad_anhaengen((struct ad_aus*)c, p, w); }
static int ad_flac(const uint8_t* d, size_t n, struct ad_aus* a, int* rate, const char** fe) {
    int kan = 0; int rc = flac_alles(d, n, ad_flac_aus, a, &kan, rate, fe);
    if (rc == -2) { *fe = a->voll ? "Datei zu lang" : "zu wenig Arbeitsspeicher"; return -1; }
    if (rc) return rc;
    a->kan = kan; return 0;
}

int audiodec_dekodieren(const uint8_t* d, size_t n, int16_t** pcm, uint32_t* frames, int* kan, int* rate, const char** fehler) {
    int r = audiodec_dekodieren_max(d, n, pcm, frames, kan, rate, fehler, AUDIODEC_MAX_WERTE);
    if (r == 1) { audiodec_frei(*pcm); *pcm = 0; *frames = 0; *fehler = "zu lang"; return -1; }   /* wie bisher: kein gekuerztes Ergebnis */
    return r;
}
int audiodec_dekodieren_max(const uint8_t* d, size_t n, int16_t** pcm, uint32_t* frames, int* kan, int* rate, const char** fehler, uint32_t max_werte) {
    struct ad_aus a; memset(&a, 0, sizeof a); a.max = max_werte; const char* fe = "Format wird nicht erkannt"; int rc = -1; *pcm = 0; *frames = 0; *kan = 0; *rate = 0;
    size_t off = 0;
    if (n >= 10 && memcmp(d, "ID3", 3) == 0) { off = 10 + (((size_t)(d[6] & 127) << 21) | ((size_t)(d[7] & 127) << 14) | ((size_t)(d[8] & 127) << 7) | (d[9] & 127)); if (off > n) off = n; }
    const uint8_t* e = d + off; size_t en = n - off;
    if (n >= 4 && memcmp(d, "OggS", 4) == 0) rc = ad_ogg(d, n, &a, rate, &fe);
    else if (n >= 4 && d[0] == 0x1A && d[1] == 0x45 && d[2] == 0xDF && d[3] == 0xA3) rc = ad_container(d, n, 1, &a, rate, &fe);
    else if (n >= 12 && (memcmp(d + 4, "ftyp", 4) == 0 || memcmp(d + 4, "moov", 4) == 0 || memcmp(d + 4, "styp", 4) == 0)) rc = ad_container(d, n, 0, &a, rate, &fe);
    else if (en >= 7 && e[0] == 0xFF && (e[1] & 0xF6) == 0xF0) rc = ad_adts(e, en, &a, rate, &fe);
    else if (en >= 4 && e[0] == 0xFF && (e[1] & 0xE0) == 0xE0) rc = ad_mp3(e, en, &a, rate, &fe);
    else if (n >= 4 && memcmp(d, "fLaC", 4) == 0) rc = ad_flac(d, n, &a, rate, &fe);
    int gekuerzt = 0;
    if (rc != 0 && a.voll && a.n > 0 && a.kan > 0) { rc = 0; gekuerzt = 1; }   /* Obergrenze erreicht: der Anfang ist da */
    if (rc != 0) { if (a.p) AD_FREI(a.p); *fehler = fe; return -1; }
    if (a.n == 0 || a.kan < 1) { if (a.p) AD_FREI(a.p); *fehler = "keine Audiodaten"; return -1; }
    *pcm = a.p; *kan = a.kan; *frames = a.n / (uint32_t)a.kan; return gekuerzt;
}
