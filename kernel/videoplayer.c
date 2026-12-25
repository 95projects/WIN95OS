/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "par.h"
#include "videoplayer.h"
#include "h264.h"
#include "mp4.h"
#include "aac.h"
#include "vp9.h"
#include "av1yuv.h"
#include "opusdec.h"
#include "audio.h"
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "dialog.h"
#include "task.h"
#include "timer.h"
#include "string.h"
#include "heap.h"
#include "vfs.h"
#include "mse.h"
#include "vidstream.h"
#include "browserbild.h"
#include "smp_lock.h"
#include "serial.h"
#include "programme.h"
#include "version.h"

/* Siehe videoplayer.h. */

enum vp_status { VP_LEER = 0, VP_LAEDT, VP_BEREIT, VP_SPIELT, VP_PAUSE, VP_FERTIG, VP_FEHLER };

#define VP_STEUER_H 84

static int vp_win = -1;
WM_ID_REG(vp_win)
static char vp_pfad[VFS_MAX_PATH] = "";
static char vp_name[64] = "";
static char vp_fehler[96] = "";
static volatile int vp_status = VP_LEER;
static volatile int vp_soll_pause = 0, vp_soll_stop = 0, vp_task_laeuft = 0;
static volatile int vp_seek_ms = -1;
static volatile uint32_t vp_pos_ms = 0, vp_dauer_ms = 0;
static volatile int vp_details = 0;
static volatile int vp_seite = 0;        /* 1 = Wiedergabe im Seitenfenster des Browsers (kein eigenes Fenster) */
static volatile uint32_t vp_bilder = 0, vp_verworfen = 0, vp_dec_ticks = 0, vp_neu = 0;
static int vp_vw = 0, vp_vh = 0;          /* Videogroesse (aus dem Container) */
static int vp_fd = -1;
static volatile int vp_io_lock = 0;      /* beide Tasks lesen aus derselben Datei */

/* Ton: eigener Task; seine Schreibposition ist die Uhr, nach der die Bilder gezeigt werden */
static struct mp4* vp_m = 0;            /* Quelle fuer den Ton (bei Dateien dasselbe wie das Video) */
static int vp_strom = 0;               /* 1 = Quelle ist ein HTTP-Strom (Pfad "strom:", siehe vidstream.c) */
static int vp_mse = 0;                  /* 1 = Quelle ist MediaSource des Browsers (Pfad "mse:") */
static volatile int vp_wartet = 0;      /* wartet auf Daten der Seite */
static volatile int vp_schleife = 0;   /* loop: am Ende nahtlos von vorn (nur Dateien/Strome, nicht MSE) */
static volatile int vp_lautst = 100;   /* 0..100 (Stumm = 0), Etappe 6 */
static volatile int vp_audio_laeuft = 0, vp_audio_aktiv = 0, vp_audio_stop = 0, vp_audio_seek = -1;
static volatile uint32_t vp_audio_ms = 0, vp_audio_lat = 150;
static char vp_ton_text[64] = "";
static const char* volatile vp_hinweis = 0;   /* steht statt "Wird abgespielt", z. B. bei abgebrochenen AVI-Dateien */

/* Zwei Bildpuffer (0x00RRGGBB), die Task schreibt in den hinteren, zeigt dann um */
static uint32_t* vp_rgb[2] = { 0, 0 };
static int vp_rgb_cap = 0;
static volatile int vp_vorn = -1;
static int vp_bw = 0, vp_bh = 0;
static uint32_t* vp_skal = 0; static int vp_skal_cap = 0;

static void text_kopieren(char* z, const char* q, int max) { int i = 0; if (q) while (q[i] && i < max - 1) { z[i] = q[i]; i++; } z[i] = 0; }

static void zeit_format(uint32_t ms, char* out) {
    uint32_t s = ms / 1000u, m = s / 60u, h = m / 60u; s %= 60u; m %= 60u;
    int p = 0;
    if (h) { out[p++] = (char)('0' + (h / 10) % 10); out[p++] = (char)('0' + h % 10); out[p++] = ':'; }
    out[p++] = (char)('0' + m / 10); out[p++] = (char)('0' + m % 10); out[p++] = ':';
    out[p++] = (char)('0' + s / 10); out[p++] = (char)('0' + s % 10); out[p] = 0;
}
static void zahl_text(uint32_t v, char* out) {
    char t[12]; int n = 0; if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    int p = 0; while (n) out[p++] = t[--n]; out[p] = 0;
}

static int vp_lese(void* ctx, uint64_t pos, void* buf, uint32_t n) {
    (void)ctx;
    if (vp_fd < 0) return 1;   /* frueher hier "pos > 2 GB -> Fehler" (32-Bit-Sprung); vfs_seek kann 64 Bit (exFAT: Videos ueber 4 GB) */
    while (__sync_lock_test_and_set(&vp_io_lock, 1)) task_yield();
    int rc = 1;
    if (vfs_seek(vp_fd, (int64_t)pos, 0) >= 0) rc = vfs_read(vp_fd, buf, n) == (int)n ? 0 : 1;
    __sync_lock_release(&vp_io_lock);
    return rc;
}

/* YUV 4:2:0 -> 0x00RRGGBB (ganzzahlig, BT.601 bzw. BT.709 ab 720 Zeilen) */
struct yuv_in { const uint8_t *y, *u, *v; int breite, hoehe, stride_y, stride_c; };
struct yuv_job { const struct yuv_in* b; uint32_t* out; };
static void yuv_zeilen(void* ctx, int von, int bis);
/* Zeilen auf alle Kerne verteilt (par.h: reine Pixelarbeit, keine Sperren) */
static void yuv_nach_rgb(const struct yuv_in* b, uint32_t* out) {
    struct yuv_job j = { b, out };
    par_fuer(b->hoehe, 16, (long)b->breite * b->hoehe * 4, yuv_zeilen, &j);
}
/* AVX2: 8 Pixel je Schritt, gleiche Ganzzahl-Rechnung wie die Schleife unten (bitgleich). Gibt bearbeitete Pixel zurueck. */
#include <immintrin.h>
extern int g_cpu_avx2;
__attribute__((target("avx2"))) static int yuv_zeile_avx2(const uint8_t* py, const uint8_t* pu, const uint8_t* pv, uint32_t* o, int breite, int hd) {
    const __m256i k16 = _mm256_set1_epi32(16), k128 = _mm256_set1_epi32(128), k298 = _mm256_set1_epi32(298), krund = _mm256_set1_epi32(128);
    const __m256i kre = _mm256_set1_epi32(hd ? 459 : 409), kgd = _mm256_set1_epi32(hd ? 55 : 100), kge = _mm256_set1_epi32(hd ? 136 : 208), kbd = _mm256_set1_epi32(hd ? 541 : 516);
    const __m256i null = _mm256_setzero_si256(), k255 = _mm256_set1_epi32(255);
    const __m256i dopp = _mm256_setr_epi32(0, 0, 1, 1, 2, 2, 3, 3);
    int x = 0;
    for (; x + 8 <= breite; x += 8) {
        __m256i yy = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i*)(py + x)));
        uint32_t u4, v4; memcpy(&u4, pu + (x >> 1), 4); memcpy(&v4, pv + (x >> 1), 4);
        __m256i uu = _mm256_permutevar8x32_epi32(_mm256_castsi128_si256(_mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)u4))), dopp);
        __m256i vv = _mm256_permutevar8x32_epi32(_mm256_castsi128_si256(_mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)v4))), dopp);
        __m256i c = _mm256_mullo_epi32(_mm256_sub_epi32(yy, k16), k298);
        __m256i d = _mm256_sub_epi32(uu, k128), e = _mm256_sub_epi32(vv, k128);
        __m256i r = _mm256_srai_epi32(_mm256_add_epi32(_mm256_add_epi32(c, _mm256_mullo_epi32(kre, e)), krund), 8);
        __m256i g = _mm256_srai_epi32(_mm256_add_epi32(_mm256_sub_epi32(_mm256_sub_epi32(c, _mm256_mullo_epi32(kgd, d)), _mm256_mullo_epi32(kge, e)), krund), 8);
        __m256i bl = _mm256_srai_epi32(_mm256_add_epi32(_mm256_add_epi32(c, _mm256_mullo_epi32(kbd, d)), krund), 8);
        r = _mm256_min_epi32(_mm256_max_epi32(r, null), k255);
        g = _mm256_min_epi32(_mm256_max_epi32(g, null), k255);
        bl = _mm256_min_epi32(_mm256_max_epi32(bl, null), k255);
        _mm256_storeu_si256((__m256i*)(o + x), _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(r, 16), _mm256_slli_epi32(g, 8)), bl));
    }
    return x;
}

static void yuv_zeilen(void* ctx, int von, int bis) {
    const struct yuv_in* b = ((struct yuv_job*)ctx)->b; uint32_t* out = ((struct yuv_job*)ctx)->out;
    int hd = b->hoehe >= 720;
    for (int y = von; y < bis; y++) {
        const uint8_t* py = b->y + y * b->stride_y;
        const uint8_t* pu = b->u + (y >> 1) * b->stride_c;
        const uint8_t* pv = b->v + (y >> 1) * b->stride_c;
        uint32_t* o = out + (size_t)y * b->breite;
        int x0 = g_cpu_avx2 ? yuv_zeile_avx2(py, pu, pv, o, b->breite, hd) : 0;
        for (int x = x0; x < b->breite; x++) {
            int c = 298 * ((int)py[x] - 16), d = (int)pu[x >> 1] - 128, e = (int)pv[x >> 1] - 128, r, g, bl;
            if (hd) { r = (c + 459 * e + 128) >> 8; g = (c - 55 * d - 136 * e + 128) >> 8; bl = (c + 541 * d + 128) >> 8; }
            else    { r = (c + 409 * e + 128) >> 8; g = (c - 100 * d - 208 * e + 128) >> 8; bl = (c + 516 * d + 128) >> 8; }
            r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; bl = bl < 0 ? 0 : bl > 255 ? 255 : bl;
            o[x] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
        }
    }
}

