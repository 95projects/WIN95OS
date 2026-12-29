/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * textverarb.c — Win95OS Textverarbeitung (Userspace)
 *
 * Das "Word" neben Notepad (reiner Text) und WordPad (kleine Briefe): echte Dokumente mit
 * Seiten (A4-Verhaeltnis), Cursor und Markierung, nachtraeglicher Formatierung, Rueckgaengig,
 * Suchen/Ersetzen und PDF-Export. Rechenkern: userlib/textkern.h (am PC getestet).
 *
 * Dateien: .DOK (eigenes Format, Text + Format je Zeichen), Import .WPD (altes WordPad) und .TXT.
 * Start-Argument = Dateipfad (Doppelklick im Explorer).
 *
 * Jede Taste gibt es auch als Knopf (userlib/leiste.h). Tasten (mit Strg):
 *   N Neu  O Oeffnen  S Speichern  W Speichern unter  P PDF-Export
 *   Z Rueckgaengig  Y Wiederholen  X Ausschneiden  C Kopieren  V Einfuegen  A Alles markieren
 *   F Suchen  G Weitersuchen  H Ersetzen (alle)
 *   B Fett  I Kursiv  U Unterstrichen  T Gross
 *   L Links  E Zentriert  R Rechts  J Blocksatz  M Aufzaehlung
 *   Strg+Pos1 / Strg+Ende  Dokumentanfang / -ende   Strg+Pfeil links/rechts  Wortweise
 * Sonst: Pfeile, Pos1/Ende (Shift = markieren), Bild hoch/runter, Entf, Rueckschritt, Tab (4 Leerzeichen),
 *        Maus: Klick, Ziehen, Doppelklick = Wort, Shift+Klick = Auswahl erweitern, Bildlaufleiste rechts.
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"
#include "font.h"
#include "font_gross.h"
#include "textkern.h"

#define VPW 700
#define VPH 480
#define SB_B 16
#define PGB (VPW - SB_B)
#define PX0 ((PGB - TK_SEITE_B) / 2)
#define STAT_H 24
#define LH LK_H(3)
#define KLIENT_B VPW
#define KLIENT_H (LH + VPH + STAT_H)
#define SEITE_ABST (TK_SEITE_H + TK_LUECKE)

static int win;
static uint32_t* vp;
static uint8_t* fbuf; static uint64_t fcap;
static uint8_t* pbuf; static uint64_t pcap;

static int scroll, goal = -1, modus, dirty = 1, drag, warn;
static char ptext[64]; static int ptn, pfrisch;   /* pfrisch: Vorgabetext, erstes Zeichen ersetzt ihn */
static char suchtext[64], ersatztext[64];
static char meldung[100];
static char pfad[260];
static uint32_t saved_rev;
static uint64_t letzter_klick; static int letzt_x, letzt_y;
static int sb_griff;
static uint32_t wz_rev = 0xFFFFFFFFu, wz_w, wz_z;

/* ───────────── kleine Hilfen ───────────── */
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void sapp(char* d, const char* s, int max) { int n = slen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void utoa_(char* b, uint64_t v) { char t[24]; int l = 0, p = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) b[p++] = t[--l]; b[p] = 0; }
static char gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int endet(const char* s, const char* e) { int a = slen(s), b = slen(e); if (a < b) return 0; for (int i = 0; i < b; i++) if (gross(s[a - b + i]) != gross(e[i])) return 0; return 1; }
static void melde(const char* t) { scopy(meldung, t, 100); dirty = 1; }
static int geaendert(void) { return tk_rev != saved_rev; }
static const char* dateiname_von(const char* p) { int q = slen(p); while (q > 0 && p[q - 1] != '\\') q--; return p + q; }
static int istwort(uint8_t c) { return c > 32 && c != '\n'; }

static int gesamt_hoehe(void) { tk_layout(); return tk_seiten * SEITE_ABST - TK_LUECKE; }
static void scroll_begrenzen(void) {
    int mx = gesamt_hoehe() - VPH; if (mx < 0) mx = 0;
    if (scroll > mx) scroll = mx;
    if (scroll < 0) scroll = 0;
}
static void sichtbar(void) {
    tk_layout();
    const tk_zeile_t* z = &tk_z[tk_zeile_von_pos(tk_cur)];
    int top = z->ay - 20, bot = z->ay + z->h + 20;
    if (top < scroll) scroll = top;
    if (bot > scroll + VPH) scroll = bot - VPH;
    scroll_begrenzen();
}

