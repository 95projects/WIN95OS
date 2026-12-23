/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * rekorder.c — Rekorder (Sprachaufnahme) fuer Win95OS.
 *
 * Nimmt vom Mikrofon bzw. Line-In auf (Intel HDA; siehe kernel/hda.c, Abschnitt Aufnahme), 16 Bit,
 * Mono oder Stereo, 8000 / 16000 / 22050 / 44100 / 48000 Hz, speichert als WAV. Pegelanzeige und Verlauf
 * zeigen live, ob etwas ankommt. Die Aufnahme liegt im Arbeitsspeicher (bis ca. 16 MB).
 *
 * Alle Tasten gibt es auch als Knoepfe (userlib/leiste.h):
 *   R          Aufnehmen         S / Leertaste   Stopp bzw. Aufnehmen/Stopp umschalten
 *   Strg+S     Speichern (WAV)   N               Neu (Aufnahme verwerfen)
 *   M          Mono/Stereo       F               Abtastrate weiter
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"

#define KB 560
#define LH LK_H(2)
#define KH (LH + 190)
#define MAXSEITEN 4096                 /* 16 MB */
#define VERLAUF 520

static int win;
static uint8_t* mem; static uint32_t cap, len;     /* Aufnahme: Bytes */
static int aufnahme_an, quelle_ok, dirty = 1;
static char quelle[24];
static uint32_t raten[] = { 8000, 16000, 22050, 44100, 48000 };
static int rate_i = 1, stereo = 0, gespeichert = 1;
static int pegel, spitze;                        /* 0..100 */
static uint8_t verlauf[VERLAUF]; static int verl_n;
static uint32_t v_max, v_zaehl, v_pro;           /* Maximum der laufenden 50-ms-Scheibe */
static char meldung[96] = "";
static char pfad[264] = "C:\\";

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void anh(char* d, const char* s, int max) { int n = slen(d); kopie(d + n, s, max - n); }
static void zahl_an(char* d, uint32_t v, int max) { char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } char o[12]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; anh(d, o, max); }
static void melde(const char* t) { kopie(meldung, t, sizeof meldung); dirty = 1; }

static uint32_t rate(void) { return raten[rate_i]; }
static uint32_t byte_pro_s(void) { return rate() * (stereo ? 4u : 2u); }

static void stoppen(void) {
    if (!aufnahme_an) return;
    aufnahme_schliessen(); aufnahme_an = 0;
    char m[96] = "Aufnahme beendet: "; zahl_an(m, len / byte_pro_s(), 96); anh(m, " s", 96);
    melde(m); dirty = 1;
}

static void starten(void) {
    if (aufnahme_an) return;
    if (!quelle_ok) { melde("Kein Aufnahmeeingang gefunden (Mikrofon/Line-In an Intel HDA)."); return; }
    if (len > 0 && !gespeichert && len > 0) { /* weiter anhaengen ist nur bei gleichem Format sinnvoll: neu beginnen erst mit N */ }
    if (aufnahme_oeffnen(rate(), stereo ? 2 : 1) != 0) { melde("Eingang konnte nicht geoeffnet werden."); return; }
    aufnahme_an = 1; v_max = 0; v_zaehl = 0; v_pro = byte_pro_s() / 20 / (stereo ? 4 : 2); if (!v_pro) v_pro = 1;
    melde("Aufnahme laeuft ..."); dirty = 1;
}

static void neu(void) {
    stoppen(); len = 0; verl_n = 0; pegel = spitze = 0; gespeichert = 1; melde("Neue Aufnahme."); 
}

