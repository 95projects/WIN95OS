/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * vncserver.c - Bildschirmfreigabe (VNC/RFB-Server). Siehe vncserver.h und FREIGABE_STATUS.md.
 *
 * Ablauf: Eine Kernel-Task lauscht (tcp_listen/tcp_annehmen), fuehrt pro Betrachter den RFB-Handshake
 * (Version, Kennwort-Abfrage mit DES, ServerInit) und liefert danach auf Anforderung Bildaenderungen.
 * Aenderungen werden in 16x16-Kacheln gegen ein Schattenbild verglichen; geaenderte Kacheln eines
 * Streifens werden als Hextile-Rechteck gesendet (einfarbig, wenige Teilrechtecke oder Raw).
 * Das Schattenbild wird VOR dem Senden aktualisiert (ohne Abgabe der Kernel-Sperre) und dient danach
 * als Quelle, damit ein waehrend des Sendens neu gezeichneter Bildschirm das Rechteck nicht zerreisst.
 */
#include "vncserver.h"
#include "../userlib/vncdes.h"
#include "framebuffer.h"
#include "netdev.h"
#include "tcp.h"
#include "task.h"
#include "smp_lock.h"
#include "timer.h"
#include "heap.h"
#include "string.h"
#include "mouse.h"
#include "keyboard.h"
#include "geraetekrypto.h"

#define KACHEL 16
#define AUS_MAX 65536

/* ───── Zustand ───── */
static volatile int g_laeuft, g_stop, g_verbunden, g_trennen, g_taste_sed;
static volatile uint32_t g_version, g_kib;
static const char* g_status = "Aus";
static uint16_t g_port;
static char g_kennwort[16];
static int g_nur_ansicht;

static void status(const char* s) { g_status = s; g_version++; }

int vnc_server_laeuft(void) { return g_laeuft; }
int vnc_server_verbunden(void) { return g_verbunden; }
const char* vnc_server_status(void) { return g_status; }
uint32_t vnc_server_version(void) { return g_version; }
uint32_t vnc_server_bytes(void) { return g_kib; }
void vnc_server_trennen(void) { g_trennen = 1; }
int vnc_server_strgaltentf_abholen(void) { int r = g_taste_sed; g_taste_sed = 0; return r; }

/* ───── Sitzungszustand ───── */
struct sitz {
    tcp_handle h;
    uint8_t* aus; int aus_n;                 /* Ausgabepuffer */
    uint8_t rx[8192]; int rx_n; uint32_t skip;
    uint32_t* schatten; uint32_t sw, sh;     /* Schattenbild (dicht gepackt, sw*4 Byte je Zeile) */
    uint8_t* schmutz;                        /* je Kachel 1 = geaendert */
    int bpp, grosse_endian, rmax, gmax, bmax, rsh, gsh, bsh, schnell;
    int hextile_ok, groesse_ok;              /* Kodierungen, die der Betrachter versteht */
    int anfrage, inkrementell; int ax, ay, aw, ah;
    int voll;                                /* ganzes Bild neu senden */
    int fehler;
    uint8_t tasten; int ctrl, alt;           /* Zeiger-Tasten, Modifier des Betrachters */
    uint32_t bytes;
};

static void tick_warten(uint64_t t) {        /* t Ticks (10 ms) abwarten, Task laeuft weiter */
    uint64_t ende = timer_get_ticks() + t;
    while (timer_get_ticks() < ende) netdev_bg_schritt();
}

