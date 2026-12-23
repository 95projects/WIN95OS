/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "audio.h"
#include "string.h"

/*
 * Siehe audio.h fuer die Einordnung.
 */

static const struct audio_backend* aktiver_backend = 0;
static int aktive_prioritaet = -1;

/* Alle bekannten Backends (fuer USB-Audio, das beim Abziehen wieder verschwindet). */
#define AUDIO_MAX_BACKENDS 6
static const struct audio_backend* alle_backends[AUDIO_MAX_BACKENDS];
static int alle_prio[AUDIO_MAX_BACKENDS];

/* Ein Stream global genuegt (siehe audio.h: "Mischen mehrerer Quellen
 * fuer den Anfang nicht noetig") — verhindert, dass zwei Aufrufer sich
 * gegenseitig unbemerkt die Hardware-Konfiguration ueberschreiben. */

/* 75% Grundlautstaerke — kein "0 bis stumm"-Ueberraschungsstart. Wird
 * spaeter (Schritt 7, Toene-Applet) aus C:\WIN95OS\TOENE.DAT geladen;
 * bis dahin gilt dieser Standardwert fuer jede Sitzung neu. */
static uint8_t aktuelle_lautstaerke = 75;

#include "audio_mix.h"
#include "heap.h"
#include "task.h"
#include "timer.h"
#include "spinlock.h"

/*
 * Mischer (Stufe 1-3 der Klangverbesserung, siehe KLAENGE_STATUS.md):
 *  - Die Hardware laeuft immer mit 48 kHz Stereo 16 Bit (ersatzweise 44,1 kHz). Jeder Stream bringt seine eigene Rate mit und wird
 *    hier sauber (gefenstertes Sinc, audio_mix.c) umgerechnet — die Treiber rechnen nichts mehr um.
 *  - Mehrere Streams gleichzeitig: jeder hat einen Ring; eine Mischer-Aufgabe addiert sie blockweise (1024 Frames) und schreibt
 *    sie als EIN Stream in den Treiber.
 *  - Lautstaerke digital (Q15, 0,6 dB je Prozent, ueber den Block weich verlaufend) mit Dither; der Verstaerker im Chip bleibt auf 100 %.
 */
#define AMX_MAX_STREAMS 16   /* Dez 2026: war 8 - jedes Programm hat jetzt eigene Tonkanaele (tonkanal.c), dazu die Kernel-Nutzer */
#define AMX_HW_LAUT 100      /* Verstaerker im Chip; 100 = Einheitsverstaerkung, die Lautstaerke kommt aus dem Mischer */

enum { Z_FREI = 0, Z_OFFEN = 1, Z_SCHLIESST = 2, Z_FERTIG = 3, Z_WARTET = 4, Z_FEHLER = 5, Z_ANLEGEN = 6 };

struct amx_str {
    volatile int zustand;
    volatile uint16_t gen;
    uint32_t rate;
    int art;
    int16_t* ring;                 /* AMX_RING Stereo-Frames */
    volatile uint64_t wr, tail;    /* absolute Frame-Zaehler: geschrieben / freigegeben */
    uint64_t pos;                  /* Leseposition Q24, absolute Frame-Zaehler */
    uint64_t ende;                 /* beim Schliessen: Zaehler hinter dem letzten echten Frame */
    volatile uint32_t gain;        /* Lautstaerke dieses Stroms, Q15 (32768 = unveraendert); wirkt beim Schreiben in den Ring */
};
static struct amx_str str_tab[AMX_MAX_STREAMS];
static struct spinlock str_sperre = SPINLOCK_INIT("audio");
static volatile int mischer_laeuft = 0;
static volatile int konfiguriert = 0;      /* Hardware steht auf aus_rate */
static uint32_t aus_rate = 48000;
static uint16_t gen_zaehler = 0;

static int32_t mixL[AMX_BLK], mixR[AMX_BLK];
static int16_t ausblock[AMX_BLK * 2];

static void str_freigeben(struct amx_str* st) {
    int16_t* r = st->ring; st->ring = 0;
    if (r) kfree(r);
    __sync_synchronize();
    st->zustand = Z_FREI;
}

