/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "medienzugriff.h"
#include "uvc.h"
#include "audio.h"
#include "browserbild.h"
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "string.h"
#include "heap.h"

static int mz_win = -1;
WM_ID_REG(mz_win)
static volatile int mz_dlg;          /* 0 frei, 1 offen, 2 erlaubt, 3 blockiert */
static int mz_maske_frage, mz_erl;
static char mz_host[64];
static int mz_kam_offen, mz_mik_offen_;
static uint32_t mz_seq;
static uint8_t* mz_raw; static uint32_t mz_raw_cap = 2u * 1024u * 1024u;

int mz_verfuegbar(void) { return (uvc_verfuegbar() ? 1 : 0) | (audio_record_verfuegbar() ? 2 : 0); }
const char* mz_kamera_name(void) { return uvc_verfuegbar() ? uvc_name() : ""; }
const char* mz_mikro_name(void) { return audio_record_verfuegbar() ? audio_record_quelle() : ""; }

#define MZ_B 380
#define MZ_H 150
static void mz_zu(int id, int erlaubt) {
    wm_destroy_window(id); mz_win = -1; wm_mark_dirty();
    if (erlaubt) { mz_erl |= mz_maske_frage; mz_dlg = 2; } else mz_dlg = 3;
}
static void mz_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    char z[96]; int n = 0; const char* wer = mz_host[0] ? mz_host : "Diese Seite";
    while (wer[n] && n < 80) { z[n] = wer[n]; n++; } z[n] = 0;
    wg_text((int32_t)x + 10, (int32_t)y + 10, z, 0);
    const char* was = (mz_maske_frage == 3) ? "moechte Kamera und Mikrofon verwenden." : (mz_maske_frage == 1) ? "moechte die Kamera verwenden." : "moechte das Mikrofon verwenden.";
    wg_text((int32_t)x + 10, (int32_t)y + 28, was, 0);
    wg_text((int32_t)x + 10, (int32_t)y + 50, "Der Zugriff endet, wenn die Seite geschlossen wird.", 1);
    wg_knopf((int32_t)x + 10, (int32_t)y + (int32_t)h - 34, 110, WG_KNOPF_H, "Erlauben", 0, 1);
    wg_knopf((int32_t)x + (int32_t)w - 120, (int32_t)y + (int32_t)h - 34, 110, WG_KNOPF_H, "Blockieren", 0, 1);
}
static void mz_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { mz_zu(id, 0); return; }
    if (type == WM_EVENT_KEY) { if ((char)p1 == 27) mz_zu(id, 0); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch); (void)cx; (void)cy;
    if (wg_knopf_getroffen(10, (int32_t)ch - 34, 110, WG_KNOPF_H, rx, ry)) { mz_zu(id, 1); return; }
    if (wg_knopf_getroffen((int32_t)cw - 120, (int32_t)ch - 34, 110, WG_KNOPF_H, rx, ry)) mz_zu(id, 0);
}
int mz_fragen(int maske, const char* host) {
    if (mz_dlg == 1) return -1;
    mz_maske_frage = maske & 3;
    if (!mz_maske_frage) { mz_dlg = 3; return 0; }
    if ((mz_erl & mz_maske_frage) == mz_maske_frage) { mz_dlg = 2; return 0; }      /* schon erlaubt */
    { int k = 0; while (host && host[k] && k < 63) { mz_host[k] = host[k]; k++; } mz_host[k] = 0; }
    mz_dlg = 1;
    mz_win = wm_create_window("Kamera und Mikrofon", 260, 140, MZ_B, MZ_H, 0);
    if (mz_win < 0) { mz_dlg = 3; return 0; }
    wm_set_paint_callback(mz_win, mz_paint);
    wm_set_event_callback(mz_win, mz_event);
    return 0;
}
int mz_stand(void) {
    int s = mz_dlg;
    if (s == 1) return -1;
    if (s == 0) return 0;
    mz_dlg = 0; return s == 2 ? 1 : 0;
}
int mz_erlaubt(void) { return mz_erl; }