static uint32_t uhr_ms(uint64_t t0, uint32_t basis) { return basis + (uint32_t)((timer_get_ticks() - t0) * 10u); }

static uint32_t vp_uhr(uint64_t t0, uint32_t basis) {
    if (vp_audio_aktiv) { int32_t c = (int32_t)vp_audio_ms - (int32_t)vp_audio_lat; return c < 0 ? 0u : (uint32_t)c; }
    return uhr_ms(t0, basis);
}

/* Puffer fuer ein Sample vergroessern (Live: Groessen sind vorab unbekannt) */
static int puffer_sichern(uint8_t** p, uint32_t* cap, uint32_t need) {
    if (need + 16 <= *cap) return 1;
    uint32_t nc = need + 16; if (nc < 65536) nc = 65536;
    uint8_t* n = (uint8_t*)kmalloc(nc);
    if (!n) return 0;
    if (*p) kfree(*p);
    *p = n; *cap = nc;
    return 1;
}
static void warte_ein_bisschen(void) { task_yield(); __asm__ volatile("hlt"); }

static void ton_text(const char* a, const char* b) {
    int p = 0;
    for (int i = 0; a && a[i] && p < (int)sizeof vp_ton_text - 1; i++) vp_ton_text[p++] = a[i];
    for (int i = 0; b && b[i] && p < (int)sizeof vp_ton_text - 1; i++) vp_ton_text[p++] = b[i];
    vp_ton_text[p] = 0;
}

static void vp_audio_entry(void) {
    struct mp4* m = vp_m;
    struct aac* a = 0; struct audio_stream st; int offen = 0;
    uint8_t* buf = 0; int16_t* pcm = 0; uint32_t buf_cap = 0;
    int opus = (m->audio.codec == MP4_C_OPUS);
    struct opusdec* od = 0; int op_skip = 0;
    int rate, nout;
    if (opus) {
        nout = m->audio.kanaele > 1 ? 2 : 1; rate = 48000;
        od = opusdec_neu(nout);
        if (!od) { ton_text("Ton: zu wenig Arbeitsspeicher", 0); goto ende; }
        if (!audio_verfuegbar()) { ton_text("Ton: kein Ausgabegeraet gefunden", 0); goto ende; }
        /* OpusHead (CodecPrivate): Byte 10..11 = Vorlauf in Samples */
        op_skip = (m->audio.konfig && m->audio.konfig_len >= 12) ? (m->audio.konfig[10] | (m->audio.konfig[11] << 8)) : 312;
    } else {
        int ot = m->audio.objekttyp;
        if (ot != 0x40 && ot != 0x66 && ot != 0x67 && ot != 0x68) { ton_text("Ton: Format wird nicht unterstuetzt (kein AAC)", 0); goto ende; }
        a = aac_neu();
        if (!a) { ton_text("Ton: zu wenig Arbeitsspeicher", 0); goto ende; }
        if (aac_konfig(a, m->audio.konfig, m->audio.konfig_len)) { ton_text("Ton: ", aac_fehlertext(a)); goto ende; }
        if (!audio_verfuegbar()) { ton_text("Ton: kein Ausgabegeraet gefunden", 0); goto ende; }
        rate = (int)aac_abtastrate(a); nout = aac_kanaele(a);
    }
    int ar = audio_open(&st, (uint32_t)rate, (uint8_t)nout, 16);
    if (ar == -2) { ton_text("Ton: Ausgabe ist belegt", 0); goto ende; }
    if (ar != 0) { ton_text("Ton: Ausgabe nicht moeglich", 0); goto ende; }
    offen = 1;
    static int16_t stille[1024 * 2];
    pcm = (int16_t*)kmalloc(5760 * 2 * sizeof(int16_t));
    if (!pcm || !puffer_sichern(&buf, &buf_cap, 4096)) { ton_text("Ton: zu wenig Arbeitsspeicher", 0); goto ende; }
    {
        const char* bn = audio_backend_name();
        uint32_t ring = (bn[0] == 'A' && bn[1] == 'C') ? 126976u : 61440u;   /* Ringpuffer-Fuellstand der Treiber */
        vp_audio_lat = (uint32_t)(((uint64_t)ring * 1000u) / ((uint64_t)rate * (uint64_t)nout * 2u)) + 8192u * 1000u / (uint32_t)rate;   /* dazu der Ring des Mischers */
    }
    ton_text(opus ? "Ton: Opus, " : "Ton: AAC, ", 0);
    {
        char z[16]; zahl_text((uint32_t)rate, z);
        char t[48]; int p = 0; const char* q = opus ? "Ton: Opus, " : "Ton: AAC, ";
        for (int i = 0; q[i]; i++) t[p++] = q[i];
        for (int i = 0; z[i]; i++) t[p++] = z[i];
        const char* r = nout == 1 ? " Hz, Mono" : " Hz, Stereo";
        for (int i = 0; r[i]; i++) t[p++] = r[i];
        t[p] = 0; ton_text(t, 0);
    }
    uint32_t idx = m->audio.erste, geschrieben = 0, basis_ms = 0;
    if (m->audio.n > m->audio.erste) basis_ms = mp4_dts_ms(&m->audio, m->audio.erste);
    vp_audio_ms = basis_ms; vp_audio_aktiv = 1;
    while (!vp_audio_stop && !vp_soll_stop) {
        if (idx >= m->audio.n && vp_audio_seek < 0) {
            if (m->webm && !m->wb_ende && !vp_mse) { if (audio_write(&st, stille, 256u * (uint32_t)nout * 2u) < 0) break; continue; }   /* WebM: der Videotask liest nach */
            if (vp_schleife && !vp_mse) { if (audio_write(&st, stille, 256u * (uint32_t)nout * 2u) < 0) break; continue; }   /* Schleife: auf den Sprung nach vorn warten */
            if (!vp_mse || mse_ende()) break;
            /* Live: auf Daten warten; die Hardware spielt Stille, die Uhr bleibt stehen */
            if (audio_write(&st, stille, 256u * (uint32_t)nout * 2u) < 0) break;
            continue;
        }
        if (vp_soll_pause) { task_yield(); __asm__ volatile("hlt"); continue; }
        if (vp_audio_seek >= 0) {
            uint32_t s = (uint32_t)vp_audio_seek;
            idx = mp4_suche_zeit(&m->audio, s);
            if (od) { opusdec_zuruecksetzen(od); op_skip = 0; } else aac_zuruecksetzen(a);
            basis_ms = s; geschrieben = 0; vp_audio_ms = s; vp_audio_seek = -1;
            continue;
        }
        if (idx < m->audio.erste) { idx = m->audio.erste; continue; }      /* mit remove() entfernt */
        if (idx >= m->audio.n) continue;
        uint32_t gr = mp4_sample_groesse(&m->audio, idx);
        if (!puffer_sichern(&buf, &buf_cap, gr)) break;
        if (mp4_sample(m, &m->audio, idx, buf)) { if (vp_mse && idx < m->audio.erste) continue; break; }
        int n;
        if (od) {
            n = opusdec_paket(od, buf, (int)gr, pcm, 5760);
            idx++;
            if (n > 0 && op_skip > 0) {
                int w = op_skip < n ? op_skip : n;
                op_skip -= w; n -= w;
                if (n > 0) memmove(pcm, pcm + w * nout, (size_t)n * (size_t)nout * 2u);
                else continue;
            }
            if (n <= 0) { memset(pcm, 0, 960 * 2 * sizeof(int16_t)); n = 960; }
        } else {
            n = aac_dekodieren(a, buf, (int)gr, pcm);
            idx++;
            if (n <= 0) { memset(pcm, 0, 1024 * 2 * sizeof(int16_t)); n = 1024; }   /* defekter Block: Stille, Zeit laeuft weiter */
        }
        { int lv = vp_lautst; if (lv < 100) { int16_t* sp = pcm; int cnt = n * nout; if (lv <= 0) memset(pcm, 0, (size_t)cnt * 2u); else { int g = (lv * lv * 256) / 10000; for (int q = 0; q < cnt; q++) sp[q] = (int16_t)(((int)sp[q] * g) >> 8); } } }   /* quadratische Kennlinie wie in den Browsern */
        if (audio_write(&st, pcm, (uint32_t)n * (uint32_t)nout * 2u) < 0) break;
        geschrieben += (uint32_t)n;
        vp_audio_ms = basis_ms + (uint32_t)(((uint64_t)geschrieben * 1000u) / (uint64_t)rate);
    }
ende:
    vp_audio_aktiv = 0;
    if (offen) audio_close(&st);
    if (buf) kfree(buf);
    if (pcm) kfree(pcm);
    if (a) aac_frei(a);
    if (od) opusdec_frei(od);
    vp_audio_seek = -1;
    vp_audio_laeuft = 0;
    task_exit();
}

static void fehler_setzen(const char* t) { text_kopieren(vp_fehler, t, (int)sizeof vp_fehler); vp_status = VP_FEHLER; }

static void vp_task_ende(void) {
    if (vp_fd >= 0) { vfs_close(vp_fd); vp_fd = -1; }
    vp_task_laeuft = 0;
    task_exit();
}