static void mischer_task(void) {
    const struct audio_backend* be_alt = 0;
    int gestartet = 0;
    uint32_t rng = 0x2545F491u;
    uint32_t g_alt = amx_lautstaerke_q15(aktuelle_lautstaerke);
    for (;;) {
        const struct audio_backend* be = aktiver_backend;
        if (be != be_alt) { be_alt = be; konfiguriert = 0; gestartet = 0; }
        int offene = 0;
        for (int i = 0; i < AMX_MAX_STREAMS; i++) {
            int z = str_tab[i].zustand;
            if (z == Z_OFFEN || z == Z_SCHLIESST || z == Z_WARTET) offene++;
        }
        if (!be) {   /* Hardware weg: alles verwerfen, Schreiber bekommen -1 */
            for (int i = 0; i < AMX_MAX_STREAMS; i++) {
                struct amx_str* st = &str_tab[i];
                if (st->zustand == Z_SCHLIESST || st->zustand == Z_FERTIG) str_freigeben(st);
                else if (st->zustand == Z_WARTET) st->zustand = Z_FEHLER;
            }
            task_yield(); continue;
        }
        if (offene == 0) {
            /* abgebrochene Stroeme (audio_abbrechen) liegen evtl. noch als Z_FERTIG da: hier freigeben, sonst endet die Aufgabe nie */
            for (int i = 0; i < AMX_MAX_STREAMS; i++) if (str_tab[i].zustand == Z_FERTIG) str_freigeben(&str_tab[i]);
            if (gestartet || konfiguriert) { if (be->stille) be->stille(); gestartet = 0; konfiguriert = 0; }
            /* Leerlauf: Aufgabe beenden (sonst frisst sie dauerhaft Rechenzeit); audio_open() startet sie bei Bedarf neu */
            unsigned long f = spin_lock_irqsave(&str_sperre);
            int frei = 1;
            for (int i = 0; i < AMX_MAX_STREAMS; i++) if (str_tab[i].zustand != Z_FREI) frei = 0;
            if (frei) mischer_laeuft = 0;
            spin_unlock_irqrestore(&str_sperre, f);
            if (frei) task_exit();
            task_yield(); continue;
        }
        if (!konfiguriert) {
            int ok = 0;
            static const uint32_t raten[2] = { 48000, 44100 };
            for (int k = 0; k < 2 && !ok; k++)
                if (be->stream_konfigurieren(raten[k], 2, 16) == 0) { aus_rate = raten[k]; ok = 1; }
            if (ok) { if (be->lautstaerke_setzen) be->lautstaerke_setzen(AMX_HW_LAUT); konfiguriert = 1; }
            else {   /* Hardware nimmt weder 48 noch 44,1 kHz: wartende Streams scheitern */
                for (int i = 0; i < AMX_MAX_STREAMS; i++)
                    if (str_tab[i].zustand == Z_WARTET) str_tab[i].zustand = Z_FEHLER;
                task_yield(); continue;
            }
        }
        /* Wartende Streams freigeben, Raten pruefen, Bereitschaft feststellen */
        int bereit = 0, mischen_n = 0;
        int mit[AMX_MAX_STREAMS];
        for (int i = 0; i < AMX_MAX_STREAMS; i++) {
            struct amx_str* st = &str_tab[i];
            mit[i] = 0;
            if (st->zustand == Z_WARTET) {
                st->art = amx_art(st->rate, aus_rate);
                if (st->art < 0) { st->zustand = Z_FEHLER; continue; }
                __sync_synchronize(); st->zustand = Z_OFFEN;
            }
            if (st->zustand != Z_OFFEN && st->zustand != Z_SCHLIESST) continue;
            st->art = amx_art(st->rate, aus_rate);
            if (st->art < 0) { st->zustand = (st->zustand == Z_SCHLIESST) ? Z_FERTIG : Z_FEHLER; continue; }   /* Rate passt nicht zur Ausgaberate */
            uint64_t schritt = amx_schritt(st->rate, aus_rate);
            uint64_t ende = ((st->pos + (uint64_t)(AMX_BLK - 1) * schritt) >> 24) + (uint64_t)amx_halb(st->art) + 1;
            if (st->zustand == Z_SCHLIESST) {
                while (st->wr < ende) { uint32_t ix = (uint32_t)st->wr & (AMX_RING - 1); st->ring[2 * ix] = 0; st->ring[2 * ix + 1] = 0; st->wr++; }
                mit[i] = 1; bereit++;
            } else if (st->wr >= ende) { mit[i] = 1; bereit++; }
        }
        if (!gestartet && !bereit) { task_yield(); continue; }   /* erst anfangen, wenn Daten da sind (kein Stille-Vorlauf) */
        gestartet = 1;
        for (int n = 0; n < AMX_BLK; n++) { mixL[n] = 0; mixR[n] = 0; }
        for (int i = 0; i < AMX_MAX_STREAMS; i++) {
            if (!mit[i]) continue;
            struct amx_str* st = &str_tab[i];
            uint64_t schritt = amx_schritt(st->rate, aus_rate);
            amx_block_mischen(st->ring, st->pos, schritt, st->art, mixL, mixR);
            mischen_n++;
            st->pos += (uint64_t)AMX_BLK * schritt;
            uint64_t mitte = st->pos >> 24, vor = (uint64_t)amx_halb(st->art) - 1;
            if (mitte > vor && mitte - vor > st->tail) st->tail = mitte - vor;   /* Frames davor sind nie mehr noetig */
            if (st->tail > st->wr) st->tail = st->wr;
            if (st->zustand == Z_SCHLIESST && mitte >= st->ende) st->zustand = Z_FERTIG;
        }
        uint32_t g_neu = amx_lautstaerke_q15(aktuelle_lautstaerke);
        amx_ausgabe(mixL, mixR, mischen_n > 1, g_alt, g_neu, &rng, ausblock);
        g_alt = g_neu;
        if (be->schreiben(ausblock, sizeof ausblock) < 0) task_yield();
        for (int i = 0; i < AMX_MAX_STREAMS; i++) if (str_tab[i].zustand == Z_FERTIG) str_freigeben(&str_tab[i]);
    }
}

