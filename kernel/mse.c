/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - Speicher hinter MediaSource/SourceBuffer. Siehe mse.h. */
#include "mse.h"
#include "pmm.h"
#include "heap.h"
#include "string.h"

#define MSE_MAX 2
struct sb {
    int belegt, art;
    uint8_t* buf; uint64_t seiten; uint32_t cap;   /* cap: Zweierpotenz (Ringpuffer) */
    uint64_t n, lo;                                /* angehaengt insgesamt / aeltestes noch gueltiges Byte (virtuelle Positionen) */
    struct mp4* m; volatile int offen;
};
static struct sb SB[MSE_MAX];
static volatile int mse_ende_flag = 0;
static volatile uint32_t mse_dauer_ms = 0;
static char mse_fehler[96];

static void text(const char* t) { int i = 0; while (t && t[i] && i < (int)sizeof mse_fehler - 1) { mse_fehler[i] = t[i]; i++; } mse_fehler[i] = 0; }
const char* mse_fehlertext(void) { return mse_fehler; }


/* Der Videoplayer liest vielleicht noch aus den alten Puffern: erst freigeben, wenn er nicht mehr laeuft (mse_tick). */
extern int programm_videoplayer_mse_laeuft(void);
extern void programm_videoplayer_mse_stop(void);
#define MUELL_MAX 8
static struct { uint8_t* buf; uint64_t seiten; struct mp4* m; } MUELL[MUELL_MAX];
static void muell_leeren(void) {
    for (int i = 0; i < MUELL_MAX; i++) {
        if (!MUELL[i].buf && !MUELL[i].m) continue;
        if (MUELL[i].m) { mp4_schliessen(MUELL[i].m); kfree(MUELL[i].m); }
        if (MUELL[i].buf) pmm_free_pages_range(MUELL[i].buf, MUELL[i].seiten);
        MUELL[i].buf = 0; MUELL[i].m = 0;
    }
}
void mse_tick(void) { if (!programm_videoplayer_mse_laeuft()) muell_leeren(); }

void mse_neu_sitzung(void) {
    programm_videoplayer_mse_stop();
    for (int i = 0; i < MSE_MAX; i++) {
        if (!SB[i].belegt) continue;
        SB[i].offen = 0;
        int j = 0; while (j < MUELL_MAX && (MUELL[j].buf || MUELL[j].m)) j++;
        if (j == MUELL_MAX) { if (!programm_videoplayer_mse_laeuft()) { muell_leeren(); j = 0; } }
        if (j < MUELL_MAX) { MUELL[j].buf = SB[i].buf; MUELL[j].seiten = SB[i].seiten; MUELL[j].m = SB[i].m; memset(&SB[i], 0, sizeof SB[i]); }
        else memset(&SB[i], 0, sizeof SB[i]);     /* Muellliste voll und Player laeuft noch: lieber Speicher verlieren als abstuerzen */
    }
    mse_ende_flag = 0; mse_dauer_ms = 0; mse_fehler[0] = 0;
}
int mse_sitzung_aktiv(void) { for (int i = 0; i < MSE_MAX; i++) if (SB[i].belegt) return 1; return 0; }

int mse_puffer_neu(int art) {
    if (art != MSE_VIDEO && art != MSE_TON) return -1;
    for (int i = 0; i < MSE_MAX; i++) if (SB[i].belegt && SB[i].art == art) return -1;   /* je Art nur einer */
    for (int i = 0; i < MSE_MAX; i++) {
        if (SB[i].belegt) continue;
        memset(&SB[i], 0, sizeof SB[i]);
        SB[i].belegt = 1; SB[i].art = art;
        return i;
    }
    return -1;
}

#ifndef MSE_VIDEO_KAP
#define MSE_VIDEO_KAP (32u << 20)
#define MSE_TON_KAP   (8u << 20)
#define MSE_KAP_MIN   (1u << 20)
#endif
static int puffer_holen(struct sb* s) {
    uint32_t wunsch = s->art == MSE_VIDEO ? MSE_VIDEO_KAP : MSE_TON_KAP;
    for (; wunsch >= MSE_KAP_MIN; wunsch >>= 1) {
        uint64_t seiten = (wunsch + PAGE_SIZE - 1) / PAGE_SIZE;
        void* p = pmm_alloc_pages(seiten);
        if (p) { s->buf = (uint8_t*)p; s->seiten = seiten; s->cap = wunsch; return 1; }
    }
    return 0;
}

/* Ringpuffer: virtuelle Position v liegt bei v & (cap-1). Die Positionen in den Sample-Tabellen sind nur 32 Bit breit
 * (modulo 2^32), deshalb wird die volle Position aus dem Fenster [lo, n) zurueckgerechnet. */
static int sb_lese(void* ctx, uint64_t pos, void* b, uint32_t n) {
    struct sb* s = (struct sb*)ctx;
    uint64_t lo = s->lo, v = lo + (uint32_t)((uint32_t)pos - (uint32_t)lo);
    if (v + n > s->n) return 1;
    uint32_t ph = (uint32_t)(v & (s->cap - 1)), a = s->cap - ph;
    if (a >= n) memcpy(b, s->buf + ph, n);
    else { memcpy(b, s->buf + ph, a); memcpy((uint8_t*)b + a, s->buf, n - a); }
    return 0;
}