/* ───── Senden ───── */
static int spuelen(struct sitz* s) {
    int off = 0;
    while (off < s->aus_n && !s->fehler) {
        int n = s->aus_n - off; if (n > 8192) n = 8192;
        int r = tcp_senden(s->h, s->aus + off, (uint16_t)n, 400);
        if (r != n) { s->fehler = 1; break; }
        off += n; s->bytes += (uint32_t)n; g_kib = s->bytes >> 10;
        if (g_stop || g_trennen) { s->fehler = 1; break; }
    }
    s->aus_n = 0;
    return s->fehler ? -1 : 0;
}
static void sende(struct sitz* s, const void* d, int n) {
    const uint8_t* p = (const uint8_t*)d;
    while (n > 0 && !s->fehler) {
        int fr = AUS_MAX - s->aus_n;
        if (fr == 0) { spuelen(s); continue; }
        int k = n < fr ? n : fr;
        memcpy(s->aus + s->aus_n, p, (size_t)k); s->aus_n += k; p += k; n -= k;
    }
}
static void b1(struct sitz* s, unsigned v) { uint8_t c = (uint8_t)v; sende(s, &c, 1); }
static void b2(struct sitz* s, unsigned v) { uint8_t c[2] = { (uint8_t)(v >> 8), (uint8_t)v }; sende(s, c, 2); }
static void b4(struct sitz* s, uint32_t v) { uint8_t c[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; sende(s, c, 4); }

/* ───── Empfangen ───── */
static int lesen_genau(struct sitz* s, void* buf, int n, uint64_t timeout) {
    uint8_t* p = (uint8_t*)buf; int got = 0;
    uint64_t ende = timer_get_ticks() + timeout;
    while (got < n) {
        if (g_stop || g_trennen) return -1;
        int r = tcp_lesen(s->h, p + got, (uint16_t)(n - got));
        if (r > 0) { got += r; continue; }
        if (r < 0) return -1;
        if (timer_get_ticks() >= ende) return -1;
        netdev_bg_schritt();
    }
    return 0;
}

/* ───── Pixel ───── */
static inline uint32_t roh_zu_rgb(uint32_t v) {      /* Bildpuffer-Pixel -> 0x00RRGGBB */
    return fb_get_swap_rb() ? (((v & 0xFF) << 16) | (v & 0xFF00) | ((v >> 16) & 0xFF)) : (v & 0xFFFFFF);
}
static inline uint32_t zu_format(struct sitz* s, uint32_t rgb) {
    uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    if (s->schnell) return rgb;
    return ((r * (uint32_t)s->rmax + 127) / 255) << s->rsh | ((g * (uint32_t)s->gmax + 127) / 255) << s->gsh | ((b * (uint32_t)s->bmax + 127) / 255) << s->bsh;
}
static void pix_aus(struct sitz* s, uint32_t rgb) {
    uint32_t v = zu_format(s, rgb);
    int n = s->bpp / 8;
    uint8_t c[4];
    for (int i = 0; i < n; i++) c[i] = (uint8_t)(v >> (s->grosse_endian ? 8 * (n - 1 - i) : 8 * i));
    sende(s, c, n);
}
static void format_standard(struct sitz* s) {
    s->bpp = 32; s->grosse_endian = 0; s->rmax = s->gmax = s->bmax = 255; s->rsh = 16; s->gsh = 8; s->bsh = 0; s->schnell = 1;
}
static void format_setzen(struct sitz* s, const uint8_t* f) {   /* 16 Byte PIXEL_FORMAT */
    int bpp = f[0], wahr = f[3];
    if (!wahr || (bpp != 8 && bpp != 16 && bpp != 32)) { format_standard(s); return; }   /* Farbtabelle: nicht unterstuetzt -> Standard */
    s->bpp = bpp; s->grosse_endian = f[2];
    s->rmax = (f[4] << 8) | f[5]; s->gmax = (f[6] << 8) | f[7]; s->bmax = (f[8] << 8) | f[9];
    s->rsh = f[10]; s->gsh = f[11]; s->bsh = f[12];
    if (s->rmax < 1 || s->gmax < 1 || s->bmax < 1) { format_standard(s); return; }
    s->schnell = (bpp == 32 && !s->grosse_endian && s->rmax == 255 && s->gmax == 255 && s->bmax == 255 && s->rsh == 16 && s->gsh == 8 && s->bsh == 0);
}

/* ───── Bildabgleich ───── */
static int bild_vorbereiten(struct sitz* s, uint32_t w, uint32_t h) {
    if (s->schatten && s->sw == w && s->sh == h) return 0;
    if (s->schatten) kfree(s->schatten);
    if (s->schmutz) kfree(s->schmutz);
    s->schatten = (uint32_t*)kmalloc((size_t)w * h * 4);
    uint32_t kn = ((w + KACHEL - 1) / KACHEL) * ((h + KACHEL - 1) / KACHEL);
    s->schmutz = (uint8_t*)kmalloc(kn);
    if (!s->schatten || !s->schmutz) { if (s->schatten) kfree(s->schatten); if (s->schmutz) kfree(s->schmutz); s->schatten = 0; s->schmutz = 0; return -1; }
    s->sw = w; s->sh = h; s->voll = 1;
    memset(s->schatten, 0, (size_t)w * h * 4);
    return 1;
}

/* Vergleicht den Bildpuffer mit dem Schattenbild im Anfragebereich, uebernimmt Aenderungen ins Schattenbild
 * und markiert Kacheln. Rueckgabe: Anzahl geaenderter Kacheln. Gibt die Kernel-Sperre NICHT ab. */
static int bild_abgleichen(struct sitz* s) {
    uint32_t pitch; const uint32_t* fb = fb_zeichenpuffer(&pitch);
    uint32_t w = s->sw, h = s->sh;
    uint32_t kx = (w + KACHEL - 1) / KACHEL, ky = (h + KACHEL - 1) / KACHEL;
    uint32_t x0 = (uint32_t)s->ax, y0 = (uint32_t)s->ay, x1 = x0 + (uint32_t)s->aw, y1 = y0 + (uint32_t)s->ah;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    memset(s->schmutz, 0, kx * ky);
    int anz = 0;
    for (uint32_t ty = y0 / KACHEL; ty * KACHEL < y1; ty++) {
        for (uint32_t tx = x0 / KACHEL; tx * KACHEL < x1; tx++) {
            uint32_t px = tx * KACHEL, py = ty * KACHEL;
            uint32_t pw = px + KACHEL > w ? w - px : KACHEL, ph = py + KACHEL > h ? h - py : KACHEL;
            int anders = s->voll || !s->inkrementell;
            if (!anders) for (uint32_t r = 0; r < ph && !anders; r++)
                if (memcmp((const uint8_t*)fb + (size_t)(py + r) * pitch + px * 4, s->schatten + (size_t)(py + r) * w + px, pw * 4) != 0) anders = 1;
            if (!anders) continue;
            for (uint32_t r = 0; r < ph; r++)
                memcpy(s->schatten + (size_t)(py + r) * w + px, (const uint8_t*)fb + (size_t)(py + r) * pitch + px * 4, pw * 4);
            s->schmutz[ty * kx + tx] = 1; anz++;
        }
    }
    return anz;
}

/* ───── Hextile ───── */
static void kachel_senden(struct sitz* s, uint32_t px, uint32_t py, uint32_t pw, uint32_t ph, int* hg_gueltig, uint32_t* hg) {
    uint32_t t[KACHEL * KACHEL];
    for (uint32_t r = 0; r < ph; r++)
        for (uint32_t c = 0; c < pw; c++) t[r * KACHEL + c] = roh_zu_rgb(s->schatten[(size_t)(py + r) * s->sw + px + c]);
    uint32_t bg = t[0]; int einfarbig = 1;
    for (uint32_t r = 0; r < ph && einfarbig; r++) for (uint32_t c = 0; c < pw; c++) if (t[r * KACHEL + c] != bg) { einfarbig = 0; break; }
    int pb = s->bpp / 8;
    if (einfarbig) {
        if (*hg_gueltig && *hg == bg) { b1(s, 0); }
        else { b1(s, 2); pix_aus(s, bg); *hg = bg; *hg_gueltig = 1; }
        return;
    }
    /* Teilrechtecke (alle farbig): Hintergrund = Pixel links oben, Rest per Zeilenlaufe + Erweiterung nach unten */
    uint8_t bedeckt[KACHEL][KACHEL]; memset(bedeckt, 0, sizeof bedeckt);
    uint8_t sr[256 * 4]; int sn = 0, ueber = 0;   /* x, y, w-1|h-1, (Farbe als Index in sf) */
    uint32_t sf[256];
    for (uint32_t r = 0; r < ph && !ueber; r++) {
        for (uint32_t c = 0; c < pw; c++) {
            if (bedeckt[r][c] || t[r * KACHEL + c] == bg) continue;
            uint32_t f = t[r * KACHEL + c], bw = 1, bh = 1;
            while (c + bw < pw && !bedeckt[r][c + bw] && t[r * KACHEL + c + bw] == f) bw++;
            for (; r + bh < ph; bh++) {
                int ok = 1;
                for (uint32_t k = 0; k < bw; k++) if (bedeckt[r + bh][c + k] || t[(r + bh) * KACHEL + c + k] != f) { ok = 0; break; }
                if (!ok) break;
            }
            for (uint32_t rr = 0; rr < bh; rr++) for (uint32_t k = 0; k < bw; k++) bedeckt[r + rr][c + k] = 1;
            if (sn >= 255 || (sn + 1) * (pb + 2) + pb >= (int)(pw * ph) * pb) { ueber = 1; break; }
            sr[sn * 4] = (uint8_t)c; sr[sn * 4 + 1] = (uint8_t)r; sr[sn * 4 + 2] = (uint8_t)(bw - 1); sr[sn * 4 + 3] = (uint8_t)(bh - 1);
            sf[sn] = f; sn++;
        }
    }
    if (!ueber && sn > 0) {
        int bg_neu = !(*hg_gueltig && *hg == bg);
        b1(s, 8 | 16 | (bg_neu ? 2 : 0));
        if (bg_neu) { pix_aus(s, bg); *hg = bg; *hg_gueltig = 1; }
        b1(s, (unsigned)sn);
        for (int i = 0; i < sn; i++) { pix_aus(s, sf[i]); b1(s, (unsigned)((sr[i * 4] << 4) | sr[i * 4 + 1])); b1(s, (unsigned)((sr[i * 4 + 2] << 4) | sr[i * 4 + 3])); }
        return;
    }
    b1(s, 1);
    for (uint32_t r = 0; r < ph; r++) for (uint32_t c = 0; c < pw; c++) pix_aus(s, t[r * KACHEL + c]);
    *hg_gueltig = 0;   /* nach Raw Hintergrund neu angeben */
}

static void rechteck_roh(struct sitz* s, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    b2(s, x); b2(s, y); b2(s, w); b2(s, h); b4(s, 0);
    for (uint32_t r = 0; r < h; r++) {
        for (uint32_t c = 0; c < w; c++) { pix_aus(s, roh_zu_rgb(s->schatten[(size_t)(y + r) * s->sw + x + c])); }
        if (s->aus_n > AUS_MAX - 4096) spuelen(s);
    }
}

static void aktualisierung_senden(struct sitz* s) {
    uint32_t w = s->sw, h = s->sh;
    uint32_t kx = (w + KACHEL - 1) / KACHEL, ky = (h + KACHEL - 1) / KACHEL;
    /* Streifen (Kachelzeile) -> Laufe zusammenhaengender Kacheln = Rechtecke; erst zaehlen */
    uint32_t zahl = 0;
    for (uint32_t ty = 0; ty < ky; ty++) { int in = 0; for (uint32_t tx = 0; tx < kx; tx++) { int d = s->schmutz[ty * kx + tx]; if (d && !in) zahl++; in = d; } }
    if (!zahl) return;
    b1(s, 0); b1(s, 0); b2(s, zahl);
    for (uint32_t ty = 0; ty < ky; ty++) {
        uint32_t tx = 0;
        while (tx < kx) {
            if (!s->schmutz[ty * kx + tx]) { tx++; continue; }
            uint32_t e = tx; while (e < kx && s->schmutz[ty * kx + e]) e++;
            uint32_t x = tx * KACHEL, y = ty * KACHEL, rw = (e * KACHEL > w ? w : e * KACHEL) - x, rh = (y + KACHEL > h ? h - y : KACHEL);
            if (s->hextile_ok) {
                b2(s, x); b2(s, y); b2(s, rw); b2(s, rh); b4(s, 5);
                int hg_ok = 0; uint32_t hg = 0;
                for (uint32_t k = tx; k < e; k++) {
                    uint32_t px = k * KACHEL, pw = px + KACHEL > w ? w - px : KACHEL;
                    kachel_senden(s, px, y, pw, rh, &hg_ok, &hg);
                }
            } else rechteck_roh(s, x, y, rw, rh);
            if (s->aus_n > AUS_MAX - 8192) spuelen(s);
            if (s->fehler) return;
            tx = e;
        }
    }
    spuelen(s);
}

/* ───── Eingabe ───── */
static void taste_umsetzen(struct sitz* s, uint32_t ks, int down) {
    if (g_nur_ansicht) return;
    int sc = -1;
    switch (ks) {
    case 0xFFE1: sc = 0x2A; break; case 0xFFE2: sc = 0x36; break;
    case 0xFFE3: sc = 0x1D; s->ctrl = down; break; case 0xFFE4: sc = 0x11D; s->ctrl = down; break;
    case 0xFFE9: case 0xFFE7: sc = 0x38; s->alt = down; break; case 0xFFEA: case 0xFFE8: sc = 0x138; s->alt = down; break;
    case 0xFFEB: sc = 0x15B; break; case 0xFFEC: sc = 0x15C; break;
    }
    if (sc >= 0) { keyboard_taste(sc, down, 1); return; }
    if (!down) return;
    int z = -1;
    if (ks >= 0x20 && ks <= 0x7E) z = (int)ks;
    else if (ks >= 0xA0 && ks <= 0xFF) z = (int)ks;
    else if (ks == 0x20AC || ks == 0x10020AC) z = 0x80;
    else if (ks >= 0x01000000 && ks < 0x01000100) z = (int)(ks & 0xFF);
    else switch (ks) {
    case 0xFF08: z = '\b'; break; case 0xFF09: z = '\t'; break;
    case 0xFF0D: case 0xFF8D: z = '\n'; break; case 0xFF1B: z = 27; break;
    case 0xFFFF: if (s->ctrl && s->alt) { g_taste_sed = 1; return; } z = KEY_CODE_ENTF; break;
    case 0xFF50: z = KEY_CODE_POS1; break; case 0xFF51: z = KEY_CODE_LINKS; break; case 0xFF52: z = KEY_CODE_HOCH; break;
    case 0xFF53: z = KEY_CODE_RECHTS; break; case 0xFF54: z = KEY_CODE_RUNTER; break;
    case 0xFF55: z = 0x0B; break; case 0xFF56: z = 0x0C; break;
    case 0xFF57: z = KEY_CODE_ENDE; break; case 0xFF63: z = KEY_CODE_EINFG; break;
    default:
        if (ks >= 0xFFBE && ks <= 0xFFC9) z = KEY_CODE_F1 + (int)(ks - 0xFFBE);
        else if (ks >= 0xFFB0 && ks <= 0xFFB9) z = '0' + (int)(ks - 0xFFB0);
        break;
    }
    if (z < 0) return;
    /* Strg+Alt zusammen bei einem Zeichen = AltGr-Nachbildung mancher Betrachter: Modifier loesen */
    if (ks >= 0x20 && s->ctrl && s->alt) { keyboard_taste(0x1D, 0, 1); keyboard_taste(0x11D, 0, 1); keyboard_taste(0x38, 0, 1); keyboard_taste(0x138, 0, 1); }
    keyboard_inject_char((char)z);
}

static void zeiger_umsetzen(struct sitz* s, uint8_t maske, uint32_t x, uint32_t y) {
    if (g_nur_ansicht) return;
    uint8_t b = 0;
    if (maske & 1) b |= MOUSE_LEFT;
    if (maske & 2) b |= MOUSE_MIDDLE;
    if (maske & 4) b |= MOUSE_RIGHT;
    uint32_t w = fb_desk_width(), h = fb_desk_height();
    if (x >= w) x = w ? w - 1 : 0;
    if (y >= h) y = h ? h - 1 : 0;
    mouse_position_inject((int32_t)x, (int32_t)y, b);
    if ((maske & 8) && !(s->tasten & 8)) mouse_wheel_inject(-1);
    if ((maske & 16) && !(s->tasten & 16)) mouse_wheel_inject(1);
    s->tasten = maske;
}

/* ───── Nachrichten des Betrachters ───── */
static int nachrichten(struct sitz* s) {
    for (;;) {
        if (s->skip) { int k = s->rx_n; if ((uint32_t)k > s->skip) k = (int)s->skip; s->skip -= (uint32_t)k; memmove(s->rx, s->rx + k, (size_t)(s->rx_n - k)); s->rx_n -= k; if (s->skip) return 0; }
        if (s->rx_n < 1) return 0;
        int t = s->rx[0], len;
        switch (t) {
        case 0: len = 20; break;
        case 2: if (s->rx_n < 4) return 0; len = 4 + 4 * ((s->rx[2] << 8) | s->rx[3]); if (len > (int)sizeof s->rx) return -1; break;
        case 3: len = 10; break;
        case 4: len = 8; break;
        case 5: len = 6; break;
        case 6: len = 8; break;
        default: return -1;
        }
        if (s->rx_n < len) return 0;
        const uint8_t* m = s->rx;
        switch (t) {
        case 0: format_setzen(s, m + 4); break;
        case 2: {
            int n = (m[2] << 8) | m[3]; s->hextile_ok = 0; s->groesse_ok = 0;
            for (int i = 0; i < n; i++) { int32_t e = (int32_t)((uint32_t)m[4 + 4 * i] << 24 | (uint32_t)m[5 + 4 * i] << 16 | (uint32_t)m[6 + 4 * i] << 8 | m[7 + 4 * i]); if (e == 5) s->hextile_ok = 1; if (e == -223) s->groesse_ok = 1; }
            break; }
        case 3:
            s->anfrage = 1; s->inkrementell = m[1]; s->ax = (m[2] << 8) | m[3]; s->ay = (m[4] << 8) | m[5]; s->aw = (m[6] << 8) | m[7]; s->ah = (m[8] << 8) | m[9];
            if (!m[1]) s->voll = 1;
            break;
        case 4: taste_umsetzen(s, (uint32_t)m[4] << 24 | (uint32_t)m[5] << 16 | (uint32_t)m[6] << 8 | m[7], m[1]); break;
        case 5: zeiger_umsetzen(s, m[1], (uint32_t)(m[2] << 8 | m[3]), (uint32_t)(m[4] << 8 | m[5])); break;
        case 6: s->skip = ((uint32_t)m[4] << 24 | (uint32_t)m[5] << 16 | (uint32_t)m[6] << 8 | m[7]); break;
        }
        memmove(s->rx, s->rx + len, (size_t)(s->rx_n - len)); s->rx_n -= len;
    }
}

/* ───── Handshake ───── */
static int handshake(struct sitz* s) {
    uint8_t v[12];
    sende(s, "RFB 003.008\n", 12); spuelen(s);
    if (lesen_genau(s, v, 12, 1000) < 0) return -1;
    if (memcmp(v, "RFB 003.", 8) != 0) return -1;
    int minor = (v[8] - '0') * 100 + (v[9] - '0') * 10 + (v[10] - '0');
    int v33 = minor < 7, v38 = minor >= 8;
    int mit_kw = g_kennwort[0] != 0;
    if (v33) { b4(s, mit_kw ? 2 : 1); spuelen(s); }
    else {
        b1(s, 1); b1(s, mit_kw ? 2 : 1); spuelen(s);
        uint8_t w; if (lesen_genau(s, &w, 1, 1000) < 0 || w != (mit_kw ? 2 : 1)) return -1;
    }
    if (mit_kw) {
        uint8_t ch[16], an[16], soll[16];
        gk_zufall_aussen(ch, 16);
        sende(s, ch, 16); spuelen(s);
        if (lesen_genau(s, an, 16, 3000) < 0) return -1;
        vnc_antwort(g_kennwort, ch, soll);
        int diff = 0; for (int i = 0; i < 16; i++) diff |= an[i] ^ soll[i];
        if (diff) {
            status("Falsches Kennwort vom Betrachter");
            tick_warten(150);   /* Raten bremsen */
            b4(s, 1);
            if (v38) { const char* t = "Falsches Kennwort"; b4(s, (uint32_t)strlen(t)); sende(s, t, (int)strlen(t)); }
            spuelen(s);
            return -1;
        }
        b4(s, 0); spuelen(s);
    } else if (v38) { b4(s, 0); spuelen(s); }
    uint8_t teilen; if (lesen_genau(s, &teilen, 1, 1000) < 0) return -1;
    uint32_t w = fb_desk_width(), h = fb_desk_height();
    if (bild_vorbereiten(s, w, h) < 0) return -1;
    b2(s, w); b2(s, h);
    uint8_t pf[16] = { 32, 24, 0, 1, 0, 255, 0, 255, 0, 255, 16, 8, 0, 0, 0, 0 };   /* 32 Bit, Tiefe 24, little endian, true colour, RGB 16/8/0 */
    sende(s, pf, 16);
    const char* name = "Win95OS"; b4(s, (uint32_t)strlen(name)); sende(s, name, (int)strlen(name));
    spuelen(s);
    return s->fehler ? -1 : 0;
}

static void sitzung(tcp_handle h) {
    struct sitz* s = (struct sitz*)kmalloc(sizeof *s);
    if (!s) { tcp_schliessen(h, 100); return; }
    memset(s, 0, sizeof *s);
    s->h = h; s->aus = (uint8_t*)kmalloc(AUS_MAX);
    if (!s->aus) { kfree(s); tcp_schliessen(h, 100); return; }
    format_standard(s);
    g_trennen = 0; g_kib = 0;
    status("Betrachter verbindet sich ...");
    if (handshake(s) == 0) {
        g_verbunden = 1; status(g_nur_ansicht ? "Verbunden (nur Ansicht)" : "Verbunden");
        uint64_t letzte = 0; int leer = 0;
        while (!g_stop && !g_trennen && !s->fehler) {
            int r = tcp_lesen(h, s->rx + s->rx_n, (uint16_t)(sizeof s->rx - (size_t)s->rx_n));
            if (r < 0) break;
            if (r > 0) s->rx_n += r;
            if (nachrichten(s) < 0) break;
            uint64_t jetzt = timer_get_ticks();
            if (s->anfrage && jetzt - letzte >= 3) {
                letzte = jetzt;
                uint32_t w = fb_desk_width(), hh = fb_desk_height();
                int neu = 0;
                if (w != s->sw || hh != s->sh) {
                    if (!s->groesse_ok) { status("Aufloesung geaendert - Betrachter versteht das nicht"); break; }
                    neu = bild_vorbereiten(s, w, hh);
                    if (neu < 0) { status("Zu wenig Speicher fuer das Schattenbild"); break; }
                    {
                        b1(s, 0); b1(s, 0); b2(s, 1); b2(s, 0); b2(s, 0); b2(s, w); b2(s, hh); b4(s, (uint32_t)-223); spuelen(s);
                    }
                    s->ax = 0; s->ay = 0; s->aw = (int)w; s->ah = (int)hh; s->voll = 1;
                }
                if (bild_abgleichen(s) > 0) {
                    s->voll = 0; s->anfrage = 0;
                    aktualisierung_senden(s);
                }
            }
            if ((++leer & 31) == 0) { tcp_handle h2 = tcp_annehmen(0); if (h2 >= 0) tcp_schliessen(h2, 50); }   /* zweiten Betrachter abweisen */
            netdev_bg_schritt();
        }
    }
    g_verbunden = 0;
    tcp_schliessen(h, 100);
    if (s->schatten) kfree(s->schatten);
    if (s->schmutz) kfree(s->schmutz);
    kfree(s->aus); kfree(s);
    g_trennen = 0;
}

/* ───── Task ───── */
static void vs_task(void) {
    kernel_lock();
    int tid = task_current_id();
    netdev_koop_anmelden(tid);
    struct netdev* dev = netdev_default();
    if (!dev) { status("Keine Netzwerkkarte gefunden"); }
    else {
        tcp_listen(dev, g_port);
        status("Wartet auf Betrachter");
        while (!g_stop) {
            tcp_handle h = tcp_annehmen(20);
            if (h < 0) { netdev_bg_schritt(); continue; }
            sitzung(h);
            if (!g_stop) status("Wartet auf Betrachter");
        }
        tcp_horchen_beenden();
    }
    netdev_koop_abmelden(tid);
    g_verbunden = 0; g_laeuft = 0;
    if (!dev) { /* Fehlertext stehen lassen */ } else status("Aus");
    kernel_unlock();
    task_exit();
}

int vnc_server_starten(uint16_t port, const char* kennwort, int nur_ansicht) {
    if (g_laeuft) return 0;
    g_port = port ? port : VNC_PORT_STANDARD;
    int i = 0; if (kennwort) while (kennwort[i] && i < 8) { g_kennwort[i] = kennwort[i]; i++; }
    g_kennwort[i] = 0;
    g_nur_ansicht = nur_ansicht; g_stop = 0; g_trennen = 0; g_laeuft = 1;
    if (task_create_kernel("vncserver", vs_task) < 0) { g_laeuft = 0; status("Task konnte nicht gestartet werden"); return -1; }
    status("Startet ...");
    return 0;
}

void vnc_server_stoppen(void) {
    if (!g_laeuft) return;
    g_stop = 1;
    status("Wird beendet ...");
}
