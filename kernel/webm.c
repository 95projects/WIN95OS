/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - WebM/Matroska-Leser (EBML). Siehe mp4.h: fuellt dieselben Sample-Tabellen wie der MP4-Leser.
 *
 * Gelesen wird nur das Noetige: EBML-Kopf, Segment, Info (Zeitskala, Dauer), Tracks, Cluster mit SimpleBlock/BlockGroup.
 * Cues/SeekHead/Tags werden uebersprungen. Die Sample-Tabellen wachsen beim Lesen (webm_weitere): der Player liest nur
 * soweit voraus, wie er die Daten braucht (ein per HTTP-Range gestreamtes WebM wird so nicht komplett geladen). Cluster mit
 * unbekannter Groesse (Live-Strom) funktionieren, weil Segment und Cluster nur "betreten" werden.
 * Zeitbasis der Spuren: immer 1000 (Millisekunden). Videospuren: V_VP9 (vp9.c), V_AV1 (av1.c) und V_MPEG4/ISO/AVC (h264.c);
 * Tonspuren: A_OPUS (opus.c) und A_AAC. Nicht unterstuetzt: Lacing (mehrere Frames je Block), Verschluesselung, VP8/Vorbis.
 * Keine Gleitkommazahlen (Kernel baut ohne SSE): Dauer und Abtastrate werden aus den IEEE-Bits berechnet.
 */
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

#define WB_FENSTER 65536u

#define ID_EBML      0x1A45DFA3u
#define ID_SEGMENT   0x18538067u
#define ID_INFO      0x1549A966u
#define ID_TRACKS    0x1654AE6Bu
#define ID_CLUSTER   0x1F43B675u
#define ID_TIMECODE  0xE7u
#define ID_SIMPLEBLK 0xA3u
#define ID_BLOCKGRP  0xA0u
#define ID_BLOCK     0xA1u
#define ID_REFBLOCK  0xFBu
#define ID_TRACKENT  0xAEu
#define ID_TNUMBER   0xD7u
#define ID_TTYPE     0x83u
#define ID_CODECID   0x86u
#define ID_CPRIVATE  0x63A2u
#define ID_VIDEO     0xE0u
#define ID_PIXW      0xB0u
#define ID_PIXH      0xBAu
#define ID_AUDIO     0xE1u
#define ID_FREQ      0xB5u
#define ID_CHANNELS  0x9Fu
#define ID_TSCALE    0x2AD7B1u
#define ID_DURATION  0x4489u

/* Fenster: liefert Zeiger auf n Bytes ab pos (n <= WB_FENSTER) oder 0 */
static const uint8_t* fenster(struct mp4* m, uint64_t pos, uint32_t n, uint64_t groesse) {
    if (pos + n > groesse) return 0;
    if (!(m->wb_fenster_n && pos >= m->wb_fenster_pos && pos + n <= m->wb_fenster_pos + m->wb_fenster_n)) {
        uint32_t k = WB_FENSTER; if (pos + k > groesse) k = (uint32_t)(groesse - pos);
        if (k < n) return 0;
        if (m->lese(m->ctx, pos, m->wb_fenster, k)) { m->wb_fenster_n = 0; return 0; }
        m->wb_fenster_pos = pos; m->wb_fenster_n = k;
    }
    return m->wb_fenster + (pos - m->wb_fenster_pos);
}