static uint64_t vp_wb_groesse;      /* Dateigroesse (WebM wird beim Abspielen nachgelesen) */

/* WebM: weitere Cluster einlesen. 0 = nichts mehr / Ende, 1 = ok */
static void wb_nachlesen(struct mp4* m, uint32_t stop_ms) {
    if (!m->webm || m->wb_ende) return;
    int r = webm_weitere(m, vp_wb_groesse, stop_ms);
    if (r <= 0) m->wb_ende = 1;
}

/* ══════════════ AVI mit MJPEG-Bild und PCM-Ton (die Dateien aus dem Programm "Kamera") ══════════════
 * Jedes Bild ist ein ganzes JPEG; ein leerer Block heisst "letztes Bild bleibt stehen". Verzeichnis: idx1; fehlt es
 * (Aufnahme abgebrochen), werden die Bloecke der Reihe nach gelesen, soweit sie vollstaendig sind. */
#define AVI_MAX_EINTRAEGE (1u << 20)
#define AVI_MAX_BILD      (8u * 1024u * 1024u)
struct avi_e { uint64_t off; uint32_t gr, vor; };          /* off: Beginn der Nutzdaten; vor: Ton-Bytes davor */
struct avi_liste { struct avi_e* e; uint32_t n, cap; };
struct avi {
    struct avi_liste v, a;
    uint32_t scale, rate, us_bild, b, h;
    uint32_t ton_rate, ton_bytes;
    uint16_t ton_art, ton_kan, ton_bits;
    int v_nr, a_nr, mjpg, unvollstaendig;
};
static struct avi* vp_avi = 0;

static uint32_t av32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t av16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static int av4(const uint8_t* p, const char* t) { return p[0] == (uint8_t)t[0] && p[1] == (uint8_t)t[1] && p[2] == (uint8_t)t[2] && p[3] == (uint8_t)t[3]; }

static int avi_dazu(struct avi_liste* l, uint64_t off, uint32_t gr, uint32_t vor) {
    if (l->n == l->cap) {
        uint32_t nc = l->cap ? l->cap * 2u : 4096u;
        if (nc > AVI_MAX_EINTRAEGE) return 0;
        struct avi_e* ne = (struct avi_e*)kmalloc((size_t)nc * sizeof *ne);
        if (!ne) return 0;
        if (l->e) { memcpy(ne, l->e, (size_t)l->n * sizeof *ne); kfree(l->e); }
        l->e = ne; l->cap = nc;
    }
    l->e[l->n].off = off; l->e[l->n].gr = gr; l->e[l->n].vor = vor; l->n++;
    return 1;
}
/* Block "NNdc"/"NNdb"/"NNwb" in die passende Liste */
static int avi_block(struct avi* a, const uint8_t* id, uint64_t daten, uint32_t gr) {
    if (id[0] < '0' || id[0] > '9' || id[1] < '0' || id[1] > '9') return 1;
    int nr = (id[0] - '0') * 10 + (id[1] - '0');
    if (nr == a->v_nr && id[2] == 'd') return avi_dazu(&a->v, daten, gr, 0);
    if (nr == a->a_nr && id[2] == 'w' && id[3] == 'b' && a->ton_bytes < 0xF0000000u) {
        if (!avi_dazu(&a->a, daten, gr, a->ton_bytes)) return 0;
        a->ton_bytes += gr;
    }
    return 1;
}
static void avi_kopfdaten(struct avi* a, const uint8_t* d, uint32_t n) {
    uint32_t p = 0; int nr = 0;
    while (p + 8 <= n) {
        uint32_t gr = av32(d + p + 4);
        if (gr > n - p - 8) break;
        if (av4(d + p, "avih") && gr >= 40) a->us_bild = av32(d + p + 8);
        if (av4(d + p, "LIST") && gr >= 4 && av4(d + p + 8, "strl")) {
            const uint8_t* s = d + p + 12; uint32_t sn = gr - 4, q = 0; int art = 0;
            while (q + 8 <= sn) {
                uint32_t g = av32(s + q + 4);
                if (g > sn - q - 8) break;
                const uint8_t* c = s + q + 8;
                if (av4(s + q, "strh") && g >= 32) {
                    if (av4(c, "vids") && a->v_nr < 0) { art = 1; a->v_nr = nr; a->scale = av32(c + 20); a->rate = av32(c + 24); }
                    else if (av4(c, "auds") && a->a_nr < 0) { art = 2; a->a_nr = nr; }
                } else if (av4(s + q, "strf")) {
                    if (art == 1 && g >= 40) {
                        a->b = av32(c + 4); int32_t h = (int32_t)av32(c + 8); a->h = (uint32_t)(h < 0 ? -h : h);
                        a->mjpg = (c[16] | 32) == 'm' && (c[17] | 32) == 'j' && (c[18] | 32) == 'p' && (c[19] | 32) == 'g';
                    } else if (art == 2 && g >= 16) { a->ton_art = av16(c); a->ton_kan = av16(c + 2); a->ton_rate = av32(c + 4); a->ton_bits = av16(c + 14); }
                }
                q += 8 + g + (g & 1);
            }
            nr++;
        }
        p += 8 + gr + (gr & 1);
    }
}
static void avi_frei(struct avi* a) { if (!a) return; if (a->v.e) kfree(a->v.e); if (a->a.e) kfree(a->a.e); kfree(a); }

/* 0 = ok, sonst Meldung */
static const char* avi_oeffnen(struct avi* a, uint64_t groesse) {
    uint8_t h[12];
    a->v_nr = a->a_nr = -1;
    uint64_t pos = 12, movi = 0, movi_ende = 0, idx = 0; uint32_t idx_gr = 0;
    for (int schutz = 0; schutz < 64 && pos + 8 <= groesse; schutz++) {
        if (vp_lese(0, pos, h, 8)) break;
        uint32_t gr = av32(h + 4);
        if (av4(h, "LIST") && pos + 12 <= groesse && !vp_lese(0, pos + 8, h + 8, 4)) {
            if (av4(h + 8, "hdrl") && gr > 4 && gr <= 262144u && pos + 8 + gr <= groesse) {
                uint8_t* d = (uint8_t*)kmalloc(gr - 4);
                if (!d) return "Zu wenig Arbeitsspeicher.";
                if (!vp_lese(0, pos + 12, d, gr - 4)) avi_kopfdaten(a, d, gr - 4);
                kfree(d);
            } else if (av4(h + 8, "movi")) {
                movi = pos + 8;
                if (gr > 4 && pos + 8 + gr <= groesse) movi_ende = pos + 8 + gr;
                else { movi_ende = groesse; a->unvollstaendig = 1; break; }
            }
        } else if (av4(h, "idx1")) {
            idx = pos + 8; idx_gr = gr;
            if ((uint64_t)gr > groesse - idx) { idx_gr = (uint32_t)(groesse - idx); a->unvollstaendig = 1; }
        }
        pos += 8u + (uint64_t)gr + (gr & 1u);
    }
    if (a->v_nr < 0 || !movi) return "AVI-Datei beschaedigt oder ohne Bildspur.";
    if (!a->mjpg) return "AVI: dieses Bildformat wird nicht abgespielt (nur MJPEG).";
    if (!a->b || !a->h || a->b > 4096 || a->h > 4096) return "AVI: ungueltige Bildgroesse.";

    int verzeichnis = 0;
    if (idx && idx_gr >= 16 && !a->unvollstaendig) {
        uint8_t* t = (uint8_t*)kmalloc(16 * 4096);
        if (!t) return "Zu wenig Arbeitsspeicher.";
        uint32_t anzahl = idx_gr / 16u; uint64_t basis = 0;
        if (!vp_lese(0, idx, t, 16)) {                          /* Offsets ab 'movi' (ueblich) oder ab Dateianfang */
            uint8_t k[4];
            uint64_t o = av32(t + 8);
            if (movi + o + 8 <= groesse && !vp_lese(0, movi + o, k, 4) && !memcmp(k, t, 4)) { basis = movi; verzeichnis = 1; }
            else if (o + 8 <= groesse && !vp_lese(0, o, k, 4) && !memcmp(k, t, 4)) { basis = 0; verzeichnis = 1; }
        }
        for (uint32_t i = 0; verzeichnis && i < anzahl; i += 4096u) {
            uint32_t n = anzahl - i < 4096u ? anzahl - i : 4096u;
            if (vp_lese(0, idx + (uint64_t)i * 16u, t, n * 16u)) { a->unvollstaendig = 1; break; }
            for (uint32_t k = 0; k < n; k++) {
                const uint8_t* e = t + k * 16u;
                uint64_t daten = basis + av32(e + 8) + 8u; uint32_t gr = av32(e + 12);
                if (daten > groesse || gr > groesse - daten) { a->unvollstaendig = 1; continue; }
                if (!avi_block(a, e, daten, gr)) { a->unvollstaendig = 1; i = anzahl; break; }
            }
        }
        kfree(t);
    }
    if (!verzeichnis) {                                          /* ohne Verzeichnis: Block fuer Block */
        a->unvollstaendig = 1;
        uint64_t p = movi + 4;
        while (p + 8 <= movi_ende && !vp_soll_stop) {
            if (vp_lese(0, p, h, 8)) break;
            if (av4(h, "LIST")) { p += 12; continue; }
            uint32_t gr = av32(h + 4);
            if (gr > movi_ende - p - 8 || h[0] < 32 || h[0] > 126) break;
            if (!avi_block(a, h, p + 8, gr)) break;
            p += 8u + (uint64_t)gr + (gr & 1u);
        }
    }
    if (!a->v.n) return "AVI: keine vollstaendigen Bilder in der Datei.";
    if (!a->scale || !a->rate || a->rate / a->scale > 240u) {
        a->scale = a->us_bild > 4000u && a->us_bild < 10000000u ? a->us_bild : 33333u;
        a->rate = 1000000u;
    }
    return 0;
}
static uint32_t avi_bild_ms(const struct avi* a, uint32_t i) { return (uint32_t)((uint64_t)i * 1000u * a->scale / a->rate); }