static void poll_aufnahme(void) {
    static uint8_t buf[8192];
    if (!aufnahme_an) return;
    for (int runde = 0; runde < 8; runde++) {
        int n = aufnahme_lesen(buf, sizeof buf);
        if (n < 0) { stoppen(); melde("Aufnahme abgebrochen (Eingang nicht mehr lesbar)."); return; }
        if (n == 0) break;
        if (len + (uint32_t)n > cap) { n = (int)(cap - len); stoppen(); melde("Speicher voll - Aufnahme beendet."); }
        for (int i = 0; i < n; i++) mem[len + i] = buf[i];
        int16_t* s = (int16_t*)buf; int ns = n / 2, kan = stereo ? 2 : 1;
        for (int i = 0; i < ns; i++) {
            int v = s[i] < 0 ? -s[i] : s[i];
            if ((uint32_t)v > v_max) v_max = (uint32_t)v;
            if ((i % kan) == kan - 1 && ++v_zaehl >= v_pro) {
                int p = (int)(v_max * 100 / 32768); if (p > 100) p = 100;
                pegel = p; if (p > spitze) spitze = p;
                if (verl_n < VERLAUF) verlauf[verl_n++] = (uint8_t)p;
                else { for (int k = 1; k < VERLAUF; k++) verlauf[k - 1] = verlauf[k]; verlauf[VERLAUF - 1] = (uint8_t)p; }
                v_max = 0; v_zaehl = 0; dirty = 1;
            }
        }
        len += (uint32_t)n;
        if (!aufnahme_an) return;
    }
    dirty = 1; gespeichert = 0;
}

static void w32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static void speichern(void) {
    stoppen();
    if (len == 0) { melde("Nichts aufgenommen."); return; }
    char p[264]; kopie(p, pfad, 264);
    int r = datei_dialog(win, KB, KH, 1, "Aufnahme speichern", "WAV", p);
    dirty = 1;
    if (r < 0) { return; }
    if (r == 0) { melde("Speichern abgebrochen."); return; }
    kopie(pfad, p, 264);
    if (file_open(p) >= 0) { /* vorhanden: neu anlegen */ file_delete(p); }
    if (file_create(p) != 0) { melde("Datei konnte nicht angelegt werden."); return; }
    int fd = file_open(p);
    if (fd < 0) { melde("Datei konnte nicht geoeffnet werden."); return; }
    uint8_t h[44]; for (int i = 0; i < 44; i++) h[i] = 0;
    uint32_t bps = byte_pro_s(); int kan = stereo ? 2 : 1;
    h[0]='R'; h[1]='I'; h[2]='F'; h[3]='F'; w32(h + 4, 36 + len); h[8]='W'; h[9]='A'; h[10]='V'; h[11]='E';
    h[12]='f'; h[13]='m'; h[14]='t'; h[15]=' '; w32(h + 16, 16); h[20] = 1; h[22] = (uint8_t)kan;
    w32(h + 24, rate()); w32(h + 28, bps); h[32] = (uint8_t)(kan * 2); h[34] = 16;
    h[36]='d'; h[37]='a'; h[38]='t'; h[39]='a'; w32(h + 40, len);
    int ok = file_write(fd, h, 44) == 44;
    uint32_t off = 0;
    while (ok && off < len) { uint32_t c = len - off > 16384 ? 16384 : len - off; ok = file_write(fd, mem + off, c) == (int)c; off += c; }
    file_close(fd);
    if (ok) { gespeichert = 1; melde("Gespeichert."); } else melde("Schreibfehler - Datei unvollstaendig!");
}

static void format_wechseln(int was) {
    if (aufnahme_an || len > 0) { melde("Format aendert sich nur bei leerer Aufnahme (N = neu)."); return; }
    if (was == 0) rate_i = (rate_i + 1) % 5; else stereo = !stereo;
    dirty = 1;
}

static int an_aufnehmen(void) { return aufnahme_an; }
static int aktiv_aufnehmen(void) { return !aufnahme_an && quelle_ok; }
static int aktiv_stopp(void) { return aufnahme_an; }
static int aktiv_speichern(void) { return len > 0; }
static int aktiv_neu(void) { return len > 0 || aufnahme_an; }

static const lk_t K[] = {
    { "Aufnehmen", 'r', 0, an_aufnehmen, aktiv_aufnehmen },
    { "Stopp", 's', 0, 0, aktiv_stopp },
    LK_TRENNER,
    { "Speichern", 's', MOD_STRG, 0, aktiv_speichern },
    { "Neu", 'n', 0, 0, aktiv_neu },
    LK_TRENNER,
    { "Mono/Stereo", 'm', 0, 0, 0 },
    { "Rate", 'f', 0, 0, 0 },
};