/* Elementkopf. 1 = ok, 0 = unvollstaendig, -1 = ungueltig. size = 0xFFFFFFFFFFFFFFFF bei unbekannter Groesse */
static int kopf(const uint8_t* p, uint32_t verf, uint32_t* id, uint32_t* idlen, uint32_t* szlen, uint64_t* size) {
    if (verf < 2) return 0;
    uint8_t b = p[0]; uint32_t il = 1;
    if (b & 0x80) il = 1; else if (b & 0x40) il = 2; else if (b & 0x20) il = 3; else if (b & 0x10) il = 4; else return -1;
    if (verf < il + 1) return 0;
    uint32_t v = 0; for (uint32_t i = 0; i < il; i++) v = (v << 8) | p[i];
    uint8_t s = p[il]; uint32_t sl = 1;
    while (sl <= 8 && !(s & (0x80 >> (sl - 1)))) sl++;
    if (sl > 8) return -1;
    if (verf < il + sl) return 0;
    uint64_t sz = s & (0xFFu >> sl); int alle1 = (sz == (0xFFu >> sl));
    for (uint32_t i = 1; i < sl; i++) { sz = (sz << 8) | p[il + i]; if (p[il + i] != 0xFF) alle1 = 0; }
    *id = v; *idlen = il; *szlen = sl; *size = alle1 ? ~0ull : sz;
    return 1;
}
static uint64_t uint_lesen(const uint8_t* p, uint32_t n) { uint64_t v = 0; for (uint32_t i = 0; i < n && i < 8; i++) v = (v << 8) | p[i]; return v; }
/* IEEE-Gleitkommazahl (4 oder 8 Byte) als ganze Zahl, auf Tausendstel genau: rueckgabe = wert * 1000 */
static uint64_t float_x1000(const uint8_t* p, uint32_t n) {
    uint64_t bits = uint_lesen(p, n), mant; int e;
    if (n == 4) { e = (int)((bits >> 23) & 0xFF) - 127 - 23; mant = (bits & 0x7FFFFF) | 0x800000; if (((bits >> 23) & 0xFF) == 0) return 0; if (bits >> 31) return 0; }
    else if (n == 8) { e = (int)((bits >> 52) & 0x7FF) - 1023 - 52; mant = (bits & 0xFFFFFFFFFFFFFull) | 0x10000000000000ull; if (((bits >> 52) & 0x7FF) == 0) return 0; if (bits >> 63) return 0; }
    else return 0;
    /* mant * 2^e * 1000 */
    while (mant > (1ull << 50) && e < 0) { mant >>= 1; e++; }     /* Platz fuer * 1000 schaffen */
    if (e > 20) return 0;
    mant *= 1000u;
    return e >= 0 ? (mant << e) : (-e >= 63 ? 0 : mant >> -e);
}

struct wtrk {
    uint32_t nr, typ; char codec[24];
    const uint8_t* priv; uint32_t priv_n;
    uint32_t w, h, kan; uint32_t rate_x1000;
};

static int spur_cmp_ep(struct mp4_spur* s, int w, int h) {
    const struct mp4_epoche* c = s->ep_zaehler > s->ep_erste ? &s->ep[(s->ep_zaehler - 1) % MP4_EP_MAX] : 0;
    return c && c->breite == w && c->hoehe == h;
}

static int codec_ist(const char* c, const char* s) { return strcmp(c, s) == 0; }