/* ───────────── Zeichnen ───────────── */
static void rect(int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > PGB) w = PGB - x;
    if (y + h > VPH) h = VPH - y;
    for (int j = 0; j < h; j++) { uint32_t* r = vp + (y + j) * VPW + x; for (int i = 0; i < w; i++) r[i] = c; }
}
static void glyph(int x, int y, uint8_t ch, uint8_t at, uint32_t col) {
    if (at & TK_G) {
        const uint16_t* g = font_gross_get_glyph((char)ch);
        if (!g) return;
        for (int r = 0; r < 24; r++) {
            uint32_t v = (uint32_t)g[r] << 16;
            if (!v) continue;
            if (at & TK_B) v |= v >> 1;
            int sh = (at & TK_I) ? (23 - r) / 6 : 0;
            int yy = y + r; if (yy < 0 || yy >= VPH) continue;
            for (int c = 0; c <= 16; c++) if (v & (0x80000000u >> c)) { int xx = x + c + sh; if (xx >= 0 && xx < PGB) vp[yy * VPW + xx] = col; }
        }
    } else {
        const uint8_t* g = font_get_glyph((char)ch);
        if (!g) return;
        for (int r = 0; r < 16; r++) {
            uint32_t v = (uint32_t)g[r] << 8;
            if (!v) continue;
            if (at & TK_B) v |= v >> 1;
            int sh = (at & TK_I) ? (15 - r) / 5 : 0;
            int yy = y + r; if (yy < 0 || yy >= VPH) continue;
            for (int c = 0; c <= 8; c++) if (v & (0x8000u >> c)) { int xx = x + c + sh; if (xx >= 0 && xx < PGB) vp[yy * VPW + xx] = col; }
        }
    }
}

static void zeile_zeichnen(uint32_t zi, uint32_t czi) {
    const tk_zeile_t* z = &tk_z[zi];
    int vy = z->ay - scroll;
    int hasg = 0;
    for (uint32_t k = z->s; k < z->e; k++) if (tk_a[k] & TK_G) hasg = 1;
    if (z->e == z->s) hasg = (tk_a[z->e] & TK_G) != 0;
    int base = hasg ? 18 : 12;
    uint32_t sa = tk_sel_a(), sb = tk_sel_b(); int hs = tk_hat_sel();
    if ((z->fl & 4) && (z->fl & 2)) {
        int bo = base - 3 - (hasg ? 4 : 0);
        rect(PX0 + TK_RAND_X + 8, vy + bo - 5, 5, 5, COLOR_BLACK);
    }
    int x = PX0 + z->x, k = 0;
    int basis = z->ns ? z->ex / z->ns : 0, rest = z->ns ? z->ex % z->ns : 0;
    int caret_x = -1;
    for (uint32_t i = z->s; i < z->e; i++) {
        uint8_t at = tk_a[i]; int cw = tk_cw(at);
        if (tk_t[i] == ' ' && z->ns && k < z->ns) { cw += basis + (k < rest ? 1 : 0); k++; }
        int sel = hs && i >= sa && i < sb;
        if (i == tk_cur && zi == czi) caret_x = x;
        if (sel) rect(x, vy, cw, z->h, rgb(0, 0, 128));
        if (tk_t[i] != ' ') glyph(x, vy + base - ((at & TK_G) ? 18 : 12), tk_t[i], at, sel ? COLOR_WHITE : COLOR_BLACK);
        if (at & TK_U) rect(x, vy + base + 2, cw, 1, sel ? COLOR_WHITE : COLOR_BLACK);
        x += cw;
    }
    if (z->fl & 1) {                                   /* Absatzende: markierter Zeilenumbruch + Cursor am Ende */
        if (hs && z->e >= sa && z->e < sb) rect(x, vy, 6, z->h, rgb(0, 0, 128));
        if (z->e == tk_cur && zi == czi) caret_x = x;
    } else if (zi == czi && tk_cur == z->e && caret_x < 0) caret_x = x;
    if (caret_x >= 0) rect(caret_x, vy, 2, z->h - TK_LEAD, COLOR_BLACK);
}

