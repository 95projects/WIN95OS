/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "usb_audio.h"
#include "audio.h"
#include "treiber.h"
#include "task.h"
#include "dma.h"
#include "serial.h"
#include "string.h"

#define FIFO_SAMPLES 16384
#define MAX_RATEN 12

struct ua {
    int used;
    uint8_t adresse, max0;
    uint8_t ifnr, alt, ep, binterval;
    uint16_t mps;
    uint8_t dev_ch;
    int rate_ctrl;
    int stetig; uint32_t rmin, rmax;
    uint32_t raten[MAX_RATEN]; int n_raten;
    /* Zustand des laufenden Streams */
    uint32_t in_rate, dev_rate; uint8_t in_ch;
    uint32_t acc;
    uint32_t gain;                    /* 0..256 */
    int16_t fifo[FIFO_SAMPLES];
    int kopf, ende, belegt;           /* in Samples */
    uint32_t pkt_acc;
    int rate_gesetzt;
};
static struct ua ua0;
static uint8_t stage[2048];
static uint16_t laengen_puf[8];

static int steuer(uint8_t adr, uint8_t max0, uint8_t typ, uint8_t req, uint16_t wv, uint16_t wi, void* d, uint16_t len, int in) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, typ, req, wv, wi, len);
    return usb_control_transfer(adr, max0, setup, d, len, in, 0);
}

static uint8_t konfig[1024];

static int rate_ok(struct ua* u, uint32_t r) {
    if (u->stetig) return r >= u->rmin && r <= u->rmax;
    for (int i = 0; i < u->n_raten; i++) if (u->raten[i] == r) return 1;
    return 0;
}

static uint32_t rate_waehlen(struct ua* u, uint32_t wunsch) {
    if (rate_ok(u, wunsch)) return wunsch;
    if (u->stetig) return wunsch < u->rmin ? u->rmin : u->rmax;
    uint32_t beste = 0, bd = 0xFFFFFFFFu;
    for (int i = 0; i < u->n_raten; i++) {
        uint32_t d = u->raten[i] > wunsch ? u->raten[i] - wunsch : wunsch - u->raten[i];
        if (d < bd) { bd = d; beste = u->raten[i]; }
    }
    return beste;
}

/* FIFO -> Isochron-Pakete (je 1 ms). */
static void pumpen(struct ua* u) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!u->used || !hc || !hc->iso_out_queue) return;
    for (int runde = 0; runde < 16; runde++) {
        int frei = hc->iso_out_frei(u->adresse, u->ep);
        if (frei <= 0) return;
        int verf_frames = u->belegt / u->dev_ch;
        if (verf_frames <= 0) return;
        int n = 0; uint32_t bytes = 0;
        uint32_t acc = u->pkt_acc;
        int frames_gesamt = 0;
        int max_n = frei > 8 ? 8 : frei;
        while (n < max_n) {
            acc += u->dev_rate % 1000;
            uint32_t fr = u->dev_rate / 1000;
            if (acc >= 1000) { acc -= 1000; fr++; }
            uint32_t b = fr * u->dev_ch * 2;
            if (frames_gesamt + (int)fr > verf_frames || bytes + b > sizeof(stage) || b > u->mps) {
                /* nicht genug Daten fuer dieses Paket: Akkumulator zuruecknehmen */
                break;
            }
            laengen_puf[n] = (uint16_t)b;
            bytes += b; frames_gesamt += (int)fr; n++;
            u->pkt_acc = acc;
        }
        if (n == 0) return;
        int samples = frames_gesamt * u->dev_ch;
        for (int i = 0; i < samples; i++) {
            ((int16_t*)stage)[i] = u->fifo[u->kopf];
            u->kopf = (u->kopf + 1) % FIFO_SAMPLES;
        }
        u->belegt -= samples;
        int q = hc->iso_out_queue(u->adresse, u->ep, stage, laengen_puf, n);
        if (q < n) return;   /* sollte nicht vorkommen (frei wurde geprueft) */
    }
}

static int ua_konfigurieren(uint32_t rate, uint8_t ch, uint8_t bits) {
    struct ua* u = &ua0;
    if (!u->used || bits != 16) return -1;
    u->in_rate = rate; u->in_ch = ch; u->acc = 0;
    u->dev_rate = rate_waehlen(u, rate);
    if (u->dev_rate == 0) return -1;
    if (u->rate_ctrl) {
        uint8_t f[3] = { (uint8_t)u->dev_rate, (uint8_t)(u->dev_rate >> 8), (uint8_t)(u->dev_rate >> 16) };
        steuer(u->adresse, u->max0, 0x22, 0x01, 0x0100, u->ep, f, 3, 0);
    }
    u->kopf = u->ende = u->belegt = 0;
    u->pkt_acc = 0;
    return 0;
}