int mse_anhaengen(int id, const void* d, uint32_t n) {
    if (id < 0 || id >= MSE_MAX || !SB[id].belegt) return -3;
    struct sb* s = &SB[id];
    if (!s->buf && !puffer_holen(s)) { text("MediaSource: zu wenig Arbeitsspeicher"); return -1; }
    if (n > s->cap - (uint32_t)(s->n - s->lo)) { text("MediaSource: Puffer voll (remove() gibt Platz frei)"); return -1; }
    {
        uint32_t ph = (uint32_t)(s->n & (s->cap - 1)), a = s->cap - ph;
        if (a >= n) memcpy(s->buf + ph, d, n);
        else { memcpy(s->buf + ph, d, a); memcpy(s->buf, (const uint8_t*)d + a, n - a); }
    }
    s->n += n;
    if (!s->m) {
        s->m = (struct mp4*)kmalloc(sizeof(struct mp4));
        if (!s->m) { text("MediaSource: zu wenig Arbeitsspeicher"); return -1; }
        memset(s->m, 0, sizeof(struct mp4));
    }
    if (!s->offen) {
        struct mp4* m = s->m;
        int rc = mp4_oeffnen_live(m, sb_lese, s, s->n);
        if (rc == 0) {
            if ((s->art == MSE_VIDEO && !m->video.vorhanden) || (s->art == MSE_TON && !m->audio.vorhanden)) {
                mp4_schliessen(m);
                text(s->art == MSE_VIDEO ? "MediaSource: keine H.264/AV1-Videospur im Init-Segment" : "MediaSource: keine AAC-Tonspur (Opus u.a. werden nicht unterstuetzt)");
                return -2;
            }
            __sync_synchronize();
            s->offen = 1;
        } else if (rc == 6) { text("MediaSource: keine H.264/AAC-Spur im Init-Segment"); return -2; }
        else if (s->n > (4u << 20)) { text("MediaSource: Init-Segment nicht lesbar"); return -2; }
        return 0;       /* Init-Segment noch unvollstaendig: spaeter erneut */
    }
    int r = mp4_weitere_fragmente(s->m, s->n);
    if (r < 0) { text(r == -2 ? "MediaSource: zu viele Aufloesungswechsel im Puffer" : "MediaSource: beschaedigtes Fragment"); return -2; }
    return 0;
}

int mse_id_art(int art) { for (int i = 0; i < MSE_MAX; i++) if (SB[i].belegt && SB[i].art == art) return i; return -1; }
struct mp4* mse_mp4(int id) { if (id < 0 || id >= MSE_MAX || !SB[id].belegt || !SB[id].offen) return 0; return SB[id].m; }
uint32_t mse_belegt(int id) { return (id >= 0 && id < MSE_MAX && SB[id].belegt) ? (uint32_t)(SB[id].n - SB[id].lo) : 0; }

int mse_bereich(int id, uint32_t* von, uint32_t* bis) {
    struct mp4* m = mse_mp4(id);
    if (!m) return 0;
    const struct mp4_spur* sp = SB[id].art == MSE_VIDEO ? &m->video : &m->audio;
    uint32_t n = sp->n, e = sp->erste;
    if (n <= e) return 0;
    uint32_t a = mp4_pts_ms(sp, e), b = mp4_pts_ms(sp, n - 1);
    for (uint32_t i = e; i < n && i < e + 64; i++) { uint32_t t = mp4_pts_ms(sp, i); if (t < a) a = t; }
    for (uint32_t i = n - e > 64 ? n - 64 : e; i < n; i++) { uint32_t t = mp4_pts_ms(sp, i); if (t > b) b = t; }
    uint32_t dur = sp->dauer_ms;
    if (dur > b) b = dur;       /* Ende des letzten Samples ~ Gesamtdauer */
    *von = a; *bis = b;
    return 1;
}

void mse_ende_setzen(int e) { mse_ende_flag = e; }
int mse_ende(void) { return mse_ende_flag; }
void mse_dauer_setzen(uint32_t ms) { mse_dauer_ms = ms; }
uint32_t mse_dauer(void) { return mse_dauer_ms; }

/* SourceBuffer.remove(von, bis) in ms. Unterstuetzt: den Anfang (alles vor bis_ms; gibt den Platz im Ringpuffer frei),
 * das Ende (alles ab von_ms) und den ganzen Puffer. Ein Bereich mitten im Puffer wird nicht entfernt (die Sample-Tabelle
 * kennt keine Luecken); der Aufrufer sieht das an buffered. Rueckgabe: Bytes, die danach wieder frei sind (>= 0), -3 = Kennung. */
int mse_entfernen(int id, uint32_t von_ms, uint32_t bis_ms) {
    if (id < 0 || id >= MSE_MAX || !SB[id].belegt) return -3;
    struct sb* s = &SB[id];
    struct mp4* m = mse_mp4(id);
    if (!m) return 0;
    struct mp4_spur* sp = s->art == MSE_VIDEO ? &m->video : &m->audio;
    uint32_t a, b;
    if (!mse_bereich(id, &a, &b)) return 0;
    if (bis_ms <= von_ms) return 0;
    int vorn = von_ms <= a, hinten = bis_ms >= b;
    if (hinten && !vorn) mp4_hinten_entfernen(m, sp, von_ms);
    else if (vorn) {
        if (hinten) mp4_vorn_entfernen(sp, 0xFFFFFFFFu);    /* alles */
        else mp4_vorn_entfernen(sp, bis_ms);
        /* Platz im Ringpuffer: bis zum ersten behaltenen Sample, aber nie hinter die Lesestelle fuer Fragmente */
        uint64_t neu_lo = s->lo;
        if (sp->erste >= sp->n) neu_lo = m->frag_pos;
        else { uint64_t v = s->lo + (uint32_t)(sp->pos[sp->fest ? sp->erste % sp->kap : sp->erste] - (uint32_t)s->lo); neu_lo = v; }
        if (neu_lo > m->frag_pos) neu_lo = m->frag_pos;
        if (neu_lo > s->lo) s->lo = neu_lo;
    }
    return (int)(s->cap - (uint32_t)(s->n - s->lo));
}
