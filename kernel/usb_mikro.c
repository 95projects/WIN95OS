/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "usb_mikro.h"
#include "audio.h"
#include "treiber.h"
#include "serial.h"
#include "string.h"
#include "timer.h"
#include "uvc.h"

static const struct audio_backend usb_mikro_backend;

#define FIFO_SAMPLES 32768
#define MAX_RATEN 12

struct mik {
    int used;
    uint8_t adresse, max0;
    uint8_t ifnr, alt, ep, binterval;
    uint16_t mps;
    uint8_t dev_ch;
    int rate_ctrl;
    int stetig; uint32_t rmin, rmax;
    uint32_t raten[MAX_RATEN]; int n_raten;
    char name[48];
};
static struct mik mks[KAM_MAX];    /* je Kamera eines */
static int aktiv_i;                 /* geoeffnetes Mikrofon; offen ist immer nur eines */
#define mk mks[aktiv_i]
static int anzahl(void) { int n = 0; for (int i = 0; i < KAM_MAX; i++) if (mks[i].used) n++; return n; }
static int index_adresse(uint8_t a) { for (int i = 0; i < KAM_MAX; i++) if (mks[i].used && mks[i].adresse == a) return i; return -1; }

/* Zustand des laufenden Streams */
static int offen;
static uint32_t aus_rate, dev_rate, acc;
static uint8_t aus_ch;
static int16_t fifo[FIFO_SAMPLES];
static int f_kopf, f_ende, f_belegt;
static uint64_t pakete_gesamt, byte_gesamt, t_diag;
static uint8_t pkt[3072];
static uint8_t konfig[1024];

static int steuer(uint8_t adr, uint8_t max0, uint8_t typ, uint8_t req, uint16_t wv, uint16_t wi, void* d, uint16_t len, int in) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, typ, req, wv, wi, len);
    return usb_control_transfer(adr, max0, setup, d, len, in, 0);
}

static uint32_t rate_waehlen(const struct mik* u, uint32_t wunsch) {
    if (u->stetig) return wunsch < u->rmin ? u->rmin : (wunsch > u->rmax ? u->rmax : wunsch);
    uint32_t beste = 0, bd = 0xFFFFFFFFu;
    for (int i = 0; i < u->n_raten; i++) {
        if (u->raten[i] == wunsch) return wunsch;
        uint32_t d = u->raten[i] > wunsch ? u->raten[i] - wunsch : wunsch - u->raten[i];
        if (d < bd) { bd = d; beste = u->raten[i]; }
    }
    return beste;
}

static void dbgz(const char* t, uint64_t v) {
    char b[24]; int n = 0; char r[24];
    if (!v) r[n++] = '0';
    while (v) { r[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) b[i] = r[n - 1 - i];
    b[n] = 0;
    serial_debug_print(t); serial_debug_print(b); serial_debug_print("\n");
}

/* Ein Paket (dev_ch Kanaele, 16 Bit) -> FIFO im gewuenschten Format. */
static void paket_umrechnen(const uint8_t* d, int len) {
    int frames = len / (2 * mk.dev_ch);
    const int16_t* in = (const int16_t*)d;
    for (int f = 0; f < frames; f++) {
        int32_t l = in[f * mk.dev_ch];
        int32_t r = mk.dev_ch == 2 ? in[f * 2 + 1] : l;
        acc += aus_rate;
        while (acc >= dev_rate) {
            acc -= dev_rate;
            if (f_belegt + aus_ch > FIFO_SAMPLES) return;   /* FIFO voll: neueste Daten verwerfen */
            if (aus_ch == 2) {
                fifo[f_ende] = (int16_t)l; f_ende = (f_ende + 1) % FIFO_SAMPLES;
                fifo[f_ende] = (int16_t)r; f_ende = (f_ende + 1) % FIFO_SAMPLES;
                f_belegt += 2;
            } else {
                fifo[f_ende] = (int16_t)((l + r) / 2); f_ende = (f_ende + 1) % FIFO_SAMPLES;
                f_belegt += 1;
            }
        }
    }
}

static void holen(void) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!offen || !mk.used || !hc || !hc->iso_in_lesen) return;
    for (int i = 0; i < 512; i++) {
        int n = hc->iso_in_lesen(mk.adresse, mk.ep, pkt, sizeof(pkt));
        if (n < 0) break;
        pakete_gesamt++;
        if (n > 0) { byte_gesamt += (uint64_t)n; paket_umrechnen(pkt, n); }
    }
}

void usb_mikro_tick(void) {
    if (!offen) return;
    holen();
    uint64_t jetzt = timer_get_ticks();
    if (jetzt - t_diag >= 500) {
        if (t_diag) { dbgz("[mikro] Pakete=", pakete_gesamt); dbgz("[mikro] Bytes=", byte_gesamt); }
        t_diag = jetzt;
    }
}