static void ua_lautstaerke(uint8_t p) {
    if (p > 100) p = 100;
    ua0.gain = ((uint32_t)p * p * 256u) / 10000u;
}

static int ua_schreiben(const void* data, uint32_t laenge) {
    struct ua* u = &ua0;
    if (!u->used) return -1;
    const int16_t* in = (const int16_t*)data;
    uint32_t frames_in = laenge / (2u * u->in_ch);
    for (uint32_t f = 0; f < frames_in; f++) {
        int32_t l = in[f * u->in_ch];
        int32_t r = (u->in_ch == 2) ? in[f * u->in_ch + 1] : l;
        l = (l * (int32_t)u->gain) >> 8;
        r = (r * (int32_t)u->gain) >> 8;
        u->acc += u->dev_rate;
        while (u->acc >= u->in_rate) {
            u->acc -= u->in_rate;
            /* Platz fuer einen Frame? */
            while (u->belegt + u->dev_ch > FIFO_SAMPLES) {
                if (!u->used) return -1;
                pumpen(u);
                if (u->belegt + u->dev_ch > FIFO_SAMPLES) task_yield();
            }
            if (u->dev_ch == 2) {
                u->fifo[u->ende] = (int16_t)l; u->ende = (u->ende + 1) % FIFO_SAMPLES;
                u->fifo[u->ende] = (int16_t)r; u->ende = (u->ende + 1) % FIFO_SAMPLES;
                u->belegt += 2;
            } else {
                u->fifo[u->ende] = (int16_t)((l + r) / 2); u->ende = (u->ende + 1) % FIFO_SAMPLES;
                u->belegt += 1;
            }
        }
    }
    pumpen(u);
    return 0;
}

static void ua_stille(void) {
    struct ua* u = &ua0;
    if (!u->used) return;
    /* restliche Daten ausspielen (hoechstens ca. 1 s warten) */
    for (int i = 0; i < 4000 && u->belegt >= u->dev_ch && u->used; i++) {
        pumpen(u);
        task_yield();
    }
}

static const struct audio_backend ua_backend = {
    .name = "USB-Audio",
    .stream_konfigurieren = ua_konfigurieren,
    .schreiben = ua_schreiben,
    .lautstaerke_setzen = ua_lautstaerke,
    .stille = ua_stille,
};

void usb_audio_tick(void) {
    if (ua0.used && ua0.belegt >= ua0.dev_ch) pumpen(&ua0);
}

