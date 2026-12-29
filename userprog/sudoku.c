/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * sudoku.c — Win95OS Sudoku (Userspace)
 *
 * Immer eindeutig loesbare Raetsel (Erzeuger + Loeser in userlib/sudokukern.h, am PC getestet),
 * drei Stufen (leicht 40, mittel 32, schwer ~26 Vorgaben). Eingabe, Notizen (Kandidaten),
 * Rueckgaengig/Wiederholen, Fehler anzeigen, Tipp, automatische Notizen, Zeit.
 *
 * Tasten (jeweils auch als Knopf):
 *   1-9 Ziffer setzen (nochmal = loeschen) bzw. Notiz umschalten   Entf/0/Rueckschritt Feld leeren
 *   Pfeile Feld waehlen   Maus: Feld anklicken
 *   t Notizmodus   f Fehler zeigen   h Tipp   a Notizen automatisch   z Rueckgaengig (auch Strg+Z)   y Wiederholen (auch Strg+Y)
 *   e leicht   m mittel   s schwer   n neues Spiel in gleicher Stufe
 * Spielstand: p / Strg+S speichern, o / Strg+O laden (Endung .SDK, Doppelklick im Explorer; gespeichert werden Raetsel,
 * Loesung, Eingaben, Notizen, Stufe, Tipps und die bisherige Zeit - der Rueckgaengig-Verlauf nicht).
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"
#include "font.h"
#include "sudokukern.h"
#include "spielton.h"

#define CELL 48
#define BW (9 * CELL)
#define BX 24
#define BY 8
#define KLIENT_B 480
#define AREA_H (BY + BW + 8)
#define STAT_H 24
#define KLIENT_H (LH + AREA_H + STAT_H)

static int win, LH;
static uint32_t* vp;
static int8_t val[81], sol[81]; static uint8_t fix[81]; static uint16_t notes[81];
static int sel = 40, notiz, fehler_an, stufe = SK_MITTEL, hints, solved, dirty = 1, vorgaben;
static uint64_t t0, tend;
static uint32_t partie;
static char meldung[100];
static char pfad[260];
static int geaendert, warn;

typedef struct { int16_t c; int8_t ov, nv; uint16_t on, nn; uint16_t grp; } u_t;
#define UMAX 2048
static u_t ust[UMAX]; static int un, uend; static uint16_t grp_nr;

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void sapp(char* d, const char* s, int max) { int n = slen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void utoa_(char* b, uint64_t v) { char t[24]; int l = 0, p = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) b[p++] = t[--l]; b[p] = 0; }
static void melde(const char* t) { scopy(meldung, t, 100); dirty = 1; }

/* ───────────── Spielzustand ───────────── */
static void neues_spiel(int st) {
    stufe = st;
    sk_seed((uint32_t)sys_get_ticks() * 2654435761u + (++partie) * 40503u);
    int8_t p[81];
    vorgaben = sk_erzeugen(st, p, sol);
    for (int i = 0; i < 81; i++) { val[i] = p[i]; fix[i] = p[i] != 0; notes[i] = 0; }
    un = uend = 0; hints = 0; solved = 0; sel = 40; notiz = 0; geaendert = 0; warn = 0; pfad[0] = 0;
    t0 = sys_get_ticks(); tend = 0; meldung[0] = 0; dirty = 1;
}
static uint64_t sekunden(void) { return ((solved ? tend : sys_get_ticks()) - t0) / 100; }