/* Tracks-Element (Inhalt b, n Bytes). Erstes Mal: Spuren anlegen; spaeter (neues Init-Segment): Aufloesung nachfuehren. */
static int tracks_lesen(struct mp4* m, const uint8_t* b, uint32_t n) {
    struct wtrk t[8]; int nt = 0;
    const uint8_t* p = b; const uint8_t* e = b + n;
    while (p < e && nt < 8) {
        uint32_t id, il, sl; uint64_t sz;
        if (kopf(p, (uint32_t)(e - p), &id, &il, &sl, &sz) != 1) break;
        const uint8_t* body = p + il + sl;
        if (sz == ~0ull || sz > (uint64_t)(e - body)) break;
        if (id == ID_TRACKENT) {
            struct wtrk* tk = &t[nt]; memset(tk, 0, sizeof *tk);
            const uint8_t* q = body; const uint8_t* qe = body + sz;
            while (q < qe) {
                uint32_t id2, il2, sl2; uint64_t sz2;
                if (kopf(q, (uint32_t)(qe - q), &id2, &il2, &sl2, &sz2) != 1) break;
                const uint8_t* b2 = q + il2 + sl2;
                if (sz2 == ~0ull || sz2 > (uint64_t)(qe - b2)) break;
                if (id2 == ID_TNUMBER) tk->nr = (uint32_t)uint_lesen(b2, (uint32_t)sz2);
                else if (id2 == ID_TTYPE) tk->typ = (uint32_t)uint_lesen(b2, (uint32_t)sz2);
                else if (id2 == ID_CODECID) { uint32_t k = (uint32_t)sz2; if (k > sizeof tk->codec - 1) k = sizeof tk->codec - 1; memcpy(tk->codec, b2, k); tk->codec[k] = 0; }
                else if (id2 == ID_CPRIVATE) { tk->priv = b2; tk->priv_n = (uint32_t)sz2; }
                else if (id2 == ID_VIDEO || id2 == ID_AUDIO) {
                    const uint8_t* r = b2; const uint8_t* re = b2 + sz2;
                    while (r < re) {
                        uint32_t id3, il3, sl3; uint64_t sz3;
                        if (kopf(r, (uint32_t)(re - r), &id3, &il3, &sl3, &sz3) != 1) break;
                        const uint8_t* b3 = r + il3 + sl3;
                        if (sz3 == ~0ull || sz3 > (uint64_t)(re - b3)) break;
                        if (id3 == ID_PIXW) tk->w = (uint32_t)uint_lesen(b3, (uint32_t)sz3);
                        else if (id3 == ID_PIXH) tk->h = (uint32_t)uint_lesen(b3, (uint32_t)sz3);
                        else if (id3 == ID_CHANNELS) tk->kan = (uint32_t)uint_lesen(b3, (uint32_t)sz3);
                        else if (id3 == ID_FREQ) tk->rate_x1000 = (uint32_t)float_x1000(b3, (uint32_t)sz3);
                        r = b3 + sz3;
                    }
                }
                q = b2 + sz2;
            }
            nt++;
        }
        p = body + sz;
    }
    int vi = -1, ai = -1;
    for (int i = 0; i < nt; i++) {
        if (t[i].typ == 1 && vi < 0 && (codec_ist(t[i].codec, "V_VP9") || codec_ist(t[i].codec, "V_AV1") || (codec_ist(t[i].codec, "V_MPEG4/ISO/AVC") && t[i].priv_n > 6))) vi = i;
        if (t[i].typ == 2 && ai < 0 && (codec_ist(t[i].codec, "A_OPUS") || (codec_ist(t[i].codec, "A_AAC") && t[i].priv_n >= 2))) ai = i;
    }
    if (vi < 0 && !(m->live && ai >= 0)) return 8;
    int rc = 0;
    int erst = !m->video.vorhanden && !m->audio.vorhanden;
    if (vi >= 0) {
        struct mp4_spur* s = &m->video; struct wtrk* tk = &t[vi];
        int vp9 = codec_ist(tk->codec, "V_VP9");
        uint8_t kf[MP4_KONFIG_MAX]; int kl;
        if (vp9) { kf[0] = (uint8_t)(tk->w >> 8); kf[1] = (uint8_t)tk->w; kf[2] = (uint8_t)(tk->h >> 8); kf[3] = (uint8_t)tk->h; kl = 4; }
        else { kl = tk->priv_n > MP4_KONFIG_MAX ? MP4_KONFIG_MAX : (int)tk->priv_n; memcpy(kf, tk->priv, (size_t)kl); }
        if (!s->vorhanden) {
            rc = mp4_spur_reservieren(s, MP4_LIVE_VIDEO_MAX);
            if (rc) return rc;
            s->typ = 1; s->zeitbasis = 1000; s->codec = vp9 ? MP4_C_VP9 : codec_ist(tk->codec, "V_AV1") ? MP4_C_AV1 : MP4_C_H264;
            s->breite = (int)tk->w; s->hoehe = (int)tk->h;
            s->konfig = (uint8_t*)M_ALLOC((size_t)kl); if (!s->konfig) return 4;
            memcpy(s->konfig, kf, (size_t)kl); s->konfig_len = kl;
            rc = mp4_ep_neu(s, 0, (int)tk->w, (int)tk->h, kf, kl);
            if (rc) return rc;
            s->vorhanden = 1;
        } else if (!spur_cmp_ep(s, (int)tk->w, (int)tk->h) && m->live) {
            rc = mp4_ep_neu(s, s->n, (int)tk->w, (int)tk->h, kf, kl);
            if (rc) return rc;
            s->breite = (int)tk->w; s->hoehe = (int)tk->h;
        }
        m->wb_trk[0] = (int)tk->nr;
    }
    if (ai >= 0 && !m->audio.vorhanden) {
        struct mp4_spur* s = &m->audio; struct wtrk* tk = &t[ai];
        int opus = codec_ist(tk->codec, "A_OPUS");
        rc = mp4_spur_reservieren(s, MP4_LIVE_AUDIO_MAX);
        if (rc) return rc;
        s->typ = 2; s->zeitbasis = 1000; s->codec = opus ? MP4_C_OPUS : MP4_C_AAC;
        s->kanaele = tk->kan ? (int)tk->kan : 2; s->abtastrate = tk->rate_x1000 ? (int)(tk->rate_x1000 / 1000) : 48000;
        if (opus) s->abtastrate = 48000;
        s->objekttyp = 0x40;
        if (tk->priv_n) { s->konfig = (uint8_t*)M_ALLOC(tk->priv_n); if (!s->konfig) return 4; memcpy(s->konfig, tk->priv, tk->priv_n); s->konfig_len = (int)tk->priv_n; }
        s->vorhanden = 1;
    }
    if (ai >= 0) m->wb_trk[1] = (int)t[ai].nr;
    (void)erst;
    return 0;
}

