/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Linux-Programme: Ton ueber die ALSA-Kernelschnittstelle (Dez 2026).
 *
 * Geraete: /dev/snd/controlC0 (Karte "Win95OS") und /dev/snd/pcmC0D0p (Wiedergabe). libasound aus dem Linux-Abbild
 * spricht sie direkt an; Programme mit PulseAudio/PipeWire-Ausgabe fallen ohne laufenden Server meist auf ALSA zurueck
 * (SDL, Chromium/Electron, viele Spiele). Ohne Eintrag in /usr/share/alsa/cards gilt "default" = plug:hw:0, d. h.
 * libasound rechnet Formate, Kanaele und Raten selbst um.
 *
 * Was das Geraet kann: Wiedergabe, Zugriff RW_INTERLEAVED (write/WRITEI), Formate U8, S16_LE, S32_LE, FLOAT_LE,
 * 1-2 Kanaele, 8000-96000 Hz. Jede Oeffnung bekommt einen eigenen Strom im Kernel-Mischer (audio.c) - mehrere Programme
 * gleichzeitig gehen also ohne dmix. Nicht da: Aufnahme (pcmC0D0c), mmap-Zugriff (libasound weicht auf SYNC_PTR aus),
 * Mixer-Elemente (amixer zeigt nichts; die Lautstaerke regelt Win95OS), 32-Bit-Programme (deren Strukturen sind anders).
 *
 * Zeiger wie im Linux-Kernel: appl = vom Programm geschrieben, hw = an den Kernel-Mischer uebergeben. Eine eigene
 * Aufgabe ("alsapumpe") schiebt alle 10 ms nach, auch wenn das Programm gerade schlaeft. Ein Unterlauf fuehrt nicht zu
 * XRUN: es klingt kurz still, dann geht es weiter (Programme muessen nichts wiederherstellen). */
#include "linux_snd.h"
#include "audio.h"
#include "audio_mix.h"
#include "heap.h"
#include "string.h"
#include "task.h"
#include "timer.h"
#include "spinlock.h"

#define E_BADFD 77
#define E_INVAL 22
#define E_AGAIN 11
#define E_INTR 4
#define E_NOTTY 25
#define E_NXIO 6
#define E_NOMEM 12
#define E_NOENT 2

enum { ST_OPEN = 0, ST_SETUP, ST_PREPARED, ST_RUNNING, ST_XRUN, ST_DRAINING, ST_PAUSED };
enum { P_ACCESS = 0, P_FORMAT = 1, P_SUBFORMAT = 2, P_SAMPLE_BITS = 8, P_FRAME_BITS, P_CHANNELS, P_RATE, P_PERIOD_TIME, P_PERIOD_SIZE,
       P_PERIOD_BYTES, P_PERIODS, P_BUFFER_TIME, P_BUFFER_SIZE, P_BUFFER_BYTES, P_TICK_TIME };
#define F_U8 1
#define F_S16 2
#define F_S32 10
#define F_FLOAT 14
#define ACC_RW_I 3
#define INFO_GERAET (0x00000100u /* INTERLEAVED */ | 0x00080000u /* PAUSE */ | 0x00000010u /* BATCH */)

struct lsnd {
    int art;                    /* 1 control, 2 pcm */
    int zustand;
    int format, kan, fb;        /* fb: Bytes je Frame im Format des Programms */
    uint32_t rate;
    uint64_t puffer, periode;
    uint64_t avail_min, start_thr, stop_thr, boundary;
    int16_t* ring;              /* puffer Frames, kan Kanaele, 16 Bit */
    uint64_t appl, hw;
    struct audio_stream st; int st_offen;
    uint64_t k_gesendet, k_echt_bis;
    uint64_t virt_ms;
    uint64_t trigger_ms;
    int tstamp_typ;
    struct lsnd* next;
};

static struct spinlock lsnd_sperre = SPINLOCK_INIT("lsnd");
static struct lsnd* lsnd_liste;
static volatile int pumpe_laeuft;

static uint64_t ms_jetzt(void) { return timer_get_ticks() * 10; }
static uint32_t fmt_bits(int f) { return f == F_U8 ? 8 : f == F_S16 ? 16 : 32; }

int lsnd_pfad(const char* n) {
    if (!strcmp(n, "/dev/snd/controlC0")) return 1;
    if (!strcmp(n, "/dev/snd/pcmC0D0p")) return 2;
    return 0;
}