int usb_mikro_pruefen(struct usb_geraet* g) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    int frei = -1; for (int i = KAM_MAX - 1; i >= 0; i--) if (!mks[i].used) frei = i;
    if (!g || frei < 0 || !hc || !hc->iso_in_einrichten || !hc->iso_in_starten || !hc->iso_in_lesen || !hc->iso_in_stoppen) return 0;
    int n = steuer(g->adresse, g->max_paketgroesse0, 0x80, 0x06, 0x0200, 0, konfig, 9, 1);
    if (n < 9) return 0;
    uint16_t gesamt = (uint16_t)(konfig[2] | (konfig[3] << 8));
    if (gesamt > sizeof(konfig)) gesamt = sizeof(konfig);
    n = steuer(g->adresse, g->max_paketgroesse0, 0x80, 0x06, 0x0200, 0, konfig, gesamt, 1);
    if (n < 9) return 0;
    if (gesamt > (uint16_t)n) gesamt = (uint16_t)n;

    static struct mik c;
    memset(&c, 0, sizeof(c));
    int cur_if = -1, cur_alt = 0, cur_cls = 0, cur_sub = 0, cur_proto = 0;
    int fmt_ok = 0; uint8_t nch = 0; int sub16 = 0;
    uint32_t raten[MAX_RATEN]; int nr = 0; int stetig = 0; uint32_t rmin = 0, rmax = 0;
    int gefunden = 0;
    int pos = konfig[0];
    while (pos + 2 <= (int)gesamt && !gefunden) {
        uint8_t len = konfig[pos], typ = konfig[pos + 1];
        if (len == 0) break;
        if (typ == 4 && pos + 9 <= (int)gesamt) {
            cur_if = konfig[pos + 2]; cur_alt = konfig[pos + 3];
            cur_cls = konfig[pos + 5]; cur_sub = konfig[pos + 6]; cur_proto = konfig[pos + 7];
            fmt_ok = 0; nch = 0; sub16 = 0; nr = 0; stetig = 0;
        } else if (typ == 0x24 && cur_cls == 1 && cur_sub == 2 && cur_proto == 0 && cur_alt != 0) {
            uint8_t st = konfig[pos + 2];
            if (st == 1 && len >= 7) { if (konfig[pos + 5] != 1 || konfig[pos + 6] != 0) fmt_ok = -1; }   /* PCM */
            if (st == 2 && len >= 8 && fmt_ok >= 0 && konfig[pos + 3] == 1) {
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
        } else if (typ == 5 && pos + 7 <= (int)gesamt && cur_cls == 1 && cur_sub == 2 && cur_proto == 0 && cur_alt != 0 &&
                   fmt_ok == 1 && sub16 && (nch == 1 || nch == 2) && (konfig[pos + 3] & 3) == 1 && (konfig[pos + 2] & 0x80)) {
            c.ifnr = (uint8_t)cur_if; c.alt = (uint8_t)cur_alt; c.ep = konfig[pos + 2];
            c.mps = (uint16_t)(konfig[pos + 4] | (konfig[pos + 5] << 8)) & 0x7FF;
            c.binterval = konfig[pos + 6];
            c.dev_ch = nch;
            c.stetig = stetig; c.rmin = rmin; c.rmax = rmax;
            c.n_raten = nr; for (int i = 0; i < nr; i++) c.raten[i] = raten[i];
            int p2 = pos + len;
            if (p2 + 4 <= (int)gesamt && konfig[p2 + 1] == 0x25 && konfig[p2 + 2] == 1) c.rate_ctrl = konfig[p2 + 3] & 1;
            gefunden = 1;
        }
        pos += len;
    }
    if (!gefunden || (!c.stetig && c.n_raten == 0) || c.mps == 0) return 0;

    mks[frei] = c;       /* eine laufende Aufnahme des anderen Mikrofons bleibt unberuehrt */
    mks[frei].used = 1;
    mks[frei].adresse = g->adresse; mks[frei].max0 = g->max_paketgroesse0;
    audio_aufnahme_zusatz_setzen(&usb_mikro_backend);
    treiber_eintragen(frei ? "usbmikro1" : "usbmikro0", "1.0", "USB-Mikrofon (Audio Class 1, Aufnahme)", TR_LAEUFT, TK_AUDIO);
    serial_debug_print("[mikro] USB-Mikrofon gefunden.\n");
    return 1;
}