static int spur_von_nr(struct mp4* m, uint64_t nr) {
    if (m->video.vorhanden && (uint64_t)m->wb_trk[0] == nr) return 0;
    if (m->audio.vorhanden && (uint64_t)m->wb_trk[1] == nr) return 1;
    return -1;
}

/* Block (Inhalt b, n Bytes, an Dateiposition fpos): Spur, Zeit relativ zum Cluster, Flags. Frame = Rest. */
static int block_eintragen(struct mp4* m, const uint8_t* b, uint32_t n, uint64_t fpos, int ref) {
    if (n < 4) return 0;
    uint8_t v = b[0]; uint32_t vl = 1;
    while (vl <= 8 && !(v & (0x80 >> (vl - 1)))) vl++;
    if (vl > 4 || n < vl + 3) return 0;
    uint64_t nr = v & (0xFFu >> vl); for (uint32_t i = 1; i < vl; i++) nr = (nr << 8) | b[i];
    int ti = spur_von_nr(m, nr);
    if (ti < 0) return 0;
    int16_t rel = (int16_t)(((uint16_t)b[vl] << 8) | b[vl + 1]);
    uint8_t fl = b[vl + 2];
    if (fl & 0x06) return 0;                       /* Lacing: nicht unterstuetzt, Block wird uebersprungen */
    uint32_t off = vl + 3, gr = n - off;
    if (gr == 0) return 0;
    struct mp4_spur* s = ti ? &m->audio : &m->video;
    int64_t tc = (int64_t)m->wb_tc + rel;
    int64_t ms = tc * (int64_t)m->wb_skala_ns / 1000000;
    if (ms < 0) ms = 0;
    uint8_t sync = ti ? 1 : (uint8_t)(ref >= 0 ? ref : ((fl & 0x80) ? 1 : 0));   /* ref: 0/1 erzwungen (BlockGroup), -1 = Flag des SimpleBlock */
    int r = mp4_spur_add(s, gr, (uint32_t)(fpos + off), (uint32_t)ms, 0, sync);
    if (r) return -r;
    if ((uint32_t)ms > m->wb_ms) m->wb_ms = (uint32_t)ms;
    if ((uint32_t)ms > s->dauer_ms) s->dauer_ms = (uint32_t)ms;
    return 1;
}

int webm_oeffnen(struct mp4* m, mp4_lese_fn lese, void* ctx, uint64_t groesse, int live) {
    (void)lese; (void)ctx;
    m->webm = 1; m->fragmentiert = 1; m->live = live; m->wb_skala_ns = 1000000;
    m->wb_fenster = (uint8_t*)M_ALLOC(WB_FENSTER);
    if (!m->wb_fenster) { m->webm = 0; return 4; }
    m->frag_pos = 0;
    int r = webm_weitere(m, groesse, 0);                  /* nur Kopf: bis zum ersten Cluster */
    if (r < 0) { mp4_schliessen(m); return -r; }
    if (!m->video.vorhanden && !m->audio.vorhanden) {
        int unvollst = m->frag_pos < groesse;            /* kein Cluster erreicht -> Kopf (noch) nicht komplett */
        mp4_schliessen(m);
        return (live && unvollst) ? 2 : (unvollst ? 7 : 7);
    }
    r = webm_weitere(m, groesse, live ? 0xFFFFFFFFu : 3000u);
    if (r < 0) { mp4_schliessen(m); return -r; }
    m->dauer_ms = m->wb_dauer_ms ? m->wb_dauer_ms : (m->video.vorhanden ? m->video.dauer_ms : m->audio.dauer_ms);
    return 0;
}

void webm_schliessen(struct mp4* m) { M_FREE(m->wb_fenster); m->wb_fenster = 0; m->wb_fenster_n = 0; }

