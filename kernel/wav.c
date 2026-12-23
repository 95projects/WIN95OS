/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "wav.h"
#include "vfs.h"
#include "audio.h"
#include "heap.h"
#include "string.h"

/*
 * Siehe wav.h. RIFF-Aufbau (little-endian, wie x86 selbst):
 *   Bytes 0-3:   "RIFF"
 *   Bytes 4-7:   Gesamtgroesse - 8 (ungenutzt hier)
 *   Bytes 8-11:  "WAVE"
 *   danach: Kette von Chunks, je "<4-Byte-Kennung><4-Byte-Groesse><Daten>"
 *     "fmt " - Format (mind. 16 Byte, siehe struct wav_fmt_chunk)
 *     "data" - die eigentlichen Samples
 *   Andere Chunks (z.B. "LIST" mit Metadaten) werden uebersprungen,
 *   nicht als Fehler behandelt — reale WAV-Dateien enthalten oft mehr
 *   als nur fmt+data.
 */

struct wav_fmt_chunk {
    uint16_t audio_format;   /* 1 = PCM */
    uint16_t kanaele;
    uint32_t abtastrate;
    uint32_t byte_rate;      /* ungenutzt, aus abtastrate/kanaele/bits ableitbar */
    uint16_t block_align;    /* ungenutzt */
    uint16_t bits_pro_sample;
} __attribute__((packed));

#define WAV_LESE_PUFFER 8192

/* Sucht ab der aktuellen Dateiposition den naechsten Chunk mit
 * Kennung `gesucht` (4 Zeichen, ohne Nullterminierung noetig — wird
 * intern auf genau 4 Byte verglichen). Ueberspringt jeden anderen
 * Chunk anhand seiner eigenen Groessenangabe. Schreibt die Groesse des
 * gefundenen Chunks nach *groesse_out. Gibt 0 bei Erfolg zurueck, -1
 * wenn die Datei vorher endet (Chunk nicht gefunden). */
static int chunk_suchen(int fd, const char* gesucht, uint32_t* groesse_out) {
    for (;;) {
        char kennung[4];
        uint32_t groesse;
        if (vfs_read(fd, kennung, 4) != 4) return -1;
        if (vfs_read(fd, &groesse, 4) != 4) return -1;

        if (memcmp(kennung, gesucht, 4) == 0) {
            *groesse_out = groesse;
            return 0;
        }

        /* RIFF-Chunks sind auf gerade Byte-Grenzen gepolstert — ein
         * Chunk mit ungerader Groesse hat 1 zusaetzliches Fuellbyte,
         * das mit uebersprungen werden muss, sonst verschiebt sich
         * die Ausrichtung fuer alle folgenden Chunks. */
        uint32_t ueberspringen = groesse + (groesse & 1);
        char wegwerf[256];
        while (ueberspringen > 0) {
            uint32_t stueck = (ueberspringen < sizeof(wegwerf)) ? ueberspringen : (uint32_t)sizeof(wegwerf);
            if (vfs_read(fd, wegwerf, stueck) != (int)stueck) return -1;
            ueberspringen -= stueck;
        }
    }
}

/* Gemeinsamer Kern fuer wav_abspielen()/wav_info(): oeffnet die Datei,
 * prueft RIFF/WAVE/fmt, findet den data-Chunk. Bei Erfolg steht die
 * Dateiposition GENAU am Anfang der Sample-Daten, *fmt_out ist gefuellt
 * und *daten_groesse_out enthaelt die Laenge des data-Chunks in Byte.
 * Der Aufrufer muss fd im Erfolgsfall selbst schliessen. */
