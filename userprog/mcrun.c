/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * mcrun.c — Laufzeit fuer uebersetzte MiniC-Programme (MCRUN.ELF)
 *
 * MCRUN.ELF ist die Vorlage: Die MiniC-Programmierumgebung (Knopf "Kompilieren", Strg+K) kopiert diese Datei und haengt das
 * uebersetzte Programm (Bytecode) an. Das Ergebnis ist eine eigenstaendige .ELF-Datei, die sich wie jedes andere Programm
 * starten laesst. Beim Start liest sie sich selbst (eigener_pfad()), findet am Dateiende das Programm und fuehrt es aus.
 * Das ist kein Maschinencode, sondern die MiniC-Laufzeit samt Programm in einer Datei.
 *
 * Dateiende:  [Programmdaten (mc_export)] [u32 Laenge] ["MCEXE001"]
 * Tasten (auch als Knopf): Strg+R Neustart, Esc Stopp, Strg+E Ausgabe leeren.
 */
#include "w95lib.h"
#include "leiste.h"
#include "font.h"
#include "minickern.h"

#define OC      86
#define OROWS   24
#define OL      400
#define OHEAD   0
#define CANVAS_MAXB 1000
#define CANVAS_MAXH 700
#define KLIENT_B (OC * 8 + 8)
#define OH      (OROWS * 16 + 4)
#define STAT_H  24
#define DATEI_MAX (1024 * 1024)

static int win, LH, KLIENT_H, OY, SY;
static int d_ausgabe = 1, d_status = 1, d_leiste = 1, d_alles = 1;
static uint32_t* canvas_px;
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void sapp(char* d, const char* s, int max) { int n = slen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void utoa_(char* b, uint64_t v) { char t[24]; int l = 0, p = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) b[p++] = t[--l]; b[p] = 0; }
static void sappz(char* d, int v, int max) { char t[24]; utoa_(t, (uint64_t)(v < 0 ? 0 : v)); sapp(d, t, max); }

#include "mcrt.h"

static uint8_t* datei;
static int blob_off, blob_len;
static char meldung[120]; static int meldung_ok;
static void melde(const char* t, int ok) { scopy(meldung, t, 120); meldung_ok = ok; d_status = 1; }

static int a_stop(void) { return laeuft; }
static int a_start(void) { return !laeuft; }
static const lk_t K[] = {
    { "Neu starten", 'r', MOD_STRG, 0, a_start }, { "Stopp", 27, 0, 0, a_stop },
    LK_TRENNER,
    { "Leeren", 'e', MOD_STRG, 0, 0 },
};

static void zeichne_ausgabe(void) {
    gfx_fill_rect(win, 0, OY, KLIENT_B, OH, COLOR_WHITE);
    gfx_draw_bevel(win, 0, OY, KLIENT_B, OH, 0);
    int last = o_last - o_scroll;
    for (int r = OROWS - 1; r >= 0; r--) {
        int idx = ((last - (OROWS - 1 - r)) % OL + OL) % OL;
        int y = OY + 2 + r * 16;
        gfx_draw_text(win, 4, y, ol[idx], ocol[idx]);
        if (r == OROWS - 1 && o_scroll == 0 && input_modus) {
            int x = 4 + slen(ol[idx]) * 8;
            gfx_draw_text(win, x, y, inbuf, 0x00000080);
            gfx_fill_rect(win, x + inn * 8, y, 8, 16, COLOR_BLACK);
        }
    }
}
static void zeichne_status(void) {
    gfx_fill_rect(win, 0, SY, KLIENT_B, STAT_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, SY, KLIENT_B, STAT_H, 0);
    const char* t = meldung[0] ? meldung : laeuft ? (input_modus ? "Programm wartet auf Ihre Eingabe." : "Programm laeuft ... (Esc oder Knopf Stopp beendet es)") : "Programm beendet.";
    gfx_draw_text(win, 8, SY + 4, t, meldung[0] ? (meldung_ok ? rgb(0, 110, 0) : rgb(176, 0, 0)) : COLOR_BLACK);
}
static void zeichnen(void) {
    if (d_alles) { d_alles = d_leiste = d_ausgabe = d_status = 1; }
    if (d_leiste) { leiste_zeichnen(win, K, LK_N(K), KLIENT_B); d_leiste = 0; }
    if (d_ausgabe) { zeichne_ausgabe(); d_ausgabe = 0; }
    if (d_status) { zeichne_status(); d_status = 0; }
    d_alles = 0;
    gfx_flush();
}