/* ───── Weiterschieben in den Kernel-Mischer (Sperre gehalten) ───── */
static uint64_t echt_im_kernel(struct lsnd* s) {
    if (!s->st_offen) return 0;
    int frei = audio_frei_frames(&s->st);
    if (frei < 0) return 0;
    uint64_t wartet = (uint64_t)(AMX_RING - frei);
    uint64_t verbraucht = s->k_gesendet > wartet ? s->k_gesendet - wartet : 0;
    return s->k_echt_bis > verbraucht ? s->k_echt_bis - verbraucht : 0;
}
static void pumpen(struct lsnd* s) {
    if (s->art != 2 || !s->ring) return;
    if (s->zustand != ST_RUNNING && s->zustand != ST_DRAINING) return;
    uint64_t offen = s->appl - s->hw;
    if (s->st_offen && audio_frei_frames(&s->st) < 0) { audio_abbrechen(&s->st); s->st_offen = 0; s->k_gesendet = s->k_echt_bis = 0; }
    if (!s->st_offen) {   /* keine Tonhardware: im Takt der Zeit "abspielen", damit niemand ewig wartet */
        uint64_t t = ms_jetzt();
        if (!s->virt_ms) s->virt_ms = t;
        uint64_t n = (t - s->virt_ms) * s->rate / 1000;
        if (n) { if (n > offen) n = offen; s->hw += n; s->virt_ms = t; }
        return;
    }
    s->virt_ms = 0;
    uint64_t blk = (uint64_t)s->rate * AMX_BLK / 48000 + 64;   /* etwas mehr als ein Mischerblock in der Rate des Stroms */
    uint64_t ziel = (uint64_t)s->rate / 20 + blk;              /* ~50 ms + ein Block Vorrat im Mischer */
    int frei = audio_frei_frames(&s->st);
    uint64_t wartet = (uint64_t)(AMX_RING - frei);
    uint64_t n = offen;
    if (n > (uint64_t)frei) n = (uint64_t)frei;
    if (wartet >= ziel) n = 0; else if (n > ziel - wartet) n = ziel - wartet;
    while (n) {
        uint64_t pos = s->hw % s->puffer;
        uint64_t k = s->puffer - pos; if (k > n) k = n;
        if (audio_write(&s->st, s->ring + pos * (uint64_t)s->kan, (uint32_t)(k * (uint64_t)s->kan * 2)) != 0) break;
        s->hw += k; s->k_gesendet += k; s->k_echt_bis = s->k_gesendet; n -= k;
    }
    /* Rest unter einem Mischerblock: der Mischer spielt einen offenen Strom nur in vollen Bloecken - mit Stille nachschieben */
    if (s->appl == s->hw && echt_im_kernel(s) && wartet < 2 * blk) {
        static const int16_t stille[2 * 256];
        uint64_t r = blk;
        while (r && audio_frei_frames(&s->st) >= 256) { uint64_t k = r > 256 ? 256 : r; if (audio_write(&s->st, stille, (uint32_t)(k * (uint64_t)s->kan * 2)) != 0) break; s->k_gesendet += k; r -= k; }
    }
}
static void pumpe_task(void) {
    for (;;) {
        task_warten_anmelden(&lsnd_liste, lsnd_liste ? 1 : 50);
        task_warten_schlafen();
        unsigned long f = spin_lock_irqsave(&lsnd_sperre);
        for (struct lsnd* s = lsnd_liste; s; s = s->next) pumpen(s);
        spin_unlock_irqrestore(&lsnd_sperre, f);
    }
}

struct lsnd* lsnd_oeffnen(int art, int* fehler) {
    if (art == 2 && !audio_verfuegbar()) { *fehler = -E_NOENT; return 0; }   /* ohne Tonhardware gibt es kein Wiedergabegeraet */
    struct lsnd* s = (struct lsnd*)kmalloc(sizeof *s);
    if (!s) { *fehler = -E_NOMEM; return 0; }
    memset(s, 0, sizeof *s);
    s->art = art; s->zustand = ST_OPEN;
    if (art == 2) {
        unsigned long f = spin_lock_irqsave(&lsnd_sperre);
        s->next = lsnd_liste; lsnd_liste = s;
        int start = !pumpe_laeuft; pumpe_laeuft = 1;
        spin_unlock_irqrestore(&lsnd_sperre, f);
        if (start && task_create_kernel_systemraum("alsapumpe", pumpe_task, 0) < 0) pumpe_laeuft = 0;
    }
    *fehler = 0;
    return s;
}
static void strom_zu(struct lsnd* s) {
    if (s->st_offen) { audio_abbrechen(&s->st); s->st_offen = 0; }
    s->k_gesendet = s->k_echt_bis = 0;
}
void lsnd_schliessen(struct lsnd* s) {
    if (!s) return;
    unsigned long f = spin_lock_irqsave(&lsnd_sperre);
    for (struct lsnd** p = &lsnd_liste; *p; p = &(*p)->next) if (*p == s) { *p = s->next; break; }
    spin_unlock_irqrestore(&lsnd_sperre, f);
    strom_zu(s);
    if (s->ring) kfree(s->ring);
    kfree(s);
}

/* ───── hw_params: Verfeinerung wie im Linux-Kernel (sound/core/pcm_lib.c) ───── */
#define IV_OMIN 1u
#define IV_OMAX 2u
#define IV_INT 4u
#define IV_LEER 8u
typedef struct { uint32_t min, max, fl; } iv_t;
#define HP_MASKE(p, i) ((uint32_t*)((p) + 4 + (i) * 32))
#define HP_IV(p, i) ((iv_t*)((p) + 260 + ((i) - 8) * 12))
#define HP_RMASK(p) (*(uint32_t*)((p) + 512))
#define HP_CMASK(p) (*(uint32_t*)((p) + 516))
#define HP_INFO(p) (*(uint32_t*)((p) + 520))
#define HP_MSBITS(p) (*(uint32_t*)((p) + 524))
#define HP_RNUM(p) (*(uint32_t*)((p) + 528))
#define HP_RDEN(p) (*(uint32_t*)((p) + 532))
#define HP_FIFO(p) (*(uint64_t*)((p) + 536))
#define HP_GROESSE 608