static void ansicht_zeichnen(void) {
    tk_layout();
    for (int j = 0; j < VPH; j++) { uint32_t* r = vp + j * VPW; for (int i = 0; i < PGB; i++) r[i] = rgb(128, 128, 140); }
    int p0 = scroll / SEITE_ABST, p1 = (scroll + VPH) / SEITE_ABST;
    if (p1 >= tk_seiten) p1 = tk_seiten - 1;
    for (int p = p0; p <= p1; p++) {
        int y0 = p * SEITE_ABST - scroll;
        rect(PX0 + 4, y0 + 4, TK_SEITE_B, TK_SEITE_H, rgb(64, 64, 72));
        rect(PX0, y0, TK_SEITE_B, TK_SEITE_H, COLOR_WHITE);
    }
    uint32_t czi = tk_zeile_von_pos(tk_cur);
    uint32_t zi = tk_zeile_von_y(scroll);
    for (; zi < tk_zn; zi++) {
        if (tk_z[zi].ay - scroll >= VPH) break;
        zeile_zeichnen(zi, czi);
    }
    /* Bildlaufleiste */
    for (int j = 0; j < VPH; j++) { uint32_t* r = vp + j * VPW + PGB; for (int i = 0; i < SB_B; i++) r[i] = rgb(210, 210, 210); }
    int total = gesamt_hoehe(), th = total > VPH ? VPH * VPH / total : VPH;
    if (th < 24) th = 24;
    int mx = total - VPH, ty = mx > 0 ? scroll * (VPH - th) / mx : 0;
    for (int j = ty; j < ty + th && j < VPH; j++) {
        uint32_t* r = vp + j * VPW + PGB;
        for (int i = 0; i < SB_B; i++) r[i] = (i == 0 || i == SB_B - 1 || j == ty || j == ty + th - 1) ? rgb(96, 96, 96) : rgb(236, 236, 236);
    }
}

/* ───────────── Knopfleiste ───────────── */
static int a_ok(void) { return modus == 0; }
static int a_undo(void) { return modus == 0 && tk_uo >= sizeof(tk_hdr_t); }
static int a_redo(void) { return modus == 0 && tk_ro >= sizeof(tk_hdr_t); }
static int a_sel(void) { return modus == 0 && tk_hat_sel(); }
static int a_einf(void) { return modus == 0 && tk_kn > 0; }
static int an_b(void) { return tk_format_hier(TK_B); }
static int an_i(void) { return tk_format_hier(TK_I); }
static int an_u(void) { return tk_format_hier(TK_U); }
static int an_g(void) { return tk_format_hier(TK_G); }
static int an_l(void) { return tk_ausrichtung_hier() == TK_LINKS; }
static int an_m(void) { return tk_ausrichtung_hier() == TK_MITTE; }
static int an_r(void) { return tk_ausrichtung_hier() == TK_RECHTS; }
static int an_bl(void) { return tk_ausrichtung_hier() == TK_BLOCK; }
static int an_li(void) { return tk_aufzaehlung_hier(); }

static const lk_t K[] = {
    { "Neu", 'n', MOD_STRG, 0, a_ok }, { "Oeffnen", 'o', MOD_STRG, 0, a_ok }, { "Speichern", 's', MOD_STRG, 0, a_ok },
    { "Unter", 'w', MOD_STRG, 0, a_ok }, { "PDF", 'p', MOD_STRG, 0, a_ok },
    LK_TRENNER,
    { "Rueck", 'z', MOD_STRG, 0, a_undo }, { "Wiederh", 'y', MOD_STRG, 0, a_redo },
    LK_TRENNER,
    { "Ausschn", 'x', MOD_STRG, 0, a_sel }, { "Kopier", 'c', MOD_STRG, 0, a_sel }, { "Einfg", 'v', MOD_STRG, 0, a_einf }, { "Alles", 'a', MOD_STRG, 0, a_ok },
    LK_TRENNER,
    { "Suchen", 'f', MOD_STRG, 0, a_ok }, { "Weiter", 'g', MOD_STRG, 0, a_ok }, { "Ersetz", 'h', MOD_STRG, 0, a_ok },
    { "Fett", 'b', MOD_STRG, an_b, a_ok }, { "Kursiv", 'i', MOD_STRG, an_i, a_ok }, { "Unterstr", 'u', MOD_STRG, an_u, a_ok }, { "Gross", 't', MOD_STRG, an_g, a_ok },
    LK_TRENNER,
    { "Links", 'l', MOD_STRG, an_l, a_ok }, { "Mitte", 'e', MOD_STRG, an_m, a_ok }, { "Rechts", 'r', MOD_STRG, an_r, a_ok }, { "Block", 'j', MOD_STRG, an_bl, a_ok },
    { "Liste", 'm', MOD_STRG, an_li, a_ok },
    LK_TRENNER,
    { "Anfang", KEY_POS1, MOD_STRG, 0, a_ok }, { "Ende", KEY_ENDE, MOD_STRG, 0, a_ok },
    { "<Seite", 0x0B, 0, 0, a_ok }, { "Seite>", 0x0C, 0, 0, a_ok },
};

