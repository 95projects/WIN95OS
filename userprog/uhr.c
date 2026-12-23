/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * uhr.c — Win95OS Uhr: Retro Watch ueber Bluetooth LE (fest in KERNEL.BIN einkompiliert, siehe kernel/uhr_einbau.c)
 *
 * Alles geht ueber kernel/uhr.c (Syscalls 246-249); Protokoll Version 1: docs/protokoll-v1.md im Uhr-Repo. Gekoppelt wird in
 * Systemsteuerung > Bluetooth. Gesendet wird nur auf Knopfdruck.
 *
 * Tasten (jeweils auch als Knopf):
 *   Strg+B Verbinden       Strg+T Trennen         Strg+D Details
 *   Strg+L Zeit lesen      Strg+S Zeit stellen (Zeit dieses Rechners)
 *   Meldung tippen; Enter oder Strg+M Senden; Strg+H Wichtig
 *   Strg+R Wecker lesen    Strg+U Wecker an die Uhr senden
 *   Strg+N Wecker neu      Entf Wecker entfernen  Strg+E ein/aus       Hoch/Runter Auswahl
 *   Links/Rechts Stunde    Strg+Links/Rechts Minute                    Strg+1..7 Montag..Sonntag
 *   Strg+P Stoppuhr lesen
 *   Anrufton (Freisprechen): Strg+A verbinden  Strg+X trennen  Strg+G Geraet waehlen (Bluetooth)
 *
 * Der Anrufton laeuft ueber Bluetooth Classic (kernel/bt_hfp.c), nicht ueber die LE-Verbindung darueber.
 * Ehrlich gesagt (auch in UHR_PROTOKOLL.md): nur gegen eine nachgebildete Uhr getestet, nicht an einer echten.
 * Es wird keine Datei gelesen oder geschrieben.
 */
#include "w95lib.h"
#include "leiste.h"
#include "uhr_protokoll.h"   /* uhr_ascii(): was aus der Meldung an die Uhr geht */

const char* tr_schwach(const char* de);   /* Systemsprache (w95lib.c) */
#define T(x) tr_schwach(x)

#define KB 500
#define ZUSTAND_BEREIT 4
#define ZUSTAND_AUS 0
#define ZUSTAND_FEHLER 5
#define W_MAX 8