static void vp_avi_ton_entry(void) {
    struct avi* a = vp_avi;
    struct audio_stream st; int offen = 0;
    int16_t* pcm = 0;
    uint32_t block = (uint32_t)a->ton_kan * 2u;
    if (a->ton_art != 1 || a->ton_bits != 16 || a->ton_kan < 1 || a->ton_kan > 2 || a->ton_rate < 8000 || a->ton_rate > 192000) { ton_text("Ton: Format wird nicht unterstuetzt (nur PCM 16 Bit)", 0); goto ende; }
    if (!audio_verfuegbar()) { ton_text("Ton: kein Ausgabegeraet gefunden", 0); goto ende; }
    int ar = audio_open(&st, a->ton_rate, (uint8_t)a->ton_kan, 16);
    if (ar == -2) { ton_text("Ton: Ausgabe ist belegt", 0); goto ende; }
    if (ar != 0) { ton_text("Ton: Ausgabe nicht moeglich", 0); goto ende; }
    offen = 1;
    pcm = (int16_t*)kmalloc(4096);
    if (!pcm) { ton_text("Ton: zu wenig Arbeitsspeicher", 0); goto ende; }
    {
        const char* bn = audio_backend_name();
        uint32_t ring = (bn[0] == 'A' && bn[1] == 'C') ? 126976u : 61440u;
        vp_audio_lat = (uint32_t)(((uint64_t)ring * 1000u) / ((uint64_t)a->ton_rate * block)) + 8192u * 1000u / a->ton_rate;
        char z[16], t[48]; int p = 0; zahl_text(a->ton_rate, z);
        const char* q = "Ton: PCM, "; for (int i = 0; q[i]; i++) t[p++] = q[i];
        for (int i = 0; z[i]; i++) t[p++] = z[i];
        q = a->ton_kan == 1 ? " Hz, Mono" : " Hz, Stereo"; for (int i = 0; q[i]; i++) t[p++] = q[i];
        t[p] = 0; ton_text(t, 0);
    }
    uint32_t i = 0, in = 0, basis_ms = 0, geschrieben = 0;
    vp_audio_ms = 0; vp_audio_aktiv = 1;
    while (!vp_audio_stop && !vp_soll_stop) {
        if (vp_audio_seek >= 0) {
            uint32_t s = (uint32_t)vp_audio_seek;
            uint64_t ziel = (uint64_t)s * a->ton_rate / 1000u * block;
            uint32_t lo = 0, hi = a->a.n;                        /* letzter Block, der nicht hinter dem Ziel beginnt */
            while (lo + 1 < hi) { uint32_t m = (lo + hi) / 2; if (a->a.e[m].vor <= ziel) lo = m; else hi = m; }
            i = lo; in = 0;
            if (a->a.n && ziel > a->a.e[lo].vor) { uint64_t d = ziel - a->a.e[lo].vor; if (d >= a->a.e[lo].gr) { i = lo + 1; } else in = (uint32_t)d; }
            basis_ms = s; geschrieben = 0; vp_audio_ms = s; vp_audio_seek = -1;
            continue;
        }
        if (vp_soll_pause) { task_yield(); __asm__ volatile("hlt"); continue; }
        if (i >= a->a.n) { if (vp_schleife) { task_yield(); __asm__ volatile("hlt"); continue; } break; }
        uint32_t rest = a->a.e[i].gr - in, n = rest < 4096u ? rest : 4096u;
        n -= n % block;
        if (!n) { i++; in = 0; continue; }
        if (vp_lese(0, a->a.e[i].off + in, pcm, n)) break;
        in += n;
        if (in >= a->a.e[i].gr) { i++; in = 0; }
        { int lv = vp_lautst; if (lv < 100) { int g = lv <= 0 ? 0 : (lv * lv * 256) / 10000; for (uint32_t k = 0; k < n / 2; k++) pcm[k] = (int16_t)(((int)pcm[k] * g) >> 8); } }
        if (audio_write(&st, pcm, n) < 0) break;
        geschrieben += n / block;
        vp_audio_ms = basis_ms + (uint32_t)((uint64_t)geschrieben * 1000u / a->ton_rate);
    }
ende:
    vp_audio_aktiv = 0;
    if (offen) audio_close(&st);
    if (pcm) kfree(pcm);
    vp_audio_seek = -1;
    vp_audio_laeuft = 0;
    task_exit();
}

/* ein Bild zeigen: 1 = dekodiert, 0 = defekt, -1 = zu wenig Speicher */
static int avi_zeigen(const struct avi* a, uint32_t i, uint8_t** puf, uint32_t* cap) {
    uint32_t gr = a->v.e[i].gr;
    if (gr < 4 || gr > AVI_MAX_BILD) return 0;
    if (!puffer_sichern(puf, cap, gr)) return -1;
    if (vp_lese(0, a->v.e[i].off, *puf, gr)) return 0;
    int w = 0, h = 0; uint64_t seiten = 0; const char* fe = 0;
    int lt = kernel_lock_ganz_freigeben();       /* Dekodieren rechnet nur im eigenen Puffer: Oberflaeche laeuft weiter */
    uint32_t* px = browserbild_mjpeg_argb(*puf, gr, &w, &h, &seiten, &fe);
    kernel_lock_wieder_holen(lt);
    if (!px) return 0;
    if (w < 1 || h < 1 || w > 4096 || h > 4096) { browserbild_puffer_frei(px, seiten); return 0; }
    int need = w * h;
    if (need > vp_rgb_cap) {
        uint32_t* n0 = (uint32_t*)kmalloc((size_t)need * 4); uint32_t* n1 = (uint32_t*)kmalloc((size_t)need * 4);
        if (!n0 || !n1) { if (n0) kfree(n0); if (n1) kfree(n1); browserbild_puffer_frei(px, seiten); return -1; }
        vp_vorn = -1;
        if (vp_rgb[0]) kfree(vp_rgb[0]);
        if (vp_rgb[1]) kfree(vp_rgb[1]);
        vp_rgb[0] = n0; vp_rgb[1] = n1; vp_rgb_cap = need;
    }
    int hinten = vp_vorn == 0 ? 1 : 0;
    for (int k = 0; k < need; k++) vp_rgb[hinten][k] = px[k] & 0x00FFFFFFu;
    browserbild_puffer_frei(px, seiten);
    vp_bw = w; vp_bh = h; vp_vorn = hinten; vp_neu = 1;
    return 1;
}