static void run_stop(const char* grund) {
    if (!laeuft) return;
    laeuft = 0; input_modus = 0; d_leiste = d_ausgabe = d_status = 1;
    out_zeile_farbe(grund, FARBE_INFO);
}
static int run_start(void) {
    canvas_schliessen();
    out_leeren(); meldung[0] = 0;
    if (mc_import(datei + blob_off, blob_len) != 0) { melde("Programmdaten sind beschaedigt.", 0); return -1; }
    mc.rng ^= (uint64_t)sys_get_ticks() * 0x9E3779B97F4A7C15ull; if (!mc.rng) mc.rng = 1;
    kq_a = kq_n = 0; click_offen = 0; input_modus = 0; inn = 0; ccolor = 0;
    laeuft = 1; t_start = ms_ticks();
    d_leiste = d_ausgabe = d_status = 1;
    return 0;
}
static void run_slice(void) {
    int st = mc_step(30000);
    if (st == MC_WAIT_INPUT && !input_modus) { input_modus = 1; inn = 0; inbuf[0] = 0; d_status = 1; }
    if (st == MC_DONE) {
        char m[80]; m[0] = 0; sapp(m, "[Programm beendet nach ", 80); sappz(m, (int)(ms_ticks() - t_start), 80); sapp(m, " ms]", 80);
        run_stop(m);
    } else if (st == MC_ERROR) {
        char m[200]; m[0] = 0;
        sapp(m, "Laufzeitfehler in Zeile ", 200); sappz(m, mc.err_line, 200); sapp(m, ": ", 200); sapp(m, mc.err, 200);
        laeuft = 0; input_modus = 0;
        out_zeile_farbe(m, FARBE_FEHLER); melde(m, 0);
        d_leiste = d_ausgabe = d_status = 1;
    }
    d_ausgabe = 1;
}
static void input_taste(int c) {
    d_ausgabe = 1;
    if (c == '\n' || c == '\r') {
        for (int i = 0; i < inn; i++) out_putc(inbuf[i], 0x00000080);
        out_putc('\n', FARBE_TEXT);
        input_modus = 0; mc_input_geben(inbuf, inn); inn = 0; d_status = 1;
        return;
    }
    if (c == '\b') { if (inn) inbuf[--inn] = 0; return; }
    if (c >= 32 && c < 127 && inn < 190) { inbuf[inn++] = (char)c; inbuf[inn] = 0; }
}
static void taste(int c, int mod) {
    int k = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (mod & MOD_STRG) {
        if (k == 'e') { out_leeren(); return; }
        if (k == 'r' && !laeuft) run_start();
        return;
    }
    if (!laeuft) return;
    if (c == 27) { run_stop("[Programm gestoppt]"); return; }
    if (input_modus) { input_taste(c); return; }
    if (kq_n < 32) { keyq[(kq_a + kq_n) % 32] = c; kq_n++; }
}
static void beenden(void) { canvas_schliessen(); win_destroy(win); sys_exit(); }