static int iv_leer(const iv_t* i) { return (i->fl & IV_LEER) || i->min > i->max || (i->min == i->max && (i->fl & (IV_OMIN | IV_OMAX))); }
static int iv_refine(iv_t* i, const iv_t* v) {
    int ch = 0;
    if (iv_leer(i)) return -1;
    if (i->min < v->min) { i->min = v->min; i->fl = (i->fl & ~IV_OMIN) | (v->fl & IV_OMIN); ch = 1; }
    else if (i->min == v->min && !(i->fl & IV_OMIN) && (v->fl & IV_OMIN)) { i->fl |= IV_OMIN; ch = 1; }
    if (i->max > v->max) { i->max = v->max; i->fl = (i->fl & ~IV_OMAX) | (v->fl & IV_OMAX); ch = 1; }
    else if (i->max == v->max && !(i->fl & IV_OMAX) && (v->fl & IV_OMAX)) { i->fl |= IV_OMAX; ch = 1; }
    if (!(i->fl & IV_INT) && (v->fl & IV_INT)) { i->fl |= IV_INT; ch = 1; }
    if (i->fl & IV_INT) {
        if (i->fl & IV_OMIN) { i->min++; i->fl &= ~IV_OMIN; }
        if (i->fl & IV_OMAX) { i->max--; i->fl &= ~IV_OMAX; }
    } else if (!(i->fl & (IV_OMIN | IV_OMAX)) && i->min == i->max) i->fl |= IV_INT;
    if (iv_leer(i)) { i->fl |= IV_LEER; return -1; }
    return ch;
}
static uint32_t mul32(uint32_t a, uint32_t b) { uint64_t r = (uint64_t)a * b; return r > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)r; }
static uint32_t div32(uint32_t a, uint32_t b, uint32_t* rest) { if (!b) { *rest = 0; return 0xFFFFFFFFu; } *rest = a % b; return a / b; }
static uint32_t muldiv32(uint32_t a, uint32_t b, uint32_t c, uint32_t* rest) {
    uint64_t n = (uint64_t)a * b;
    if (!c) { *rest = 0; return 0xFFFFFFFFu; }
    uint64_t q = n / c; *rest = (uint32_t)(n % c);
    if (q > 0xFFFFFFFFu) { *rest = 0; return 0xFFFFFFFFu; }
    return (uint32_t)q;
}
static void iv_mul(const iv_t* a, const iv_t* b, iv_t* c) {
    c->fl = 0;
    c->min = mul32(a->min, b->min); if ((a->fl | b->fl) & IV_OMIN) c->fl |= IV_OMIN;
    c->max = mul32(a->max, b->max); if ((a->fl | b->fl) & IV_OMAX) c->fl |= IV_OMAX;
    if ((a->fl & IV_INT) && (b->fl & IV_INT)) c->fl |= IV_INT;
}
static void iv_div(const iv_t* a, const iv_t* b, iv_t* c) {
    uint32_t r; c->fl = 0;
    c->min = div32(a->min, b->max, &r); if (r || (a->fl & IV_OMIN) || (b->fl & IV_OMAX)) c->fl |= IV_OMIN;
    if (b->min > 0) { c->max = div32(a->max, b->min, &r); if (r) { c->max++; c->fl |= IV_OMAX; } else if ((a->fl & IV_OMAX) || (b->fl & IV_OMIN)) c->fl |= IV_OMAX; }
    else c->max = 0xFFFFFFFFu;
}
static void iv_muldivk(const iv_t* a, const iv_t* b, uint32_t k, iv_t* c) {
    uint32_t r; c->fl = 0;
    c->min = muldiv32(a->min, b->min, k, &r); if (r || ((a->fl | b->fl) & IV_OMIN)) c->fl |= IV_OMIN;
    c->max = muldiv32(a->max, b->max, k, &r); if (r) { c->max++; c->fl |= IV_OMAX; } else if ((a->fl | b->fl) & IV_OMAX) c->fl |= IV_OMAX;
}
static void iv_mulkdiv(const iv_t* a, uint32_t k, const iv_t* b, iv_t* c) {
    uint32_t r; c->fl = 0;
    c->min = muldiv32(a->min, k, b->max, &r); if (r || (a->fl & IV_OMIN) || (b->fl & IV_OMAX)) c->fl |= IV_OMIN;
    if (b->min > 0) { c->max = muldiv32(a->max, k, b->min, &r); if (r) { c->max++; c->fl |= IV_OMAX; } else if ((a->fl & IV_OMAX) || (b->fl & IV_OMIN)) c->fl |= IV_OMAX; }
    else c->max = 0xFFFFFFFFu;
}
static int iv_single(const iv_t* i) { return !iv_leer(i) && (i->min == i->max || (i->min + 1 == i->max && (i->fl & (IV_OMIN | IV_OMAX)))); }
static uint32_t iv_wert(const iv_t* i) { return (i->fl & IV_OMIN) ? i->min + 1 : i->min; }

static int maske_leer(const uint32_t* m) { for (int i = 0; i < 8; i++) if (m[i]) return 0; return 1; }
static int maske_und(uint32_t* m, const uint32_t* v) { int ch = 0; for (int i = 0; i < 8; i++) { uint32_t n = m[i] & v[i]; if (n != m[i]) { m[i] = n; ch = 1; } } return maske_leer(m) ? -1 : ch; }

