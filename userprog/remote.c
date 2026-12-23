/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * remote.c — Remote Desktop fuer Win95OS (REMOTE.ELF, installierbares Paket REMOTE.PKG).
 *
 * VNC-Client (RFB 3.3 / 3.7 / 3.8): zeigt den Bildschirm eines anderen Rechners im Fenster und gibt Maus und Tastatur
 * weiter. Server gibt es fuer Windows (TightVNC, UltraVNC, RealVNC), Linux (x11vnc, TigerVNC), macOS (Bildschirmfreigabe)
 * und in QEMU (-vnc).
 *
 * Kann:   Anmeldung ohne Kennwort oder mit VNC-Kennwort (DES-Antwort, siehe userlib/vncdes.h), Kodierungen Raw, CopyRect,
 *         Hextile, Aenderung der Fernbildschirm-Groesse, Anpassen an das Fenster oder 1:1 mit Verschieben, linke/rechte
 *         Maustaste, Mausrad, Tastatur (Latin-1, Pfeile, F1-F12 ...), Strg+Alt+Entf, Windows-Taste, Alt+Tab,
 *         .VNC-Dateien (Verbindung oeffnen/speichern), letzte Adresse wird gemerkt (ohne Kennwort).
 * Kann nicht (ehrlich):
 *         KEINE Verschluesselung (VNC-Klartext im Netz; das Kennwort wird nur mit DES beantwortet - im Heimnetz oder ueber
 *         einen SSH-/VPN-Tunnel nutzen). Kein RDP, keine Zwischenablage, kein Ton, keine Dateiuebertragung,
 *         keine Kodierungen ZRLE/Tight (der Server schickt dann Hextile - bei grossen Bildschirmen etwas mehr Daten),
 *         nur eine Maus-Taste gleichzeitig beim Ziehen (die linke), Tasten werden als Druck+Loslassen gesendet
 *         (Taste gedrueckt halten wiederholt wie beim Server ueblich nicht), Mittlere Maustaste fehlt.
 *
 * Bedienung: jede Taste gibt es auch als Knopf (userlib/leiste.h). Im Anmeldebild: Eingabetaste = Verbinden,
 * Strg+O = Oeffnen (.VNC), Strg+S = Speichern. Waehrend der Verbindung gehen ALLE Tasten an den Fernrechner;
 * die Knoepfe oben (Trennen, Strg+Alt+Entf, ...) sind dann nur per Maus bedienbar.
 */
#include "w95lib.h"
#include "widgets.h"
#include "framebuffer_user.h"
#include "leiste.h"
#include "dateidialog.h"
#include "vncdes.h"