int usb_audio_geraet_pruefen(struct usb_geraet* g) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!g || ua0.used || !hc || !hc->iso_out_einrichten || !hc->iso_out_queue || !hc->iso_out_frei) return 0;
    int n = steuer(g->adresse, g->max_paketgroesse0, 0x80, 0x06, 0x0200, 0, konfig, 9, 1);
    if (n < 9) return 0;
    uint16_t gesamt = (uint16_t)(konfig[2] | (konfig[3] << 8));
    if (gesamt > sizeof(konfig)) gesamt = sizeof(konfig);
    n = steuer(g->adresse, g->max_paketgroesse0, 0x80, 0x06, 0x0200, 0, konfig, gesamt, 1);
    if (n < 9) return 0;
    if (gesamt > (uint16_t)n) gesamt = (uint16_t)n;

    static struct ua c;
    memset(&c, 0, sizeof(c));
    int cur_if = -1, cur_alt = 0, cur_cls = 0, cur_sub = 0;
    int fmt_ok = 0; uint8_t nch = 0; int sub16 = 0;
    uint32_t raten[MAX_RATEN]; int nr = 0; int stetig = 0; uint32_t rmin = 0, rmax = 0;
    int gefunden = 0;
    int pos = konfig[0];
    while (pos + 2 <= (int)gesamt && !gefunden) {
        uint8_t len = konfig[pos], typ = konfig[pos + 1];
        if (len == 0) break;
        if (typ == 4 && pos + 9 <= (int)gesamt) {
            cur_if = konfig[pos + 2]; cur_alt = konfig[pos + 3];
            cur_cls = konfig[pos + 5]; cur_sub = konfig[pos + 6];
            int proto = konfig[pos + 7];
            if (cur_cls == 1 && proto == 0x20) { fmt_ok = 0; }   /* UAC2: nicht unterstuetzt */
            fmt_ok = 0; nch = 0; sub16 = 0; nr = 0; stetig = 0;
        } else if (typ == 0x24 && cur_cls == 1 && cur_sub == 2 && cur_alt != 0) {
            uint8_t st = konfig[pos + 2];
            if (st == 1 && len >= 7) { /* AS_GENERAL */ if (konfig[pos + 5] != 1 || konfig[pos + 6] != 0) fmt_ok = -1; }
            if (st == 2 && len >= 8 && fmt_ok >= 0 && konfig[pos + 3] == 1) {   /* FORMAT_TYPE_I */
                nch = konfig[pos + 4];
                sub16 = (konfig[pos + 5] == 2 && konfig[pos + 6] == 16);
                uint8_t nf = konfig[pos + 7];
                if (nf == 0 && len >= 14) {
                    stetig = 1;
                    rmin = (uint32_t)(konfig[pos + 8] | (konfig[pos + 9] << 8) | (konfig[pos + 10] << 16));
                    rmax = (uint32_t)(konfig[pos + 11] | (konfig[pos + 12] << 8) | (konfig[pos + 13] << 16));
                } else {
                    for (int i = 0; i < nf && nr < MAX_RATEN && pos + 8 + 3 * i + 3 <= pos + len; i++)
                        raten[nr++] = (uint32_t)(konfig[pos + 8 + 3 * i] | (konfig[pos + 9 + 3 * i] << 8) | (konfig[pos + 10 + 3 * i] << 16));
                }
                if (fmt_ok == 0) fmt_ok = 1;
            }
        } else if (typ == 5 && pos + 7 <= (int)gesamt && cur_cls == 1 && cur_sub == 2 && cur_alt != 0 &&
                   fmt_ok == 1 && sub16 && (nch == 1 || nch == 2) && (konfig[pos + 3] & 3) == 1 && !(konfig[pos + 2] & 0x80)) {
            c.ifnr = (uint8_t)cur_if; c.alt = (uint8_t)cur_alt; c.ep = konfig[pos + 2];
            c.mps = (uint16_t)(konfig[pos + 4] | (konfig[pos + 5] << 8)) & 0x7FF;
            c.binterval = konfig[pos + 6];
            c.dev_ch = nch;
            c.stetig = stetig; c.rmin = rmin; c.rmax = rmax;
            c.n_raten = nr; for (int i = 0; i < nr; i++) c.raten[i] = raten[i];
            /* Sampling-Frequency-Control steht im folgenden klassenspezifischen Endpunkt-Deskriptor */
            int p2 = pos + len;
            if (p2 + 4 <= (int)gesamt && konfig[p2 + 1] == 0x25 && konfig[p2 + 2] == 1) c.rate_ctrl = konfig[p2 + 3] & 1;
            gefunden = 1;
        }
        pos += len;
    }
    if (!gefunden || (!c.stetig && c.n_raten == 0)) return 0;

    /* Erst beim Controller anmelden (Bandbreite), dann die Alternative aktivieren */
    if (!hc->iso_out_einrichten(g->adresse, c.ep, c.mps, c.binterval)) {
        serial_debug_print("[usbaudio] Isochron-Endpunkt nicht einrichtbar.\n");
        return 0;
    }
    if (steuer(g->adresse, g->max_paketgroesse0, 0x01, 0x0B, c.alt, c.ifnr, 0, 0, 0) < 0) {
        serial_debug_print("[usbaudio] SET_INTERFACE fehlgeschlagen.\n");
        return 0;
    }

    memset(&ua0, 0, sizeof(ua0));
    ua0 = c;
    ua0.used = 1;
    ua0.adresse = g->adresse; ua0.max0 = g->max_paketgroesse0;
    ua0.gain = 144;   /* 75 % */
    audio_backend_registrieren(3, &ua_backend);
    treiber_eintragen("usbaudio0", "1.0", "USB-Audio (Audio Class 1, Wiedergabe)", TR_LAEUFT, TK_AUDIO);
    serial_debug_print("[usbaudio] USB-Audio eingerichtet.\n");
    return 1;
}

void usb_audio_geraet_entfernt(struct usb_geraet* g) {
    if (!g || !ua0.used || ua0.adresse != g->adresse) return;
    ua0.used = 0;
    audio_backend_entfernen(&ua_backend);
    treiber_eintragen("usbaudio0", "1.0", "USB-Audio: entfernt", TR_KEIN_GERAET, TK_AUDIO);
}