/* Regel anwenden: ziel = ergebnis; changed-Bit setzen */
static int regel(uint8_t* p, int ziel, const iv_t* e, int* geaendert) {
    int r = iv_refine(HP_IV(p, ziel), e);
    if (r < 0) return -1;
    if (r) { HP_CMASK(p) |= 1u << ziel; *geaendert = 1; }
    return 0;
}
static int hp_verfeinern(uint8_t* p) {
    /* Geraetegrenzen */
    uint32_t acc[8] = { 1u << ACC_RW_I }, fmt[8] = { (1u << F_U8) | (1u << F_S16) | (1u << F_S32) | (1u << F_FLOAT) }, sub[8] = { 1u };
    int r;
    if ((r = maske_und(HP_MASKE(p, P_ACCESS), acc)) < 0) return -E_INVAL; if (r) HP_CMASK(p) |= 1u << P_ACCESS;
    if ((r = maske_und(HP_MASKE(p, P_FORMAT), fmt)) < 0) return -E_INVAL; if (r) HP_CMASK(p) |= 1u << P_FORMAT;
    if ((r = maske_und(HP_MASKE(p, P_SUBFORMAT), sub)) < 0) return -E_INVAL; if (r) HP_CMASK(p) |= 1u << P_SUBFORMAT;
    static const struct { int p; iv_t v; } grenzen[] = {
        { P_SAMPLE_BITS, { 8, 32, IV_INT } }, { P_FRAME_BITS, { 8, 64, IV_INT } }, { P_CHANNELS, { 1, 2, IV_INT } }, { P_RATE, { 8000, 96000, IV_INT } },
        { P_PERIOD_SIZE, { 16, 0xFFFFFFFFu, IV_INT } }, { P_PERIOD_BYTES, { 64, 256 * 1024, IV_INT } }, { P_PERIODS, { 2, 1024, IV_INT } },
        { P_BUFFER_SIZE, { 32, 0xFFFFFFFFu, IV_INT } }, { P_BUFFER_BYTES, { 128, 1024 * 1024, IV_INT } },
        { P_PERIOD_TIME, { 0, 0xFFFFFFFFu, 0 } }, { P_BUFFER_TIME, { 0, 0xFFFFFFFFu, 0 } }, { P_TICK_TIME, { 0, 0xFFFFFFFFu, 0 } } };
    int g = 0;
    for (unsigned i = 0; i < sizeof grenzen / sizeof grenzen[0]; i++) if (regel(p, grenzen[i].p, &grenzen[i].v, &g) < 0) return -E_INVAL;
    /* Beziehungen, bis sich nichts mehr aendert */
    for (int runde = 0; runde < 64; runde++) {
        int ch = 0; iv_t t;
        /* SAMPLE_BITS <-> FORMAT */
        uint32_t m = HP_MASKE(p, P_FORMAT)[0]; uint32_t bmin = 32, bmax = 8;
        for (int f = 0; f < 32; f++) if (m & (1u << f)) { uint32_t b = fmt_bits(f); if (b < bmin) bmin = b; if (b > bmax) bmax = b; }
        t.min = bmin; t.max = bmax; t.fl = IV_INT; if (regel(p, P_SAMPLE_BITS, &t, &ch) < 0) return -E_INVAL;
        { iv_t* sb = HP_IV(p, P_SAMPLE_BITS); uint32_t neu = 0;
          for (int f = 0; f < 32; f++) if (m & (1u << f)) { uint32_t b = fmt_bits(f); if (b >= iv_wert(sb) && b <= sb->max) neu |= 1u << f; }
          if (!neu) return -E_INVAL; if (neu != m) { HP_MASKE(p, P_FORMAT)[0] = neu; HP_CMASK(p) |= 1u << P_FORMAT; ch = 1; } }
        iv_mul(HP_IV(p, P_SAMPLE_BITS), HP_IV(p, P_CHANNELS), &t); if (regel(p, P_FRAME_BITS, &t, &ch) < 0) return -E_INVAL;
        iv_div(HP_IV(p, P_FRAME_BITS), HP_IV(p, P_CHANNELS), &t); if (regel(p, P_SAMPLE_BITS, &t, &ch) < 0) return -E_INVAL;
        iv_div(HP_IV(p, P_FRAME_BITS), HP_IV(p, P_SAMPLE_BITS), &t); if (regel(p, P_CHANNELS, &t, &ch) < 0) return -E_INVAL;
        iv_mulkdiv(HP_IV(p, P_PERIOD_SIZE), 1000000, HP_IV(p, P_PERIOD_TIME), &t); if (regel(p, P_RATE, &t, &ch) < 0) return -E_INVAL;
        iv_mulkdiv(HP_IV(p, P_BUFFER_SIZE), 1000000, HP_IV(p, P_BUFFER_TIME), &t); if (regel(p, P_RATE, &t, &ch) < 0) return -E_INVAL;
        iv_div(HP_IV(p, P_BUFFER_SIZE), HP_IV(p, P_PERIODS), &t); if (regel(p, P_PERIOD_SIZE, &t, &ch) < 0) return -E_INVAL;
        iv_muldivk(HP_IV(p, P_PERIOD_BYTES), &(iv_t){ 8, 8, IV_INT }, 1, &t); { iv_t u; iv_div(&t, HP_IV(p, P_FRAME_BITS), &u); if (regel(p, P_PERIOD_SIZE, &u, &ch) < 0) return -E_INVAL; }
        iv_muldivk(HP_IV(p, P_PERIOD_TIME), HP_IV(p, P_RATE), 1000000, &t); if (regel(p, P_PERIOD_SIZE, &t, &ch) < 0) return -E_INVAL;
        iv_div(HP_IV(p, P_BUFFER_SIZE), HP_IV(p, P_PERIOD_SIZE), &t); if (regel(p, P_PERIODS, &t, &ch) < 0) return -E_INVAL;
        iv_mul(HP_IV(p, P_PERIOD_SIZE), HP_IV(p, P_PERIODS), &t); if (regel(p, P_BUFFER_SIZE, &t, &ch) < 0) return -E_INVAL;
        iv_muldivk(HP_IV(p, P_BUFFER_BYTES), &(iv_t){ 8, 8, IV_INT }, 1, &t); { iv_t u; iv_div(&t, HP_IV(p, P_FRAME_BITS), &u); if (regel(p, P_BUFFER_SIZE, &u, &ch) < 0) return -E_INVAL; }
        iv_muldivk(HP_IV(p, P_BUFFER_TIME), HP_IV(p, P_RATE), 1000000, &t); if (regel(p, P_BUFFER_SIZE, &t, &ch) < 0) return -E_INVAL;
        iv_muldivk(HP_IV(p, P_PERIOD_SIZE), HP_IV(p, P_FRAME_BITS), 8, &t); if (regel(p, P_PERIOD_BYTES, &t, &ch) < 0) return -E_INVAL;
        iv_muldivk(HP_IV(p, P_BUFFER_SIZE), HP_IV(p, P_FRAME_BITS), 8, &t); if (regel(p, P_BUFFER_BYTES, &t, &ch) < 0) return -E_INVAL;
        iv_mulkdiv(HP_IV(p, P_PERIOD_SIZE), 1000000, HP_IV(p, P_RATE), &t); if (regel(p, P_PERIOD_TIME, &t, &ch) < 0) return -E_INVAL;
        iv_mulkdiv(HP_IV(p, P_BUFFER_SIZE), 1000000, HP_IV(p, P_RATE), &t); if (regel(p, P_BUFFER_TIME, &t, &ch) < 0) return -E_INVAL;
        if (!ch) break;
    }
    /* wie fixup_unreferenced_params im Linux-Kernel */
    HP_INFO(p) = INFO_GERAET;
    HP_FIFO(p) = 0;
    if (iv_single(HP_IV(p, P_SAMPLE_BITS))) HP_MSBITS(p) = iv_wert(HP_IV(p, P_SAMPLE_BITS));
    if (iv_single(HP_IV(p, P_RATE))) { HP_RNUM(p) = iv_wert(HP_IV(p, P_RATE)); HP_RDEN(p) = 1; }
    HP_RMASK(p) = 0;
    return 0;
}
static int erstes_bit(const uint32_t* m) { for (int i = 0; i < 256; i++) if (m[i / 32] & (1u << (i % 32))) return i; return -1; }
static void maske_einzeln(uint32_t* m, int b) { for (int i = 0; i < 8; i++) m[i] = 0; m[b / 32] = 1u << (b % 32); }
static int hp_waehlen(uint8_t* p) {
    static const int folge[] = { P_ACCESS, P_FORMAT, P_SUBFORMAT, P_CHANNELS, P_RATE, P_PERIOD_TIME, P_BUFFER_SIZE, P_TICK_TIME };
    for (unsigned k = 0; k < sizeof folge / sizeof folge[0]; k++) {
        int q = folge[k];
        if (q < 8) { int b = erstes_bit(HP_MASKE(p, q)); if (b < 0) return -E_INVAL; maske_einzeln(HP_MASKE(p, q), b); }
        else {
            iv_t* i = HP_IV(p, q);
            if (q == P_BUFFER_SIZE) { uint32_t v = (i->fl & IV_OMAX) ? i->max - 1 : i->max; i->min = i->max = v; }
            else { uint32_t v = iv_wert(i); i->min = i->max = v; }
            i->fl = IV_INT;
        }
        int r = hp_verfeinern(p); if (r < 0) return r;
    }
    return 0;
}