static void vp_avi_spielen(uint64_t groesse) {
    uint8_t* puf = 0; uint32_t cap = 0;
    struct avi* a = (struct avi*)kmalloc(sizeof *a);
    if (!a) { fehler_setzen("Zu wenig Arbeitsspeicher."); return; }
    memset(a, 0, sizeof *a);
    const char* f = avi_oeffnen(a, groesse);
    if (f) { fehler_setzen(f); avi_frei(a); return; }
    if (a->unvollstaendig) vp_hinweis = "Datei unvollstaendig: abgespielt wird, was da ist.";
    vp_vw = (int)a->b; vp_vh = (int)a->h;
    vp_dauer_ms = avi_bild_ms(a, a->v.n);
    vp_status = VP_SPIELT; wm_mark_dirty();

    vp_ton_text[0] = 0; vp_audio_aktiv = 0; vp_audio_stop = 0; vp_audio_seek = -1; vp_audio_ms = 0;
    if (a->a.n) {
        vp_avi = a; vp_audio_laeuft = 1;
        if (task_create_kernel("vp_audio", vp_avi_ton_entry) < 0) { vp_audio_laeuft = 0; ton_text("Ton: kein freier Task-Platz", 0); }
        else {
            uint64_t w0 = timer_get_ticks();
            while (vp_audio_laeuft && !vp_audio_aktiv && !vp_soll_stop && timer_get_ticks() - w0 < 150) { task_yield(); __asm__ volatile("hlt"); }
        }
    } else ton_text("Ton: keine Tonspur", 0);

    uint32_t i = 0, basis = 0, pause_start = 0, gut = 0, defekt = 0, max_ticks = 0;
    uint64_t t0 = timer_get_ticks(), summe_ticks = 0;
    int war_audio = 0, pausiert = 0;
    while (!vp_soll_stop) {
        if (vp_soll_pause) {
            if (!pausiert) { pausiert = 1; pause_start = vp_pos_ms; }
            task_yield(); __asm__ volatile("hlt");
            continue;
        }
        if (war_audio && !vp_audio_aktiv) { basis = vp_pos_ms; t0 = timer_get_ticks(); war_audio = 0; }
        if (vp_audio_aktiv) war_audio = 1;
        if (pausiert) { pausiert = 0; basis = pause_start; t0 = timer_get_ticks(); }
        if (vp_seek_ms >= 0) {
            uint32_t s = (uint32_t)vp_seek_ms; vp_seek_ms = -1;
            i = (uint32_t)((uint64_t)s * a->rate / ((uint64_t)a->scale * 1000u));
            if (i >= a->v.n) i = a->v.n - 1;
            { uint32_t k = i; while (k > 0 && a->v.e[k].gr == 0) k--; if (k < i) avi_zeigen(a, k, &puf, &cap); }   /* stehendes Bild an der Zielstelle */
            basis = s; t0 = timer_get_ticks(); vp_pos_ms = s;
            if (vp_audio_aktiv) {
                vp_audio_seek = (int)s;
                while (vp_audio_seek >= 0 && vp_audio_aktiv && !vp_soll_stop) { task_yield(); __asm__ volatile("hlt"); }
            }
        }
        if (i >= a->v.n) {
            if (vp_schleife) { vp_seek_ms = 0; continue; }
            break;
        }
        uint32_t pts = avi_bild_ms(a, i);
        while (!vp_soll_stop && !vp_soll_pause && vp_seek_ms < 0 && vp_uhr(t0, basis) + 5 < pts) {
            if (war_audio && !vp_audio_aktiv) break;
            task_yield(); __asm__ volatile("hlt");
        }
        if (vp_soll_stop) break;
        if (vp_soll_pause || vp_seek_ms >= 0 || (war_audio && !vp_audio_aktiv)) continue;
        uint32_t jetzt = vp_uhr(t0, basis);
        if (a->v.e[i].gr) {
            /* zu spaet und das naechste Bild ist auch schon faellig: auslassen */
            if (jetzt > pts + 100 && i + 1 < a->v.n && jetzt >= avi_bild_ms(a, i + 1) && gut) {
                if (!vp_audio_aktiv && jetzt > pts + 1000) { basis = pts; t0 = timer_get_ticks(); }
                else { vp_verworfen++; i++; continue; }
            }
            uint64_t d0 = timer_get_ticks();
            int r = avi_zeigen(a, i, &puf, &cap);
            if (r < 0) { fehler_setzen("Zu wenig Arbeitsspeicher."); break; }
            if (r > 0) {
                uint32_t dt = (uint32_t)(timer_get_ticks() - d0);
                gut++; vp_bilder++; summe_ticks += dt; if (dt > max_ticks) max_ticks = dt; vp_dec_ticks = dt;
            } else if (++defekt > 30 && !gut) { fehler_setzen("AVI: die Bilder sind nicht lesbar (Datei beschaedigt)."); break; }
            else if (defekt == 1) vp_hinweis = "Datei enthaelt defekte Bilder.";
        }
        vp_pos_ms = pts;
        i++;
    }
    if (vp_status != VP_FEHLER) {
        if (!gut && !vp_soll_stop) fehler_setzen("AVI: die Bilder sind nicht lesbar (Datei beschaedigt).");
        else vp_status = vp_soll_stop ? VP_BEREIT : VP_FERTIG;
    }
    if (vp_audio_laeuft) {
        if (!vp_soll_stop && vp_status != VP_FEHLER) while (vp_audio_laeuft && !vp_soll_stop) { task_yield(); __asm__ volatile("hlt"); }
        vp_audio_stop = 1;
        while (vp_audio_laeuft) { task_yield(); __asm__ volatile("hlt"); }
    }
    vp_avi = 0;
    serial_debug_print("vp-avi: gezeigt "); serial_debug_put_hex(gut, 8);
    serial_debug_print(" ausgelassen "); serial_debug_put_hex(vp_verworfen, 8);
    serial_debug_print(" dekodier-ticks summe "); serial_debug_put_hex(summe_ticks, 8);
    serial_debug_print(" max "); serial_debug_put_hex(max_ticks, 8); serial_debug_print("\n");
    vp_soll_stop = 0; vp_soll_pause = 0;
    if (puf) kfree(puf);
    avi_frei(a);
}