/* ───────────── Statusleiste ───────────── */
static void status_zeichnen(void) {
    int y = LH + VPH;
    gfx_fill_rect(win, 0, y, KLIENT_B, STAT_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, y, KLIENT_B, STAT_H, 0);
    char s[200]; s[0] = 0; char n[24];
    if (modus) {
        scopy(s, modus == 1 ? "Suchen: " : modus == 2 ? "Ersetzen - Suchen nach: " : "Ersetzen durch: ", 200);
        sapp(s, ptext, 200); sapp(s, "_    (Enter = ok, Esc = Abbruch)", 200);
        gfx_draw_text(win, 8, y + 4, s, COLOR_BLACK); return;
    }
    if (meldung[0]) { gfx_draw_text(win, 8, y + 4, meldung, rgb(160, 0, 0)); return; }
    if (wz_rev != tk_rev) { tk_zaehlen(&wz_w, &wz_z); wz_rev = tk_rev; }
    tk_layout();
    sapp(s, "Seite ", 200); utoa_(n, tk_z[tk_zeile_von_pos(tk_cur)].page + 1); sapp(s, n, 200);
    sapp(s, "/", 200); utoa_(n, (uint64_t)tk_seiten); sapp(s, n, 200);
    sapp(s, "  |  ", 200); utoa_(n, wz_w); sapp(s, n, 200); sapp(s, " Woerter, ", 200); utoa_(n, wz_z); sapp(s, n, 200); sapp(s, " Zeichen", 200);
    if (tk_hat_sel()) { sapp(s, "  |  ", 200); utoa_(n, tk_sel_b() - tk_sel_a()); sapp(s, n, 200); sapp(s, " markiert", 200); }
    sapp(s, "  |  ", 200); sapp(s, pfad[0] ? dateiname_von(pfad) : "(unbenannt)", 200);
    if (geaendert()) sapp(s, " *", 200);
    gfx_draw_text(win, 8, y + 4, s, COLOR_BLACK);
}

static char titel_alt[140];
static void zeichnen(void) {
    ansicht_zeichnen();
    zeiger_bereich(0, LH, VPW, VPH, ZG_TEXT);
    gfx_blit(win, 0, LH, VPW, VPH, vp);
    leiste_zeichnen(win, K, LK_N(K), KLIENT_B);
    status_zeichnen();
    gfx_flush();
    char t[140]; scopy(t, "Textverarbeitung - ", 140); sapp(t, pfad[0] ? dateiname_von(pfad) : "(unbenannt)", 140);
    if (geaendert()) sapp(t, " *", 140);
    int gleich = 1; for (int i = 0; i < 140; i++) { if (t[i] != titel_alt[i]) { gleich = 0; break; } if (!t[i]) break; }
    if (!gleich) { win_set_title(win, t); scopy(titel_alt, t, 140); }
}

/* ───────────── Dateien ───────────── */
static int lesen_alles(const char* p, uint64_t* n) {
    int fd = file_open(p);
    if (fd < 0) return -1;
    uint64_t t = 0;
    for (;;) {
        if (t >= fcap) { file_close(fd); return -2; }
        uint64_t c = fcap - t; if (c > 32768) c = 32768;
        int r = file_read(fd, fbuf + t, (size_t)c);
        if (r <= 0) break;
        t += (uint64_t)r;
    }
    file_close(fd); *n = t; return 0;
}
static int schreiben_alles(const char* p, const uint8_t* d, uint64_t n) {
    file_delete(p);
    if (file_create(p) != 0) return -1;
    int fd = file_open(p); if (fd < 0) return -1;
    for (uint64_t o = 0; o < n; o += 32768) {
        uint64_t c = n - o < 32768 ? n - o : 32768;
        if (file_write(fd, d + o, (size_t)c) != (int)c) { file_close(fd); return -1; }
    }
    file_close(fd);
    return 0;
}
static void nach_laden(void) { scroll = 0; goal = -1; tk_tipp_neu(); saved_rev = tk_rev; wz_rev = 0xFFFFFFFFu; dirty = 1; }