/* ───── Strukturen (x86-64) ───── */
static void ts_aus(uint8_t* o, uint64_t ms) { ((uint64_t*)o)[0] = ms / 1000; ((uint64_t*)o)[1] = (ms % 1000) * 1000000ULL; }
static uint64_t verzoegerung(struct lsnd* s) { return (s->appl - s->hw) + echt_im_kernel(s); }
static void status_fuellen(struct lsnd* s, uint8_t* o) {
    uint64_t jetzt = ms_jetzt();
    memset(o, 0, 152);
    *(int32_t*)(o + 0) = s->zustand;
    ts_aus(o + 8, s->trigger_ms); ts_aus(o + 24, jetzt);
    *(uint64_t*)(o + 40) = s->appl; *(uint64_t*)(o + 48) = s->hw;
    *(int64_t*)(o + 56) = (s->zustand == ST_RUNNING || s->zustand == ST_DRAINING) ? (int64_t)verzoegerung(s) : 0;
    uint64_t avail = s->puffer + s->hw - s->appl;
    *(uint64_t*)(o + 64) = avail; *(uint64_t*)(o + 72) = avail;
    ts_aus(o + 112, jetzt);
}
static void info_fuellen(uint8_t* o) {
    memset(o, 0, 288);
    strcpy((char*)o + 16, "Win95OS"); strcpy((char*)o + 80, "Win95OS"); strcpy((char*)o + 160, "subdevice #0");
    *(uint32_t*)(o + 200) = 1; *(uint32_t*)(o + 204) = 1;
}