static void vp_task_entry(void) {
    struct mp4* m = 0;
    struct vp9_ctx* vc = 0;
    struct av1_ctx* a1 = 0; uint8_t* a1buf = 0; uint32_t a1cap = 0;
    struct h264_ctx* hc = 0; uint8_t* sbuf = 0; uint32_t sbuf_cap = 0;
    int eigen = 0;      /* m gehoert dem Player (Datei), sonst dem MSE-Modul */
    vp_mse = (vp_pfad[0] == 'm' && vp_pfad[1] == 's' && vp_pfad[2] == 'e' && vp_pfad[3] == ':');
    vp_strom = (vp_pfad[0] == 's' && vp_pfad[1] == 't' && vp_pfad[2] == 'r' && vp_pfad[3] == 'o' && vp_pfad[4] == 'm' && vp_pfad[5] == ':');
    vp_wartet = 0;
    if (vp_strom) {
        m = (struct mp4*)kmalloc(sizeof *m); eigen = 1;
        if (!m) { fehler_setzen("Zu wenig Arbeitsspeicher."); vs_schliessen(); vp_task_ende(); return; }
        vs_stopmarke = &vp_soll_stop;
        while (vs_zustand() == VS_SONDIERT && !vp_soll_stop) warte_ein_bisschen();
        if (vs_zustand() != VS_BEREIT) {
            /* kein Range (der Browser laedt dann die ganze Datei), Fehler oder Abbruch */
            if (vs_zustand() == VS_FEHLER) fehler_setzen(vs_text()); else { vp_status = VP_BEREIT; vp_soll_stop = 0; }
            kfree(m); vs_stopmarke = 0; vp_strom = 0; vp_task_ende(); return;
        }
        vp_wb_groesse = vs_groesse();
        int rc = mp4_oeffnen(m, vs_lese, 0, vs_groesse());
        if (rc) { if (!vp_soll_stop) fehler_setzen(mp4_fehlertext(rc)); else { vp_status = VP_BEREIT; vp_soll_stop = 0; } kfree(m); vs_schliessen(); vs_stopmarke = 0; vp_strom = 0; vp_task_ende(); return; }
    } else if (!vp_mse) {
        m = (struct mp4*)kmalloc(sizeof *m); eigen = 1;
        if (!m) { fehler_setzen("Zu wenig Arbeitsspeicher."); vp_task_ende(); return; }
        vp_fd = vfs_open(vp_pfad);
        if (vp_fd < 0) { fehler_setzen("Datei nicht lesbar."); kfree(m); vp_task_ende(); return; }
        struct vfs_dirent info;
        uint64_t groesse = 0;
        if (vfs_stat(vp_pfad, &info) == 0) groesse = info.groesse;   /* 64 Bit: Videos ueber 4 GB auf exFAT */
        vp_wb_groesse = groesse;
        {   uint8_t sig[12];                        /* AVI hat einen eigenen Weg */
            if (groesse >= 12 && !vp_lese(0, 0, sig, 12) && av4(sig, "RIFF") && av4(sig + 8, "AVI ")) {
                kfree(m);
                vp_avi_spielen(groesse);
                vp_task_ende(); return;
            } }
        int rc = mp4_oeffnen(m, vp_lese, 0, groesse);
        if (rc) { fehler_setzen(mp4_fehlertext(rc)); kfree(m); vp_task_ende(); return; }
    } else {
        int vid = mse_id_art(MSE_VIDEO);
        vp_status = VP_SPIELT; vp_wartet = 1; wm_mark_dirty();
        while (!vp_soll_stop && !(m = mse_mp4(vid))) { vid = mse_id_art(MSE_VIDEO); warte_ein_bisschen(); }
        vp_wartet = 0;
        if (!m) { vp_status = VP_BEREIT; vp_soll_stop = 0; vp_task_ende(); return; }
    }
    uint32_t ep_cur = 0xFFFFFFFFu;       /* Nummer der Epoche (Aufloesung), mit der der Decoder gerade eingestellt ist */
    if (m->video.codec == MP4_C_VP9) {
        vc = vp9_neu();
        if (!vc) { fehler_setzen("Zu wenig Arbeitsspeicher."); goto ende; }
    } else if (m->video.codec == MP4_C_AV1) {
        a1 = av1_neu();
        if (!a1) { fehler_setzen("Zu wenig Arbeitsspeicher."); goto ende; }
        const struct mp4_epoche* e0 = m->video.ep_zaehler ? mp4_epoche(&m->video, m->video.erste) : 0;
        const uint8_t* k0 = e0 ? e0->konfig : m->video.konfig; int kl0 = e0 ? e0->konfig_len : m->video.konfig_len;
        if (k0 && kl0 > 4) av1_konfig(a1, k0 + 4, kl0 - 4);      /* av1C: 4 Kopfbytes, danach Konfigurations-OBUs */
    } else {
        hc = h264_neu();
        const struct mp4_epoche* e0 = m->video.ep_zaehler ? mp4_epoche(&m->video, m->video.erste) : 0;
        const uint8_t* k0 = e0 ? e0->konfig : m->video.konfig; int kl0 = e0 ? e0->konfig_len : m->video.konfig_len;
        if (!hc || !h264_avcc(hc, k0, kl0)) { fehler_setzen("Video-Konfiguration (avcC) unlesbar."); goto ende; }
        if (e0) ep_cur = e0->id;
    }
    if (!puffer_sichern(&sbuf, &sbuf_cap, 65536)) { fehler_setzen("Zu wenig Arbeitsspeicher."); goto ende; }
    vp_vw = m->video.breite; vp_vh = m->video.hoehe;
    vp_dauer_ms = vp_mse ? (mse_dauer() > m->dauer_ms ? mse_dauer() : m->dauer_ms) : m->dauer_ms;
    vp_status = VP_SPIELT;
    wm_mark_dirty();

    struct mp4* ma = m;      /* Tonquelle */
    vp_ton_text[0] = 0; vp_audio_aktiv = 0; vp_audio_stop = 0; vp_audio_seek = -1; vp_audio_ms = 0;
    if (vp_mse) {
        int tid = mse_id_art(MSE_TON);
        ma = 0;
        if (tid >= 0) {
            uint64_t w0 = timer_get_ticks();    /* Init-Segment des Tons: kurz abwarten */
            while (!vp_soll_stop && !(ma = mse_mp4(tid)) && timer_get_ticks() - w0 < 500) warte_ein_bisschen();
        }
    }
    if (ma && ma->audio.vorhanden && (ma->audio.n || vp_mse)) {
        vp_m = ma; vp_audio_laeuft = 1;
        if (task_create_kernel("vp_audio", vp_audio_entry) < 0) { vp_audio_laeuft = 0; ton_text("Ton: kein freier Task-Platz", 0); }
        else {   /* kurz warten, bis der Ton laeuft oder aufgibt - dann steht fest, welche Uhr gilt */
            uint64_t w0 = timer_get_ticks();
            while (vp_audio_laeuft && !vp_audio_aktiv && !vp_soll_stop && timer_get_ticks() - w0 < 150) { task_yield(); __asm__ volatile("hlt"); }
        }
    } else ton_text("Ton: keine Tonspur", 0);

    uint32_t idx = m->video.erste, basis = 0;
    int war_audio = 0, wechsel = 0;
    const struct mp4_epoche* ep_neu = 0;
    uint64_t d0 = 0;
    uint64_t t0 = timer_get_ticks();
    uint32_t pts_tab[256]; uint32_t sample_pts = 0;
    uint32_t erster_pts = 0xFFFFFFFFu; (void)erster_pts;
    uint32_t pause_start = 0; int pausiert = 0;
    int ziel_ms = -1;     /* nach einem Sprung: Bilder davor nicht anzeigen */
    while (1) {
        if (vp_soll_stop) break;
        if (vp_mse) { uint32_t d = mse_dauer() > m->dauer_ms ? mse_dauer() : m->dauer_ms; if (d != vp_dauer_ms) vp_dauer_ms = d; }
        if (idx < m->video.erste) {      /* vom Skript mit remove() entfernt: ab dem ersten vorhandenen Sample weiter */
            idx = m->video.erste; if (vc) vp9_zuruecksetzen(vc); else if (a1) av1_zuruecksetzen(a1); else h264_zuruecksetzen(hc); ep_cur = 0xFFFFFFFFu; wechsel = 0;
            if (idx < m->video.n && vp_seek_ms < 0) vp_seek_ms = (int)mp4_dts_ms(&m->video, idx);
        }
        if (m->webm && !vp_mse && !m->wb_ende && idx + 90 >= m->video.n) wb_nachlesen(m, m->wb_ms + 3000u);
        if (idx >= m->video.n && vp_seek_ms < 0) {
            if (vp_schleife && !vp_mse && (!m->webm || m->wb_ende)) { vp_seek_ms = 0; continue; }
            if (!vp_mse || mse_ende()) break;
            vp_wartet = 1; warte_ein_bisschen(); continue;      /* Live: auf Daten der Seite warten */
        }
        vp_wartet = 0;
        if (vp_soll_pause) {
            if (!pausiert) { pausiert = 1; pause_start = uhr_ms(t0, basis); }
            task_yield(); __asm__ volatile("hlt");
            continue;
        }
        if (war_audio && !vp_audio_aktiv) { basis = vp_pos_ms; t0 = timer_get_ticks(); war_audio = 0; }   /* Tonspur zu Ende: Uhr geht von selbst weiter */
        if (vp_audio_aktiv) war_audio = 1;
        if (pausiert) { pausiert = 0; basis = pause_start; t0 = timer_get_ticks(); }
        if (vp_seek_ms >= 0) {
            uint32_t s = (uint32_t)vp_seek_ms; vp_seek_ms = -1;
            if (m->webm && !vp_mse) while (!m->wb_ende && m->wb_ms < s + 3000u && !vp_soll_stop) wb_nachlesen(m, s + 3000u);
            idx = mp4_suche_sync(&m->video, s);
            if (vc) vp9_zuruecksetzen(vc); else if (a1) av1_zuruecksetzen(a1); else h264_zuruecksetzen(hc); ep_cur = 0xFFFFFFFFu; wechsel = 0;
            basis = s; t0 = timer_get_ticks(); ziel_ms = (int)s;
            vp_pos_ms = s;
            if (vp_audio_aktiv) {
                vp_audio_seek = (int)s;
                while (vp_audio_seek >= 0 && vp_audio_aktiv && !vp_soll_stop) { task_yield(); __asm__ volatile("hlt"); }
            }
        }
        if (idx >= m->video.n) continue;
        if (!wechsel && hc) {
            const struct mp4_epoche* e = m->video.ep_zaehler ? mp4_epoche(&m->video, idx) : 0;
            if (e && e->id != ep_cur) {
                if (ep_cur == 0xFFFFFFFFu) {      /* nach Sprung/Start: sofort umstellen */
                    h264_avcc(hc, e->konfig, e->konfig_len); ep_cur = e->id;
                } else {                          /* Aufloesungswechsel im Strom: erst alle Bilder der alten Aufloesung ausgeben */
                    h264_leeren(hc); wechsel = 1; ep_neu = e;
                }
            }
        }
        d0 = timer_get_ticks();
        if (!wechsel) {
            uint32_t gr = mp4_sample_groesse(&m->video, idx);
            if (!puffer_sichern(&sbuf, &sbuf_cap, gr)) { fehler_setzen("Zu wenig Arbeitsspeicher."); break; }
            if (mp4_sample(m, &m->video, idx, sbuf)) {
                if (vp_soll_stop) break;                           /* Strom: beim Warten auf Daten abgebrochen */
                if (vp_mse && idx < m->video.erste) continue;     /* gerade entfernt */
                fehler_setzen("Lesefehler in der Videodatei."); break;
            }
            sample_pts = mp4_pts_ms(&m->video, idx);
            if (vc) vp9_sample(vc, sbuf, (int)gr);
            else if (a1) av1_sample(a1, sbuf, (int)gr);
            else { h264_sample(hc, sbuf, (int)gr); pts_tab[h264_serial(hc) & 255] = sample_pts; }
            idx++;
        }
        struct yuv_in b;
        for (;;) {
            uint32_t pts;
            if (vc) { struct vp9_bild vb; if (!vp9_ausgabe(vc, &vb)) break; b.y = vb.y; b.u = vb.u; b.v = vb.v; b.breite = vb.breite; b.hoehe = vb.hoehe; b.stride_y = vb.stride_y; b.stride_c = vb.stride_c; pts = sample_pts; }
            else if (a1) {
                struct av1_bild ab; if (!av1_ausgabe(a1, &ab)) break;
                uint32_t need8 = av1yuv_groesse(ab.breite, ab.hoehe);
                if (!puffer_sichern(&a1buf, &a1cap, need8)) { fehler_setzen("Zu wenig Arbeitsspeicher."); goto ende; }
                av1yuv_wandeln(&ab, a1buf);
                int cw8 = (ab.breite + 1) >> 1;
                b.y = a1buf; b.u = a1buf + (size_t)ab.breite * ab.hoehe; b.v = b.u + (size_t)cw8 * ((ab.hoehe + 1) >> 1);
                b.breite = ab.breite; b.hoehe = ab.hoehe; b.stride_y = ab.breite; b.stride_c = cw8; pts = sample_pts;
            }
            else { struct h264_bild hb; if (!h264_ausgabe(hc, &hb)) break; b.y = hb.y; b.u = hb.u; b.v = hb.v; b.breite = hb.breite; b.hoehe = hb.hoehe; b.stride_y = hb.stride_y; b.stride_c = hb.stride_c; pts = pts_tab[hb.serial & 255]; }
            vp_dec_ticks = (uint32_t)(timer_get_ticks() - d0);
            if (ziel_ms >= 0 && (int)pts < ziel_ms) continue;
            ziel_ms = -1;
            /* warten bis zur Anzeigezeit */
            while (!vp_soll_stop && !vp_soll_pause && vp_seek_ms < 0 && vp_uhr(t0, basis) + 5 < pts) { task_yield(); __asm__ volatile("hlt"); }
            if (vp_soll_stop || vp_seek_ms >= 0) break;
            uint32_t jetzt = vp_uhr(t0, basis);
            if (jetzt > pts + 200) {
                if (!vp_audio_aktiv && jetzt > pts + 1000) { basis = pts; t0 = timer_get_ticks(); }   /* Rechner zu langsam: Zeit neu abgleichen statt einzufrieren */
                else { vp_verworfen++; continue; }
            }
            int need = b.breite * b.hoehe;
            if (need > vp_rgb_cap) {
                uint32_t* n0 = (uint32_t*)kmalloc((size_t)need * 4); uint32_t* n1 = (uint32_t*)kmalloc((size_t)need * 4);
                if (!n0 || !n1) { if (n0) kfree(n0); if (n1) kfree(n1); fehler_setzen("Zu wenig Arbeitsspeicher."); goto ende; }
                int alt = vp_vorn; vp_vorn = -1;
                if (vp_rgb[0]) kfree(vp_rgb[0]);
                if (vp_rgb[1]) kfree(vp_rgb[1]);
                vp_rgb[0] = n0; vp_rgb[1] = n1; vp_rgb_cap = need; (void)alt;
            }
            int hinten = vp_vorn == 0 ? 1 : 0;
            yuv_nach_rgb(&b, vp_rgb[hinten]);
            vp_bw = b.breite; vp_bh = b.hoehe;
            vp_vorn = hinten; vp_bilder++; vp_neu = 1;
            vp_pos_ms = pts;
        }
        if (wechsel) {
            wechsel = 0;
            if (ep_neu) { h264_avcc(hc, ep_neu->konfig, ep_neu->konfig_len); ep_cur = ep_neu->id; vp_vw = ep_neu->breite; vp_vh = ep_neu->hoehe; }
        }
        if (vc) { if (vp9_letzter_fehler(vc) && vp_bilder == 0) { fehler_setzen(vp9_fehlertext(vc)); break; } }
        else if (a1) { if (av1_letzter_fehler(a1) && vp_bilder == 0) { fehler_setzen(av1_fehlertext(a1)); break; } }
        else if (h264_letzter_fehler(hc) && vp_bilder == 0) { fehler_setzen(h264_fehlertext(hc)); break; }
    }
    if (vp_status != VP_FEHLER) {
        if (hc) h264_leeren(hc);
        vp_status = vp_soll_stop ? VP_BEREIT : VP_FERTIG;
    }
ende:
    if (vp_audio_laeuft) {
        if (!vp_soll_stop && vp_status != VP_FEHLER) while (vp_audio_laeuft && !vp_soll_stop) { task_yield(); __asm__ volatile("hlt"); }   /* Rest der Tonspur ausspielen */
        vp_audio_stop = 1;
        while (vp_audio_laeuft) { task_yield(); __asm__ volatile("hlt"); }
    }
    vp_soll_stop = 0; vp_soll_pause = 0;
    if (sbuf) kfree(sbuf);
    if (hc) h264_frei(hc);
    if (vc) vp9_frei(vc);
    if (a1) av1_frei(a1);
    if (a1buf) kfree(a1buf);
    if (eigen) { mp4_schliessen(m); kfree(m); }
    if (vp_strom) { vs_schliessen(); vs_stopmarke = 0; }
    vp_mse = 0; vp_strom = 0; vp_wartet = 0;
    vp_task_ende();
}