static void oeffnen_pfad(const char* p) {
    uint64_t n;
    int r = lesen_alles(p, &n);
    if (r == -1) { melde("Datei konnte nicht geoeffnet werden."); return; }
    if (r == -2) { melde("Datei zu gross."); return; }
    const char* f; int wpd = 0, txt = 0;
    if (endet(p, ".DOK")) f = tk_dok_lesen(fbuf, (uint32_t)n);
    else if (endet(p, ".WPD")) { f = tk_wpd_lesen(fbuf, (uint32_t)n); wpd = 1; }
    else { f = tk_txt_lesen(fbuf, (uint32_t)n); txt = 1; }
    if (f) { melde(f); return; }
    scopy(pfad, wpd ? "" : p, 260);
    nach_laden();
    if (wpd) { melde("WordPad-Datei importiert - Speichern legt eine neue .DOK-Datei an."); saved_rev = tk_rev - 1; }
    else if (txt) melde("Textdatei geladen (Format entfaellt beim Speichern als .TXT).");
}
static void melde_voll(void) { melde("Dokument ist voll (max. 300000 Zeichen)."); }

static int speichern_pfad(const char* p) {
    uint32_t n;
    if (endet(p, ".TXT")) n = tk_txt_groesse(), tk_txt_bauen(fbuf);
    else n = tk_dok_bauen(fbuf);
    if (schreiben_alles(p, fbuf, n) != 0) return -1;
    return 0;
}
static void speichern_unter(void) {
    char p[260]; scopy(p, pfad[0] ? pfad : eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "Speichern unter (.DOK, oder .TXT als reiner Text)", "DOK;TXT", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) {
        if (speichern_pfad(p) == 0) {
            scopy(pfad, p, 260); saved_rev = tk_rev; warn = 0;
            melde(endet(p, ".TXT") ? "Als Text gespeichert (Formatierung entfaellt)." : "Gespeichert.");
        } else melde("Speichern fehlgeschlagen - Daten noch im Speicher!");
    }
    dirty = 1;
}
static void speichern(void) {
    if (!pfad[0]) { speichern_unter(); return; }
    if (speichern_pfad(pfad) == 0) { saved_rev = tk_rev; warn = 0; melde(endet(pfad, ".TXT") ? "Als Text gespeichert (Formatierung entfaellt)." : "Gespeichert."); }
    else melde("Speichern fehlgeschlagen - Daten noch im Speicher!");
}
static int verwerfen_ok(void) {
    if (!geaendert() || warn) return 1;
    warn = 1;
    melde("Ungespeicherte Aenderungen! Dasselbe nochmal = verwerfen.");
    return 0;
}
static void oeffnen_dialog(void) {
    if (!verwerfen_ok()) return;
    char p[260]; scopy(p, pfad[0] ? pfad : eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 0, "Oeffnen (DOK, WPD, TXT)", "DOK;WPD;TXT", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) { warn = 0; oeffnen_pfad(p); }
    dirty = 1;
}
static void pdf_export(void) {
    char p[260];
    if (pfad[0]) { scopy(p, pfad, 260); int q = slen(p); while (q > 0 && p[q - 1] != '.' && p[q - 1] != '\\') q--; if (q > 0 && p[q - 1] == '.') { p[q] = 0; sapp(p, "PDF", 260); } }
    else scopy(p, eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "PDF exportieren (Courier, wie die Seitenansicht)", "PDF", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) {
        int64_t n = tk_pdf_bauen(pbuf, (uint32_t)pcap);
        if (n < 0) melde("PDF zu gross fuer den Speicher (oder mehr als 1500 Seiten).");
        else if (schreiben_alles(p, pbuf, (uint64_t)n) != 0) melde("PDF: Schreibfehler.");
        else { char m[100], z[24]; scopy(m, "PDF gespeichert (", 100); utoa_(z, (uint64_t)tk_seiten); sapp(m, z, 100); sapp(m, tk_seiten == 1 ? " Seite)." : " Seiten).", 100); melde(m); }
    }
    dirty = 1;
}