/* ───── Daten schreiben ───── */
static int16_t wert16(const uint8_t* q, int format) {
    switch (format) {
        case F_U8: return (int16_t)(((int)q[0] - 128) << 8);
        case F_S16: { int16_t v; memcpy(&v, q, 2); return v; }
        case F_S32: { int32_t v; memcpy(&v, q, 4); return (int16_t)(v >> 16); }
        default: {   /* FLOAT_LE ohne Gleitkomma (der Kernel rechnet ohne SSE): IEEE-754 von Hand */
            uint32_t bits; memcpy(&bits, q, 4);
            int e = (int)((bits >> 23) & 0xFF) - 127;            /* Wert = 1.m * 2^e */
            int32_t v;
            if (e >= 0) v = 32767;                                /* |Wert| >= 1: Vollaussteuerung */
            else if (e < -16) v = 0;
            else v = (int32_t)(((uint64_t)((bits & 0x7FFFFFu) | 0x800000u) * 32767u) >> (23 - e));
            return (bits >> 31) ? (int16_t)-v : (int16_t)v;
        }
    }
}
static void start_pruefen(struct lsnd* s) {
    if (s->zustand == ST_PREPARED && s->appl - s->hw >= (s->start_thr ? s->start_thr : 1)) { s->zustand = ST_RUNNING; s->trigger_ms = ms_jetzt(); }
}
static int64_t daten_schreiben(struct lsnd* s, uint64_t buf, uint64_t frames, const struct lsnd_ctx* c) {
    if (s->zustand == ST_OPEN || s->zustand == ST_SETUP || !s->ring) return -E_BADFD;
    if (!c->ok(c->g, buf, frames * (uint64_t)s->fb)) return -14;
    uint64_t fertig = 0;
    uint8_t roh[1024]; int16_t zw[512];
    while (fertig < frames) {
        unsigned long f = spin_lock_irqsave(&lsnd_sperre);
        pumpen(s);
        uint64_t frei = s->puffer - (s->appl - s->hw);
        spin_unlock_irqrestore(&lsnd_sperre, f);
        if (!frei) {
            if (c->nonblock) break;
            if (s->zustand == ST_PREPARED) { f = spin_lock_irqsave(&lsnd_sperre); s->zustand = ST_RUNNING; s->trigger_ms = ms_jetzt(); spin_unlock_irqrestore(&lsnd_sperre, f); }   /* voller Puffer startet */
            if (c->warten(c->g)) return fertig ? (int64_t)fertig : -E_INTR;
            continue;
        }
        uint64_t n = frames - fertig; if (n > frei) n = frei;
        uint64_t max = sizeof roh / (uint64_t)s->fb; if (n > max) n = max;
        if (n > 512 / (uint64_t)s->kan) n = 512 / (uint64_t)s->kan;
        memcpy(roh, (const void*)(buf + fertig * (uint64_t)s->fb), n * (uint64_t)s->fb);   /* Benutzerspeicher ausserhalb der Sperre lesen */
        uint32_t wb = fmt_bits(s->format) / 8;
        for (uint64_t i = 0; i < n * (uint64_t)s->kan; i++) zw[i] = wert16(roh + i * wb, s->format);
        f = spin_lock_irqsave(&lsnd_sperre);
        for (uint64_t i = 0; i < n; i++) {
            uint64_t pos = (s->appl + i) % s->puffer;
            for (int k = 0; k < s->kan; k++) s->ring[pos * (uint64_t)s->kan + (uint64_t)k] = zw[i * (uint64_t)s->kan + (uint64_t)k];
        }
        s->appl += n;
        start_pruefen(s);
        pumpen(s);
        spin_unlock_irqrestore(&lsnd_sperre, f);
        fertig += n;
    }
    if (!fertig && c->nonblock && frames) return -E_AGAIN;
    return (int64_t)fertig;
}
int64_t lsnd_schreiben(struct lsnd* s, uint64_t buf, uint64_t n, const struct lsnd_ctx* c) {
    if (!s || s->art != 2) return -E_INVAL;
    if (!s->fb) return -E_BADFD;
    int64_t r = daten_schreiben(s, buf, n / (uint64_t)s->fb, c);
    return r > 0 ? r * s->fb : r;
}

int lsnd_bereit(struct lsnd* s) {
    if (!s || s->art != 2) return 0;
    unsigned long f = spin_lock_irqsave(&lsnd_sperre);
    pumpen(s);
    int r;
    uint64_t avail = s->puffer + s->hw - s->appl;
    switch (s->zustand) {
        case ST_RUNNING: case ST_PREPARED: case ST_PAUSED: r = avail >= (s->avail_min ? s->avail_min : 1) ? 4 : 0; break;
        case ST_DRAINING: r = 0; break;
        default: r = 4 | 8; break;
    }
    spin_unlock_irqrestore(&lsnd_sperre, f);
    return r;
}