static enum wav_fehler wav_oeffnen_und_pruefen(const char* pfad, int* fd_out,
                                               struct wav_fmt_chunk* fmt_out,
                                               uint32_t* daten_groesse_out) {
    int fd = vfs_open(pfad);
    if (fd < 0) return WAV_FEHLER_DATEI;

    char kopf[12];
    if (vfs_read(fd, kopf, 12) != 12 ||
        memcmp(kopf, "RIFF", 4) != 0 || memcmp(kopf + 8, "WAVE", 4) != 0) {
        vfs_close(fd);
        return WAV_FEHLER_FORMAT;
    }

    uint32_t fmt_groesse;
    if (chunk_suchen(fd, "fmt ", &fmt_groesse) != 0 || fmt_groesse < sizeof(struct wav_fmt_chunk)) {
        vfs_close(fd);
        return WAV_FEHLER_FORMAT;
    }
    if (vfs_read(fd, fmt_out, sizeof(struct wav_fmt_chunk)) != (int)sizeof(struct wav_fmt_chunk)) {
        vfs_close(fd);
        return WAV_FEHLER_FORMAT;
    }
    /* Restliche fmt-Bytes (z.B. bei WAVE_FORMAT_EXTENSIBLE) ueberspringen —
     * uns interessieren nur die ersten 16 Byte. */
    uint32_t fmt_rest = fmt_groesse - (uint32_t)sizeof(struct wav_fmt_chunk);
    fmt_rest += (fmt_groesse & 1);   /* Polsterbyte, siehe chunk_suchen() */
    char wegwerf[64];
    while (fmt_rest > 0) {
        uint32_t stueck = (fmt_rest < sizeof(wegwerf)) ? fmt_rest : (uint32_t)sizeof(wegwerf);
        if (vfs_read(fd, wegwerf, stueck) != (int)stueck) { vfs_close(fd); return WAV_FEHLER_FORMAT; }
        fmt_rest -= stueck;
    }

    if (fmt_out->audio_format != 1) { vfs_close(fd); return WAV_FEHLER_NICHT_PCM; }
    if (fmt_out->bits_pro_sample != 16) { vfs_close(fd); return WAV_FEHLER_BITTIEFE; }

    uint32_t daten_groesse;
    if (chunk_suchen(fd, "data", &daten_groesse) != 0) {
        vfs_close(fd);
        return WAV_FEHLER_FORMAT;
    }

    *fd_out = fd;
    *daten_groesse_out = daten_groesse;
    return WAV_OK;
}

enum wav_fehler wav_abspielen(const char* pfad) {
    int fd;
    struct wav_fmt_chunk fmt;
    uint32_t daten_groesse;

    enum wav_fehler f = wav_oeffnen_und_pruefen(pfad, &fd, &fmt, &daten_groesse);
    if (f != WAV_OK) return f;

    struct audio_stream stream;
    if (audio_open(&stream, fmt.abtastrate, (uint8_t)fmt.kanaele, 16) != 0) {
        vfs_close(fd);
        return WAV_FEHLER_HARDWARE;
    }

    uint8_t* puffer = (uint8_t*)kmalloc(WAV_LESE_PUFFER);
    uint32_t rest = daten_groesse;
    int schreibfehler = 0;
    while (rest > 0 && puffer) {
        uint32_t stueck = (rest < WAV_LESE_PUFFER) ? rest : WAV_LESE_PUFFER;
        int gelesen = vfs_read(fd, puffer, stueck);
        if (gelesen <= 0) break;   /* Datei endet frueher als der data-Chunk
                                    * angibt — abbrechen statt Altdaten
                                    * abzuspielen, kein Absturz */
        if (audio_write(&stream, puffer, (uint32_t)gelesen) < 0) { schreibfehler = 1; break; }   /* Stream haengt/gesperrt: nicht weiter versuchen */
        rest -= (uint32_t)gelesen;
    }

    audio_close(&stream);
    vfs_close(fd);
    if (puffer) kfree(puffer);
    return schreibfehler ? WAV_FEHLER_HARDWARE : WAV_OK;
}

enum wav_fehler wav_wiedergabe_oeffnen(struct wav_wiedergabe* wg, const char* pfad) {
    memset(wg, 0, sizeof(*wg));