static void vp_datei_laden(const char* pfad) {
    if (vp_task_laeuft) return;
    vp_hinweis = 0;
    text_kopieren(vp_pfad, pfad, (int)sizeof vp_pfad);
    const char* l = vp_pfad; for (const char* p = vp_pfad; *p; p++) if (*p == '\\' || *p == '/') l = p + 1;
    text_kopieren(vp_name, l, (int)sizeof vp_name);
    vp_status = VP_BEREIT; vp_pos_ms = 0; vp_dauer_ms = 0; vp_bilder = 0; vp_verworfen = 0; vp_vorn = -1; vp_fehler[0] = 0;
    wm_mark_dirty();
}

static void vp_abspielen(void) {
    if (vp_status == VP_PAUSE) { vp_soll_pause = 0; vp_status = VP_SPIELT; return; }
    if ((vp_status == VP_BEREIT || vp_status == VP_FERTIG) && !vp_task_laeuft && vp_pfad[0]) {
        vp_soll_stop = 0; vp_soll_pause = 0; vp_seek_ms = -1; vp_pos_ms = 0; vp_bilder = 0; vp_verworfen = 0;
        vp_task_laeuft = 1; vp_status = VP_LAEDT; vp_hinweis = 0;
        if (task_create_kernel("vp_bg", vp_task_entry) < 0) { vp_task_laeuft = 0; fehler_setzen("Kein freier Task-Platz."); }
    }
}
static void vp_pausieren(void) { if (vp_status == VP_SPIELT) { vp_soll_pause = 1; vp_status = VP_PAUSE; } }
static void vp_stoppen(void) { if (vp_status == VP_SPIELT || vp_status == VP_PAUSE || vp_status == VP_LAEDT) { vp_soll_stop = 1; vp_soll_pause = 0; } }

static void vp_oeffnen_cb(int ok, const char* pfad) { if (ok) vp_datei_laden(pfad); }

static const char* status_text(void) {
    if (vp_hinweis && (vp_status == VP_SPIELT || vp_status == VP_PAUSE || vp_status == VP_FERTIG)) return vp_hinweis;
    switch (vp_status) {
        case VP_LEER: return "Keine Datei geoeffnet.";
        case VP_LAEDT: return "Datei wird gelesen...";
        case VP_BEREIT: return "Bereit.";
        case VP_SPIELT: return vp_wartet ? "Wartet auf Daten der Seite..." : "Wird abgespielt...";
        case VP_PAUSE: return "Angehalten.";
        case VP_FERTIG: return "Fertig.";
        case VP_FEHLER: return vp_fehler;
        default: return "";
    }
}

static void vp_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int32_t vh = (int32_t)h - VP_STEUER_H; if (vh < 16) vh = 16;
    fb_fill_rect(x, y, w, (uint32_t)vh, 0x00000000);
    int vorn = vp_vorn;
    if (vorn >= 0 && vp_rgb[vorn] && vp_bw > 0 && vp_bh > 0) {
        int sw = (int)w, sh = (int)((int64_t)vp_bh * sw / vp_bw);
        if (sh > vh) { sh = vh; sw = (int)((int64_t)vp_bw * sh / vp_bh); }
        if (sw < 1) sw = 1;
        if (sh < 1) sh = 1;
        if (sw * sh > vp_skal_cap) {
            if (vp_skal) kfree(vp_skal);
            vp_skal = (uint32_t*)kmalloc((size_t)sw * sh * 4); vp_skal_cap = vp_skal ? sw * sh : 0;
        }
        if (vp_skal) {
            const uint32_t* src = vp_rgb[vorn];
            for (int yy = 0; yy < sh; yy++) {
                const uint32_t* row = src + (size_t)((int64_t)yy * vp_bh / sh) * vp_bw;
                uint32_t* o = vp_skal + (size_t)yy * sw;
                if (sw == vp_bw) { for (int xx = 0; xx < sw; xx++) o[xx] = row[xx]; }
                else for (int xx = 0; xx < sw; xx++) o[xx] = row[(int64_t)xx * vp_bw / sw];
            }
            fb_blit_rgb((int32_t)x + ((int)w - sw) / 2, (int32_t)y + (vh - sh) / 2, vp_skal, (uint32_t)sw, (uint32_t)sh);
        }
    } else {
        wg_text(x + 12, y + 12, vp_name[0] ? vp_name : "(keine Datei)", 0);
    }
    if (vp_details) {
        char z[48], t[16]; int p;
        const char* kopf = "Video: ";
        p = 0; for (int i = 0; kopf[i]; i++) z[p++] = kopf[i];
        zahl_text((uint32_t)vp_vw, t); for (int i = 0; t[i]; i++) z[p++] = t[i];
        z[p++] = 'x'; zahl_text((uint32_t)vp_vh, t); for (int i = 0; t[i]; i++) z[p++] = t[i];
        z[p] = 0;
        fb_fill_rect(x + 4, y + 4, 330, 66, WG_HINTERGRUND);
        wg_text(x + 8, y + 6, z, 0);
        p = 0; const char* a = "Bilder: "; for (int i = 0; a[i]; i++) z[p++] = a[i];
        zahl_text(vp_bilder, t); for (int i = 0; t[i]; i++) z[p++] = t[i]; z[p] = 0;
        wg_text(x + 8, y + 20, z, 0);
        p = 0; a = "Verworfen: "; for (int i = 0; a[i]; i++) z[p++] = a[i];
        zahl_text(vp_verworfen, t); for (int i = 0; t[i]; i++) z[p++] = t[i]; z[p] = 0;
        wg_text(x + 8, y + 34, z, 0);
        wg_text(x + 8, y + 48, vp_ton_text[0] ? vp_ton_text : "Ton: -", 0);
    }
    int32_t by2 = (int32_t)h - 8 - WG_KNOPF_H;
    int32_t bar_y = by2 - 8 - 16;
    char za[16], zg[16], zeile[40]; int p = 0;
    zeit_format(vp_pos_ms, za); zeit_format(vp_dauer_ms, zg);
    for (int i = 0; za[i]; i++) zeile[p++] = za[i];
    zeile[p++] = ' '; zeile[p++] = '/'; zeile[p++] = ' ';
    for (int i = 0; zg[i]; i++) zeile[p++] = zg[i];
    zeile[p] = 0;
    wg_text(x + 8, y + bar_y - 18, status_text(), vp_status == VP_FEHLER ? 0 : 1);
    wg_text(x + w - 8 - 8 * (uint32_t)p, y + bar_y - 18, zeile, 1);
    fb_draw_bevel_sunken(x + 8, y + bar_y, w - 16, 16);
    if (vp_dauer_ms > 0) {
        uint32_t f = (uint32_t)(((uint64_t)(w - 20) * (vp_pos_ms > vp_dauer_ms ? vp_dauer_ms : vp_pos_ms)) / vp_dauer_ms);
        if (f) fb_fill_rect(x + 10, y + bar_y + 2, f, 12, 0x00000080);
    }
    int bereit = vp_status == VP_BEREIT || vp_status == VP_FERTIG || vp_status == VP_PAUSE;
    wg_knopf(x + 8,   y + by2, 70, WG_KNOPF_H, "Datei...",  0, !vp_task_laeuft || vp_status == VP_FEHLER);
    wg_knopf(x + 84,  y + by2, 76, WG_KNOPF_H, "Abspielen", 0, bereit);
    wg_knopf(x + 166, y + by2, 70, WG_KNOPF_H, "Pause",     0, vp_status == VP_SPIELT);
    wg_knopf(x + 242, y + by2, 70, WG_KNOPF_H, "Stopp",     0, vp_status == VP_SPIELT || vp_status == VP_PAUSE);
    wg_knopf(x + 318, y + by2, 80, WG_KNOPF_H, vp_details ? "Details <<" : "Details >>", 0, 1);
}