int audio_backend_registrieren(int prioritaet, const struct audio_backend* backend) {
    if (!backend) return -1;
    for (int i = 0; i < AUDIO_MAX_BACKENDS; i++) {
        if (alle_backends[i] == backend) { alle_prio[i] = prioritaet; break; }   /* schon eingetragen (Ruhezustand: erneute Anmeldung) */
        if (!alle_backends[i]) { alle_backends[i] = backend; alle_prio[i] = prioritaet; break; }
    }

    if (aktiver_backend && aktive_prioritaet >= prioritaet) {
        return -1;   /* bereits ein mindestens gleichwertiger Backend aktiv */
    }

    aktiver_backend = backend;
    aktive_prioritaet = prioritaet;
    if (aktiver_backend->lautstaerke_setzen) aktiver_backend->lautstaerke_setzen(AMX_HW_LAUT);
    return 0;
}

void audio_backend_entfernen(const struct audio_backend* backend) {
    if (!backend) return;
    for (int i = 0; i < AUDIO_MAX_BACKENDS; i++)
        if (alle_backends[i] == backend) alle_backends[i] = 0;
    if (aktiver_backend != backend) return;
    /* Der aktive Backend verschwindet: besten verbliebenen waehlen; der Mischer bemerkt den Wechsel und konfiguriert neu. */
    const struct audio_backend* neu = 0; int np = -1;
    for (int i = 0; i < AUDIO_MAX_BACKENDS; i++)
        if (alle_backends[i] && alle_prio[i] > np) { neu = alle_backends[i]; np = alle_prio[i]; }
    aktive_prioritaet = np;
    aktiver_backend = neu;
}

int audio_verfuegbar(void) {
    return aktiver_backend != 0;
}

const char* audio_backend_name(void) {
    return aktiver_backend ? aktiver_backend->name : "";
}

int audio_open(struct audio_stream* s, uint32_t sample_rate, uint8_t channels, uint8_t bits) {
    if (!s) return -1;
    if (!aktiver_backend) return -1;
    /* Nur 16 Bit; Quellrate 4000..96000 Hz (siehe audio_mix.h) */
    if (bits != 16) return -1;
    if (channels != 1 && channels != 2) return -1;
    if (amx_art(sample_rate, 48000) < 0 && amx_art(sample_rate, 44100) < 0) return -1;

    int16_t* ring = (int16_t*)kmalloc((size_t)AMX_RING * 4);
    if (!ring) return -1;
    memset(ring, 0, (size_t)AMX_RING * 4);

    int id = -1;
    unsigned long f = spin_lock_irqsave(&str_sperre);
    for (int i = 0; i < AMX_MAX_STREAMS; i++) if (str_tab[i].zustand == Z_FREI) { id = i; str_tab[i].zustand = Z_ANLEGEN; break; }
    spin_unlock_irqrestore(&str_sperre, f);
    if (id < 0) { kfree(ring); return -2; }   /* alle Plaetze belegt */

    struct amx_str* st = &str_tab[id];
    st->ring = ring; st->rate = sample_rate; st->art = 0;
    st->wr = st->tail = AMX_VOR; st->pos = (uint64_t)AMX_VOR << 24; st->ende = 0; st->gain = 32768u;
    st->gen = ++gen_zaehler;
    memset(s, 0, sizeof(*s));
    s->sample_rate = sample_rate; s->channels = channels; s->bits = bits;
    s->_offen = 1; s->_id = (uint8_t)id; s->_gen = st->gen;
    __sync_synchronize();
    st->zustand = Z_WARTET;

    /* Mischer-Aufgabe starten, falls sie im Leerlauf beendet wurde (Platz ist schon belegt, sie beendet sich dann nicht) */
    {
        unsigned long f2 = spin_lock_irqsave(&str_sperre);
        int neu = !mischer_laeuft; mischer_laeuft = 1;
        spin_unlock_irqrestore(&str_sperre, f2);
        if (neu && task_create_kernel_systemraum("audiomix", mischer_task, 0)   /* nicht im Adressraum des Programms, das zufaellig den ersten Ton oeffnet */ < 0) {
            mischer_laeuft = 0; s->_offen = 0;
            int16_t* r = st->ring; st->ring = 0; if (r) kfree(r);
            st->zustand = Z_FREI; return -1;
        }
    }
    /* Auf den Mischer warten (konfiguriert die Hardware, falls noetig) */
    uint64_t t0 = timer_get_ticks();
    while (st->zustand == Z_WARTET) {
        if (timer_get_ticks() - t0 > 300) break;   /* 3 s */
        task_yield();
    }
    if (st->zustand != Z_OFFEN) {
        /* Fehler oder Zeitueberschreitung: Platz zurueckgeben (der Mischer fasst Z_FEHLER nicht mehr an) */
        if (st->zustand == Z_WARTET) { s->_offen = 0; st->zustand = Z_FEHLER; }
        s->_offen = 0;
        int16_t* r = st->ring; st->ring = 0; if (r) kfree(r);
        st->zustand = Z_FREI;
        return -1;
    }
    return 0;
}