static void taste(int c, int mod) {
    if (c >= 'A' && c <= 'Z') c += 32;
    if (c == ' ' && !mod) { if (aufnahme_an) stoppen(); else starten(); return; }
    if (c == 'r' && !mod) starten();
    else if (c == 's' && (mod & MOD_STRG)) speichern();
    else if (c == 's') stoppen();
    else if (c == 'n' && !mod) neu();
    else if (c == 'm' && !mod) format_wechseln(1);
    else if (c == 'f' && !mod) format_wechseln(0);
    dirty = 1;
}

static void zeichnen(void) {
    wg_fenster_setzen(win);
    int lh = leiste_hoehe(K, LK_N(K), KB);
    gfx_fill_rect(win, 0, 0, KB, KH, COLOR_GREY);
    leiste_zeichnen(win, K, LK_N(K), KB);
    int y = lh + 8;
    char z[96] = "Quelle: "; anh(z, quelle_ok ? quelle : "keine", 96);
    anh(z, "    Format: ", 96); zahl_an(z, rate(), 96); anh(z, " Hz, 16 Bit, ", 96); anh(z, stereo ? "Stereo" : "Mono", 96);
    wg_text(8, y, z, 0);
    char t[96] = "Dauer: "; uint32_t s = byte_pro_s() ? len / byte_pro_s() : 0;
    zahl_an(t, s / 60, 96); anh(t, ":", 96); if (s % 60 < 10) anh(t, "0", 96); zahl_an(t, s % 60, 96);
    anh(t, "    Groesse: ", 96); zahl_an(t, (len + 512) / 1024, 96); anh(t, " KB", 96);
    wg_text(8, y + 18, t, 0);
    /* Pegel */
    wg_text(8, y + 42, "Pegel", 0);
    gfx_fill_rect(win, 70, y + 42, 300, 14, COLOR_WHITE);
    gfx_draw_rect(win, 70, y + 42, 300, 14, COLOR_DARK_GREY);
    int bw = pegel * 298 / 100;
    gfx_fill_rect(win, 71, y + 43, bw, 12, pegel > 90 ? COLOR_RED : COLOR_GREEN);
    if (spitze > 0) gfx_fill_rect(win, 71 + spitze * 298 / 100 - 1, y + 43, 2, 12, COLOR_NAVY);
    /* Verlauf */
    gfx_fill_rect(win, 8, y + 66, VERLAUF + 2, 66, COLOR_WHITE);
    gfx_draw_rect(win, 8, y + 66, VERLAUF + 2, 66, COLOR_DARK_GREY);
    for (int i = 0; i < verl_n; i++) {
        int hh = verlauf[i] * 31 / 100;
        gfx_fill_rect(win, 9 + i, y + 66 + 33 - hh, 1, 2 * hh + 1, COLOR_NAVY);
    }
    wg_text(8, y + 138, meldung[0] ? meldung : "Bereit.", 1);
    if (!quelle_ok) wg_text(8, y + 154, "Aufnahme braucht einen Eingang (Mikrofon/Line-In).", 1);
    else wg_text(8, y + 154, "Gespeicherte WAV-Dateien oeffnet die Medienwiedergabe.", 1);
}

static void klick(int x, int y) {
    int c, m;
    if (leiste_klick(K, LK_N(K), KB, x, y, &c, &m)) taste(c, m);
}

void _start(void) {
    win = win_create("Rekorder", 30, 20, KB + 6, KH + 24);
    if (win < 0) sys_exit();
    mem = (uint8_t*)sys_alloc(MAXSEITEN);
    cap = mem ? (uint32_t)MAXSEITEN * 4096u : 0;
    if (!mem) melde("Kein Speicher fuer die Aufnahme.");
    quelle_ok = aufnahme_info(quelle, sizeof quelle) > 0 && mem != 0;
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
        }
        poll_aufnahme();
        if (dirty && laeuft) { zeichnen(); dirty = 0; }
        sys_sleep(15);
    }
    if (aufnahme_an) aufnahme_schliessen();
    win_destroy(win);
    sys_exit();
}
