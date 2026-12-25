/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * terminal.c — Terminal (Dez 2026): mit Geraeten an einer seriellen Schnittstelle sprechen, wie frueher HyperTerminal.
 * Fest eingebaut wie die Eingabeaufforderung (Startmenue > Programme > Terminal).
 *
 * Anschluesse: COM1-COM4 (16550-UART, nur wenn vorhanden) und USB-COM1..4 (usb_seriell.c: CDC-ACM wie Arduino/ESP32/Pico,
 * FTDI, CP210x, CH340). COM1 benutzt das System sonst fuer seine Diagnose-Ausgabe: solange das Terminal COM1 offen hat,
 * schweigt diese dort (auf dem Bildschirm bleibt sie). Ein Anschluss der seriellen Maus wird nicht angeboten.
 * Anzeige: Textraster mit Ruecklauf (Mausrad). Steuerzeichen: CR, LF, Ruecktaste, Tab, Klingel (still); ANSI-Folgen
 * (ESC [ ...) werden ueberlesen, nur "Bildschirm loeschen" (ESC[2J) und "Zeile ab hier loeschen" (ESC[K) wirken.
 * Zeichensatz UTF-8 (Vorgabe, wie Arduino) oder Latin-1. Getippte Zeichen gehen sofort hinaus, Enter als CR, LF oder CR+LF,
 * Pfeiltasten als ANSI-Folgen, Strg+Buchstabe als Steuerzeichen (Strg+C = 3).
 * Tasten fuer das Programm selbst sind F-Tasten (alles andere geht an das Geraet), jede auch als Knopf:
 *   F2 Verbinden/Trennen, F3 Leeren, F4 Text kopieren, F5 Zwischenablage senden, F6 Mitschnitt speichern, F7 lokales Echo,
 *   F8 DTR/RTS (bei vielen Arduinos startet das Einschalten von DTR die Platine neu).
 */
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "font.h"
#include "string.h"
#include "serial.h"
#include "io.h"
#include "keyboard.h"
#include "clipboard.h"
#include "dialog.h"
#include "vfs.h"
#include "usb_seriell.h"
#include "heap.h"
#include "cursor.h"

#define T_SPALTEN 80
#define T_ZEILEN  24
#define T_PUF     600                  /* Zeilen im Ruecklauf */
#define T_OBEN    92
#define T_W (T_SPALTEN * FONT_WIDTH + 26)
#define T_H (T_OBEN + T_ZEILEN * FONT_HEIGHT + 30 + 28)   /* +30 Titelleiste/Rahmen (wie die Eingabeaufforderung), +28 Statuszeile */
#define MITSCHNITT_MAX (256u * 1024u)

extern int serial_com1_terminal;       /* serial.c: 1 = COM1 gehoert dem Terminal, Diagnose schweigt dort */
extern int sermouse_present(void);
extern uint16_t sermouse_port(void);

static int t_win = -1;
WM_ID_REG(t_win)

/* Anschluesse: 0..3 = COM1..COM4, 4..7 = USB-COM1..4 */
static const uint16_t com_port[4] = { COM1, COM2, COM3, COM4 };
static int anschluss = 4, offen = -1;          /* offen = Anschluss, der gerade verbunden ist */
static const uint32_t baudraten[] = { 300, 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600 };
#define N_BAUD ((int)(sizeof baudraten / sizeof baudraten[0]))
static int baud_i = 4;                          /* 9600 wie Arduino-Beispiele */
static const char* formate[] = { "8N1", "8E1", "8O1", "7E1", "7O1", "8N2" };
static int format_i = 0;
static const char* zeilenenden[] = { "CR", "LF", "CR+LF" };
static int zeilenende_i = 0;
static int echo = 0, dtr_rts = 1, utf8 = 1;

static char buf[T_PUF][T_SPALTEN];
static int zeile = 0, spalte = 0, oben_versatz = 0;    /* oben_versatz: Zeilen zurueckgeblaettert */
static int esc_zustand = 0; static char esc_param[16]; static int esc_n = 0;
static uint32_t utf8_wert = 0; static int utf8_rest = 0;
static char meldung[96];
static char* mitschnitt; static uint32_t mitschnitt_n;

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void an(char* d, const char* s, int max) { int n = (int)strlen(d); while (*s && n < max - 1) d[n++] = *s++; d[n] = 0; }

static int com_vorhanden(int i) {
    uint16_t p = com_port[i];
    if (sermouse_present() && sermouse_port() == p) return 0;
    return inb((uint16_t)(p + 5)) != 0xFF;
}
static int anschluss_vorhanden(int a) { return a < 4 ? com_vorhanden(a) : (a - 4 < 4 && usb_seriell_vorhanden(a - 4) && !usb_seriell_belegt(a - 4)); }
static const char* anschluss_name(int a) {
    static const char* com[4] = { "COM1", "COM2", "COM3", "COM4" };
    static const char* usb[4] = { "USB-COM1", "USB-COM2", "USB-COM3", "USB-COM4" };
    return a < 4 ? com[a] : usb[a - 4];
}

/* ─── Textraster ─── */
static void neue_zeile(void) {
    spalte = 0;
    if (zeile < T_PUF - 1) zeile++;
    else { for (int i = 1; i < T_PUF; i++) memcpy(buf[i - 1], buf[i], T_SPALTEN); }
    memset(buf[zeile], 0, T_SPALTEN);
}
static void leeren(void) { memset(buf, 0, sizeof buf); zeile = 0; spalte = 0; oben_versatz = 0; }
static void zeichen_setzen(unsigned char c) {
    if (spalte >= T_SPALTEN) neue_zeile();
    buf[zeile][spalte++] = (char)c;
}
static void mitschneiden(unsigned char c) {
    if (!mitschnitt) { mitschnitt = (char*)kmalloc(MITSCHNITT_MAX); mitschnitt_n = 0; if (!mitschnitt) return; }
    if (mitschnitt_n < MITSCHNITT_MAX) mitschnitt[mitschnitt_n++] = (char)c;
}
static void ansi_ende(char befehl) {
    esc_param[esc_n] = 0;
    if (befehl == 'J' && esc_param[0] == '2') { int z = zeile; leeren(); (void)z; }
    else if (befehl == 'K') { for (int i = spalte; i < T_SPALTEN; i++) buf[zeile][i] = 0; }
}
static void empfangen(unsigned char c) {
    mitschneiden(c);
    if (esc_zustand == 1) { esc_zustand = (c == '[') ? 2 : 0; esc_n = 0; return; }
    if (esc_zustand == 2) {
        if (c >= 0x40 && c <= 0x7E) { esc_zustand = 0; ansi_ende((char)c); }
        else if (esc_n < 15) esc_param[esc_n++] = (char)c;
        return;
    }
    if (utf8 && c >= 0x80) {                                   /* UTF-8 -> Latin-1 (sonst '?') */
        if (utf8_rest) { utf8_wert = (utf8_wert << 6) | (c & 0x3F); if (--utf8_rest == 0) zeichen_setzen(utf8_wert < 256 ? (unsigned char)utf8_wert : (utf8_wert == 0x20AC ? 0x80 : '?')); return; }
        if ((c & 0xE0) == 0xC0) { utf8_wert = c & 0x1F; utf8_rest = 1; return; }
        if ((c & 0xF0) == 0xE0) { utf8_wert = c & 0x0F; utf8_rest = 2; return; }
        if ((c & 0xF8) == 0xF0) { utf8_wert = c & 0x07; utf8_rest = 3; return; }
        zeichen_setzen('?'); return;
    }
    utf8_rest = 0;
    switch (c) {
        case '\r': spalte = 0; return;
        case '\n': neue_zeile(); return;
        case '\b': if (spalte) spalte--; return;
        case '\t': do zeichen_setzen(' '); while (spalte % 8 && spalte < T_SPALTEN); return;
        case 7: return;                                        /* Klingel */
        case 27: esc_zustand = 1; return;
        case 12: leeren(); return;                             /* Seitenvorschub = Bildschirm loeschen */
    }
    if (c < 32) return;
    zeichen_setzen(c);
}

/* ─── Senden ─── */
static void roh_senden(const unsigned char* d, int n) {
    if (offen < 0 || n <= 0) return;
    if (offen < 4) { for (int i = 0; i < n; i++) serial_putc(com_port[offen], (char)d[i]); }
    else if (usb_seriell_senden(offen - 4, d, n) < 0) kopie(meldung, "Senden fehlgeschlagen (Geraet abgezogen?).", sizeof meldung);
    if (echo) for (int i = 0; i < n; i++) empfangen(d[i]);
}
static void zeichen_senden(unsigned char c) {           /* Latin-1 -> UTF-8, wenn eingestellt */
    if (utf8 && c >= 0x80) {
        uint32_t u = c == 0x80 ? 0x20AC : c;
        unsigned char b[3]; int n;
        if (u < 0x800) { b[0] = (unsigned char)(0xC0 | (u >> 6)); b[1] = (unsigned char)(0x80 | (u & 0x3F)); n = 2; }
        else { b[0] = (unsigned char)(0xE0 | (u >> 12)); b[1] = (unsigned char)(0x80 | ((u >> 6) & 0x3F)); b[2] = (unsigned char)(0x80 | (u & 0x3F)); n = 3; }
        roh_senden(b, n); return;
    }
    roh_senden(&c, 1);
}
static void zeilenende_senden(void) {
    static const unsigned char cr = '\r', lf = '\n', crlf[2] = { '\r', '\n' };
    if (zeilenende_i == 0) roh_senden(&cr, 1); else if (zeilenende_i == 1) roh_senden(&lf, 1); else roh_senden(crlf, 2);
}

/* ─── Verbinden ─── */
static void trennen(void) {
    if (offen < 0) return;
    if (offen >= 4) usb_seriell_schliessen(offen - 4);
    if (offen == 0) serial_com1_terminal = 0;
    offen = -1;
    kopie(meldung, "Getrennt.", sizeof meldung);
}
static void verbinden(void) {
    if (offen >= 0) { trennen(); return; }
    if (!anschluss_vorhanden(anschluss)) { kopie(meldung, "Diesen Anschluss gibt es gerade nicht.", sizeof meldung); return; }
    const char* f = formate[format_i];
    int db = f[0] - '0', par = f[1] == 'E' ? 2 : f[1] == 'O' ? 1 : 0, sb = f[2] - '0';
    uint32_t baud = baudraten[baud_i];
    if (anschluss < 4) {
        uint16_t p = com_port[anschluss];
        if (anschluss == 0) serial_com1_terminal = 1;
        serial_init(p, baud, (uint8_t)db, (uint8_t)sb, (uint8_t)par);
        while (serial_getc_nonblock(p) >= 0) { }               /* alte Zeichen verwerfen */
        serial_set_dtr(p, dtr_rts); serial_set_rts(p, dtr_rts);
    } else {
        if (usb_seriell_oeffnen(anschluss - 4, baud, db, par, sb) != 0) { kopie(meldung, "Das Geraet hat die Einstellungen nicht angenommen.", sizeof meldung); return; }
        if (!dtr_rts) usb_seriell_dtr_rts(anschluss - 4, 0, 0);
    }
    offen = anschluss;
    meldung[0] = 0; an(meldung, "Verbunden: ", sizeof meldung); an(meldung, anschluss_name(anschluss), sizeof meldung);
    if (anschluss == 0) an(meldung, " (die Diagnose-Ausgabe schweigt solange auf COM1)", sizeof meldung);
}
static void dtr_rts_umschalten(void) {
    dtr_rts = !dtr_rts;
    if (offen >= 4) usb_seriell_dtr_rts(offen - 4, dtr_rts, dtr_rts);
    else if (offen >= 0) { serial_set_dtr(com_port[offen], dtr_rts); serial_set_rts(com_port[offen], dtr_rts); }
}

/* ─── Kopieren, Einfuegen, Mitschnitt ─── */
static void text_kopieren(void) {
    static char t[T_PUF * (T_SPALTEN + 2) + 1];
    int n = 0;
    for (int z = 0; z <= zeile; z++) {
        int l = T_SPALTEN; while (l > 0 && !buf[z][l - 1]) l--;
        for (int i = 0; i < l; i++) t[n++] = buf[z][i] ? buf[z][i] : ' ';
        if (z < zeile) { t[n++] = '\r'; t[n++] = '\n'; }
    }
    t[n] = 0;
    clipboard_text_setzen(t);
    kopie(meldung, "Text des Fensters in die Zwischenablage kopiert.", sizeof meldung);
}
static void einfuegen_senden(void) {
    if (offen < 0) { kopie(meldung, "Erst verbinden (F2).", sizeof meldung); return; }
    const char* t = clipboard_text_lesen();
    if (!t || !t[0]) { kopie(meldung, "Die Zwischenablage enthaelt keinen Text.", sizeof meldung); return; }
    for (const char* p = t; *p; p++) {
        if (*p == '\r') continue;
        if (*p == '\n') zeilenende_senden(); else zeichen_senden((unsigned char)*p);
    }
}
static void mitschnitt_gespeichert(int ok, const char* pfad) {
    if (!ok || !pfad || !pfad[0] || !mitschnitt) return;
    vfs_delete(pfad);
    if (vfs_create(pfad) != 0) { kopie(meldung, "Speichern fehlgeschlagen.", sizeof meldung); wm_mark_dirty(); return; }
    int fd = vfs_open(pfad);
    if (fd >= 0) { vfs_write(fd, mitschnitt, mitschnitt_n); vfs_close(fd); }
    kopie(meldung, "Mitschnitt gespeichert (alles Empfangene, unveraendert).", sizeof meldung);
    wm_mark_dirty();
}
static void mitschnitt_speichern(void) {
    if (!mitschnitt || !mitschnitt_n) { kopie(meldung, "Noch nichts empfangen.", sizeof meldung); return; }
    dialog_datei_speichern("*.TXT", "MITSCHNITT.TXT", mitschnitt_gespeichert);
}

/* ─── Bedienung ─── */
struct t_knopf { int x, y, w; int taste; };   /* taste: F-Taste oder 1000+n fuer Einstellungs-Pfeile */
#define K_ANS_L 1000
#define K_ANS_R 1001
#define K_BAUD_L 1002
#define K_BAUD_R 1003
#define K_FMT_L 1004
#define K_FMT_R 1005
#define K_ZE_L 1006
#define K_ZE_R 1007
#define K_ZS    1008
#define F(n) (0x0E + (n) - 1)
static const struct t_knopf knoepfe[] = {
    { 92, 4, 20, K_ANS_L }, { 186, 4, 20, K_ANS_R }, { 260, 4, 20, K_BAUD_L }, { 336, 4, 20, K_BAUD_R }, { 426, 4, 20, K_FMT_L }, { 480, 4, 20, K_FMT_R },
    { 8, 32, 124, F(2) }, { 136, 32, 100, F(3) }, { 240, 32, 116, F(4) }, { 360, 32, 124, F(5) }, { 488, 32, 132, F(6) },
    { 344, 62, 20, K_ZE_L }, { 412, 62, 20, K_ZE_R }, { 444, 62, 176, K_ZS },
};
#define N_KN ((int)(sizeof knoepfe / sizeof knoepfe[0]))
static const char* knopf_text(int t) {
    switch (t) {
        case K_ANS_L: case K_BAUD_L: case K_FMT_L: case K_ZE_L: return "<";
        case K_ANS_R: case K_BAUD_R: case K_FMT_R: case K_ZE_R: return ">";
        case K_ZS: return utf8 ? "Zeichensatz UTF-8" : "Zeichensatz Latin-1";
        case F(2): return offen >= 0 ? "Trennen (F2)" : "Verbinden (F2)";
        case F(3): return "Leeren (F3)";
        case F(4): return "Kopieren (F4)";
        case F(5): return "Einfuegen (F5)";
        case F(6): return "Mitschnitt (F6)";
    }
    return "";
}
static int knopf_aktiv(int t) {
    if (t >= K_ANS_L && t <= K_FMT_R) return offen < 0;          /* Einstellungen nur getrennt aendern */
    if (t == F(5)) return offen >= 0;
    return 1;
}
static void befehl(int t) {
    meldung[0] = 0;
    switch (t) {
        case K_ANS_L: case K_ANS_R: {                            /* naechster vorhandener Anschluss */
            for (int k = 1; k <= 8; k++) { int a = (anschluss + (t == K_ANS_R ? k : 8 - k)) % 8; if (anschluss_vorhanden(a)) { anschluss = a; break; } }
            break;
        }
        case K_BAUD_L: if (baud_i > 0) baud_i--; break;
        case K_BAUD_R: if (baud_i < N_BAUD - 1) baud_i++; break;
        case K_FMT_L: format_i = (format_i + 5) % 6; break;
        case K_FMT_R: format_i = (format_i + 1) % 6; break;
        case K_ZE_L: zeilenende_i = (zeilenende_i + 2) % 3; break;
        case K_ZE_R: zeilenende_i = (zeilenende_i + 1) % 3; break;
        case K_ZS: utf8 = !utf8; break;
        case F(2): verbinden(); break;
        case F(3): leeren(); break;
        case F(4): text_kopieren(); break;
        case F(5): einfuegen_senden(); break;
        case F(6): mitschnitt_speichern(); break;
        case F(7): echo = !echo; break;
        case F(8): dtr_rts_umschalten(); break;
    }
    wm_mark_dirty();
}

static void t_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    if (!anschluss_vorhanden(anschluss) && offen < 0) for (int a = 0; a < 8; a++) if (anschluss_vorhanden((anschluss + a) % 8)) { anschluss = (anschluss + a) % 8; break; }
    wg_text(x + 8, y + 8, "Anschluss:", 0);
    wg_text(x + 116, y + 8, anschluss_vorhanden(anschluss) ? anschluss_name(anschluss) : "(keiner)", 0);
    wg_text(x + 216, y + 8, "Baud:", 0);
    { char b[12]; uint32_t v = baudraten[baud_i]; int n = 0; char r[12]; do { r[n++] = (char)('0' + v % 10); v /= 10; } while (v); int p = 0; while (n) b[p++] = r[--n]; b[p] = 0; wg_text(x + 284, y + 8, b, 0); }
    wg_text(x + 366, y + 8, "Format:", 0);
    wg_text(x + 450, y + 8, formate[format_i], 0);
    wg_haekchen(x + 8, y + 66, "Echo (F7)", echo, 1);
    wg_haekchen(x + 116, y + 66, "DTR/RTS (F8)", dtr_rts, 1);
    wg_text(x + 252, y + 66, "Zeilenende:", 0);
    wg_text(x + 368, y + 66, zeilenenden[zeilenende_i], 0);
    for (int i = 0; i < N_KN; i++) {
        const struct t_knopf* k = &knoepfe[i];
        wg_knopf(x + k->x, y + k->y, (uint32_t)k->w, k->y == 32 ? WG_KNOPF_H : 20, knopf_text(k->taste), k->taste == F(2) && offen >= 0, knopf_aktiv(k->taste));
    }
    /* Textbereich */
    uint32_t tx = x + 8, ty = y + T_OBEN;
    fb_fill_rect(tx - 2, ty - 2, T_SPALTEN * FONT_WIDTH + 4, T_ZEILEN * FONT_HEIGHT + 4, 0x00000000);
    wg_zeiger_bereich((int32_t)tx, (int32_t)ty, T_SPALTEN * FONT_WIDTH, T_ZEILEN * FONT_HEIGHT, CURSOR_TEXT);
    int erste = zeile - T_ZEILEN + 1 - oben_versatz; if (erste < 0) erste = 0;
    for (int r = 0; r < T_ZEILEN && erste + r <= zeile; r++) {
        for (int c = 0; c < T_SPALTEN; c++) {
            char ch = buf[erste + r][c];
            if (!ch || ch == ' ') continue;
            const uint8_t* g = font_get_glyph(ch);
            for (int gy = 0; gy < FONT_HEIGHT; gy++) for (int gx = 0; gx < FONT_WIDTH; gx++)
                if (g[gy] & (0x80 >> gx)) fb_put_pixel(tx + (uint32_t)(c * FONT_WIDTH + gx), ty + (uint32_t)(r * FONT_HEIGHT + gy), 0x00C0C0C0);
        }
    }
    if (offen >= 0 && !oben_versatz) {                          /* Schreibmarke */
        int r = zeile - erste;
        if (r >= 0 && r < T_ZEILEN && spalte < T_SPALTEN) fb_fill_rect(tx + (uint32_t)(spalte * FONT_WIDTH), ty + (uint32_t)(r * FONT_HEIGHT + 13), FONT_WIDTH, 2, 0x00C0C0C0);
    }
    /* Statuszeile */
    const char* st = meldung;
    char s[120];
    if (!st[0]) {
        s[0] = 0;
        if (offen >= 0) { an(s, "Verbunden: ", sizeof s); an(s, anschluss_name(offen), sizeof s); }
        else { an(s, "Nicht verbunden.", sizeof s); }
        if (anschluss >= 4 && usb_seriell_vorhanden(anschluss - 4)) { an(s, "   ", sizeof s); an(s, usb_seriell_art(anschluss - 4), sizeof s); }
        if (oben_versatz) an(s, "   (zurueckgeblaettert)", sizeof s);
        st = s;
    }
    wg_text(x + 8, y + T_OBEN + T_ZEILEN * FONT_HEIGHT + 8, st, 1);
}

static void t_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { trennen(); wm_destroy_window(id); t_win = -1; return; }
    if (type == WM_EVENT_SCROLL) {
        oben_versatz += p1 > 0 ? -3 : 3;
        int max = zeile - T_ZEILEN + 1; if (max < 0) max = 0;
        if (oben_versatz < 0) oben_versatz = 0;
        if (oben_versatz > max) oben_versatz = max;
        wm_mark_dirty(); return;
    }
    if (type == WM_EVENT_KEY) {
        int c = p1 & 0xFF;
        if (c >= F(2) && c <= F(8)) { befehl(c); return; }
        if (offen < 0) { kopie(meldung, "Nicht verbunden: F2 oder Knopf Verbinden.", sizeof meldung); wm_mark_dirty(); return; }
        oben_versatz = 0;
        int mods = keyboard_letzte_mods();
        if ((mods & 1) && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) { unsigned char k = (unsigned char)((c | 0x20) - 'a' + 1); roh_senden(&k, 1); }
        else if (c == '\n' || c == '\r') zeilenende_senden();
        else if (c >= 0x1C && c <= 0x1F) { static const char pf[4] = { 'A', 'B', 'D', 'C' }; unsigned char e[3] = { 27, '[', (unsigned char)pf[c - 0x1C] }; roh_senden(e, 3); }
        else if (c == '\b' || c == 0x7F || c == '\t' || c == 27 || c >= 32) zeichen_senden((unsigned char)c);
        wm_mark_dirty();
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    (void)p2;
    for (int i = 0; i < N_KN; i++) {
        const struct t_knopf* k = &knoepfe[i];
        if (wg_knopf_getroffen(k->x, k->y, (uint32_t)k->w, k->y == 32 ? WG_KNOPF_H : 20, rx, ry)) { if (knopf_aktiv(k->taste)) befehl(k->taste); return; }
    }
    if (wg_haekchen_getroffen(8, 66, "Echo (F7)", rx, ry)) { befehl(F(7)); return; }
    if (wg_haekchen_getroffen(116, 66, "DTR/RTS (F8)", rx, ry)) { befehl(F(8)); return; }
}

void programm_terminal_open(void) {
    if (t_win >= 0) { wm_focus_window(t_win); return; }
    t_win = wm_create_window("Terminal", 120, 60, T_W, T_H, 0);
    if (t_win < 0) return;
    wm_set_paint_callback(t_win, t_paint);
    wm_set_event_callback(t_win, t_event);
    wm_menubar_einfach(t_win);
    meldung[0] = 0;
    /* Vorgabe: der erste USB-Anschluss, sonst der erste COM-Anschluss ab COM2 */
    if (offen < 0) {
        anschluss = -1;
        for (int a = 4; a < 8 && anschluss < 0; a++) if (anschluss_vorhanden(a)) anschluss = a;
        for (int a = 1; a < 4 && anschluss < 0; a++) if (anschluss_vorhanden(a)) anschluss = a;
        if (anschluss < 0) anschluss = anschluss_vorhanden(0) ? 0 : 4;
    }
}

/* Aus der Hauptschleife: Empfangenes abholen und anzeigen; abgezogenes USB-Geraet bemerken */
void terminal_tick(void) {
    if (t_win < 0 || offen < 0) return;
    unsigned char b[512];
    int n = 0, gesamt = 0;
    do {
        if (offen < 4) { n = 0; int c; while (n < (int)sizeof b && (c = serial_getc_nonblock(com_port[offen])) >= 0) b[n++] = (unsigned char)c; }
        else {
            n = usb_seriell_lesen(offen - 4, b, sizeof b);
            if (n < 0) { offen = -1; kopie(meldung, "Das Geraet wurde abgezogen - getrennt.", sizeof meldung); wm_mark_dirty(); return; }
        }
        for (int i = 0; i < n; i++) empfangen(b[i]);
        gesamt += n;
    } while (n == (int)sizeof b && gesamt < 16384);
    if (gesamt) wm_mark_dirty();
}