static int tl(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void tc(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void ta(char* d, const char* s, int max) { int n = tl(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void tz(char* d, uint32_t v, int stellen, int max) { char b[16], o[16]; int n = 0, k = 0; do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (n < stellen) b[n++] = '0'; while (n) o[k++] = b[--n]; o[k] = 0; ta(d, o, max); }
static void t0(void* p, int n) { uint8_t* b = (uint8_t*)p; for (int i = 0; i < n; i++) b[i] = 0; }

static int win = -1, LH = 0, dirty = 1, details = 0;
static struct uhr_status st;
static struct anrufton_status an;
static char meldung[120]; static int meldung_ok = 0;
static char text[161]; static int wichtig = 0;
static struct uhr_wecker_st w[W_MAX]; static int wn = 0, wsel = -1, wgeaendert = 0, wgelesen = 0;
static int offen = 0;                 /* laufende Anfrage: 1 Zeit stellen, 2 Zeit lesen, 3 Wecker lesen, 4 Stoppuhr, 7 Meldung, 8 Wecker senden */

static void melde(const char* t, int ok) { tc(meldung, t, sizeof meldung); meldung_ok = ok; dirty = 1; }

static int bereit(void) { return st.zustand == ZUSTAND_BEREIT; }
static int frei(void) { return bereit() && !st.beschaeftigt && !offen; }
static int a_verbinden(void) { return st.gekoppelt && (st.zustand == ZUSTAND_AUS || st.zustand == ZUSTAND_FEHLER); }
static int a_trennen(void) { return st.zustand != ZUSTAND_AUS && st.zustand != ZUSTAND_FEHLER; }
static int an_details(void) { return details; }
static int t_verbinden(void) { return an.gemerkt && (an.zustand == 0 || an.zustand == 3); }
static int t_trennen(void) { return an.zustand == 1 || an.zustand == 2; }
static int an_wichtig(void) { return wichtig; }

static const lk_t K[] = {
    { "Verbinden", 'b', MOD_STRG, 0, a_verbinden }, { " Trennen ", 't', MOD_STRG, 0, a_trennen }, LK_TRENNER,
    { "Zeit lesen", 'l', MOD_STRG, 0, frei }, { "Zeit stellen", 's', MOD_STRG, 0, frei }, LK_TRENNER,
    { "Wecker lesen", 'r', MOD_STRG, 0, frei }, { "Stoppuhr lesen", 'p', MOD_STRG, 0, frei }, LK_TRENNER,
    { "Details >>", 'd', MOD_STRG, an_details, 0 },
};

/* ───────── Aktionen ───────── */
static void anfrage(int art) {
    if (!frei()) { melde(bereit() ? "Eine Anfrage laeuft noch." : "Keine Verbindung zur Uhr.", 0); return; }
    if (uhr_aktion(art) != 0) { melde("Die Anfrage liess sich nicht starten.", 0); return; }
    offen = art; melde("Wird an die Uhr gesendet...", 1);
}
static void meldung_senden(void) {
    if (!text[0]) { melde("Das Meldungsfeld ist leer.", 0); return; }
    if (uhr_ascii(text, 0, 0) > UHR_MELDUNG_MAX) { melde("Die Meldung ist zu lang: die Uhr nimmt 64 Zeichen.", 0); return; }
    if (!frei()) { melde(bereit() ? "Eine Anfrage laeuft noch." : "Keine Verbindung zur Uhr.", 0); return; }
    if (uhr_meldung(text, wichtig) != 0) { melde("Die Meldung liess sich nicht senden.", 0); return; }
    offen = 7; melde("Meldung wird gesendet...", 1);
}
static void wecker_senden(void) {
    if (!frei()) { melde(bereit() ? "Eine Anfrage laeuft noch." : "Keine Verbindung zur Uhr.", 0); return; }
    if (uhr_wecker_setzen(w, wn) != 0) { melde("Die Wecker liessen sich nicht senden.", 0); return; }
    offen = 8; melde("Wecker werden gesendet...", 1);
}
static void geaendert(void) { wgeaendert = 1; dirty = 1; }
static void wecker_neu(void) {
    if (wn >= W_MAX) { melde("Mehr als 8 Wecker gibt es im Protokoll nicht.", 0); return; }
    int id = 1; for (;; id++) { int da = 0; for (int i = 0; i < wn; i++) if (w[i].id == id) da = 1; if (!da) break; }
    w[wn].id = (uint8_t)id; w[wn].stunde = 7; w[wn].minute = 0; w[wn].tage = 0; w[wn].flags = 1;
    wsel = wn++; geaendert();
}
static void wecker_weg(void) {
    if (wsel < 0 || wsel >= wn) return;
    for (int i = wsel; i + 1 < wn; i++) w[i] = w[i + 1];
    wn--; if (wsel >= wn) wsel = wn - 1;
    geaendert();
}
static void wecker_stunde(int d) { if (wsel < 0) return; w[wsel].stunde = (uint8_t)((w[wsel].stunde + 24 + d) % 24); geaendert(); }
static void wecker_minute(int d) { if (wsel < 0) return; w[wsel].minute = (uint8_t)((w[wsel].minute + 60 + d) % 60); geaendert(); }
static void wecker_tag(int t) { if (wsel < 0) return; w[wsel].tage ^= (uint8_t)(1 << t); geaendert(); }
static void wecker_ein(void) { if (wsel < 0) return; w[wsel].flags ^= 1; geaendert(); }

/* ───────── Ergebnis einer Anfrage ───────── */
static void status_pruefen(void) {
    if (!offen) return;
    if (!bereit()) { offen = 0; melde("Die Verbindung ist weg - ob die Uhr die Anfrage bekommen hat, ist unbekannt.", 0); return; }
    if (st.beschaeftigt) return;
    int art = offen; offen = 0;
    if (st.letzte_status == -1) { melde("Keine Antwort von der Uhr.", 0); return; }
    if (st.letzte_status == -2) { melde("Das Schreiben an die Uhr ist fehlgeschlagen.", 0); return; }
    if (st.letzte_status == UHR_F_WERT && art == 8 && wn > 1) { melde("Nichts uebernommen: die Uhr nimmt weniger Wecker.", 0); return; }
    if (st.letzte_status > 0) { char t[64]; tc(t, T("Die Uhr meldet Fehler "), sizeof t); tz(t, (uint32_t)st.letzte_status, 1, sizeof t); melde(t, 0); return; }
    if (art == 3) {
        if (!st.wecker_gueltig) { melde("Die Antwort der Uhr enthielt keine lesbare Weckerliste.", 0); return; }
        wn = st.wecker_n > W_MAX ? W_MAX : st.wecker_n; for (int i = 0; i < wn; i++) w[i] = st.wecker[i];
        wsel = wn ? 0 : -1; wgeaendert = 0; wgelesen = 1; melde("Wecker gelesen.", 1); return;
    }
    if (art == 8) wgeaendert = 0;
    if (art == 7) text[0] = 0;
    melde(art == 1 ? "Die Uhr hat die Zeit angenommen." : art == 2 ? "Zeit gelesen." : art == 4 ? "Stoppuhr gelesen." : art == 7 ? "Die Uhr hat die Meldung angenommen." : "Die Uhr hat die Wecker angenommen.", 1);
}

/* ───────── Zeichnen ───────── */
static void zeit_text(const uint8_t* t, char* o, int max) {      /* Jahr ab 2000, Monat, Tag, h, min, s */
    o[0] = 0; tz(o, 2000u + t[0], 4, max); ta(o, "-", max); tz(o, t[1], 2, max); ta(o, "-", max); tz(o, t[2], 2, max); ta(o, "  ", max);
    tz(o, t[3], 2, max); ta(o, ":", max); tz(o, t[4], 2, max); ta(o, ":", max); tz(o, t[5], 2, max);
}

static const char* TAG[7] = { "Mo", "Di", "Mi", "Do", "Fr", "Sa", "So" };
#define Y_STATUS(y0) (y0)
#define Y_ZEIT(y0)   ((y0) + 20)
#define Y_MELD(y0)   ((y0) + 42)
#define Y_WKOPF(y0)  ((y0) + 86)
#define Y_LISTE(y0)  ((y0) + 104)
#define Y_WKNOPF(y0) ((y0) + 104 + W_MAX * 16 + 8)
#define Y_TAGE(y0)   (Y_WKNOPF(y0) + WG_KNOPF_H + 4)
#define Y_STOPP(y0)  (Y_TAGE(y0) + WG_KNOPF_H + 8)
#define Y_TON(y0)    (Y_STOPP(y0) + 22)
#define Y_TKNOPF(y0) (Y_TON(y0) + 20)
#define Y_MSG(y0)    (Y_TKNOPF(y0) + WG_KNOPF_H + 8)
#define FELD_B 294

struct kn { const char* t; int x, b; int taste, mod; };
static const struct kn WK[] = {
    { "Neu", 8, 40, 'n', MOD_STRG }, { "Entfernen", 52, 80, KEY_ENTF, 0 }, { "Ein/Aus", 136, 64, 'e', MOD_STRG },
    { "Std -", 204, 48, KEY_LINKS, 0 }, { "Std +", 254, 48, KEY_RECHTS, 0 }, { "Min -", 306, 48, KEY_LINKS, MOD_STRG }, { "Min +", 356, 48, KEY_RECHTS, MOD_STRG },
    { "Senden", 424, 68, 'u', MOD_STRG },
};
#define WK_N ((int)(sizeof WK / sizeof WK[0]))

static void neu_zeichnen(void) {
    int y0 = LH + 6;
    gfx_fill_rect(win, 0, 0, KB, 640, COLOR_GREY);
    wg_fenster_setzen(win);
    leiste_zeichnen(win, K, LK_N(K), KB);

    char z[128];
    tc(z, T("Uhr: "), sizeof z);
    if (st.zustand == ZUSTAND_AUS) ta(z, T(st.gekoppelt ? "nicht verbunden" : "keine gekoppelt (Koppeln: Systemsteuerung > Bluetooth)"), sizeof z);
    else if (st.zustand == ZUSTAND_FEHLER) ta(z, st.fehler, sizeof z);
    else { ta(z, st.name, sizeof z); ta(z, T(st.zustand == ZUSTAND_BEREIT ? " - verbunden" : st.zustand == 1 ? " - Verbindung wird aufgebaut..." : st.zustand == 2 ? " - Kopplung/Verschluesselung..." : " - Dienste werden gelesen..."), sizeof z); }
    gfx_draw_text(win, 8, Y_STATUS(y0) + 2, z, COLOR_BLACK);

    tc(z, T("Zeit der Uhr: "), sizeof z);
    if (st.zeit_gueltig) { char t[64]; zeit_text(st.zeit, t, sizeof t); ta(z, t, sizeof z); }
    else ta(z, T("noch nicht gelesen"), sizeof z);
    gfx_draw_text(win, 8, Y_ZEIT(y0) + 2, z, COLOR_BLACK);

    gfx_draw_text(win, 8, Y_MELD(y0) + 6, "Meldung:", COLOR_BLACK);
    gfx_fill_rect(win, 80, Y_MELD(y0), FELD_B, 22, COLOR_WHITE);
    gfx_draw_bevel(win, 80, Y_MELD(y0), FELD_B, 22, 0);
    {   int sicht = (FELD_B - 16) / 8, l = tl(text), a = l > sicht ? l - sicht : 0;
        tc(z, text + a, sizeof z); ta(z, "_", sizeof z); gfx_draw_text(win, 85, Y_MELD(y0) + 4, z, COLOR_BLACK); }
    wg_knopf(80 + FELD_B + 4, Y_MELD(y0), 64, WG_KNOPF_H, "Wichtig", an_wichtig(), 1);
    wg_knopf(80 + FELD_B + 70, Y_MELD(y0), 52, WG_KNOPF_H, "Senden", 0, frei() && text[0]);

    if (text[0]) {      /* die Uhr zeigt nur ASCII; so viele Zeichen werden daraus */
        int l = uhr_ascii(text, 0, 0);
        tc(z, T("Zeichen fuer die Uhr: "), sizeof z); tz(z, (uint32_t)l, 1, sizeof z); ta(z, " / 64", sizeof z);
        gfx_draw_text(win, 80, Y_MELD(y0) + 25, z, l > UHR_MELDUNG_MAX ? rgb(160, 0, 0) : COLOR_DARK_GREY);
    }
    tc(z, T("Wecker"), sizeof z);
    if (wgeaendert) ta(z, T(" (geaendert, noch nicht an die Uhr gesendet)"), sizeof z);
    else if (!wgelesen) ta(z, T(" (noch nicht von der Uhr gelesen)"), sizeof z);
    gfx_draw_text(win, 8, Y_WKOPF(y0) + 2, z, COLOR_BLACK);
    gfx_fill_rect(win, 8, Y_LISTE(y0), KB - 16, W_MAX * 16 + 2, COLOR_WHITE);
    gfx_draw_bevel(win, 8, Y_LISTE(y0), KB - 16, W_MAX * 16 + 2, 0);
    for (int i = 0; i < wn; i++) {
        int y = Y_LISTE(y0) + 1 + i * 16;
        if (i == wsel) gfx_fill_rect(win, 10, y, KB - 20, 16, COLOR_NAVY);
        z[0] = 0; tz(z, w[i].stunde, 2, sizeof z); ta(z, ":", sizeof z); tz(z, w[i].minute, 2, sizeof z); ta(z, T((w[i].flags & 1) ? "   ein   " : "   aus   "), sizeof z);
        if (!w[i].tage) ta(z, T("einmalig"), sizeof z); else for (int t = 0; t < 7; t++) if (w[i].tage & (1 << t)) { ta(z, T(TAG[t]), sizeof z); ta(z, " ", sizeof z); }
        gfx_draw_text(win, 14, y, z, i == wsel ? COLOR_WHITE : COLOR_BLACK);
    }
    for (int i = 0; i < WK_N; i++) {
        int akt = WK[i].taste == 'n' ? wn < W_MAX : WK[i].taste == 'u' ? frei() : wsel >= 0;
        wg_knopf(WK[i].x, Y_WKNOPF(y0), (uint32_t)WK[i].b, WG_KNOPF_H, WK[i].t, 0, akt);
    }
    for (int t = 0; t < 7; t++) wg_knopf(8 + t * 36, Y_TAGE(y0), 32, WG_KNOPF_H, TAG[t], wsel >= 0 && (w[wsel].tage & (1 << t)), wsel >= 0);

    tc(z, T("Stoppuhr: "), sizeof z);
    if (!st.stopp_gueltig) ta(z, T("noch nicht gelesen"), sizeof z);
    else {
        ta(z, T(st.stopp_zustand == 1 ? "laeuft, " : st.stopp_zustand == 2 ? "pausiert, " : "aus, "), sizeof z);
        uint32_t ms = st.stopp_ms; tz(z, ms / 60000, 2, sizeof z); ta(z, ":", sizeof z); tz(z, ms / 1000 % 60, 2, sizeof z); ta(z, ".", sizeof z); tz(z, ms / 100 % 10, 1, sizeof z);
        ta(z, T(" (Stand der letzten Abfrage)"), sizeof z);
    }
    gfx_draw_text(win, 8, Y_STOPP(y0) + 2, z, COLOR_BLACK);

    tc(z, T("Anrufton: "), sizeof z);
    if (!an.gemerkt) ta(z, T("kein Geraet ausgewaehlt"), sizeof z);
    else {
        ta(z, an.name[0] ? an.name : T("Geraet"), sizeof z);
        ta(z, T(an.zustand == 2 ? (an.sprachkanal == 2 ? " - Gespraech laeuft ueber das Geraet" : " - verbunden") : an.zustand == 1 ? " - Verbindung wird aufgebaut..." : " - nicht verbunden"), sizeof z);
    }
    gfx_draw_text(win, 8, Y_TON(y0) + 2, z, COLOR_BLACK);
    wg_knopf(8, Y_TKNOPF(y0), 130, WG_KNOPF_H, "Ton verbinden", 0, t_verbinden());
    wg_knopf(142, Y_TKNOPF(y0), 130, WG_KNOPF_H, "Ton trennen", 0, t_trennen());
    wg_knopf(276, Y_TKNOPF(y0), 150, WG_KNOPF_H, "Geraet waehlen...", 0, 1);
    if (an.fehler[0]) { tc(meldung, T(an.fehler), sizeof meldung); meldung_ok = 0; }

    gfx_draw_bevel(win, 0, Y_MSG(y0), KB, 22, 0);
    if (meldung[0]) gfx_draw_text(win, 8, Y_MSG(y0) + 4, meldung, meldung_ok ? rgb(0, 110, 0) : rgb(160, 0, 0));
    if (details) {
        int y = Y_MSG(y0) + 28;
        for (int i = 0; i < 6; i++) { char d[96]; d[0] = 0; if (uhr_details(i, d, sizeof d) != 1) break; gfx_draw_text(win, 8, y, d, COLOR_DARK_GREY); y += 16; }
        tc(z, T("Ton (Byte) vom Modem: "), sizeof z); tz(z, an.vom_modem, 1, sizeof z); ta(z, T("  zum Modem: "), sizeof z); tz(z, an.zum_modem, 1, sizeof z);
        gfx_draw_text(win, 8, y, z, COLOR_DARK_GREY);
    }
    gfx_flush();
}

/* ───────── Eingabe ───────── */
static void text_weg(void) { int n = tl(text); if (!n) return; n--; while (n > 0 && ((uint8_t)text[n] & 0xC0) == 0x80) n--; text[n] = 0; }
static void text_an(int c) {                     /* Latin-1 / Euro-Zeichen als UTF-8 anhaengen */
    uint32_t cp = c == 0x80 ? 0x20AC : (uint32_t)c; int n = tl(text);
    if (cp < 0x80) { if (n + 1 < (int)sizeof text) { text[n] = (char)cp; text[n + 1] = 0; } }
    else if (cp < 0x800) { if (n + 2 < (int)sizeof text) { text[n] = (char)(0xC0 | (cp >> 6)); text[n + 1] = (char)(0x80 | (cp & 63)); text[n + 2] = 0; } }
    else if (n + 3 < (int)sizeof text) { text[n] = (char)(0xE0 | (cp >> 12)); text[n + 1] = (char)(0x80 | ((cp >> 6) & 63)); text[n + 2] = (char)(0x80 | (cp & 63)); text[n + 3] = 0; }
}

static void taste(int c, int mod) {
    dirty = 1;
    if (c == KEY_LINKS)  { if (mod & MOD_STRG) wecker_minute(-1); else wecker_stunde(-1); return; }
    if (c == KEY_RECHTS) { if (mod & MOD_STRG) wecker_minute(1); else wecker_stunde(1); return; }
    if (c == KEY_HOCH)   { if (wsel > 0) wsel--; return; }
    if (c == KEY_RUNTER) { if (wsel + 1 < wn) wsel++; return; }
    if (c == KEY_ENTF)   { wecker_weg(); return; }
    if (mod & MOD_STRG) {
        if (c >= '1' && c <= '7') { wecker_tag(c - '1'); return; }
        switch (c) {
        case 'b': if (a_verbinden()) { if (uhr_aktion(5) != 0) melde("Die Verbindung liess sich nicht starten.", 0); else melde("", 1); } return;
        case 't': if (a_trennen()) { uhr_aktion(6); offen = 0; melde("Getrennt.", 1); } return;
        case 'l': anfrage(2); return;
        case 's': anfrage(1); return;
        case 'r': anfrage(3); return;
        case 'p': anfrage(4); return;
        case 'm': meldung_senden(); return;
        case 'h': wichtig = !wichtig; return;
        case 'u': wecker_senden(); return;
        case 'n': wecker_neu(); return;
        case 'e': wecker_ein(); return;
        case 'd': details = !details; return;
        case 'a': if (t_verbinden() && uhr_aktion(7) != 0) melde("Die Verbindung liess sich nicht starten.", 0); return;
        case 'x': if (t_trennen()) uhr_aktion(8); return;
        case 'g': uhr_aktion(9); return;
        }
        return;
    }
    if (c == '\n' || c == '\r') { meldung_senden(); return; }
    if (c == '\b') { text_weg(); return; }
    if (c >= 32 && c != 127 && c <= 255) text_an(c);
}

static void klick(int mx, int my) {
    int y0 = LH + 6;
    dirty = 1;
    if (my < LH) { int c, m; if (leiste_klick(K, LK_N(K), KB, mx, my, &c, &m)) taste(c, m); return; }
    if (wg_knopf_getroffen(80 + FELD_B + 4, Y_MELD(y0), 64, WG_KNOPF_H, mx, my)) { taste('h', MOD_STRG); return; }
    if (wg_knopf_getroffen(80 + FELD_B + 70, Y_MELD(y0), 52, WG_KNOPF_H, mx, my)) { taste('m', MOD_STRG); return; }
    for (int i = 0; i < WK_N; i++) if (wg_knopf_getroffen(WK[i].x, Y_WKNOPF(y0), (uint32_t)WK[i].b, WG_KNOPF_H, mx, my)) { taste(WK[i].taste, WK[i].mod); return; }
    for (int t = 0; t < 7; t++) if (wg_knopf_getroffen(8 + t * 36, Y_TAGE(y0), 32, WG_KNOPF_H, mx, my)) { taste('1' + t, MOD_STRG); return; }
    if (wg_knopf_getroffen(8, Y_TKNOPF(y0), 130, WG_KNOPF_H, mx, my)) { taste('a', MOD_STRG); return; }
    if (wg_knopf_getroffen(142, Y_TKNOPF(y0), 130, WG_KNOPF_H, mx, my)) { taste('x', MOD_STRG); return; }
    if (wg_knopf_getroffen(276, Y_TKNOPF(y0), 150, WG_KNOPF_H, mx, my)) { taste('g', MOD_STRG); return; }
    if (mx >= 8 && mx < KB - 8 && my >= Y_LISTE(y0) + 1 && my < Y_LISTE(y0) + 1 + wn * 16) wsel = (my - Y_LISTE(y0) - 1) / 16;
}

void _start(void) {
    LH = leiste_hoehe(K, LK_N(K), KB);
    win = win_create("Uhr", 120, 10, KB + 6, Y_MSG(LH + 6) + 22 + 30 + 7 * 16);
    if (win < 0) sys_exit();
    t0(&st, sizeof st); st.groesse = (int32_t)sizeof st;
    t0(&an, sizeof an);
    uint64_t letzte = 0; uint32_t zaehler_alt = 0; int alt_zustand = -1;
    struct event e;
    for (;;) {
        int ende = 0;
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) ende = 1;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
        }
        if (ende) break;
        uint64_t jetzt = sys_get_ticks();
        if (jetzt - letzte >= 20) {                    /* alle 200 ms: Stand abfragen */
            letzte = jetzt;
            struct anrufton_status a; t0(&a, sizeof a);
            if (anrufton_status(&a) == 0) {
                if (a.zustand != an.zustand || a.sprachkanal != an.sprachkanal || a.gemerkt != an.gemerkt) dirty = 1;
                if (an.fehler[0] && !a.fehler[0]) { meldung[0] = 0; dirty = 1; }
                if (a.fehler[0] != an.fehler[0]) dirty = 1;
                an = a;
            }
            struct uhr_status n; t0(&n, sizeof n);
            if (uhr_status(&n) == 0) {
                if (n.zustand != alt_zustand || n.antwort_zaehler != zaehler_alt || n.gekoppelt != st.gekoppelt || n.beschaeftigt != st.beschaeftigt) dirty = 1;
                st = n; alt_zustand = n.zustand; zaehler_alt = n.antwort_zaehler;
                status_pruefen();
                if (details) dirty = 1;
            }
        }
        if (dirty) { dirty = 0; neu_zeichnen(); }
        sys_sleep(20);
    }
    win_destroy(win);
    sys_exit();
}