/* ───────────── Cursor ───────────── */
static void bewege(uint32_t np, int shift, int goal_behalten) {
    if (np > tk_n - 1) np = tk_n - 1;
    tk_cur = np; if (!shift) tk_anker = np;
    tk_bruch(); tk_tipp_neu();
    if (!goal_behalten) goal = -1;
    sichtbar(); dirty = 1;
}
static uint32_t zeilenende(const tk_zeile_t* z) {
    if (z->fl & 1) return z->e;
    return (z->e > z->s && tk_t[z->e - 1] == ' ') ? z->e - 1 : z->e;
}
static void hoch_runter(int d, int shift) {
    tk_layout();
    uint32_t zi = tk_zeile_von_pos(tk_cur);
    if (goal < 0) goal = tk_x_von(zi, tk_cur);
    if (d < 0 && zi == 0) { bewege(0, shift, 1); return; }
    if (d > 0 && zi + 1 >= tk_zn) { bewege(tk_n - 1, shift, 1); return; }
    uint32_t nz = d < 0 ? zi - 1 : zi + 1;
    bewege(tk_pos_von_x(nz, goal), shift, 1);
}
static void seite_bewegen(int d, int shift) {
    tk_layout();
    uint32_t zi = tk_zeile_von_pos(tk_cur);
    if (goal < 0) goal = tk_x_von(zi, tk_cur);
    int ty = tk_z[zi].ay + d * (VPH - 40);
    uint32_t nz = tk_zeile_von_y(ty < 0 ? 0 : ty);
    scroll += d * (VPH - 40);
    uint32_t np = tk_pos_von_x(nz, goal);
    if (d > 0 && ty > tk_z[tk_zn - 1].ay) np = tk_n - 1;
    bewege(np, shift, 1);
}
static void wort_links(int shift) {
    uint32_t p = tk_cur;
    while (p > 0 && !istwort(tk_t[p - 1])) p--;
    while (p > 0 && istwort(tk_t[p - 1])) p--;
    bewege(p, shift, 0);
}
static void wort_rechts(int shift) {
    uint32_t p = tk_cur;
    while (p < tk_n - 1 && istwort(tk_t[p])) p++;
    while (p < tk_n - 1 && !istwort(tk_t[p])) p++;
    bewege(p, shift, 0);
}

/* ───────────── Suchen / Ersetzen ───────────── */
static void suche_weiter(void) {
    int nl = slen(suchtext);
    if (!nl) { melde("Erst mit Strg+F einen Suchtext eingeben."); return; }
    int64_t i = tk_suche(suchtext, nl, tk_sel_b(), 0);
    int rund = 0;
    if (i < 0) { i = tk_suche(suchtext, nl, 0, 0); rund = 1; }
    if (i < 0) { melde("Nicht gefunden."); return; }
    tk_anker = (uint32_t)i; tk_cur = (uint32_t)i + (uint32_t)nl;
    tk_bruch(); tk_tipp_neu(); goal = -1; sichtbar();
    if (rund) melde("Am Dokumentanfang weitergesucht.");
}
static void eingabe_ok(void) {
    if (modus == 1) { scopy(suchtext, ptext, 64); modus = 0; suche_weiter(); }
    else if (modus == 2) {
        if (!ptext[0]) { modus = 0; return; }
        scopy(suchtext, ptext, 64); modus = 3; scopy(ptext, ersatztext, 64); ptn = slen(ptext); pfrisch = 1;
    } else if (modus == 3) {
        scopy(ersatztext, ptext, 64); modus = 0;
        int r = tk_ersetzen_alle(suchtext, slen(suchtext), ersatztext, slen(ersatztext));
        if (r < 0) melde("Ersetzen nicht moeglich: Dokument wuerde zu gross.");
        else if (r == 0) melde("Nicht gefunden.");
        else { char m[100], z[24]; utoa_(z, (uint64_t)r); scopy(m, z, 100); sapp(m, r == 1 ? " Stelle ersetzt." : " Stellen ersetzt.", 100); melde(m); tk_tipp_neu(); sichtbar(); }
    }
    dirty = 1;
}
static void eingabe_taste(int c) {
    if (c == 27) { modus = 0; dirty = 1; return; }
    if (c == '\n' || c == '\r') { eingabe_ok(); return; }
    if (c == '\b') { pfrisch = 0; if (ptn) ptext[--ptn] = 0; dirty = 1; return; }
    if (c >= 32 && c < 127 && pfrisch) { pfrisch = 0; ptn = 0; ptext[0] = 0; }
    if (c >= 32 && c < 127 && ptn < 60) { ptext[ptn++] = (char)c; ptext[ptn] = 0; dirty = 1; }
}
static void prompt_start(int m) {
    modus = m; scopy(ptext, suchtext, 64); ptn = slen(ptext); pfrisch = 1;
    if (tk_hat_sel() && tk_sel_b() - tk_sel_a() < 60) {      /* Markierung als Suchtext vorschlagen */
        uint32_t a = tk_sel_a(), l = tk_sel_b() - a; int ok = 1;
        for (uint32_t i = 0; i < l; i++) if (tk_t[a + i] == '\n') ok = 0;
        if (ok) { for (uint32_t i = 0; i < l; i++) ptext[i] = (char)tk_t[a + i]; ptext[l] = 0; ptn = (int)l; }
    }
    dirty = 1;
}

/* ───────────── Tastatur ───────────── */
static void nach_bearbeitung(int r) { goal = -1; if (r < 0) melde_voll(); sichtbar(); dirty = 1; }