int mz_kam_oeffnen(int ww, int wh) {
    if (!(mz_erl & 1) || !uvc_verfuegbar()) return -1;
    if (mz_kam_offen) return -2;
    if (ww <= 0) ww = 640; if (wh <= 0) wh = 480;
    int best = -1; long bd = 0x7fffffff; struct uvc_modus_info m;
    for (int i = 0, n = uvc_modus_anzahl(); i < n; i++) {
        if (uvc_modus_lesen(i, &m) != 0 || m.w * m.h > 1280u * 720u || m.n_fps < 1) continue;
        long d = (long)(m.w > (uint32_t)ww ? m.w - ww : ww - m.w) + (long)(m.h > (uint32_t)wh ? m.h - wh : wh - m.h);
        if (m.format == UVC_FMT_YUY2) d += 40;                       /* MJPEG bevorzugen (mehr Bilder/s auf USB 2) */
        if (d < bd) { bd = d; best = i; }
    }
    if (best < 0 || uvc_modus_lesen(best, &m) != 0) return -3;
    if (!mz_raw) { uint64_t sn; mz_raw = (uint8_t*)browserbild_puffer(mz_raw_cap, &sn); if (!mz_raw) return -4; }
    int r = uvc_oeffnen(best, (int)m.fps[0]);
    if (r < 0) return r;
    mz_kam_offen = 1; mz_seq = 0;
    return (int)((m.w << 16) | m.h);
}
int mz_kam_bild(uint8_t* ziel, uint32_t max_px, int* ow, int* oh) {
    if (!mz_kam_offen || !mz_raw) return -1;
    uint32_t fmt = 0, w = 0, h = 0;
    int n = uvc_bild(mz_raw, mz_raw_cap, &mz_seq, &fmt, &w, &h);
    if (n <= 0) return n;
    if (fmt == UVC_FMT_YUY2) {
        if ((uint64_t)w * h > max_px || (uint64_t)w * h * 2 > (uint64_t)n) return 0;
        for (uint32_t i = 0, np = w * h / 2; i < np; i++) {
            int y0 = mz_raw[i * 4], u = mz_raw[i * 4 + 1] - 128, y1 = mz_raw[i * 4 + 2], v = mz_raw[i * 4 + 3] - 128;
            int rr = (359 * v) >> 8, gg = (88 * u + 183 * v) >> 8, bb = (454 * u) >> 8;
            int ys[2] = { y0, y1 };
            for (int k = 0; k < 2; k++) {
                int r = ys[k] + rr, g = ys[k] - gg, b = ys[k] + bb;
                uint8_t* o = ziel + (uint64_t)(i * 2 + k) * 4;
                o[0] = (uint8_t)(r < 0 ? 0 : r > 255 ? 255 : r); o[1] = (uint8_t)(g < 0 ? 0 : g > 255 ? 255 : g); o[2] = (uint8_t)(b < 0 ? 0 : b > 255 ? 255 : b); o[3] = 255;
            }
        }
        *ow = (int)w; *oh = (int)h; return 1;
    }
    int iw = 0, ih = 0; uint64_t seiten = 0; const char* fe = 0;
    uint32_t* px = browserbild_mjpeg_argb(mz_raw, (uint32_t)n, &iw, &ih, &seiten, &fe);
    if (!px) return 0;                                              /* defektes Bild: das naechste abwarten */
    if ((uint64_t)iw * ih > max_px) { browserbild_puffer_frei(px, seiten); return 0; }
    for (uint64_t i = 0, np = (uint64_t)iw * ih; i < np; i++) {
        uint32_t c = px[i]; uint8_t* o = ziel + i * 4;
        o[0] = (uint8_t)(c >> 16); o[1] = (uint8_t)(c >> 8); o[2] = (uint8_t)c; o[3] = 255;
    }
    browserbild_puffer_frei(px, seiten);
    *ow = iw; *oh = ih; return 1;
}
void mz_kam_schliessen(void) { if (mz_kam_offen) { uvc_schliessen(); mz_kam_offen = 0; } }

int mz_mik_oeffnen(uint32_t rate) {
    if (!(mz_erl & 2)) return -1;
    if (mz_mik_offen_) return -2;
    int r = audio_record_open(rate ? rate : 44100, 1);
    if (r == 0) mz_mik_offen_ = 1;
    return r;
}
int mz_mik_lesen(void* ziel, uint32_t max) { return mz_mik_offen_ ? audio_record_read(ziel, max) : -1; }
void mz_mik_schliessen(void) { if (mz_mik_offen_) { audio_record_close(); mz_mik_offen_ = 0; } }
void mz_seitenende(void) {
    mz_kam_schliessen(); mz_mik_schliessen(); mz_erl = 0;
    if (mz_win >= 0) { wm_destroy_window(mz_win); mz_win = -1; wm_mark_dirty(); }
    mz_dlg = 0;
}