int audio_write(struct audio_stream* s, const void* data, uint32_t laenge) {
    if (!s || !s->_offen || s->_id >= AMX_MAX_STREAMS) return -1;
    struct amx_str* st = &str_tab[s->_id];
    if (st->gen != s->_gen || st->zustand != Z_OFFEN) return -1;
    if (laenge == 0) return 0;
    const int16_t* q = (const int16_t*)data;
    uint32_t frames = laenge / (s->channels == 1 ? 2u : 4u);
    uint32_t i = 0;
    while (i < frames) {
        if (!aktiver_backend || st->gen != s->_gen || st->zustand != Z_OFFEN) return -1;
        uint64_t frei = AMX_RING - (st->wr - st->tail);
        if (frei == 0) { task_yield(); continue; }
        uint32_t n = frames - i; if (n > frei) n = (uint32_t)frei;
        uint32_t g = st->gain;
        if (g >= 32768u) {
            for (uint32_t k = 0; k < n; k++) {
                uint32_t ix = (uint32_t)(st->wr + k) & (AMX_RING - 1);
                if (s->channels == 1) { st->ring[2 * ix] = q[i + k]; st->ring[2 * ix + 1] = q[i + k]; }
                else { st->ring[2 * ix] = q[2 * (i + k)]; st->ring[2 * ix + 1] = q[2 * (i + k) + 1]; }
            }
        } else {   /* Kanal-Lautstaerke (tonkanal.c): Werte beim Schreiben skalieren, der Mischer bleibt unveraendert */
            for (uint32_t k = 0; k < n; k++) {
                uint32_t ix = (uint32_t)(st->wr + k) & (AMX_RING - 1);
                int32_t a = s->channels == 1 ? q[i + k] : q[2 * (i + k)];
                int32_t b = s->channels == 1 ? a : q[2 * (i + k) + 1];
                st->ring[2 * ix] = (int16_t)((a * (int32_t)g) >> 15); st->ring[2 * ix + 1] = (int16_t)((b * (int32_t)g) >> 15);
            }
        }
        __sync_synchronize();
        st->wr += n; i += n;
    }
    return 0;
}

void audio_close(struct audio_stream* s) {
    if (!s || !s->_offen) return;
    s->_offen = 0;
    if (s->_id >= AMX_MAX_STREAMS) return;
    struct amx_str* st = &str_tab[s->_id];
    if (st->gen != s->_gen) return;
    if (st->zustand == Z_FEHLER) { int16_t* r = st->ring; st->ring = 0; if (r) kfree(r); st->zustand = Z_FREI; return; }
    if (st->zustand != Z_OFFEN) return;
    st->ende = st->wr;
    __sync_synchronize();
    st->zustand = Z_SCHLIESST;
    /* Warten, bis der Mischer den Rest abgespielt hat (der Mischer gibt den Platz frei) */
    uint64_t t0 = timer_get_ticks();
    while (st->gen == s->_gen && (st->zustand == Z_SCHLIESST || st->zustand == Z_FERTIG)) {
        if (timer_get_ticks() - t0 > 500) break;   /* 5 s: Hardware haengt — nicht ewig blockieren */
        task_yield();
    }
}