static void taste(int c, int mod) {
    int strg = (mod & MOD_STRG) != 0, shift = (mod & MOD_SHIFT) != 0;
    int k = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    meldung[0] = 0; dirty = 1;
    if (modus) { eingabe_taste(c); return; }
    if (!(strg && (k == 'n' || k == 'o'))) warn = 0;
    if (strg) {
        switch (k) {
            case 'n': if (verwerfen_ok()) { tk_neu(); pfad[0] = 0; warn = 0; nach_laden(); } return;
            case 'o': oeffnen_dialog(); return;
            case 's': speichern(); return;
            case 'w': speichern_unter(); return;
            case 'p': pdf_export(); return;
            case 'z': if (tk_undo(0)) { tk_tipp_neu(); nach_bearbeitung(0); } else melde("Nichts zum Rueckgaengigmachen."); return;
            case 'y': if (tk_undo(1)) { tk_tipp_neu(); nach_bearbeitung(0); } else melde("Nichts zum Wiederholen."); return;
            case 'x': if (tk_ausschneiden()) nach_bearbeitung(0); return;
            case 'c': if (tk_kopieren()) melde("Kopiert."); return;
            case 'v': nach_bearbeitung(tk_einfuegen() < 0 ? -1 : 0); return;
            case 'a': tk_alles(); tk_bruch(); dirty = 1; return;
            case 'f': prompt_start(1); return;
            case 'g': suche_weiter(); return;
            case 'h': prompt_start(2); return;
            case 'b': tk_format(TK_B); nach_bearbeitung(0); return;
            case 'i': tk_format(TK_I); nach_bearbeitung(0); return;
            case 'u': tk_format(TK_U); nach_bearbeitung(0); return;
            case 't': tk_format(TK_G); tk_gross_leer(); nach_bearbeitung(0); return;
            case 'l': tk_ausrichten(TK_LINKS); nach_bearbeitung(0); return;
            case 'e': tk_ausrichten(TK_MITTE); nach_bearbeitung(0); return;
            case 'r': tk_ausrichten(TK_RECHTS); nach_bearbeitung(0); return;
            case 'j': tk_ausrichten(TK_BLOCK); nach_bearbeitung(0); return;
            case 'm': tk_aufzaehlung(); nach_bearbeitung(0); return;
            case KEY_POS1: bewege(0, shift, 0); return;
            case KEY_ENDE: bewege(tk_n - 1, shift, 0); return;
            case KEY_LINKS: wort_links(shift); return;
            case KEY_RECHTS: wort_rechts(shift); return;
        }
        return;
    }
    switch (c) {
        case KEY_LINKS:  bewege((!shift && tk_hat_sel()) ? tk_sel_a() : (tk_cur > 0 ? tk_cur - 1 : 0), shift, 0); return;
        case KEY_RECHTS: bewege((!shift && tk_hat_sel()) ? tk_sel_b() : tk_cur + 1, shift, 0); return;
        case KEY_HOCH:   hoch_runter(-1, shift); return;
        case KEY_RUNTER: hoch_runter(1, shift); return;
        case KEY_POS1:   tk_layout(); bewege(tk_z[tk_zeile_von_pos(tk_cur)].s, shift, 0); return;
        case KEY_ENDE:   tk_layout(); bewege(zeilenende(&tk_z[tk_zeile_von_pos(tk_cur)]), shift, 0); return;
        case 0x0B:       seite_bewegen(-1, shift); return;
        case 0x0C:       seite_bewegen(1, shift); return;
        case KEY_ENTF:   tk_entf(); nach_bearbeitung(0); return;
        case '\b':       tk_rueckschritt(); nach_bearbeitung(0); return;
        case '\n': case '\r': nach_bearbeitung(tk_zeichen('\n') ? 0 : -1); return;
        case '\t': { int r = 0; for (int i = 0; i < 4; i++) if (!tk_zeichen(' ')) r = -1; nach_bearbeitung(r); return; }
        case 27:         tk_anker = tk_cur; return;
    }
    if (c >= 32 && c <= 126) nach_bearbeitung(tk_zeichen(c) ? 0 : -1);
}