    int fd;
    struct wav_fmt_chunk fmt;
    uint32_t daten_groesse;
    enum wav_fehler f = wav_oeffnen_und_pruefen(pfad, &fd, &fmt, &daten_groesse);
    if (f != WAV_OK) return f;

    if (audio_open(&wg->stream, fmt.abtastrate, (uint8_t)fmt.kanaele, 16) != 0) {
        vfs_close(fd);
        return WAV_FEHLER_HARDWARE;
    }

    wg->lesepuffer = (uint8_t*)kmalloc(WAV_LESE_PUFFER);
    if (!wg->lesepuffer) {
        audio_close(&wg->stream);
        vfs_close(fd);
        return WAV_FEHLER_HARDWARE;   /* kein eigener "kein Speicher"-Code
                                       * noetig, siehe wav.h — Aufrufer
                                       * unterscheidet ohnehin nur OK/Fehler */
    }

    wg->fd = fd;
    wg->bytes_pro_sekunde = fmt.abtastrate * fmt.kanaele * 2u;   /* 2 = 16 Bit / 8 */
    wg->rest_bytes = daten_groesse;
    wg->gesamt_bytes = daten_groesse;
    wg->offen = 1;
    return WAV_OK;
}

int wav_wiedergabe_schritt(struct wav_wiedergabe* wg) {
    if (!wg->offen) return 0;
    if (wg->rest_bytes == 0) return 0;

    uint32_t stueck = (wg->rest_bytes < WAV_LESE_PUFFER) ? wg->rest_bytes : WAV_LESE_PUFFER;
    int gelesen = vfs_read(wg->fd, wg->lesepuffer, stueck);
    if (gelesen <= 0) {
        wg->rest_bytes = 0;   /* siehe wav_abspielen(): Datei endet frueher
                               * als angegeben -> als Ende behandeln, kein
                               * Fehler-Sonderfall fuer die Anzeige noetig */
        return 0;
    }

    if (audio_write(&wg->stream, wg->lesepuffer, (uint32_t)gelesen) < 0) {
        wg->rest_bytes = 0;   /* Stream haengt/gesperrt -> Wiedergabe beenden */
        return 0;
    }
    wg->rest_bytes -= (uint32_t)gelesen;
    return (wg->rest_bytes > 0) ? 1 : 0;
}

void wav_wiedergabe_schliessen(struct wav_wiedergabe* wg) {
    if (!wg->offen) return;
    audio_close(&wg->stream);
    vfs_close(wg->fd);
    if (wg->lesepuffer) kfree(wg->lesepuffer);
    wg->lesepuffer = 0;
    wg->offen = 0;
}

uint32_t wav_wiedergabe_position_ms(const struct wav_wiedergabe* wg) {
    if (!wg->offen || wg->bytes_pro_sekunde == 0) return 0;
    uint32_t gespielt = wg->gesamt_bytes - wg->rest_bytes;
    return (uint32_t)(((uint64_t)gespielt * 1000u) / wg->bytes_pro_sekunde);
}

uint32_t wav_wiedergabe_dauer_ms(const struct wav_wiedergabe* wg) {
    if (!wg->offen || wg->bytes_pro_sekunde == 0) return 0;
    return (uint32_t)(((uint64_t)wg->gesamt_bytes * 1000u) / wg->bytes_pro_sekunde);
}

enum wav_fehler wav_info(const char* pfad, uint32_t* dauer_ms_out) {
    *dauer_ms_out = 0;

    int fd;
    struct wav_fmt_chunk fmt;
    uint32_t daten_groesse;
    enum wav_fehler f = wav_oeffnen_und_pruefen(pfad, &fd, &fmt, &daten_groesse);
    if (f != WAV_OK) return f;
    vfs_close(fd);

    uint32_t byte_pro_sekunde = fmt.abtastrate * fmt.kanaele * 2u;   /* 2 = 16 Bit / 8 */
    if (byte_pro_sekunde > 0) {
        *dauer_ms_out = (uint32_t)(((uint64_t)daten_groesse * 1000u) / byte_pro_sekunde);
    }
    return WAV_OK;
}