/* ── Ergaenzungen fuer Tonkanaele der Programme (tonkanal.c, Dez 2026) ── */
static struct amx_str* str_von(const struct audio_stream* s) {
    if (!s || !s->_offen || s->_id >= AMX_MAX_STREAMS) return 0;
    struct amx_str* st = &str_tab[s->_id];
    return st->gen == s->_gen ? st : 0;
}
int audio_frei_frames(const struct audio_stream* s) {
    struct amx_str* st = str_von(s);
    if (!st || st->zustand != Z_OFFEN || !aktiver_backend) return -1;
    return (int)(AMX_RING - (st->wr - st->tail));
}
int audio_aktiv(const struct audio_stream* s) {
    if (!s || s->_id >= AMX_MAX_STREAMS) return 0;
    struct amx_str* st = &str_tab[s->_id];
    if (st->gen != s->_gen) return 0;
    int z = st->zustand;
    return z == Z_OFFEN || z == Z_SCHLIESST || z == Z_WARTET;
}
void audio_stream_lautstaerke(struct audio_stream* s, uint8_t prozent) {
    struct amx_str* st = str_von(s);
    if (st) st->gain = prozent >= 100 ? 32768u : amx_lautstaerke_q15(prozent);
}
void audio_schliessen_ohne_warten(struct audio_stream* s) {
    struct amx_str* st = str_von(s);
    if (!st) { if (s) s->_offen = 0; return; }
    s->_offen = 0;
    if (st->zustand == Z_FEHLER) { int16_t* r = st->ring; st->ring = 0; if (r) kfree(r); st->zustand = Z_FREI; return; }
    if (st->zustand != Z_OFFEN) return;
    st->ende = st->wr;
    __sync_synchronize();
    st->zustand = Z_SCHLIESST;   /* der Mischer spielt den Rest und gibt den Platz frei */
}
void audio_abbrechen(struct audio_stream* s) {
    if (!s || s->_id >= AMX_MAX_STREAMS) return;
    struct amx_str* st = &str_tab[s->_id];
    s->_offen = 0;
    if (st->gen != s->_gen) return;
    int z = st->zustand;
    if (z == Z_FEHLER) { int16_t* r = st->ring; st->ring = 0; if (r) kfree(r); st->zustand = Z_FREI; return; }
    if (z == Z_OFFEN || z == Z_SCHLIESST) { __sync_synchronize(); st->zustand = Z_FERTIG; }   /* sofort still; der Mischer gibt den Platz frei */
}

void audio_set_volume(uint8_t prozent) {
    if (prozent > 100) prozent = 100;
    aktuelle_lautstaerke = prozent;   /* wirkt ab dem naechsten Block (weicher Uebergang im Mischer) */
}

uint8_t audio_get_volume(void) {
    return aktuelle_lautstaerke;
}

/* ── Aufnahme ── */
static int rec_offen = 0;
static const struct audio_backend* zusatz_quelle = 0;
static const struct audio_backend* rec_backend = 0;

void audio_aufnahme_zusatz_setzen(const struct audio_backend* b) { zusatz_quelle = b; }

static const struct audio_backend* rec_waehlen(void) {
    if (aktiver_backend && aktiver_backend->aufnahme_verfuegbar && aktiver_backend->aufnahme_verfuegbar()) return aktiver_backend;
    if (zusatz_quelle && zusatz_quelle->aufnahme_verfuegbar && zusatz_quelle->aufnahme_verfuegbar()) return zusatz_quelle;
    return 0;
}

int audio_record_verfuegbar(void) {
    return rec_waehlen() != 0;
}

const char* audio_record_quelle(void) {
    const struct audio_backend* b = rec_waehlen();
    if (!b || !b->aufnahme_quelle) return "";
    return b->aufnahme_quelle();
}

int audio_record_open(uint32_t sample_rate, uint8_t channels) {
    const struct audio_backend* b = rec_waehlen();
    if (!b) return -1;
    if (rec_offen) return -2;
    if (b->aufnahme_oeffnen(sample_rate, channels) != 0) return -1;
    rec_backend = b;
    rec_offen = 1;
    return 0;
}

int audio_record_read(void* ziel, uint32_t max) {
    if (!rec_offen || !rec_backend || !rec_backend->aufnahme_lesen) return -1;
    return rec_backend->aufnahme_lesen(ziel, max);
}

void audio_record_close(void) {
    if (!rec_offen) return;
    if (rec_backend && rec_backend->aufnahme_schliessen) rec_backend->aufnahme_schliessen();
    rec_offen = 0; rec_backend = 0;
}