/* ───────────── Maus ───────────── */
static uint32_t pos_von_punkt(int x, int y) {
    tk_layout();
    int ay = y + scroll;
    uint32_t zi = tk_zeile_von_y(ay < 0 ? 0 : ay);
    return tk_pos_von_x(zi, x - PX0);
}
static void sb_setzen(int y) {
    int total = gesamt_hoehe(), th = total > VPH ? VPH * VPH / total : VPH; if (th < 24) th = 24;
    int mx = total - VPH; if (mx <= 0) return;
    int ty = y - sb_griff;
    scroll = (int)((int64_t)ty * mx / (VPH - th));
    scroll_begrenzen(); dirty = 1;
}
static void klick(int mx, int my) {
    if (my < LH) {
        int c, m;
        if (leiste_klick(K, LK_N(K), KLIENT_B, mx, my, &c, &m)) taste(c, m);
        return;
    }
    if (modus) return;
    my -= LH; meldung[0] = 0; warn = 0;
    if (my >= VPH) return;
    if (mx >= PGB) {                                     /* Bildlaufleiste */
        int total = gesamt_hoehe(), th = total > VPH ? VPH * VPH / total : VPH; if (th < 24) th = 24;
        int mxs = total - VPH, ty = mxs > 0 ? scroll * (VPH - th) / mxs : 0;
        if (my >= ty && my < ty + th) { sb_griff = my - ty; drag = 2; }
        else { scroll += my < ty ? -(VPH - 40) : (VPH - 40); scroll_begrenzen(); }
        dirty = 1; return;
    }
    uint32_t p = pos_von_punkt(mx, my);
    uint64_t t = sys_get_ticks();
    int dbl = (t - letzter_klick < 40 && mx - letzt_x < 6 && letzt_x - mx < 6 && my - letzt_y < 6 && letzt_y - my < 6);
    letzter_klick = t; letzt_x = mx; letzt_y = my;
    if (dbl) {                                           /* Wort markieren */
        uint32_t a = p, b = p;
        while (a > 0 && istwort(tk_t[a - 1])) a--;
        while (b < tk_n - 1 && istwort(tk_t[b])) b++;
        tk_anker = a; tk_cur = b; tk_bruch(); tk_tipp_neu(); letzter_klick = 0; dirty = 1; return;
    }
    if (modifiers() & MOD_SHIFT) tk_cur = p; else { tk_cur = p; tk_anker = p; }
    tk_bruch(); tk_tipp_neu(); goal = -1; drag = 1; dirty = 1;
}
static void bewegung(int mx, int my) {
    if (drag == 1) {
        my -= LH;
        if (my < 0) { scroll -= 20; scroll_begrenzen(); }
        else if (my > VPH) { scroll += 20; scroll_begrenzen(); }
        tk_cur = pos_von_punkt(mx, my < 0 ? 0 : my > VPH ? VPH : my);
        tk_tipp_neu(); dirty = 1;
    } else if (drag == 2) sb_setzen(my - LH);
}
static void loslassen(void) { drag = 0; dirty = 1; }

/* ───────────── Start ───────────── */
void _start(void) {
    win = win_create("Textverarbeitung", 4, 4, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    uint64_t kern = (tk_mem_bedarf() + 4095) & ~4095ULL;
    uint64_t vpb = (uint64_t)VPW * VPH * 4;
    uint64_t tiers[3] = { 40ULL << 20, 30ULL << 20, 24ULL << 20 };
    uint8_t* mem = 0; uint64_t total = 0;
    for (int i = 0; i < 3 && !mem; i++) { total = tiers[i]; mem = (uint8_t*)sys_alloc(total / 4096); }
    if (!mem || total < kern + vpb + (2u << 20)) {
        gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Kein Speicher fuer die Textverarbeitung.", COLOR_RED);
        gfx_flush();
        struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }
    uint64_t pos = 0;
    tk_init(mem + pos); pos += kern;
    vp = (uint32_t*)(mem + pos); pos += vpb;
    fbuf = mem + pos; fcap = 1u << 20; pos += fcap;
    pbuf = mem + pos; pcap = total - pos;
    titel_alt[0] = 0;
    {   char a[264];
        if (start_arg(a, 264) > 0) oeffnen_pfad(a);
    }
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        if (drag) {
            if (!evt_poll(&e)) {
                if (!mouse_left_held()) loslassen();
                if (dirty) { zeichnen(); dirty = 0; }
                sys_sleep(8);
                continue;
            }
        } else evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) {
                if (geaendert() && !warn) { warn = 1; melde("Ungespeichert! Fenster nochmal schliessen = verwerfen."); }
                else laeuft = 0;
            }
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_MOVE) bewegung(e.param1, e.param2);
            else if (e.type == EVT_SCROLL) { scroll += e.param1 * 48; scroll_begrenzen(); dirty = 1; }   /* Mausrad: 3 Zeilen je Raste */
        } while (laeuft && evt_poll(&e));
        if (drag && !mouse_left_held()) loslassen();
        if (dirty && laeuft) { zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