/* ───── ioctl ───── */
static int64_t pcm_ioctl(struct lsnd* s, uint32_t nr, uint32_t groesse, uint64_t a, const struct lsnd_ctx* c) {
    unsigned long f;
    switch (nr) {
        case 0x00: *(int32_t*)a = (2 << 16) | (0 << 8) | 15; return 0;                     /* PVERSION 2.0.15 */
        case 0x01: if (groesse != 288) return -E_INVAL; info_fuellen((uint8_t*)a); return 0;   /* INFO */
        case 0x02: case 0x03: s->tstamp_typ = *(int32_t*)a; return 0;                       /* TSTAMP, TTSTAMP */
        case 0x04: return 0;                                                                /* USER_PVERSION */
        case 0x10: case 0x11: {                                                             /* HW_REFINE, HW_PARAMS */
            if (groesse != HP_GROESSE) return -E_INVAL;
            uint8_t* p = (uint8_t*)kmalloc(HP_GROESSE); if (!p) return -E_NOMEM;
            memcpy(p, (void*)a, HP_GROESSE);
            int r = hp_verfeinern(p);
            if (!r && nr == 0x11) r = hp_waehlen(p);
            if (!r && nr == 0x11) {
                if (s->zustand != ST_OPEN && s->zustand != ST_SETUP && s->zustand != ST_PREPARED) r = -E_BADFD;
                else {
                    int fmt = erstes_bit(HP_MASKE(p, P_FORMAT));
                    int kan = (int)iv_wert(HP_IV(p, P_CHANNELS));
                    uint32_t rate = iv_wert(HP_IV(p, P_RATE));
                    uint64_t puf = iv_wert(HP_IV(p, P_BUFFER_SIZE)), per = iv_wert(HP_IV(p, P_PERIOD_SIZE));
                    int16_t* ring = (int16_t*)kmalloc((size_t)(puf * (uint64_t)kan * 2));
                    if (!ring) r = -E_NOMEM;
                    else {
                        memset(ring, 0, (size_t)(puf * (uint64_t)kan * 2));
                        strom_zu(s);
                        f = spin_lock_irqsave(&lsnd_sperre);
                        int16_t* alt = s->ring;
                        s->ring = ring; s->format = fmt; s->kan = kan; s->rate = rate; s->fb = kan * (int)fmt_bits(fmt) / 8;
                        s->puffer = puf; s->periode = per; s->appl = s->hw = 0;
                        s->avail_min = per; s->start_thr = 1; s->stop_thr = puf; s->boundary = puf;
                        while (s->boundary * 2 <= 0x7FFFFFFFFFFFFFFFULL - puf) s->boundary *= 2;
                        s->zustand = ST_SETUP;
                        spin_unlock_irqrestore(&lsnd_sperre, f);
                        if (alt) kfree(alt);
                    }
                }
            }
            if (!r) memcpy((void*)a, p, HP_GROESSE);
            kfree(p);
            return r;
        }
        case 0x12:                                                                          /* HW_FREE */
            if (s->zustand != ST_SETUP && s->zustand != ST_PREPARED) return -E_BADFD;
            strom_zu(s);
            f = spin_lock_irqsave(&lsnd_sperre);
            { int16_t* alt = s->ring; s->ring = 0; s->zustand = ST_OPEN; spin_unlock_irqrestore(&lsnd_sperre, f); if (alt) kfree(alt); }
            return 0;
        case 0x13: {                                                                        /* SW_PARAMS */
            if (groesse != 136) return -E_INVAL;
            if (s->zustand == ST_OPEN) return -E_BADFD;
            uint8_t* q = (uint8_t*)a;
            uint64_t am = *(uint64_t*)(q + 16), st = *(uint64_t*)(q + 32), sp = *(uint64_t*)(q + 40), bd = *(uint64_t*)(q + 64);
            if (bd && bd % s->puffer) return -E_INVAL;
            f = spin_lock_irqsave(&lsnd_sperre);
            s->avail_min = am ? am : 1; s->start_thr = st; s->stop_thr = sp; if (bd) s->boundary = bd;
            start_pruefen(s);
            spin_unlock_irqrestore(&lsnd_sperre, f);
            *(uint64_t*)(q + 64) = s->boundary;
            return 0;
        }
        case 0x20: case 0x24:                                                               /* STATUS, STATUS_EXT */
            if (groesse != 152) return -E_INVAL;
            f = spin_lock_irqsave(&lsnd_sperre); pumpen(s); status_fuellen(s, (uint8_t*)a); spin_unlock_irqrestore(&lsnd_sperre, f);
            return 0;
        case 0x21: {                                                                        /* DELAY */
            if (s->zustand == ST_OPEN || s->zustand == ST_SETUP) return -E_BADFD;
            f = spin_lock_irqsave(&lsnd_sperre); pumpen(s); *(int64_t*)a = (int64_t)verzoegerung(s); spin_unlock_irqrestore(&lsnd_sperre, f);
            return 0;
        }
        case 0x22:                                                                          /* HWSYNC */
            if (s->zustand == ST_OPEN || s->zustand == ST_SETUP) return -E_BADFD;
            f = spin_lock_irqsave(&lsnd_sperre); pumpen(s); spin_unlock_irqrestore(&lsnd_sperre, f);
            return 0;
        case 0x23: {                                                                        /* SYNC_PTR */
            if (groesse != 136) return -E_INVAL;
            uint8_t* q = (uint8_t*)a;
            uint32_t fl = *(uint32_t*)q;
            f = spin_lock_irqsave(&lsnd_sperre);
            if (fl & 1) pumpen(s);                                                          /* HWSYNC */
            if (!(fl & 2)) {                                                                /* APPL vom Programm */
                uint64_t ap = *(uint64_t*)(q + 72);
                if (s->ring && ap >= s->hw && ap - s->hw <= s->puffer) s->appl = ap;
            }
            if (!(fl & 4)) { uint64_t am = *(uint64_t*)(q + 80); s->avail_min = am ? am : 1; }
            start_pruefen(s);
            memset(q + 8, 0, 128);
            *(int32_t*)(q + 8) = s->zustand; *(uint64_t*)(q + 16) = s->hw; ts_aus(q + 24, ms_jetzt());
            *(uint64_t*)(q + 72) = s->appl; *(uint64_t*)(q + 80) = s->avail_min;
            spin_unlock_irqrestore(&lsnd_sperre, f);
            return 0;
        }
        case 0x32: return -E_NXIO;                                                          /* CHANNEL_INFO: kein mmap */
        case 0x40: {                                                                        /* PREPARE */
            if (s->zustand == ST_OPEN || !s->ring) return -E_BADFD;
            strom_zu(s);
            if (audio_verfuegbar() && audio_open(&s->st, s->rate, (uint8_t)s->kan, 16) == 0) s->st_offen = 1;
            f = spin_lock_irqsave(&lsnd_sperre);
            s->appl = s->hw; s->virt_ms = 0; s->zustand = ST_PREPARED;
            spin_unlock_irqrestore(&lsnd_sperre, f);
            return 0;
        }
        case 0x41:                                                                          /* RESET */
            f = spin_lock_irqsave(&lsnd_sperre); s->appl = s->hw; spin_unlock_irqrestore(&lsnd_sperre, f);
            return 0;
        case 0x42:                                                                          /* START */
            if (s->zustand != ST_PREPARED) return -E_BADFD;
            f = spin_lock_irqsave(&lsnd_sperre); s->zustand = ST_RUNNING; s->trigger_ms = ms_jetzt(); pumpen(s); spin_unlock_irqrestore(&lsnd_sperre, f);
            return 0;
        case 0x43:                                                                          /* DROP */
            if (s->zustand == ST_OPEN) return -E_BADFD;
            strom_zu(s);
            f = spin_lock_irqsave(&lsnd_sperre); s->appl = s->hw; s->zustand = ST_SETUP; spin_unlock_irqrestore(&lsnd_sperre, f);
            return 0;
        case 0x44: {                                                                        /* DRAIN */
            if (s->zustand == ST_OPEN || s->zustand == ST_SETUP) return -E_BADFD;
            f = spin_lock_irqsave(&lsnd_sperre);
            if (s->zustand == ST_PREPARED) { if (s->appl == s->hw) { s->zustand = ST_SETUP; spin_unlock_irqrestore(&lsnd_sperre, f); return 0; } s->trigger_ms = ms_jetzt(); }
            if (s->zustand == ST_PAUSED || s->zustand == ST_PREPARED || s->zustand == ST_RUNNING) s->zustand = ST_DRAINING;
            spin_unlock_irqrestore(&lsnd_sperre, f);
            for (int runden = 0; ; runden++) {
                f = spin_lock_irqsave(&lsnd_sperre);
                pumpen(s);
                int fertig = s->appl == s->hw && echt_im_kernel(s) == 0;
                if (fertig) s->zustand = ST_SETUP;
                spin_unlock_irqrestore(&lsnd_sperre, f);
                if (fertig) return 0;
                if (c->nonblock) return -E_AGAIN;
                if (runden > 3000) { s->zustand = ST_SETUP; return 0; }   /* nach 30 s Schluss, falls der Mischer stehen geblieben ist */
                if (c->warten(c->g)) return -E_INTR;
            }
        }
        case 0x45: {                                                                        /* PAUSE */
            int an = *(int32_t*)a;
            f = spin_lock_irqsave(&lsnd_sperre);
            int r = 0;
            if (an && s->zustand == ST_RUNNING) s->zustand = ST_PAUSED;
            else if (!an && s->zustand == ST_PAUSED) s->zustand = ST_RUNNING;
            else r = -E_BADFD;
            spin_unlock_irqrestore(&lsnd_sperre, f);
            return r;
        }
        case 0x46: case 0x49: {                                                             /* REWIND, FORWARD */
            uint64_t n = *(uint64_t*)a;
            f = spin_lock_irqsave(&lsnd_sperre);
            if (nr == 0x46) { uint64_t m = s->appl - s->hw; if (n > m) n = m; s->appl -= n; }
            else { uint64_t m = s->puffer - (s->appl - s->hw); if (n > m) n = m; s->appl += n; start_pruefen(s); }
            spin_unlock_irqrestore(&lsnd_sperre, f);
            *(int64_t*)a = (int64_t)n;
            return 0;
        }
        case 0x47: return -38;                                                              /* RESUME: kein Ruhezustand (ENOSYS) */
        case 0x48: return 0;                                                                /* XRUN: wird nie gemeldet */
        case 0x50: {                                                                        /* WRITEI_FRAMES */
            if (groesse != 24) return -E_INVAL;
            uint64_t* x = (uint64_t*)a;
            int64_t r = daten_schreiben(s, x[1], x[2], c);
            x[0] = (uint64_t)r;
            return r < 0 ? r : 0;
        }
        case 0x60: case 0x61: return -95;                                                   /* LINK, UNLINK: EOPNOTSUPP */
    }
    return -E_NOTTY;
}
static int64_t ctl_ioctl(uint32_t nr, uint32_t groesse, uint64_t a) {
    uint8_t* o = (uint8_t*)a;
    switch (nr) {
        case 0x00: *(int32_t*)a = (2 << 16) | (0 << 8) | 8; return 0;                       /* PVERSION 2.0.8 */
        case 0x01:                                                                          /* CARD_INFO */
            if (groesse != 376) return -E_INVAL;
            memset(o, 0, 376);
            strcpy((char*)o + 8, "Win95OS"); strcpy((char*)o + 24, "Win95OS"); strcpy((char*)o + 40, "Win95OS");
            { const char* n = audio_backend_name(); char* l = (char*)o + 72; strcpy(l, "Win95OS ("); size_t k = strlen(l); for (size_t i = 0; n[i] && k < 77; i++) l[k++] = n[i]; l[k++] = ')'; l[k] = 0; }
            strcpy((char*)o + 168, "Win95OS");
            return 0;
        case 0x10:                                                                          /* ELEM_LIST: keine Mixer-Elemente */
            if (groesse < 24) return -E_INVAL;
            ((uint32_t*)o)[2] = 0; ((uint32_t*)o)[3] = 0; return 0;
        case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: return -E_NOENT;             /* ELEM_INFO/READ/WRITE/LOCK/UNLOCK */
        case 0x16: if (*(int32_t*)a < 0) *(int32_t*)a = 0; return 0;                         /* SUBSCRIBE_EVENTS */
        case 0x20: case 0x40: case 0x43: *(int32_t*)a = -1; return 0;                       /* HWDEP/RAWMIDI/UMP_NEXT_DEVICE: keine */
        case 0x30: { int32_t d = *(int32_t*)a; *(int32_t*)a = d < 0 ? 0 : -1; return 0; }  /* PCM_NEXT_DEVICE */
        case 0x31:                                                                          /* PCM_INFO */
            if (groesse != 288) return -E_INVAL;
            { uint32_t dev = ((uint32_t*)o)[0], sub = ((uint32_t*)o)[1]; int32_t str = ((int32_t*)o)[2];
              if (dev != 0 || sub != 0 || str != 0) return -E_NOENT;   /* nur Wiedergabe, Geraet 0 */
              info_fuellen(o); }
            return 0;
        case 0x32: return 0;                                                                /* PCM_PREFER_SUBDEVICE */
        case 0xD0: case 0xD1: return 0;                                                     /* POWER, POWER_STATE */
    }
    return -E_NOTTY;
}
int64_t lsnd_ioctl(struct lsnd* s, uint64_t cmd, uint64_t a, const struct lsnd_ctx* c) {
    if (!s) return -E_INVAL;
    uint32_t typ = (uint32_t)(cmd >> 8) & 0xFF, nr = (uint32_t)cmd & 0xFF, groesse = (uint32_t)(cmd >> 16) & 0x3FFF;
    if (groesse && !c->ok(c->g, a, groesse)) return -14;
    if (s->art == 1) return typ == 'U' ? ctl_ioctl(nr, groesse, a) : -E_NOTTY;
    return typ == 'A' ? pcm_ioctl(s, nr, groesse, a, c) : -E_NOTTY;
}