int webm_weitere(struct mp4* m, uint64_t groesse, uint32_t stop_ms) {
    uint32_t vor = m->video.n + m->audio.n;
    uint64_t pos = m->frag_pos;
    while (pos < groesse) {
        uint32_t verf = groesse - pos > 16 ? 16 : (uint32_t)(groesse - pos);
        const uint8_t* h = fenster(m, pos, verf, groesse);
        if (!h) return -1;
        uint32_t id, il, sl; uint64_t sz;
        int k = kopf(h, verf, &id, &il, &sl, &sz);
        if (k == 0) break;
        if (k < 0) return -7;
        uint32_t hl = il + sl;
        uint64_t ende = sz == ~0ull ? 0 : pos + hl + sz;
        if (id == ID_SEGMENT || id == ID_CLUSTER) {
            if (id == ID_CLUSTER && m->wb_ms >= stop_ms && (m->video.vorhanden || m->audio.vorhanden)) break;
            pos += hl; m->frag_pos = pos; continue;                 /* betreten, Kinder einzeln lesen */
        }
        if (sz == ~0ull) return -7;
        if (id == ID_TIMECODE) {
            const uint8_t* d = fenster(m, pos + hl, (uint32_t)(sz > 8 ? 8 : sz), groesse);
            if (!d) break;
            m->wb_tc = (uint32_t)uint_lesen(d, (uint32_t)sz);
        } else if (id == ID_SIMPLEBLK || id == ID_BLOCKGRP) {
            if (!(m->video.vorhanden || m->audio.vorhanden)) return -7;
            if (ende > groesse) break;                              /* noch nicht vollstaendig */
            uint32_t bytes = sz > 0x4000000u ? 0 : (uint32_t)sz;
            if (!bytes) return -7;
            if (id == ID_SIMPLEBLK) {
                uint32_t kopfn = bytes > 16 ? 16 : bytes;
                const uint8_t* d = fenster(m, pos + hl, kopfn, groesse);
                if (!d) return -1;
                int r = block_eintragen(m, d, bytes, pos + hl, -1);
                if (r < 0) return r;
            } else {
                /* BlockGroup: Kinder im Fenster durchgehen (Block, ReferenceBlock) */
                uint64_t q = pos + hl; int ref = 0; uint64_t bpos = 0, blen = 0;
                while (q < ende) {
                    uint32_t vv = ende - q > 16 ? 16 : (uint32_t)(ende - q);
                    const uint8_t* d = fenster(m, q, vv, groesse);
                    if (!d) return -1;
                    uint32_t id2, il2, sl2; uint64_t sz2;
                    if (kopf(d, vv, &id2, &il2, &sl2, &sz2) != 1 || sz2 == ~0ull) return -7;
                    if (id2 == ID_BLOCK) { bpos = q + il2 + sl2; blen = sz2; }
                    else if (id2 == ID_REFBLOCK) ref++;
                    q += il2 + sl2 + sz2;
                }
                if (blen) {
                    uint32_t kopfn = blen > 16 ? 16 : (uint32_t)blen;
                    const uint8_t* d = fenster(m, bpos, kopfn, groesse);
                    if (!d) return -1;
                    int r = block_eintragen(m, d, (uint32_t)blen, bpos, ref ? 0 : 1);
                    if (r < 0) return r;
                }
            }
        } else if (id == ID_TRACKS || id == ID_INFO) {
            if (ende > groesse) break;
            if (sz > 1u << 20) return -7;
            uint8_t* buf = (uint8_t*)M_ALLOC((size_t)sz + 8);
            if (!buf) return -4;
            if (m->lese(m->ctx, pos + hl, buf, (uint32_t)sz)) { M_FREE(buf); return -1; }
            if (id == ID_TRACKS) {
                int rc = tracks_lesen(m, buf, (uint32_t)sz);
                if (rc) { M_FREE(buf); return -rc; }
            } else {
                const uint8_t* q = buf; const uint8_t* qe = buf + sz; uint64_t dauer_x1000 = 0;
                while (q < qe) {
                    uint32_t id2, il2, sl2; uint64_t sz2;
                    if (kopf(q, (uint32_t)(qe - q), &id2, &il2, &sl2, &sz2) != 1 || sz2 == ~0ull || sz2 > (uint64_t)(qe - (q + il2 + sl2))) break;
                    const uint8_t* b2 = q + il2 + sl2;
                    if (id2 == ID_TSCALE) { uint64_t v = uint_lesen(b2, (uint32_t)sz2); if (v > 0 && v < 0xFFFFFFFFull) m->wb_skala_ns = (uint32_t)v; }
                    else if (id2 == ID_DURATION) dauer_x1000 = float_x1000(b2, (uint32_t)sz2);
                    q = b2 + sz2;
                }
                if (dauer_x1000) m->wb_dauer_ms = (uint32_t)(dauer_x1000 / 1000 * m->wb_skala_ns / 1000000);
            }
            M_FREE(buf);
        }
        /* alles andere (Cues, SeekHead, Void, Tags, EBML-Kopf, ...) wird uebersprungen */
        pos = ende;
        m->frag_pos = pos;
    }
    if (!m->live && pos >= groesse) m->wb_ende = 1;
    m->dauer_ms = m->wb_dauer_ms > m->wb_ms ? m->wb_dauer_ms : (m->video.vorhanden ? m->video.dauer_ms : m->audio.dauer_ms);
    if (m->wb_ms > m->dauer_ms) m->dauer_ms = m->wb_ms;
    return (int)((m->video.n + m->audio.n) - vor);
}