#define NOOPT __attribute__((optimize("no-tree-loop-distribute-patterns")))
void* memcpy(void* d, const void* s, size_t n) NOOPT;
void* memmove(void* d, const void* s, size_t n) NOOPT;
void* memset(void* d, int c, size_t n) NOOPT;
int memcmp(const void* a, const void* b, size_t n) NOOPT;
void* memcpy(void* d, const void* s, size_t n) {
    uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)s;
    while (n >= 8) { *(uint64_t*)a = *(const uint64_t*)b; a += 8; b += 8; n -= 8; }
    while (n--) *a++ = *b++;
    return d;
}
void* memmove(void* d, const void* s, size_t n) {
    uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)s;
    if (a < b) { while (n--) *a++ = *b++; }
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
void* memset(void* d, int c, size_t n) {
    uint8_t* a = (uint8_t*)d; uint64_t v = (uint8_t)c; v |= v << 8; v |= v << 16; v |= v << 32;
    while (n >= 8) { *(uint64_t*)a = v; a += 8; n -= 8; }
    while (n--) *a++ = (uint8_t)c;
    return d;
}
int memcmp(const void* a, const void* b, size_t n) {
    const uint8_t* x = (const uint8_t*)a; const uint8_t* y = (const uint8_t*)b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

/* ───────── Zustand ───────── */
enum { S_AUS, S_VERB, S_PROTO, S_LAUF };
/* Parser-Zustaende */
enum { P_VER, P_SECLIST, P_SEC3, P_CHAL, P_SECRES, P_REASON, P_SINIT, P_MSG, P_RECT, P_RAW, P_COPY, P_HEX, P_SKIP };

#define RX_GR      (256 * 1024)
#define MAX_PIXEL  (16u * 1024 * 1024)     /* 64 MB Fernbild */
#define VIEW_MAXB  4096
#define STRIPE     8

static int win = -1, cw = 800, ch = 600;
static int zustand = S_AUS, ps = P_VER;
static int hnd = -1, verz = 8;
static uint8_t* rx; static int rn, rp;
static uint32_t* fb; static uint32_t fbcap;
static int fbw, fbh;
static char meldung[160];
static char servername[64];
static struct wg_textfeld feld[2];      /* 0 Adresse, 1 Kennwort */
static int feld_i;
static int dirty;                       /* 1 = alles neu zeichnen, 2 = nur Bildausschnitt */
static uint64_t t_aktiv;                /* letzte Aktivitaet im Verbindungsaufbau */
static int cv_abbruch;

/* Anzeige */
static int fit = 1, pan_x, pan_y;
static int v_x, v_y, v_w, v_h;          /* Bildbereich im Fenster */
static int g_ox, g_oy, g_dw, g_dh, g_sx, g_sy, g_sw, g_sh;   /* Ziel (im Bildbereich) und Quelle (im Fernbild) */
static int d_x0, d_y0, d_x1, d_y1;      /* ungezeichneter Bereich im Fernbild */
static uint64_t t_gezeichnet;
static uint32_t strip[VIEW_MAXB * STRIPE];
static uint16_t xmap[VIEW_MAXB];

/* Protokoll-Zwischenstand */
static int rects_left, rx_x, rx_y, rx_w, rx_h;
static int raw_x, raw_y;
static int htx, hty; static uint32_t hx_bg, hx_fg;
static int skip_n;
static int reason_len = -1;

/* Eingabe */
static int ml_down, last_mx, last_my, mx_neu;
static int send_mask;

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int min_i(int a, int b) { return a < b ? a : b; }
static int max_i(int a, int b) { return a > b ? a : b; }
static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static int be16(const uint8_t* p) { return (p[0] << 8) | p[1]; }
static void put16(uint8_t* p, int v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void melde(const char* t) { kopie(meldung, t, sizeof meldung); dirty = 1; }

/* ───────── Netz ───────── */
static void trennen(const char* grund) {
    if (hnd >= 0) { netz_schliessen(hnd); hnd = -1; }
    if (zustand == S_VERB) cv_abbruch = 1;
    zustand = S_AUS; ps = P_VER; rn = rp = 0; ml_down = 0; send_mask = 0;
    if (grund) kopie(meldung, grund, sizeof meldung); else meldung[0] = 0;
    win_set_title(win, "Remote Desktop");
    dirty = 1;
}

static int sende(const void* b, int n) {
    const uint8_t* p = (const uint8_t*)b; int off = 0; uint64_t t0 = sys_get_ticks();
    while (off < n) {
        int r = netz_senden(hnd, p + off, n - off);
        if (r < 0) { trennen("Senden fehlgeschlagen - Verbindung getrennt."); return 0; }
        if (r == 0) { if (sys_get_ticks() - t0 > 500) { trennen("Der Server nimmt keine Daten mehr an."); return 0; } sys_yield(); }
        off += r;
    }
    return 1;
}

static void anfrage(int inkrementell) {
    uint8_t m[10]; m[0] = 3; m[1] = (uint8_t)inkrementell; put16(m + 2, 0); put16(m + 4, 0); put16(m + 6, fbw); put16(m + 8, fbh);
    sende(m, 10);
}
static void taste_senden(uint32_t ks, int down) { uint8_t m[8] = { 4, (uint8_t)down, 0, 0 }; put32(m + 4, ks); sende(m, 8); }
static void zeiger_senden(int mask, int x, int y) {
    uint8_t m[6]; m[0] = 5; m[1] = (uint8_t)mask;
    x = x < 0 ? 0 : (x >= fbw ? fbw - 1 : x); y = y < 0 ? 0 : (y >= fbh ? fbh - 1 : y);
    put16(m + 2, x); put16(m + 4, y); sende(m, 6);
}

/* ───────── Fernbild ───────── */
static void dirty_add(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (d_x1 <= d_x0) { d_x0 = x; d_y0 = y; d_x1 = x + w; d_y1 = y + h; }
    else { d_x0 = min_i(d_x0, x); d_y0 = min_i(d_y0, y); d_x1 = max_i(d_x1, x + w); d_y1 = max_i(d_y1, y + h); }
    if (!dirty) dirty = 2;
}

static void starte_anzeige(void) {   /* nach neuem Fernbild: Verschiebung zuruecksetzen */
    pan_x = pan_y = 0; d_x0 = d_y0 = d_x1 = d_y1 = 0;
}

static uint32_t px(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16); }

static int hex_tile(void) {
    int av = rn - rp; if (av < 1) return 0;
    const uint8_t* p = rx + rp;
    int tw = min_i(16, rx_w - htx), th = min_i(16, rx_h - hty);
    int s = p[0], o = 1;
    uint32_t* z = fb + (size_t)(rx_y + hty) * fbw + rx_x + htx;
    if (s & 1) {
        int need = 1 + tw * th * 4; if (av < need) return 0;
        for (int yy = 0; yy < th; yy++) for (int xx = 0; xx < tw; xx++) z[(size_t)yy * fbw + xx] = px(p + o + (yy * tw + xx) * 4);
        rp += need; return 1;
    }
    uint32_t bg = hx_bg, fg = hx_fg;
    if (s & 2) { if (av < o + 4) return 0; bg = px(p + o); o += 4; }
    if (s & 4) { if (av < o + 4) return 0; fg = px(p + o); o += 4; }
    int ns = 0;
    if (s & 8) {
        if (av < o + 1) return 0;
        ns = p[o++];
        if (av < o + ns * ((s & 16) ? 6 : 2)) return 0;
    }
    for (int yy = 0; yy < th; yy++) for (int xx = 0; xx < tw; xx++) z[(size_t)yy * fbw + xx] = bg;
    for (int i = 0; i < ns; i++) {
        uint32_t c = fg;
        if (s & 16) { c = px(p + o); o += 4; }
        int xy = p[o++], wh = p[o++];
        int sx = xy >> 4, sy = xy & 15, sw = (wh >> 4) + 1, sh = (wh & 15) + 1;
        for (int yy = sy; yy < sy + sh && yy < th; yy++) for (int xx = sx; xx < sx + sw && xx < tw; xx++) z[(size_t)yy * fbw + xx] = c;
    }
    hx_bg = bg; hx_fg = fg;
    rp += o; return 1;
}

static int fb_bereitstellen(int w, int h) {
    if (w <= 0 || h <= 0 || (uint64_t)w * (uint64_t)h > MAX_PIXEL) return 0;
    uint32_t need = (uint32_t)(w * h);
    if (!fb || fbcap < need) {
        uint32_t* n = (uint32_t*)sys_alloc(((uint64_t)need * 4 + 4095) / 4096);
        if (!n) return 0;
        fb = n; fbcap = need;   /* der alte Speicher bleibt bis zum Programmende belegt */
    }
    fbw = w; fbh = h;
    for (uint32_t i = 0; i < need; i++) fb[i] = 0;
    return 1;
}

static void nachricht_senden_init(void) {
    uint8_t pf[20] = { 0, 0, 0, 0, 32, 24, 0, 1, 0, 255, 0, 255, 0, 255, 16, 8, 0, 0, 0, 0 };   /* 32 Bit, Rot ab Bit 16 -> Wort 0x00RRGGBB */
    sende(pf, 20);
    uint8_t se[4 + 16] = { 2, 0, 0, 4 };
    put32(se + 4, 5); put32(se + 8, 1); put32(se + 12, 0); put32(se + 16, (uint32_t)-223);   /* Hextile, CopyRect, Raw, DesktopSize */
    sende(se, 20);
}

/* Einen Schritt des Parsers; 1 = weitergekommen, 0 = wartet auf Daten, -1 = beendet (Fehler schon gemeldet) */
static int schritt(void) {
    int av = rn - rp; const uint8_t* p = rx + rp;
    switch (ps) {
    case P_VER: {
        if (av < 12) return 0;
        if (p[0] != 'R' || p[1] != 'F' || p[2] != 'B' || p[3] != ' ') { trennen("Das ist kein VNC-Server (falsche Begruessung)."); return -1; }
        int minor = (p[8] - '0') * 100 + (p[9] - '0') * 10 + (p[10] - '0');
        verz = minor >= 8 ? 8 : (minor >= 7 ? 7 : 3);
        char a[12] = { 'R','F','B',' ','0','0','3','.','0','0','0','\n' }; a[10] = (char)('0' + verz);
        rp += 12;
        if (!sende(a, 12)) return -1;
        ps = verz == 3 ? P_SEC3 : P_SECLIST; return 1;
    }
    case P_SECLIST: {
        if (av < 1) return 0;
        int n = p[0];
        if (n == 0) { rp += 1; ps = P_REASON; reason_len = -1; return 1; }
        if (av < 1 + n) return 0;
        int sel = 0;
        for (int i = 0; i < n; i++) if (p[1 + i] == 1) sel = 1;
        if (!sel) for (int i = 0; i < n; i++) if (p[1 + i] == 2) sel = 2;
        if (!sel) { trennen("Der Server verlangt ein Anmeldeverfahren, das dieses Programm nicht kann (nur Keine und VNC-Kennwort)."); return -1; }
        rp += 1 + n;
        uint8_t s = (uint8_t)sel; if (!sende(&s, 1)) return -1;
        if (sel == 2) ps = P_CHAL;
        else if (verz == 8) ps = P_SECRES;
        else { uint8_t ci = 1; if (!sende(&ci, 1)) return -1; ps = P_SINIT; }
        return 1;
    }
    case P_SEC3: {
        if (av < 4) return 0;
        uint32_t t = be32(p); rp += 4;
        if (t == 0) { ps = P_REASON; reason_len = -1; return 1; }
        if (t == 1) { uint8_t ci = 1; if (!sende(&ci, 1)) return -1; ps = P_SINIT; return 1; }
        if (t == 2) { ps = P_CHAL; return 1; }
        trennen("Der Server verlangt ein unbekanntes Anmeldeverfahren."); return -1;
    }
    case P_CHAL: {
        if (av < 16) return 0;
        uint8_t ant[16]; vnc_antwort(feld[1].text, p, ant); rp += 16;
        if (!sende(ant, 16)) return -1;
        ps = P_SECRES; return 1;
    }
    case P_SECRES: {
        if (av < 4) return 0;
        uint32_t r = be32(p); rp += 4;
        if (r == 0) { uint8_t ci = 1; if (!sende(&ci, 1)) return -1; ps = P_SINIT; return 1; }
        if (verz == 8) { ps = P_REASON; reason_len = -1; return 1; }
        trennen("Anmeldung abgelehnt (falsches Kennwort?)."); return -1;
    }
    case P_REASON: {
        if (reason_len < 0) { if (av < 4) return 0; reason_len = (int)be32(p); rp += 4; return 1; }
        int n = reason_len > 100 ? 100 : reason_len;
        if (av < n) return 0;
        char t[160]; const char* v = "Server lehnt ab: ";
        int q = 0; while (v[q]) { t[q] = v[q]; q++; }
        for (int i = 0; i < n; i++) t[q++] = (p[i] >= 32 && p[i] < 127) ? (char)p[i] : '?';
        t[q] = 0; trennen(t); return -1;
    }
    case P_SINIT: {
        if (av < 24) return 0;
        int nl = (int)be32(p + 20); if (nl < 0 || nl > 4096) { trennen("Ungueltige Antwort des Servers."); return -1; }
        if (av < 24 + nl) return 0;
        int w = be16(p), h = be16(p + 2);
        int n = nl < 63 ? nl : 63; for (int i = 0; i < n; i++) servername[i] = (p[24 + i] >= 32 && p[24 + i] < 127) ? (char)p[24 + i] : '?';
        servername[n] = 0;
        rp += 24 + nl;
        if (!fb_bereitstellen(w, h)) { trennen("Der Fernbildschirm ist zu gross fuer den Speicher dieses Programms."); return -1; }
        starte_anzeige();
        nachricht_senden_init();
        anfrage(0);
        { char t[100]; const char* v = "Remote Desktop - "; int q = 0; while (v[q]) { t[q] = v[q]; q++; } for (int i = 0; servername[i] && q < 98; i++) t[q++] = servername[i]; t[q] = 0; win_set_title(win, t); }
        zustand = S_LAUF; ps = P_MSG; meldung[0] = 0; dirty = 1; return 1;
    }
    case P_MSG: {
        if (av < 1) return 0;
        int t = p[0];
        if (t == 0) { if (av < 4) return 0; rects_left = be16(p + 2); rp += 4; ps = P_RECT; return 1; }
        if (t == 1) { if (av < 6) return 0; int n = be16(p + 3); skip_n = 6 + n * 6; ps = P_SKIP; return 1; }
        if (t == 2) { rp += 1; return 1; }
        if (t == 3) { if (av < 8) return 0; uint32_t l = be32(p + 4); rp += 8; skip_n = (int)l; ps = P_SKIP; return 1; }
        trennen("Unbekannte Nachricht vom Server."); return -1;
    }
    case P_SKIP: {
        /* Bei P_MSG-Typ 1 wurden die Header-Bytes noch nicht verbraucht: skip_n zaehlt ab rp */
        int n = skip_n < av ? skip_n : av;
        rp += n; skip_n -= n;
        if (skip_n == 0) { ps = P_MSG; return 1; }
        return n > 0 ? 1 : 0;
    }
    case P_RECT: {
        if (rects_left == 0) { anfrage(1); ps = P_MSG; return 1; }
        if (av < 12) return 0;
        rx_x = be16(p); rx_y = be16(p + 2); rx_w = be16(p + 4); rx_h = be16(p + 6);
        int32_t enc = (int32_t)be32(p + 8);
        rp += 12; rects_left--;
        if (enc == -223) {
            if (!fb_bereitstellen(rx_w, rx_h)) { trennen("Der Fernbildschirm ist zu gross geworden."); return -1; }
            starte_anzeige(); dirty = 1; anfrage(0); return 1;
        }
        if (rx_x + rx_w > fbw || rx_y + rx_h > fbh) { trennen("Der Server schickt ein Rechteck ausserhalb des Bildschirms."); return -1; }
        if (enc == 0) { raw_x = raw_y = 0; ps = P_RAW; dirty_add(rx_x, rx_y, rx_w, rx_h); if (rx_w == 0 || rx_h == 0) ps = P_RECT; return 1; }
        if (enc == 1) { ps = P_COPY; return 1; }
        if (enc == 5) { htx = hty = 0; hx_bg = hx_fg = 0; ps = P_HEX; dirty_add(rx_x, rx_y, rx_w, rx_h); if (rx_w == 0 || rx_h == 0) ps = P_RECT; return 1; }
        trennen("Der Server benutzt eine nicht angeforderte Kodierung."); return -1;
    }
    case P_RAW: {
        int n = av / 4; if (n == 0) return 0;
        while (n-- > 0) {
            fb[(size_t)(rx_y + raw_y) * fbw + rx_x + raw_x] = px(rx + rp);
            rp += 4;
            if (++raw_x == rx_w) { raw_x = 0; if (++raw_y == rx_h) { ps = P_RECT; break; } }
        }
        return 1;
    }
    case P_COPY: {
        if (av < 4) return 0;
        int sx = be16(p), sy = be16(p + 2); rp += 4;
        if (sx + rx_w > fbw || sy + rx_h > fbh) { trennen("Ungueltiges Kopier-Rechteck vom Server."); return -1; }
        if (sy < rx_y || (sy == rx_y && sx < rx_x)) {
            for (int y = rx_h - 1; y >= 0; y--) memmove(fb + (size_t)(rx_y + y) * fbw + rx_x, fb + (size_t)(sy + y) * fbw + sx, (size_t)rx_w * 4);
        } else {
            for (int y = 0; y < rx_h; y++) memmove(fb + (size_t)(rx_y + y) * fbw + rx_x, fb + (size_t)(sy + y) * fbw + sx, (size_t)rx_w * 4);
        }
        dirty_add(rx_x, rx_y, rx_w, rx_h); ps = P_RECT; return 1;
    }
    case P_HEX: {
        int r = hex_tile(); if (r <= 0) return 0;
        htx += 16; if (htx >= rx_w) { htx = 0; hty += 16; }
        if (hty >= rx_h) ps = P_RECT;
        return 1;
    }
    }
    return 0;
}

static void daten_holen(void) {
    if (hnd < 0) return;
    for (int runde = 0; runde < 16 && hnd >= 0; runde++) {
        if (rp == rn) rp = rn = 0;
        else if (rp > 0 && RX_GR - rn < 16384) { memmove(rx, rx + rp, (size_t)(rn - rp)); rn -= rp; rp = 0; }
        int frei = RX_GR - rn; if (frei > 16384) frei = 16384;   /* Systemaufruf liest hoechstens 16 KB */
        int r = frei > 0 ? netz_lesen(hnd, rx + rn, frei) : 0;
        if (r > 0) { rn += r; t_aktiv = sys_get_ticks(); }
        else if (r < 0) {
            while (hnd >= 0 && schritt() > 0) {}   /* Rest noch auswerten */
            if (hnd >= 0) trennen(zustand == S_LAUF ? "Verbindung vom Server beendet." : "Der Server hat die Verbindung beendet.");
            return;
        }
        int s;
        while (hnd >= 0 && (s = schritt()) > 0) {}
        if (hnd < 0) return;
        if (r <= 0) break;
    }
}

/* ───────── Verbinden ───────── */
static char adr_host[64]; static int adr_port;
static int adresse_lesen(uint32_t* ip) {
    const char* t = feld[0].text;
    while (*t == ' ') t++;
    int n = slen(t); while (n > 0 && t[n - 1] == ' ') n--;
    if (n == 0 || n > 60) return 0;
    char h[64]; int hl = n;
    for (int i = 0; i < n; i++) h[i] = t[i];
    adr_port = 5900;
    for (int i = n - 1; i >= 0; i--) if (h[i] == ':') {
        int p = 0, ok = i + 1 < n;
        for (int k = i + 1; k < n; k++) { if (h[k] < '0' || h[k] > '9') { ok = 0; break; } p = p * 10 + (h[k] - '0'); if (p > 99999) { ok = 0; break; } }
        if (!ok) return 0;
        adr_port = p < 100 ? 5900 + p : p;   /* "host:1" = Anzeige 1 = Port 5901 */
        hl = i; break;
    }
    if (hl == 0 || adr_port <= 0 || adr_port > 65535) return 0;
    h[hl] = 0; kopie(adr_host, h, sizeof adr_host);
    /* IPv4 in Punktschreibweise? */
    uint32_t a[4]; int na = 0, v = 0, hat = 0, gut = 1;
    for (int i = 0; i <= hl; i++) {
        char c = h[i];
        if (c >= '0' && c <= '9') { v = v * 10 + (c - '0'); hat = 1; if (v > 255) gut = 0; }
        else if (c == '.' || c == 0) { if (!hat || na >= 4) { gut = 0; break; } a[na++] = (uint32_t)v; v = 0; hat = 0; }
        else { gut = 0; break; }
    }
    *ip = (gut && na == 4) ? (a[0] | (a[1] << 8) | (a[2] << 16) | (a[3] << 24)) : 0;
    return 1;
}

#define DATEI_NAME "VERBINDUNG.TXT"
static int datenpfad(char* out, int max) {
    char d[200]; int n = programm_datenordner(d, sizeof d);
    if (n <= 0) return 0;
    int q = 0; for (int i = 0; d[i] && q < max - 20; i++) out[q++] = d[i];
    out[q++] = '\\'; for (const char* f = DATEI_NAME; *f; f++) out[q++] = *f;
    out[q] = 0; return 1;
}
static void adresse_speichern_in(const char* pfad) {
    char b[200]; kopie(b, feld[0].text, 190); int n = slen(b); b[n++] = '\r'; b[n++] = '\n';
    if (file_open(pfad) >= 0) file_delete(pfad);
    if (file_create(pfad) != 0) return;
    int fd = file_open(pfad); if (fd < 0) return;
    file_write(fd, b, (size_t)n); file_close(fd);
}
static void adresse_laden_aus(const char* pfad) {
    int fd = file_open(pfad); if (fd < 0) return;
    char b[200]; int n = file_read(fd, b, sizeof b - 1); file_close(fd);
    if (n <= 0) return;
    b[n] = 0; int e = 0; while (b[e] && b[e] != '\r' && b[e] != '\n') e++;
    b[e] = 0;
    kopie(feld[0].text, b, 128); feld[0].laenge = (uint32_t)slen(feld[0].text); feld[0].cursor = feld[0].laenge;
}

static void verbinden(void) {
    if (zustand != S_AUS) return;
    uint32_t ip;
    if (!adresse_lesen(&ip)) { melde("Adresse ungueltig. Form: 192.168.1.20 oder Name:Port (Port unter 100 = Anzeigenummer)."); return; }
    int r = netz_klartext_start(ip, adr_port, ip ? 0 : adr_host);
    if (r == -4) { melde("Das Netz ist gerade mit einer anderen Verbindung beschaeftigt."); return; }
    if (r < 0) { melde("Verbindung konnte nicht gestartet werden."); return; }
    cv_abbruch = 0; zustand = S_VERB; meldung[0] = 0; t_aktiv = sys_get_ticks(); dirty = 1;
}

static void verbinden_pruefen(void) {
    uint8_t fp[32];
    int r = netz_verbinden_status(fp, cv_abbruch);
    if (r == -9) { if (sys_get_ticks() - t_aktiv > 2000 && !cv_abbruch) cv_abbruch = 1; return; }
    if (cv_abbruch) { if (r >= 0) netz_schliessen(r); zustand = S_AUS; if (!meldung[0]) melde("Verbinden abgebrochen oder Zeit abgelaufen."); dirty = 1; return; }
    if (r == -3) { zustand = S_AUS; melde("Keine Netzwerk-Adresse gesetzt (Systemsteuerung Netzwerk oder DHCP)."); return; }
    if (r == -5) { zustand = S_AUS; melde("Der Name konnte nicht aufgeloest werden."); return; }
    if (r < 0) { zustand = S_AUS; melde("Der Rechner antwortet nicht (VNC-Server aus, falscher Port oder Firewall?)."); return; }
    hnd = r; rn = rp = 0; ps = P_VER; zustand = S_PROTO; t_aktiv = sys_get_ticks(); meldung[0] = 0;
    char pf[260];
    if (datenpfad(pf, sizeof pf)) adresse_speichern_in(pf);
    dirty = 1;
}

/* ───────── Anzeige ───────── */
static void geometrie(void) {
    v_x = 0; v_w = cw;
    if (v_w > VIEW_MAXB) v_w = VIEW_MAXB;
    if (fbw <= 0 || fbh <= 0) return;
    if (fit) {
        g_sx = 0; g_sy = 0; g_sw = fbw; g_sh = fbh;
        if (fbw <= v_w && fbh <= v_h) { g_dw = fbw; g_dh = fbh; }
        else if ((long long)fbw * v_h > (long long)v_w * fbh) { g_dw = v_w; g_dh = (int)((long long)fbh * v_w / fbw); }
        else { g_dh = v_h; g_dw = (int)((long long)fbw * v_h / fbh); }
        if (g_dw < 1) g_dw = 1;
        if (g_dh < 1) g_dh = 1;
    } else {
        g_dw = min_i(fbw, v_w); g_dh = min_i(fbh, v_h); g_sw = g_dw; g_sh = g_dh;
        if (pan_x > fbw - g_sw) pan_x = fbw - g_sw;
        if (pan_y > fbh - g_sh) pan_y = fbh - g_sh;
        if (pan_x < 0) pan_x = 0;
        if (pan_y < 0) pan_y = 0;
        g_sx = pan_x; g_sy = pan_y;
    }
    g_ox = (v_w - g_dw) / 2; g_oy = (v_h - g_dh) / 2;
    for (int i = 0; i < g_dw && i < VIEW_MAXB; i++) xmap[i] = (uint16_t)(g_sx + (int)((long long)i * g_sw / g_dw));
}

static int tb_h(void);

/* Bildausschnitt (in Fensterkoordinaten des Bildbereichs) zeichnen */
static void bild_zeichnen(int u0, int v0, int u1, int v1) {
    if (u0 < g_ox) u0 = g_ox;
    if (v0 < g_oy) v0 = g_oy;
    if (u1 > g_ox + g_dw) u1 = g_ox + g_dw;
    if (v1 > g_oy + g_dh) v1 = g_oy + g_dh;
    if (u1 > VIEW_MAXB) u1 = VIEW_MAXB;
    if (u1 <= u0 || v1 <= v0) return;
    int bw = u1 - u0;
    for (int v = v0; v < v1; v += STRIPE) {
        int rows = min_i(STRIPE, v1 - v);
        for (int r = 0; r < rows; r++) {
            int ry = g_sy + (int)((long long)(v + r - g_oy) * g_sh / g_dh);
            const uint32_t* src = fb + (size_t)ry * fbw;
            uint32_t* dst = strip + r * bw;
            if (g_dw == g_sw) { const uint32_t* s2 = src + g_sx + (u0 - g_ox); for (int i = 0; i < bw; i++) dst[i] = s2[i]; }
            else for (int i = 0; i < bw; i++) dst[i] = src[xmap[u0 - g_ox + i]];
        }
        gfx_blit(win, v_x + u0, v_y + v, bw, rows, strip);
    }
}

static void anzeige_neu(int ganz) {
    if (ganz) {
        win_groesse(win, &cw, &ch);
        v_y = tb_h(); v_h = ch - v_y; if (v_h < 1) v_h = 1;
        geometrie();
        gfx_fill_rect(win, 0, v_y, cw, v_h, COLOR_DARK_GREY);
        if (fbw > 0) { d_x0 = 0; d_y0 = 0; d_x1 = fbw; d_y1 = fbh; }
    }
    if (d_x1 <= d_x0) return;
    long long a0 = d_x0 - g_sx, b0 = d_y0 - g_sy, a1 = d_x1 - g_sx, b1 = d_y1 - g_sy;
    int u0 = g_ox + (int)(a0 * g_dw / g_sw) - 1, v0 = g_oy + (int)(b0 * g_dh / g_sh) - 1;
    int u1 = g_ox + (int)((a1 * g_dw + g_sw - 1) / g_sw) + 1, v1 = g_oy + (int)((b1 * g_dh + g_sh - 1) / g_sh) + 1;
    d_x0 = d_y0 = d_x1 = d_y1 = 0;
    bild_zeichnen(u0, v0, u1, v1);
}

/* ───────── Bedienleiste ───────── */
enum { A_TRENNEN = 1001, A_SAE, A_WIN, A_ALTTAB, A_FIT, A_LI, A_RE, A_HO, A_RU };
static int a_aus(void) { return zustand == S_AUS; }
static int a_lauf(void) { return zustand == S_LAUF; }
static int a_pan(void) { return zustand == S_LAUF && !fit; }
static int a_verb(void) { return zustand != S_AUS; }
static int an_fit(void) { return fit; }
static const lk_t K[] = {
    { "Verbinden", 13, 0, 0, a_aus },
    { "Oeffnen", 'o', MOD_STRG, 0, a_aus },
    { "Speichern", 's', MOD_STRG, 0, a_aus },
    LK_TRENNER,
    { "Trennen", A_TRENNEN, 0, 0, a_verb },
    LK_TRENNER,
    { "Strg+Alt+Entf", A_SAE, 0, 0, a_lauf },
    { "Win", A_WIN, 0, 0, a_lauf },
    { "Alt+Tab", A_ALTTAB, 0, 0, a_lauf },
    LK_TRENNER,
    { "Anpassen", A_FIT, 0, an_fit, a_lauf },
    { "<", A_LI, 0, 0, a_pan }, { ">", A_RE, 0, 0, a_pan }, { "^", A_HO, 0, 0, a_pan }, { "v", A_RU, 0, 0, a_pan },
};

static int tb_h(void) { return leiste_hoehe(K, LK_N(K), cw); }

static void zeichnen_form(void) {
    int y0 = v_y;
    gfx_fill_rect(win, 0, y0, cw, ch - y0, COLOR_GREY);
    int x = 16, y = y0 + 14;
    wg_text(x, y, "Remote Desktop (VNC)", 0);
    wg_text(x, y + 22, "Adresse des Rechners (Adresse oder Name, optional :Port):", 0);
    feld[0].aktiv = feld_i == 0 && zustand == S_AUS;
    wg_textfeld_zeichnen(&feld[0], x, y + 40, 320);
    wg_text(x, y + 72, "VNC-Kennwort (leer = ohne):", 0);
    feld[1].aktiv = feld_i == 1 && zustand == S_AUS; feld[1].maskiert = 1;
    wg_textfeld_zeichnen(&feld[1], x, y + 90, 320);
    if (zustand == S_VERB) wg_text(x, y + 126, "Verbindung wird aufgebaut ...", 0);
    else if (zustand == S_PROTO) wg_text(x, y + 126, "Anmeldung beim Server ...", 0);
    else if (meldung[0]) wg_text(x, y + 126, meldung, 0);
    wg_text(x, y + 160, "Eingabetaste = Verbinden. Tab = naechstes Feld.", 1);
    wg_text(x, y + 180, "Die Verbindung ist NICHT verschluesselt (VNC im Klartext);", 1);
    wg_text(x, y + 196, "das Kennwort wird nur mit DES beantwortet.", 1);
    wg_text(x, y + 216, "Waehrend der Verbindung gehen alle Tasten an den Fernrechner.", 1);
}

static void alles_zeichnen(int ganz) {
    wg_fenster_setzen(win);
    if (ganz) {
        win_groesse(win, &cw, &ch);
        leiste_zeichnen(win, K, LK_N(K), cw);
    }
    if (zustand == S_LAUF) anzeige_neu(ganz);
    else { v_y = tb_h(); zeichnen_form(); }
    gfx_flush();
}

/* ───────── Eingabe ───────── */
static uint32_t keysym_von(int c) {
    if (c >= 0x20 && c <= 0x7E) return (uint32_t)c;
    if (c >= 0xA0 && c <= 0xFF) return (uint32_t)c;
    switch (c) {
    case 0x80: return 0x20AC;
    case 8: return 0xFF08;
    case 9: return 0xFF09;
    case 10: case 13: return 0xFF0D;
    case 27: return 0xFF1B;
    case KEY_HOCH: return 0xFF52;
    case KEY_RUNTER: return 0xFF54;
    case KEY_LINKS: return 0xFF51;
    case KEY_RECHTS: return 0xFF53;
    case KEY_POS1: return 0xFF50;
    case KEY_ENDE: return 0xFF57;
    case KEY_EINFG: return 0xFF63;
    case KEY_ENTF: return 0xFFFF;
    case 0x0B: return 0xFF55;   /* Bild hoch */
    case 0x0C: return 0xFF56;   /* Bild runter */
    }
    if (c >= KEY_F1 && c <= KEY_F12) return 0xFFBEu + (uint32_t)(c - KEY_F1);
    return 0;
}
static void tippen(uint32_t ks, int mods) {
    if (mods & MOD_STRG) taste_senden(0xFFE3, 1);
    if ((mods & MOD_SHIFT) && ks >= 0xFF00) taste_senden(0xFFE1, 1);
    taste_senden(ks, 1); taste_senden(ks, 0);
    if ((mods & MOD_SHIFT) && ks >= 0xFF00) taste_senden(0xFFE1, 0);
    if (mods & MOD_STRG) taste_senden(0xFFE3, 0);
}

static void rueck_koord(int cx, int cy, int* rxo, int* ryo) {
    int u = cx - v_x - g_ox, v = cy - v_y - g_oy;
    if (u < 0) u = 0;
    if (u >= g_dw) u = g_dw - 1;
    if (v < 0) v = 0;
    if (v >= g_dh) v = g_dh - 1;
    *rxo = g_sx + (int)((long long)u * g_sw / g_dw);
    *ryo = g_sy + (int)((long long)v * g_sh / g_dh);
}

static void datei_oeffnen(void) {
    char p[260]; kopie(p, "C:\\", sizeof p);
    int r = datei_dialog(win, cw, ch, 0, "Verbindung oeffnen", "VNC", p);
    if (r > 0) { adresse_laden_aus(p); feld_i = 1; }
    dirty = 1;
}
static void datei_speichern(void) {
    char p[260]; kopie(p, "C:\\", sizeof p);
    int r = datei_dialog(win, cw, ch, 1, "Verbindung speichern", "VNC", p);
    if (r > 0) adresse_speichern_in(p);
    dirty = 1;
}

static void aktion(int c, int m) {
    if (c >= 1000) {
        switch (c) {
        case A_TRENNEN: if (zustand != S_AUS) trennen("Verbindung getrennt."); break;
        case A_SAE: if (zustand == S_LAUF) { taste_senden(0xFFE3, 1); taste_senden(0xFFE9, 1); taste_senden(0xFFFF, 1); taste_senden(0xFFFF, 0); taste_senden(0xFFE9, 0); taste_senden(0xFFE3, 0); } break;
        case A_WIN: if (zustand == S_LAUF) { taste_senden(0xFFEB, 1); taste_senden(0xFFEB, 0); } break;
        case A_ALTTAB: if (zustand == S_LAUF) { taste_senden(0xFFE9, 1); taste_senden(0xFF09, 1); taste_senden(0xFF09, 0); taste_senden(0xFFE9, 0); } break;
        case A_FIT: fit = !fit; dirty = 1; break;
        case A_LI: pan_x -= 64; dirty = 1; break;
        case A_RE: pan_x += 64; dirty = 1; break;
        case A_HO: pan_y -= 64; dirty = 1; break;
        case A_RU: pan_y += 64; dirty = 1; break;
        }
        return;
    }
    if (zustand != S_AUS) return;
    dirty = 1;
    if (c == 13 && m == 0) { verbinden(); return; }
    if (m & MOD_STRG) { if (c == 'o') datei_oeffnen(); else if (c == 's') datei_speichern(); return; }
    if (c == 9) { feld_i = 1 - feld_i; return; }
    int r = wg_textfeld_taste(&feld[feld_i], (char)c);
    if (r == 2) verbinden();
}

static void taste(int c, int m) {
    if (zustand == S_LAUF) { uint32_t ks = keysym_von(c); if (ks) tippen(ks, m); return; }
    aktion(c, m);
}

static void klick(int x, int y) {
    int c, m;
    if (y < v_y || zustand != S_LAUF) {
        wg_fenster_setzen(win);
        if (leiste_klick(K, LK_N(K), cw, x, y, &c, &m)) { aktion(c, m); return; }
    }
    if (zustand == S_LAUF) {
        if (y >= v_y) { int a, b; rueck_koord(x, y, &a, &b); ml_down = 1; last_mx = a; last_my = b; zeiger_senden(1 | send_mask, a, b); }
        return;
    }
    if (zustand == S_AUS) {
        int fx = 16, fy = v_y + 14;
        if (wg_textfeld_getroffen(fx, fy + 40, 320, x, y)) { feld_i = 0; dirty = 1; }
        else if (wg_textfeld_getroffen(fx, fy + 90, 320, x, y)) { feld_i = 1; dirty = 1; }
    }
}

void _start(void) {
    win = win_create("Remote Desktop", 20, 10, 840, 660);
    if (win < 0) sys_exit();
    win_nativ(win);
    win_capture_rightclick(win);
    rx = (uint8_t*)sys_alloc(RX_GR / 4096);
    if (!rx) { gfx_draw_text(win, 8, 40, "Zu wenig Speicher.", COLOR_BLACK); sys_sleep(3000); sys_exit(); }
    for (int i = 0; i < 2; i++) wg_textfeld_init(&feld[i], "");
    { char pf[260]; if (datenpfad(pf, sizeof pf)) adresse_laden_aus(pf); }
    { char a[260]; int n = start_arg(a, sizeof a); if (n > 4 && a[n - 4] == '.' && (a[n - 3] | 32) == 'v' && (a[n - 2] | 32) == 'n' && (a[n - 1] | 32) == 'c') { adresse_laden_aus(a); feld_i = 1; } }
    win_groesse(win, &cw, &ch);
    v_y = tb_h();
    alles_zeichnen(1); dirty = 0;
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_RKLICK && zustand == S_LAUF && e.param2 >= v_y) { int a, b; rueck_koord(e.param1, e.param2, &a, &b); zeiger_senden(4, a, b); zeiger_senden(0, a, b); }
            else if (e.type == EVT_MOVE && zustand == S_LAUF && e.param2 >= v_y) { rueck_koord(e.param1, e.param2, &last_mx, &last_my); mx_neu = 1; }
            else if (e.type == EVT_SCROLL && zustand == S_LAUF) {
                int n = e.param1 < 0 ? -e.param1 : e.param1, bit = e.param1 < 0 ? 8 : 16;
                for (int i = 0; i < n && i < 10; i++) { zeiger_senden(bit, last_mx, last_my); zeiger_senden(0, last_mx, last_my); }
            }
        }
        if (zustand == S_VERB) verbinden_pruefen();
        if (zustand == S_PROTO || zustand == S_LAUF) {
            daten_holen();
            if (zustand == S_PROTO && sys_get_ticks() - t_aktiv > 1500) trennen("Der Server antwortet nicht (kein VNC-Server oder zu langsam).");
        }
        if (zustand == S_LAUF) {
            if (ml_down && !mouse_left_held()) { ml_down = 0; zeiger_senden(0, last_mx, last_my); mx_neu = 0; }
            else if (mx_neu) { zeiger_senden(ml_down ? 1 : 0, last_mx, last_my); mx_neu = 0; }
        }
        if (dirty && laeuft && (dirty == 1 || sys_get_ticks() - t_gezeichnet >= 2)) { int d = dirty; dirty = 0; alles_zeichnen(d == 1); t_gezeichnet = sys_get_ticks(); }
        sys_sleep(zustand == S_LAUF ? 1 : 10);
    }
    if (zustand == S_VERB) { cv_abbruch = 1; for (int i = 0; i < 700 && zustand == S_VERB; i++) { verbinden_pruefen(); sys_sleep(10); } }
    trennen(0);
    win_destroy(win);
    sys_exit();
}