static void setze(int c, int nv, uint16_t nn, uint16_t grp) {
    if (val[c] == nv && notes[c] == nn) return;
    if (un >= UMAX) { for (int i = 0; i < UMAX / 2; i++) ust[i] = ust[i + UMAX / 2]; un -= UMAX / 2; }
    geaendert = 1;
    u_t* u = &ust[un++];
    u->c = (int16_t)c; u->ov = val[c]; u->nv = (int8_t)nv; u->on = notes[c]; u->nn = nn; u->grp = grp;
    uend = un;
    val[c] = (int8_t)nv; notes[c] = nn;
}
static void pruefe_fertig(void) {
    for (int i = 0; i < 81; i++) if (val[i] != sol[i]) return;
    if (!solved) st_spielen(ST_GEWONNEN);
    solved = 1; tend = sys_get_ticks(); dirty = 1;
}
static void rueckgaengig(void) {
    if (un == 0) { melde("Nichts zum Rueckgaengigmachen."); return; }
    uint16_t g = ust[un - 1].grp;
    while (un > 0 && ust[un - 1].grp == g) { u_t* u = &ust[--un]; val[u->c] = u->ov; notes[u->c] = u->on; sel = u->c; }
    solved = 0; dirty = 1;
}
static void wiederholen(void) {
    if (un >= uend) { melde("Nichts zum Wiederholen."); return; }
    uint16_t g = ust[un].grp;
    while (un < uend && ust[un].grp == g) { u_t* u = &ust[un++]; val[u->c] = u->nv; notes[u->c] = u->nn; sel = u->c; }
    pruefe_fertig(); dirty = 1;
}
static void ziffer(int d) {
    if (solved) return;
    if (fix[sel]) { melde("Vorgegebenes Feld - nicht aenderbar."); st_spielen(ST_FEHLER); return; }
    ++grp_nr;
    if (notiz) {
        if (val[sel]) { melde("Feld ist belegt - erst leeren, dann Notizen."); return; }
        setze(sel, 0, (uint16_t)(notes[sel] ^ (1u << d)), grp_nr);
    } else {
        setze(sel, val[sel] == d ? 0 : d, 0, grp_nr);
        st_spielen(fehler_an && val[sel] && val[sel] != sol[sel] ? ST_FEHLER : ST_KLICK);   /* Fehleranzeige an: falsche Ziffer hoerbar */
        pruefe_fertig();
    }
    dirty = 1;
}
static void leeren(void) {
    if (solved) return;
    if (fix[sel]) { melde("Vorgegebenes Feld - nicht aenderbar."); return; }
    ++grp_nr; setze(sel, 0, 0, grp_nr); dirty = 1;
}
static void tipp(void) {
    if (solved) return;
    int c = -1;
    if (!fix[sel] && val[sel] != sol[sel]) c = sel;
    else {
        int n = 0, cand[81];
        for (int i = 0; i < 81; i++) if (!fix[i] && val[i] != sol[i]) cand[n++] = i;
        if (!n) return;
        c = cand[sk_rnd() % (uint32_t)n];
    }
    ++grp_nr; setze(c, sol[c], 0, grp_nr); sel = c; hints++;
    melde("Tipp: Feld aufgedeckt."); pruefe_fertig();
}
static uint16_t kandidaten(int c) {
    uint16_t used = 0;
    for (int i = 0; i < 81; i++) if (val[i] && (i / 9 == c / 9 || i % 9 == c % 9 || sk_box(i) == sk_box(c))) used |= (uint16_t)(1u << val[i]);
    return (uint16_t)(~used & 0x3FE);
}
static void auto_notizen(void) {
    if (solved) return;
    ++grp_nr;
    for (int i = 0; i < 81; i++) if (!val[i] && !fix[i]) setze(i, 0, kandidaten(i), grp_nr);
    dirty = 1;
}