static void vp_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        if (vp_task_laeuft) { vp_soll_stop = 1; vp_soll_pause = 0; }
        wm_destroy_window(id); vp_win = -1; return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy, cx, cy; uint32_t cw, ch;
    wm_client_offset(id, &ox, &oy); wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t by2 = (int32_t)ch - 8 - WG_KNOPF_H, bar_y = by2 - 8 - 16;
    if (wg_knopf_getroffen(8, by2, 70, WG_KNOPF_H, rx, ry)) { if (!vp_task_laeuft || vp_status == VP_FEHLER) dialog_datei_oeffnen("*.MP4;*.M4V;*.MOV;*.WEBM;*.MKV;*.AVI", vp_oeffnen_cb); wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(84, by2, 76, WG_KNOPF_H, rx, ry)) { vp_abspielen(); wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(166, by2, 70, WG_KNOPF_H, rx, ry)) { vp_pausieren(); wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(242, by2, 70, WG_KNOPF_H, rx, ry)) { vp_stoppen(); wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(318, by2, 80, WG_KNOPF_H, rx, ry)) { vp_details = !vp_details; wm_mark_dirty(); return; }
    if (ry >= bar_y && ry < bar_y + 16 && rx >= 8 && rx < (int32_t)cw - 8 && vp_dauer_ms > 0 && (vp_status == VP_SPIELT || vp_status == VP_PAUSE)) {
        vp_seek_ms = (int)(((uint64_t)(rx - 8) * vp_dauer_ms) / (cw - 16));
        wm_mark_dirty();
    }
}

/* Menueleiste: dieselben Befehle wie die Knoepfe */
#define VPM_OEFFNEN 1
#define VPM_ABSPIELEN 2
#define VPM_PAUSE 3
#define VPM_STOPP 4
#define VPM_DETAILS 5
#define VPM_SCHLIESSEN 6
#define VPM_INFO 7
static struct wm_menubar vp_menu = {
    .menu_count = 3,
    .menus = {
        { .title = "Datei", .item_count = 3, .items = {
            { "Oeffnen...", VPM_OEFFNEN, 1, 0 }, { "-", 0, 0, 0 }, { "Schliessen", VPM_SCHLIESSEN, 1, 0 } }},
        { .title = "Wiedergabe", .item_count = 5, .items = {
            { "Abspielen", VPM_ABSPIELEN, 1, 0 }, { "Pause", VPM_PAUSE, 1, 0 }, { "Stopp", VPM_STOPP, 1, 0 },
            { "-", 0, 0, 0 }, { "Details", VPM_DETAILS, 1, 0 } }},
        { .title = "?", .item_count = 1, .items = { { "Info", VPM_INFO, 1, 0 } }},
    }
};
static void vp_menu_klick(int id, int punkt) {
    switch (punkt) {
        case VPM_OEFFNEN: if (!vp_task_laeuft || vp_status == VP_FEHLER) dialog_datei_oeffnen("*.MP4;*.M4V;*.MOV;*.WEBM;*.MKV;*.AVI", vp_oeffnen_cb); break;
        case VPM_ABSPIELEN: vp_abspielen(); break;
        case VPM_PAUSE: vp_pausieren(); break;
        case VPM_STOPP: vp_stoppen(); break;
        case VPM_DETAILS: vp_details = !vp_details; break;
        case VPM_SCHLIESSEN: vp_event(id, WM_EVENT_CLOSE, 0, 0); break;
        case VPM_INFO: programm_hinweis_open("Videoplayer", "Spielt MP4, M4V, MOV, WEBM, MKV und AVI (MJPEG).", "Version " WIN95OS_VERSION, 0); break;
    }
    wm_mark_dirty();
}

void programm_videoplayer_open(void) {
    if (vp_win >= 0) { wm_focus_window(vp_win); return; }
    vp_win = wm_create_window("Videoplayer", 60, 30, 480, 400 + WM_MENUBAR_H, 0);
    if (vp_win >= 0) { wm_set_menubar(vp_win, &vp_menu, vp_menu_klick); wm_set_paint_callback(vp_win, vp_paint); wm_set_event_callback(vp_win, vp_event); }
}
void programm_videoplayer_open_pfad(const char* pfad) {
    vp_seite = 0;
    programm_videoplayer_open();
    vp_datei_laden(pfad);
}
/* Wie open_pfad, startet aber gleich die Wiedergabe (Klick auf ein <video> im Browser). */
void programm_videoplayer_spielen_pfad(const char* pfad) {
    programm_videoplayer_open_pfad(pfad);
    vp_abspielen();
}
void (*videoplayer_seite_neu_fn)(void);
void programm_videoplayer_tick(void) {
    static uint64_t letzte = 0;
    if (vp_win >= 0 && (vp_neu || vp_task_laeuft)) { vp_neu = 0; wm_mark_dirty(); }
    else if (vp_seite && vp_neu) {      /* Seitenfenster: hoechstens alle 30 ms neu zeichnen, die Seite ist teurer als der Player */
        uint64_t t = timer_get_ticks();
        if (t - letzte >= 3) { letzte = t; vp_neu = 0; if (videoplayer_seite_neu_fn) videoplayer_seite_neu_fn(); else wm_mark_dirty(); }
    }
}

/* ---- Steuerung durch den Browser (MediaSource, <video>-Skriptschnittstelle) ---- */
int programm_videoplayer_mse_laeuft(void) { return vp_task_laeuft && vp_mse; }
/* Startet die Wiedergabe der MediaSource-Daten. 1 = laeuft/gestartet, 0 = Player ist mit einer Datei belegt. */
int programm_videoplayer_mse_start(void) {
    if (vp_task_laeuft) return vp_mse;
    vp_seite = 1;
    text_kopieren(vp_pfad, "mse:", (int)sizeof vp_pfad);
    text_kopieren(vp_name, "Video der Webseite", (int)sizeof vp_name);
    vp_status = VP_BEREIT; vp_pos_ms = 0; vp_dauer_ms = 0; vp_bilder = 0; vp_verworfen = 0; vp_vorn = -1; vp_fehler[0] = 0;
    vp_abspielen();
    return 1;
}
void programm_videoplayer_mse_stop(void) { if (vp_task_laeuft && vp_mse) { vp_soll_stop = 1; vp_soll_pause = 0; } }
uint32_t programm_videoplayer_pos_ms(void) { return vp_pos_ms; }
/* 0 aus, 1 wartet auf Daten, 2 spielt, 3 angehalten, 4 zu Ende, 5 Fehler */
int programm_videoplayer_zustand(void) {
    if (vp_status == VP_FEHLER) return 5;
    if (vp_status == VP_FERTIG) return 4;
    if (vp_status == VP_PAUSE) return 3;
    if (vp_status == VP_SPIELT) return vp_wartet ? 1 : 2;
    if (vp_status == VP_LAEDT) return 1;
    return 0;
}
void programm_videoplayer_pause_setzen(int p) {
    if (p) vp_pausieren();
    else if (vp_status == VP_PAUSE) { vp_soll_pause = 0; vp_status = VP_SPIELT; }
}
void programm_videoplayer_springen(uint32_t ms) { if (vp_status == VP_SPIELT || vp_status == VP_PAUSE) vp_seek_ms = (int)ms; }
const char* programm_videoplayer_fehler(void) { return vp_status == VP_FEHLER ? vp_fehler : ""; }

/* ---- Wiedergabe im Seitenfenster des Browsers ---- */
/* Spielt eine Datei, ohne das Playerfenster zu oeffnen; das Bild holt sich der Browser mit programm_videoplayer_bild().
 * 1 = gestartet, 0 = Player ist belegt. */
int programm_videoplayer_seite_spielen_pfad(const char* pfad) {
    if (vp_task_laeuft) return 0;
    vp_seite = 1;
    vp_datei_laden(pfad);
    vp_abspielen();
    return 1;
}
int programm_videoplayer_seite_aktiv(void) { return vp_seite && (vp_task_laeuft || vp_vorn >= 0); }
void programm_videoplayer_seite_stop(void) {
    if (!vp_seite) return;
    if (vp_task_laeuft) { vp_soll_stop = 1; vp_soll_pause = 0; }
    vp_seite = 0; vp_vorn = -1; vp_schleife = 0;
}
/* Aktuelles Bild (0x00RRGGBB) oder 0 */
const uint32_t* programm_videoplayer_bild(int* w, int* h) {
    int v = vp_vorn;
    if (v < 0 || !vp_rgb[v] || vp_bw <= 0 || vp_bh <= 0) return 0;
    *w = vp_bw; *h = vp_bh;
    return vp_rgb[v];
}
uint32_t programm_videoplayer_dauer_ms(void) { return vp_dauer_ms; }
void programm_videoplayer_schleife_setzen(int an) { vp_schleife = an != 0; }
void programm_videoplayer_lautstaerke_setzen(int prozent, int stumm) { if (prozent < 0) prozent = 0; if (prozent > 100) prozent = 100; vp_lautst = stumm ? 0 : prozent; }
/* Klick auf das Video: Pause <-> weiter, nach dem Ende von vorn. 1 = Zustand geaendert */
int programm_videoplayer_seite_umschalten(void) {
    if (!vp_seite) return 0;
    if (vp_status == VP_SPIELT) { vp_pausieren(); return 1; }
    if (vp_status == VP_PAUSE) { vp_soll_pause = 0; vp_status = VP_SPIELT; return 1; }
    if (vp_status == VP_FERTIG || vp_status == VP_BEREIT) { vp_abspielen(); return 1; }
    return 0;
}