static void ereignis(struct event* e) {
    if (cwin >= 0 && e->window_id == (uint32_t)cwin) {
        switch (e->type) {
            case EVT_CLOSE: canvas_schliessen(); if (laeuft) run_stop("[Grafikfenster geschlossen - Programm beendet]"); break;
            case EVT_REDRAW: canvas_zeigen(); break;
            case EVT_KEY: if (!laeuft) { taste(e->param1, e->param2); break; }
                          if (e->param1 == 27 && !(e->param2 & MOD_STRG)) { run_stop("[Programm gestoppt]"); break; }
                          if (!input_modus && kq_n < 32) { keyq[(kq_a + kq_n) % 32] = e->param1; kq_n++; } break;
            case EVT_CLICK: mx_ = e->param1; my_ = e->param2; click_offen = 1; break;
            case EVT_MOVE: mx_ = e->param1; my_ = e->param2; break;
        }
        return;
    }
    switch (e->type) {
        case EVT_CLOSE: beenden(); break;
        case EVT_REDRAW: d_alles = 1; break;
        case EVT_KEY: taste(e->param1, e->param2); break;
        case EVT_CLICK:
            if (e->param2 < LH) { int c, m; if (leiste_klick(K, LK_N(K), KLIENT_B, e->param1, e->param2, &c, &m)) taste(c, m); }
            break;
        case EVT_SCROLL: o_scroll -= e->param1 * 3; if (o_scroll < 0) o_scroll = 0; if (o_scroll > OL - OROWS - 1) o_scroll = OL - OROWS - 1; d_ausgabe = 1; break;
    }
}

static int hat_programm(void) {
    char pf[264]; pf[0] = 0;
    if (eigener_pfad(pf, 264) <= 0) return 0;
    {   const char* nm = pf; for (const char* c = pf; *c; c++) if (*c == '\\' || *c == '/') nm = c + 1;
        char t[60]; t[0] = 0; int k = 0; while (nm[k] && nm[k] != '.' && k < 50) { t[k] = nm[k]; k++; } t[k] = 0;
        if (k > 0) win_set_title(win, t); }
    int fd = file_open(pf); if (fd < 0) return 0;
    int n = 0;
    for (;;) { int r = file_read(fd, datei + n, (size_t)(DATEI_MAX - n)); if (r <= 0) break; n += r; if (n >= DATEI_MAX) break; }
    file_close(fd);
    if (n < 16 + 44) return 0;
    const uint8_t* t = datei + n - 12;
    static const char mg[8] = { 'M', 'C', 'E', 'X', 'E', '0', '0', '1' };
    for (int i = 0; i < 8; i++) if (t[4 + i] != (uint8_t)mg[i]) return 0;
    uint32_t l = mc_rd32(t);
    if (l < 44 || l > (uint32_t)n - 12) return 0;
    blob_len = (int)l; blob_off = n - 12 - (int)l;
    return 1;
}

void _start(void) {
    LH = leiste_hoehe(K, LK_N(K), KLIENT_B);
    OY = LH; SY = OY + OH; KLIENT_H = SY + STAT_H;
    win = win_create("MiniC-Programm", 80, 20, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    uint64_t bedarf = (uint64_t)DATEI_MAX + (uint64_t)CANVAS_MAXB * CANVAS_MAXH * 4 + mc_speicherbedarf() + 65536;
    uint8_t* mem = (uint8_t*)sys_alloc((bedarf + 4095) / 4096);
    if (!mem) { gfx_draw_text(win, 10, 10, "Zu wenig Speicher.", COLOR_RED); gfx_flush(); sys_sleep(3000); win_destroy(win); sys_exit(); }
    datei = mem; mem += DATEI_MAX;
    canvas_px = (uint32_t*)mem; mem += (uint64_t)CANVAS_MAXB * CANVAS_MAXH * 4;
    mc_init(mem);
    mc.host.out = host_out; mc.host.gfx = host_gfx; mc.host.ticks = ms_ticks;
    out_leeren();

    if (!hat_programm()) {
        out_zeile_farbe("Das ist die MiniC-Laufzeit (Vorlage), kein fertiges Programm.", FARBE_INFO);
        out_zeile_farbe("Programme erzeugst du in der MiniC-Programmierumgebung: Knopf \"Kompilieren\" (Strg+K).", FARBE_INFO);
        melde("Kein Programm enthalten.", 0);
    } else run_start();
    struct event e;
    for (;;) {
        if (laeuft && !input_modus) {
            while (evt_poll(&e)) ereignis(&e);
            if (laeuft) run_slice();
            zeichnen();
            if (mc.state == MC_SLEEP || mc.waiting_sleep) sys_sleep(8); else sys_yield();
            continue;
        }
        evt_wait(&e);
        do { ereignis(&e); } while (evt_poll(&e));
        zeichnen();
    }
}