void usb_mikro_entfernt(struct usb_geraet* g) {
    if (!g) return;
    int i = index_adresse(g->adresse);
    if (i < 0) return;
    if (offen && aktiv_i == i) offen = 0;
    mks[i].used = 0;
    if (!anzahl()) audio_aufnahme_zusatz_setzen(0);
    treiber_eintragen(i ? "usbmikro1" : "usbmikro0", "1.0", "USB-Mikrofon: entfernt", TR_KEIN_GERAET, TK_AUDIO);
}

int usb_mikro_verfuegbar(void) { return anzahl() > 0; }
int usb_mikro_hat(uint8_t adresse) { return index_adresse(adresse) >= 0; }
const char* usb_mikro_quelle(void) { return anzahl() ? "USB-Kamera-Mikrofon" : ""; }
int usb_mikro_offen(void) { return offen; }

/* Das Mikrofon der gewaehlten Kamera, sonst irgendein vorhandenes. */
int usb_mikro_oeffnen(uint32_t rate, uint8_t kanaele) {
    int i = index_adresse(uvc_adresse(0));
    for (int k = 0; i < 0 && k < KAM_MAX; k++) if (mks[k].used) i = k;
    return i < 0 ? -1 : usb_mikro_oeffnen_adresse(mks[i].adresse, rate, kanaele);
}

int usb_mikro_oeffnen_adresse(uint8_t adresse, uint32_t rate, uint8_t kanaele) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    int i = index_adresse(adresse);
    if (i < 0 || !hc) return -1;
    if (offen) return -2;
    aktiv_i = i;
    if (rate < 8000 || rate > 96000 || (kanaele != 1 && kanaele != 2)) return -1;
    dev_rate = rate_waehlen(&mk, rate);
    if (!dev_rate) return -1;
    aus_rate = rate; aus_ch = kanaele; acc = 0;
    f_kopf = f_ende = f_belegt = 0;
    pakete_gesamt = byte_gesamt = 0; t_diag = 0;
    if (!hc->iso_in_einrichten(mk.adresse, mk.ep, mk.mps, 0, mk.mps, mk.binterval)) {
        serial_debug_print("[mikro] Isochron-Endpunkt nicht einrichtbar.\n");
        return -1;
    }
    if (steuer(mk.adresse, mk.max0, 0x01, 0x0B, mk.alt, mk.ifnr, 0, 0, 0) < 0) {
        serial_debug_print("[mikro] SET_INTERFACE fehlgeschlagen.\n");
        hc->iso_in_stoppen(mk.adresse, mk.ep);
        return -1;
    }
    if (mk.rate_ctrl) {
        uint8_t f[3] = { (uint8_t)dev_rate, (uint8_t)(dev_rate >> 8), (uint8_t)(dev_rate >> 16) };
        steuer(mk.adresse, mk.max0, 0x22, 0x01, 0x0100, mk.ep, f, 3, 0);
    }
    if (!hc->iso_in_starten(mk.adresse, mk.ep)) {
        steuer(mk.adresse, mk.max0, 0x01, 0x0B, 0, mk.ifnr, 0, 0, 0);
        hc->iso_in_stoppen(mk.adresse, mk.ep);
        return -1;
    }
    offen = 1;
    return 0;
}

int usb_mikro_lesen(void* ziel, uint32_t max) {
    if (!offen) return -1;
    holen();
    int16_t* o = (int16_t*)ziel;
    uint32_t n = 0, cap = max / 2;
    while (n < cap && f_belegt > 0) {
        o[n++] = fifo[f_kopf]; f_kopf = (f_kopf + 1) % FIFO_SAMPLES; f_belegt--;
    }
    return (int)(n * 2);
}

void usb_mikro_schliessen(void) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!offen) return;
    offen = 0;
    if (!mk.used || !hc) return;
    hc->iso_in_stoppen(mk.adresse, mk.ep);   /* erst Endpunkt abmelden, dann Alternative 0 */
    steuer(mk.adresse, mk.max0, 0x01, 0x0B, 0, mk.ifnr, 0, 0, 0);
}

/* Backend nur fuer die Aufnahme (Fallback, wenn HDA/AC'97 keinen Eingang haben) */
static int b_verf(void) { return anzahl() > 0; }
static int b_oeffnen(uint32_t r, uint8_t c) { return usb_mikro_oeffnen(r, c); }
static int b_lesen(void* z, uint32_t m) { return usb_mikro_lesen(z, m); }
static void b_zu(void) { usb_mikro_schliessen(); }
static const char* b_quelle(void) { return usb_mikro_quelle(); }
static const struct audio_backend usb_mikro_backend = {
    .name = "USB-Mikrofon",
    .aufnahme_verfuegbar = b_verf,
    .aufnahme_oeffnen = b_oeffnen,
    .aufnahme_lesen = b_lesen,
    .aufnahme_schliessen = b_zu,
    .aufnahme_quelle = b_quelle,
};