/* ───────────── Spielstand (.SDK) ───────────── */
#define SDK_LEN (8 + 4 + 4 + 81 * 3 + 162)
static char gross_(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int endet(const char* s, const char* e) { int a = slen(s), b = slen(e); if (a < b) return 0; for (int i = 0; i < b; i++) if (gross_(s[a - b + i]) != gross_(e[i])) return 0; return 1; }
static const char* dateiname_von(const char* p) { int q = slen(p); while (q > 0 && p[q - 1] != '\\') q--; return p + q; }
static int speichern_pfad(const char* p) {
    uint8_t b[SDK_LEN]; int o = 0;
    const char m[8] = { 'W', '9', '5', 'S', 'D', 'K', '1', 0 };
    for (int i = 0; i < 8; i++) b[o++] = (uint8_t)m[i];
    uint64_t t = sekunden();
    b[o++] = (uint8_t)stufe; b[o++] = (uint8_t)(hints > 255 ? 255 : hints); b[o++] = (uint8_t)vorgaben; b[o++] = 0;
    for (int i = 0; i < 4; i++) b[o++] = (uint8_t)(t >> (8 * i));
    for (int i = 0; i < 81; i++) b[o++] = (uint8_t)val[i];
    for (int i = 0; i < 81; i++) b[o++] = (uint8_t)sol[i];
    for (int i = 0; i < 81; i++) b[o++] = fix[i];
    for (int i = 0; i < 81; i++) { b[o++] = (uint8_t)notes[i]; b[o++] = (uint8_t)(notes[i] >> 8); }
    file_delete(p);
    if (file_create(p) != 0) return -1;
    int fd = file_open(p); if (fd < 0) return -1;
    int r = file_write(fd, b, SDK_LEN); file_close(fd);
    return r == SDK_LEN ? 0 : -1;
}
static const char* laden_pfad(const char* p) {
    uint8_t b[SDK_LEN + 16];
    int fd = file_open(p); if (fd < 0) return "Datei konnte nicht geoeffnet werden.";
    int n = file_read(fd, b, SDK_LEN + 16); file_close(fd);
    const char m[8] = { 'W', '9', '5', 'S', 'D', 'K', '1', 0 };
    if (n < SDK_LEN) return "Keine gueltige Sudoku-Datei.";
    for (int i = 0; i < 8; i++) if (b[i] != (uint8_t)m[i]) return "Keine gueltige Sudoku-Datei.";
    int o = 8; int st = b[o++], hi = b[o++], vg = b[o++]; o++;
    uint32_t t = b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | ((uint32_t)b[o + 3] << 24); o += 4;
    if (st > 2) return "Keine gueltige Sudoku-Datei.";
    int8_t v[81], so[81]; uint8_t fx[81]; uint16_t nt[81];
    for (int i = 0; i < 81; i++) v[i] = (int8_t)b[o++];
    for (int i = 0; i < 81; i++) so[i] = (int8_t)b[o++];
    for (int i = 0; i < 81; i++) fx[i] = b[o++];
    for (int i = 0; i < 81; i++) { nt[i] = (uint16_t)(b[o] | (b[o + 1] << 8)); o += 2; }
    for (int i = 0; i < 81; i++) {                        /* pruefen: nichts uebernehmen, was nicht stimmt */
        if (v[i] < 0 || v[i] > 9 || so[i] < 1 || so[i] > 9 || fx[i] > 1 || (nt[i] & ~0x3FEu)) return "Sudoku-Datei ist beschaedigt.";
        if (fx[i] && v[i] != so[i]) return "Sudoku-Datei ist beschaedigt.";
    }
    for (int a = 0; a < 9; a++) {
        int zr = 0, sc = 0, bx = 0;
        for (int c = 0; c < 9; c++) { zr |= 1 << so[a * 9 + c]; sc |= 1 << so[c * 9 + a]; bx |= 1 << so[((a / 3) * 3 + c / 3) * 9 + (a % 3) * 3 + c % 3]; }
        if (zr != 0x3FE || sc != 0x3FE || bx != 0x3FE) return "Sudoku-Datei ist beschaedigt.";
    }
    for (int i = 0; i < 81; i++) { val[i] = v[i]; sol[i] = so[i]; fix[i] = fx[i]; notes[i] = nt[i]; }
    stufe = st; hints = hi; vorgaben = vg; un = uend = 0; sel = 40; notiz = 0; geaendert = 0; warn = 0;
    solved = 0; t0 = sys_get_ticks() - (uint64_t)t * 100;
    pruefe_fertig();
    if (solved) tend = t0 + (uint64_t)t * 100;
    scopy(pfad, p, 260); dirty = 1;
    return 0;
}
static int verwerfen_ok(void) {
    if (!geaendert || solved || warn) return 1;
    warn = 1; melde("Ungespeicherte Aenderungen! Dasselbe nochmal = verwerfen.");
    return 0;
}
static void speichern_unter(void) {
    char p[260]; scopy(p, pfad[0] ? pfad : eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "Spielstand speichern (.SDK)", "SDK", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) {
        if (speichern_pfad(p) == 0) { scopy(pfad, p, 260); geaendert = 0; warn = 0; melde("Gespeichert."); }
        else melde("Speichern fehlgeschlagen!");
    }
    dirty = 1;
}
static void speichern(void) {
    if (!pfad[0]) { speichern_unter(); return; }
    if (speichern_pfad(pfad) == 0) { geaendert = 0; warn = 0; melde("Gespeichert."); } else melde("Speichern fehlgeschlagen!");
}
static void laden_dialog(void) {
    if (!verwerfen_ok()) return;
    char p[260]; scopy(p, pfad[0] ? pfad : eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 0, "Spielstand laden (.SDK)", "SDK", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) { const char* f = laden_pfad(p); melde(f ? f : "Geladen."); }
    dirty = 1;
}

/* ───────────── Zeichnen ───────────── */
static void vrect(int x, int y, int w, int h, uint32_t c) {
    for (int j = 0; j < h; j++) { int yy = y + j; if (yy < 0 || yy >= AREA_H) continue; for (int i = 0; i < w; i++) { int xx = x + i; if (xx >= 0 && xx < KLIENT_B) vp[yy * KLIENT_B + xx] = c; } }
}
static void vglyph(int x, int y, char ch, int sk, uint32_t col, int fett) {       /* sk = Skalierung 1 oder 2 */
    const uint8_t* g = font_get_glyph(ch); if (!g) return;
    for (int r = 0; r < 16; r++) for (int c = 0; c < 8; c++) if (g[r] & (0x80 >> c)) {
        vrect(x + c * sk, y + r * sk, sk, sk, col);
        if (fett) vrect(x + c * sk + 1, y + r * sk, sk, sk, col);
    }
}
static void brett_zeichnen(void) {
    vrect(0, 0, KLIENT_B, AREA_H, COLOR_GREY);
    int sv = val[sel];
    for (int i = 0; i < 81; i++) {
        int r = i / 9, c = i % 9, x = BX + c * CELL, y = BY + r * CELL;
        uint32_t bg = COLOR_WHITE;
        if (i != sel && (r == sel / 9 || c == sel % 9 || sk_box(i) == sk_box(sel))) bg = rgb(226, 232, 248);
        if (sv && val[i] == sv && i != sel) bg = rgb(190, 215, 250);
        if (i == sel) bg = rgb(255, 240, 150);
        vrect(x, y, CELL, CELL, bg);
        if (val[i]) {
            uint32_t col = fix[i] ? COLOR_BLACK : rgb(0, 0, 200);
            if (fehler_an && !fix[i] && val[i] != sol[i]) col = rgb(210, 0, 0);
            vglyph(x + 16, y + 8, (char)('0' + val[i]), 2, col, fix[i]);
        } else if (notes[i]) {
            for (int d = 1; d <= 9; d++) if (notes[i] & (1u << d))
                vglyph(x + ((d - 1) % 3) * 16 + 4, y + ((d - 1) / 3) * 16, (char)('0' + d), 1, rgb(90, 90, 90), 0);
        }
    }
    for (int k = 0; k <= 9; k++) {
        int th = (k % 3 == 0) ? 3 : 1; uint32_t col = (k % 3 == 0) ? COLOR_BLACK : rgb(130, 130, 130);
        vrect(BX + k * CELL - th / 2, BY - th / 2, th, BW + th, col);
        vrect(BX - th / 2, BY + k * CELL - th / 2, BW + th, th, col);
    }
}

/* ───────────── Knopfleiste ───────────── */
static int a_ok(void) { return 1; }
static int a_undo(void) { return un > 0; }
static int a_redo(void) { return un < uend; }
static int an_notiz(void) { return notiz; }
static int an_fehler(void) { return fehler_an; }
static int an_l(void) { return stufe == SK_LEICHT; }
static int an_m(void) { return stufe == SK_MITTEL; }
static int an_s(void) { return stufe == SK_SCHWER; }
static const lk_t K[] = {
    { "Laden", 'o', 0, 0, a_ok }, { "Speichern", 'p', 0, 0, a_ok },
    LK_TRENNER,
    { "Leicht", 'e', 0, an_l, a_ok }, { "Mittel", 'm', 0, an_m, a_ok }, { "Schwer", 's', 0, an_s, a_ok }, { "Neu", 'n', 0, 0, a_ok },
    LK_TRENNER,
    { "Notiz", 't', 0, an_notiz, a_ok }, { "Fehler", 'f', 0, an_fehler, a_ok }, { "Tipp", 'h', 0, 0, a_ok }, { "Auto-Notiz", 'a', 0, 0, a_ok },
    LK_TRENNER,
    { "Rueck", 'z', 0, 0, a_undo }, { "Wiederh", 'y', 0, 0, a_redo },
    LK_TRENNER, ST_LEISTE,
    LK_TRENNER,
    { "1", '1', 0, 0, a_ok }, { "2", '2', 0, 0, a_ok }, { "3", '3', 0, 0, a_ok }, { "4", '4', 0, 0, a_ok }, { "5", '5', 0, 0, a_ok },
    { "6", '6', 0, 0, a_ok }, { "7", '7', 0, 0, a_ok }, { "8", '8', 0, 0, a_ok }, { "9", '9', 0, 0, a_ok }, { "Leeren", KEY_ENTF, 0, 0, a_ok },
};

static void status_zeichnen(void) {
    int y = LH + AREA_H;
    gfx_fill_rect(win, 0, y, KLIENT_B, STAT_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, y, KLIENT_B, STAT_H, 0);
    char s[160], n[24]; s[0] = 0;
    if (meldung[0] && !solved) { gfx_draw_text(win, 8, y + 4, meldung, rgb(160, 0, 0)); return; }
    sapp(s, stufe == SK_LEICHT ? "Leicht" : stufe == SK_MITTEL ? "Mittel" : "Schwer", 160);
    sapp(s, "  |  ", 160);
    uint64_t t = sekunden(); utoa_(n, t / 60); if (slen(n) < 2) { n[2] = 0; n[1] = n[0]; n[0] = '0'; } sapp(s, n, 160);
    sapp(s, ":", 160); utoa_(n, t % 60); if (slen(n) < 2) { n[2] = 0; n[1] = n[0]; n[0] = '0'; } sapp(s, n, 160);
    sapp(s, "  |  Tipps ", 160); utoa_(n, (uint64_t)hints); sapp(s, n, 160);
    if (pfad[0]) { sapp(s, "  |  ", 160); sapp(s, dateiname_von(pfad), 160); if (geaendert) sapp(s, " *", 160); }
    if (notiz) sapp(s, "  |  Notizmodus", 160);
    if (solved) sapp(s, "  |  GESCHAFFT!", 160);
    gfx_draw_text(win, 8, y + 4, s, solved ? rgb(0, 120, 0) : COLOR_BLACK);
}
static void zeichnen(void) {
    brett_zeichnen();
    zeiger_bereich(0, LH, KLIENT_B, AREA_H, ZG_HAND);
    gfx_blit(win, 0, LH, KLIENT_B, AREA_H, vp);
    leiste_zeichnen(win, K, LK_N(K), KLIENT_B);
    status_zeichnen();
    gfx_flush();
}

/* ───────────── Eingabe ───────────── */
static void taste(int c, int mod) {
    int k = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    meldung[0] = 0; dirty = 1;
    if (st_taste(c)) return;
    if ((mod & MOD_STRG) && k == 'z') { rueckgaengig(); return; }
    if ((mod & MOD_STRG) && k == 'y') { wiederholen(); return; }
    if ((mod & MOD_STRG) && k == 's') { speichern(); return; }
    if ((mod & MOD_STRG) && k == 'o') { laden_dialog(); return; }
    if (!(k == 'e' || k == 'm' || k == 's' || k == 'n' || k == 'o')) warn = 0;
    if (c >= '1' && c <= '9') { ziffer(c - '0'); return; }
    switch (c) {
        case '0': case '\b': case KEY_ENTF: leeren(); return;
        case KEY_LINKS:  if (sel % 9 > 0) sel--; return;
        case KEY_RECHTS: if (sel % 9 < 8) sel++; return;
        case KEY_HOCH:   if (sel >= 9) sel -= 9; return;
        case KEY_RUNTER: if (sel < 72) sel += 9; return;
    }
    switch (k) {
        case 'e': if (verwerfen_ok()) neues_spiel(SK_LEICHT); return;
        case 'm': if (verwerfen_ok()) neues_spiel(SK_MITTEL); return;
        case 's': if (verwerfen_ok()) neues_spiel(SK_SCHWER); return;
        case 'n': if (verwerfen_ok()) neues_spiel(stufe); return;
        case 'o': laden_dialog(); return;
        case 'p': speichern(); return;
        case 't': notiz = !notiz; return;
        case 'f': fehler_an = !fehler_an; return;
        case 'h': tipp(); return;
        case 'a': auto_notizen(); return;
        case 'z': rueckgaengig(); return;
        case 'y': wiederholen(); return;
    }
}
static void klick(int mx, int my) {
    if (my < LH) { int c, m; if (leiste_klick(K, LK_N(K), KLIENT_B, mx, my, &c, &m)) taste(c, m); return; }
    my -= LH;
    int cx = (mx - BX), cy = (my - BY);
    if (cx < 0 || cy < 0 || cx >= BW || cy >= BW) return;
    sel = (cy / CELL) * 9 + cx / CELL; meldung[0] = 0; dirty = 1;
}

void _start(void) {
    LH = leiste_hoehe(K, LK_N(K), KLIENT_B);
    win = win_create("Sudoku", 60, 8, KLIENT_B + 6, LH + AREA_H + STAT_H + 24);
    if (win < 0) sys_exit();
    vp = (uint32_t*)sys_alloc(((uint64_t)KLIENT_B * AREA_H * 4 + 4095) / 4096);
    if (!vp) sys_exit();
    neues_spiel(SK_MITTEL);
    {   char a[264];
        if (start_arg(a, 264) > 0) { const char* f = laden_pfad(a); if (f) melde(f); }
    }
    struct event e;
    for (;;) {
        evt_wait(&e);
        int ende = 0;
        do {
            if (e.type == EVT_CLOSE) { if (geaendert && !solved && !warn) { warn = 1; melde("Ungespeichert! Fenster nochmal schliessen = verwerfen."); } else ende = 1; }
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
        } while (!ende && evt_poll(&e));
        if (ende) break;
        if (dirty) { zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
