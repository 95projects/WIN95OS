/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * minic.c — MiniC-Programmierumgebung (Userspace)
 *
 * Editor + Ausgabefenster fuer die kleine C-aehnliche Sprache MiniC (Sprache und Laufzeit:
 * userlib/minickern.h; Referenz: Knopf "Hilfe"). Programme laufen als Skript im Editor-Prozess,
 * es entsteht keine .ELF-Datei. Quelltexte enden auf .MC (Doppelklick im Explorer).
 *
 * Tasten (jeweils auch als Knopf):
 *   Strg+K als Programm (.ELF) kompilieren   Strg+T als Treiber (.W95D, C:\TREIBER) kompilieren
 *   Strg+P als installierbares Programm (.PKG) kompilieren
 *   Strg+R Start   Esc Stopp   Strg+N neu   Strg+O oeffnen   Strg+S speichern   Strg+Umschalt+S speichern unter
 *   Strg+Z zurueck   Strg+Y wiederholen   Strg+C/X/V kopieren/ausschneiden/einfuegen   Strg+A alles markieren
 *   Strg+F suchen   Strg+G weitersuchen   Strg+L gehe zu Zeile   Strg+B naechstes Beispiel   Strg+H Hilfe   Strg+E Ausgabe leeren
 *   Pfeile, Pos1, Ende, Entf, Rueckschritt, Tab / Umschalt+Tab (Einruecken), Umschalt+Pfeile markieren,
 *   Strg+Pos1/Ende Textanfang/-ende, Strg+Hoch/Runter seitenweise. Maus: klicken, ziehen, Mausrad.
 * Grafikprogramme (window(...)) bekommen ein eigenes Fenster; Tasten dort kommen ueber key() an.
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"
#include "font.h"
#include "minickern.h"
#include "mcpaket.h"
#include "minicbeispiele.h"

#define EDCAP   65536
#define GW      48
#define COLS    79
#define SBW     16
#define KLIENT_B (GW + 4 + COLS * 8 + SBW)
#define ROWS    22
#define EH      (ROWS * 16)
#define OC      86
#define OROWS   9
#define OL      400
#define OHEAD   18
#define OH      (OROWS * 16 + 4)
#define STAT_H  24
#define HN      24
#define CANVAS_MAXB 1000
#define CANVAS_MAXH 700

static int win, LH, KLIENT_H;
static int d_alles = 1, d_editor = 1, d_ausgabe = 1, d_status = 1, d_leiste = 1;

/* ───────────── kleine Helfer ───────────── */
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void sapp(char* d, const char* s, int max) { int n = slen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void utoa_(char* b, uint64_t v) { char t[24]; int l = 0, p = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) b[p++] = t[--l]; b[p] = 0; }
static void sappz(char* d, int v, int max) { char t[24]; utoa_(t, (uint64_t)(v < 0 ? 0 : v)); sapp(d, t, max); }
static void bmove(char* d, const char* s, int n) {
    if (d < s) for (int i = 0; i < n; i++) d[i] = s[i];
    else if (d > s) for (int i = n - 1; i >= 0; i--) d[i] = s[i];
}

static char meldung[110]; static int meldung_ok;
static void melde(const char* t) { scopy(meldung, t, 110); meldung_ok = 0; d_status = 1; }
static void melde_ok(const char* t) { melde(t); meldung_ok = 1; }

/* ───────────── Speicher ───────────── */
static char *buf, *clip, *snapb, *dpuf;
static int* lstart;
static uint8_t* lcol;
static uint32_t* canvas_px;
static int blen, cur, anker, wunsch = -1, top, links_sp;
static int nlines, lines_ok, clip_n;
static int geaendert, warn, fehlerzeile = -1;
static char pfad[260], dokname[60] = "Unbenannt";

/* ───────────── Zeilen ───────────── */
static void lines_update(void) {
    if (lines_ok) return;
    nlines = 0; lstart[nlines++] = 0;
    for (int i = 0; i < blen; i++) if (buf[i] == '\n') lstart[nlines++] = i + 1;
    lines_ok = 1;
}
static int line_of(int pos) {
    lines_update();
    int a = 0, b = nlines - 1;
    while (a < b) { int m = (a + b + 1) / 2; if (lstart[m] <= pos) a = m; else b = m - 1; }
    return a;
}
static int line_end(int ln) { lines_update(); return ln + 1 < nlines ? lstart[ln + 1] - 1 : blen; }
static int sel_a(void) { return cur < anker ? cur : anker; }
static int sel_b(void) { return cur < anker ? anker : cur; }

/* ───────────── Verlauf (Rueckgaengig/Wiederholen) ───────────── */
static struct { int len, cur; } hs[HN];
static int h_first, hn, hp, letzte_art;
static void h_speichern(int idx) {
    int k = (h_first + idx) % HN;
    char* d = snapb + (uint64_t)k * EDCAP;
    for (int i = 0; i < blen; i++) d[i] = buf[i];
    hs[k].len = blen; hs[k].cur = cur;
}
static void h_neu(void) { h_first = 0; hn = 0; hp = 0; letzte_art = 0; h_speichern(0); hn = 1; }
static void h_nach_edit(int art) {
    if (art && art == letzte_art && hp == hn - 1) { h_speichern(hp); return; }
    if (hp < hn - 1) hn = hp + 1;
    if (hn == HN) { h_first = (h_first + 1) % HN; hn--; hp--; }
    h_speichern(hn); hn++; hp = hn - 1; letzte_art = art;
}
static void h_laden(int idx) {
    int k = (h_first + idx) % HN;
    const char* s = snapb + (uint64_t)k * EDCAP;
    blen = hs[k].len; for (int i = 0; i < blen; i++) buf[i] = s[i];
    cur = anker = hs[k].cur; lines_ok = 0; wunsch = -1;
}

/* ───────────── Titel ───────────── */
static void titel_setzen(void) {
    char t[120]; t[0] = 0;
    sapp(t, "MiniC - ", 120); sapp(t, dokname, 120); if (geaendert) sapp(t, " *", 120);
    win_set_title(win, t);
}
static void aenderung(void) { if (!geaendert) { geaendert = 1; titel_setzen(); } warn = 0; fehlerzeile = -1; d_editor = 1; d_status = 1; }

/* ───────────── Bearbeiten ───────────── */
static void ersetzen(int a, int b, const char* s, int n) {
    if (blen - (b - a) + n > EDCAP - 2) { melde("Text zu gross (hoechstens 64 KB)."); return; }
    bmove(buf + a + n, buf + b, blen - b);
    for (int i = 0; i < n; i++) buf[a + i] = s[i];
    blen += n - (b - a); lines_ok = 0; cur = anker = a + n; wunsch = -1;
    aenderung();
}
static void sichtbar(void) {
    lines_update();
    int ln = line_of(cur), sp = cur - lstart[ln];
    if (ln < top) top = ln;
    if (ln >= top + ROWS) top = ln - ROWS + 1;
    if (top > nlines - 1) top = nlines - 1;
    if (top < 0) top = 0;
    if (sp < links_sp) links_sp = sp;
    if (sp >= links_sp + COLS - 1) links_sp = sp - COLS + 2;
    if (links_sp < 0) links_sp = 0;
    d_editor = 1; d_status = 1;
}
static void einfuegen(const char* s, int n, int art) {
    int a = sel_a(), b = sel_b();
    if (a != b) art = 0;
    ersetzen(a, b, s, n);
    h_nach_edit(art);
    sichtbar();
}
static void loeschen_sel(void) { if (sel_a() != sel_b()) { ersetzen(sel_a(), sel_b(), "", 0); h_nach_edit(0); sichtbar(); } }

static int einrueckung(int ln) { int a = lstart[ln], n = 0; while (a + n < blen && buf[a + n] == ' ') n++; return n; }

static void zeichen_tippen(int c) {
    lines_update();
    char tmp[2]; tmp[0] = (char)c;
    if (c == '}' && sel_a() == sel_b()) {                 /* Zeile nur mit Leerzeichen davor: eine Stufe zurueck */
        int ln = line_of(cur), a = lstart[ln], nur = 1;
        for (int i = a; i < cur; i++) if (buf[i] != ' ') nur = 0;
        if (nur && cur - a >= 4) { ersetzen(cur - 4, cur, "", 0); }
    }
    einfuegen(tmp, 1, 1);
}
static void enter_tippen(void) {
    lines_update();
    int a = sel_a(), ln = line_of(a);
    int ein = einrueckung(ln);
    int p = a - 1; while (p >= lstart[ln] && buf[p] == ' ') p--;
    if (p >= lstart[ln] && buf[p] == '{') ein += 4;
    char tmp[200]; int n = 0; tmp[n++] = '\n';
    for (int i = 0; i < ein && n < 190; i++) tmp[n++] = ' ';
    einfuegen(tmp, n, 0);
}
static void tab_tippen(int shift) {
    lines_update();
    int a = sel_a(), b = sel_b();
    int la = line_of(a), lb = line_of(b);
    if (la != lb || shift) {                              /* mehrere Zeilen (oder Umschalt+Tab): Block ein-/ausruecken */
        if (b > a && b == lstart[lb] && lb > la) lb--;
        int neu_cur = cur, neu_anker = anker;
        for (int l = lb; l >= la; l--) {
            lines_update();
            int s = lstart[l];
            if (!shift) { char sp[4] = { ' ', ' ', ' ', ' ' }; bmove(buf + s + 4, buf + s, blen - s); for (int i = 0; i < 4; i++) buf[s + i] = sp[i]; blen += 4;
                          if (neu_cur >= s) neu_cur += 4;
                          if (neu_anker >= s) neu_anker += 4; }
            else { int k = 0; while (k < 4 && buf[s + k] == ' ') k++;
                   if (k) { bmove(buf + s, buf + s + k, blen - s - k); blen -= k;
                            if (neu_cur > s) neu_cur -= (neu_cur - s < k ? neu_cur - s : k);
                            if (neu_anker > s) neu_anker -= (neu_anker - s < k ? neu_anker - s : k); } }
            lines_ok = 0;
        }
        cur = neu_cur; anker = neu_anker; wunsch = -1; aenderung(); h_nach_edit(0); sichtbar();
        return;
    }
    int sp = cur - lstart[la], n = 4 - sp % 4;
    char tmp[4] = { ' ', ' ', ' ', ' ' };
    einfuegen(tmp, n, 1);
}

static void bewegen(int neu, int shift, int vertikal) {
    if (neu < 0) neu = 0;
    if (neu > blen) neu = blen;
    if (!vertikal) wunsch = -1;
    cur = neu; if (!shift) anker = cur;
    letzte_art = 0; sichtbar();
}
static void zeile_springen(int ln, int shift, int spalte) {
    lines_update();
    if (ln < 0) ln = 0;
    if (ln >= nlines) ln = nlines - 1;
    int len = line_end(ln) - lstart[ln];
    int sp = spalte < len ? spalte : len;
    bewegen(lstart[ln] + sp, shift, 1);
}

static void kopieren(void) {
    int a = sel_a(), b = sel_b();
    if (a == b) { melde("Nichts markiert."); return; }
    clip_n = b - a; for (int i = 0; i < clip_n; i++) clip[i] = buf[a + i];
    { static char t[65537]; if (clip_n <= 65536) { for (int i = 0; i < clip_n; i++) t[i] = clip[i]; t[clip_n] = 0; zwischenablage_text_setzen(t); } }
    melde_ok("Kopiert.");
}
static void einfuegen_clip(void) {
    { static char t[65537]; int n = zwischenablage_text_lesen(t, 65536);   /* systemweite Ablage hat Vorrang */
      if (n > 0) { einfuegen(t, n, 0); return; } }
    if (!clip_n) { melde("Die Zwischenablage ist leer."); return; }
    einfuegen(clip, clip_n, 0);
}

/* ───────────── Suchen / Gehe zu ───────────── */
static int modus;                    /* 0 normal, 1 suchen, 2 gehe zu */
static char ptext[64]; static int ptn; static char suchtext[64];
static void suche_weiter(void) {
    if (!suchtext[0]) { melde("Zuerst Strg+F: Suchtext eingeben."); return; }
    int m = slen(suchtext), start = sel_b() > cur ? sel_b() : cur;
    for (int durchgang = 0; durchgang < 2; durchgang++) {
        int von = durchgang ? 0 : start, bis = durchgang ? start + m : blen;
        if (bis > blen) bis = blen;
        for (int i = von; i + m <= bis; i++) {
            int k = 0; while (k < m && buf[i + k] == suchtext[k]) k++;
            if (k == m) { anker = i; cur = i + m; wunsch = -1; letzte_art = 0; sichtbar(); if (durchgang) melde_ok("Am Textanfang weitergesucht."); else meldung[0] = 0; return; }
        }
    }
    melde("Nicht gefunden.");
}
static void prompt_start(int m) {
    modus = m; ptext[0] = 0; ptn = 0; d_status = 1;
    if (m == 1) {
        scopy(ptext, suchtext, 64);
        if (sel_a() != sel_b() && sel_b() - sel_a() < 60) {
            int ok = 1; for (int i = sel_a(); i < sel_b(); i++) if (buf[i] == '\n') ok = 0;
            if (ok) { ptn = sel_b() - sel_a(); for (int i = 0; i < ptn; i++) ptext[i] = buf[sel_a() + i]; ptext[ptn] = 0; }
        }
        ptn = slen(ptext);
    }
}
static void prompt_ok(void) {
    if (modus == 1) { scopy(suchtext, ptext, 64); modus = 0; suche_weiter(); }
    else if (modus == 2) {
        int v = 0, ok = ptn > 0; for (int i = 0; i < ptn; i++) { if (ptext[i] < '0' || ptext[i] > '9') ok = 0; else v = v * 10 + (ptext[i] - '0'); if (v > 10000000) ok = 0; }
        modus = 0;
        if (!ok || v < 1) { melde("Bitte eine Zeilennummer eingeben."); }
        else { lines_update(); if (v > nlines) { v = nlines; melde("Letzte Zeile erreicht."); } zeile_springen(v - 1, 0, 0); }
    }
    d_status = 1;
}
static void prompt_taste(int c) {
    d_status = 1;
    if (c == 27) { modus = 0; return; }
    if (c == '\n' || c == '\r') { prompt_ok(); return; }
    if (c == '\b') { if (ptn) ptext[--ptn] = 0; return; }
    if (c >= 32 && c < 127 && ptn < 60) {
        if (modus == 2 && (c < '0' || c > '9')) return;
        ptext[ptn++] = (char)c; ptext[ptn] = 0;
    }
}

#include "mcrt.h"

/* ───────────── Programm ausfuehren ───────────── */
static void fehlerstelle_zeigen(int zeile, int spalte) {
    lines_update();
    if (zeile < 1) return;
    fehlerzeile = zeile - 1 < nlines ? zeile - 1 : nlines - 1;
    int len = line_end(fehlerzeile) - lstart[fehlerzeile];
    int sp = spalte > 0 ? spalte - 1 : 0; if (sp > len) sp = len;
    bewegen(lstart[fehlerzeile] + sp, 0, 0);
    d_editor = 1;
}

static void run_stop(const char* grund) {
    if (!laeuft) return;
    laeuft = 0; input_modus = 0; d_leiste = d_ausgabe = d_status = 1;
    out_zeile_farbe(grund, FARBE_INFO);
}
/* Quelltext uebersetzen; bei Fehler Meldung + Sprung zur Stelle. 0 = ok */
static int uebersetzen(void) {
    canvas_schliessen();
    out_leeren(); fehlerzeile = -1; meldung[0] = 0; modus = 0;
    lines_update();
    buf[blen] = 0;
    if (mc_compile(buf, blen) != 0) {
        char m[160]; m[0] = 0;
        sapp(m, "Fehler in Zeile ", 160); sappz(m, mc.err_line, 160); sapp(m, ": ", 160); sapp(m, mc.err, 160);
        out_zeile_farbe(m, FARBE_FEHLER);
        fehlerstelle_zeigen(mc.err_line, mc.err_col);
        melde(m);
        d_alles = 1;
        return -1;
    }
    return 0;
}
static void run_start(void) {
    if (laeuft) return;
    if (uebersetzen() != 0) return;
    mc.rng ^= (uint64_t)sys_get_ticks() * 0x9E3779B97F4A7C15ull; if (!mc.rng) mc.rng = 1;
    kq_a = kq_n = 0; click_offen = 0; input_modus = 0; inn = 0; ccolor = 0;
    laeuft = 1; t_start = ms_ticks();
    d_leiste = d_ausgabe = d_status = 1;
}
static void run_ende_pruefen(int st) {
    if (st == MC_DONE) {
        char m[80]; m[0] = 0; sapp(m, "[Programm beendet nach ", 80); sappz(m, (int)(ms_ticks() - t_start), 80); sapp(m, " ms]", 80);
        run_stop(m);
    } else if (st == MC_ERROR) {
        char m[200]; m[0] = 0;
        sapp(m, "Laufzeitfehler in Zeile ", 200); sappz(m, mc.err_line, 200); sapp(m, ": ", 200); sapp(m, mc.err, 200);
        laeuft = 0; input_modus = 0;
        out_zeile_farbe(m, FARBE_FEHLER);
        fehlerstelle_zeigen(mc.err_line, 0);
        melde(m);
        d_leiste = d_ausgabe = d_status = d_editor = 1;
    }
}
static void run_slice(void) {
    int st = mc_step(30000);
    if (st == MC_WAIT_INPUT && !input_modus) { input_modus = 1; inn = 0; inbuf[0] = 0; d_status = 1; }
    run_ende_pruefen(st);
    d_ausgabe = 1;
}
static void input_taste(int c) {
    d_ausgabe = 1;
    if (c == '\n' || c == '\r') {
        for (int i = 0; i < inn; i++) out_putc(inbuf[i], 0x00000080);
        out_putc('\n', FARBE_TEXT);
        input_modus = 0;
        mc_input_geben(inbuf, inn);
        inn = 0; d_status = 1;
        return;
    }
    if (c == '\b') { if (inn) inbuf[--inn] = 0; return; }
    if (c >= 32 && c < 127 && inn < 190) { inbuf[inn++] = (char)c; inbuf[inn] = 0; }
}

/* ───────────── Dateien ───────────── */
static void dokument_setzen(const char* name, const char* text, int n, const char* p) {
    int k = 0;
    for (int i = 0; i < n && k < EDCAP - 8; i++) {
        char c = text[i];
        if (c == '\r') continue;
        if (c == '\t') { do { buf[k++] = ' '; } while (k % 4 && k < EDCAP - 8); continue; }
        if ((uint8_t)c < 32 && c != '\n') continue;
        if ((uint8_t)c > 126) c = '?';
        buf[k++] = c;
    }
    blen = k; cur = anker = 0; top = 0; links_sp = 0; wunsch = -1; lines_ok = 0; geaendert = 0; warn = 0; fehlerzeile = -1;
    scopy(pfad, p ? p : "", 260); scopy(dokname, name, 60);
    h_neu(); titel_setzen(); d_alles = 1;
}
static int verwerfen_ok(void) {
    if (!geaendert || warn) return 1;
    warn = 1; melde("Ungespeicherte Aenderungen! Dasselbe nochmal = verwerfen.");
    return 0;
}
static const char* name_von(const char* p) { const char* n = p; for (; *p; p++) if (*p == '\\' || *p == '/') n = p + 1; return n; }

static const char* laden_pfad(const char* p) {
    int fd = file_open(p);
    if (fd < 0) return "Datei konnte nicht geoeffnet werden.";
    int n = file_read(fd, dpuf, EDCAP);
    file_close(fd);
    if (n < 0) return "Datei konnte nicht gelesen werden.";
    if (n >= EDCAP) return "Datei ist zu gross (hoechstens 64 KB).";
    dokument_setzen(name_von(p), dpuf, n, p);
    return 0;
}
static int speichern_pfad(const char* p) {
    file_delete(p);
    if (file_create(p) != 0) return -1;
    int fd = file_open(p); if (fd < 0) return -1;
    int w = blen ? file_write(fd, buf, (size_t)blen) : 0;
    file_close(fd);
    return w == blen ? 0 : -1;
}
static void beenden(void) { canvas_schliessen(); win_destroy(win); sys_exit(); }

static void speichern_unter(void) {
    char p[260]; scopy(p, pfad[0] ? pfad : eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "Programm speichern (.MC)", "MC", p);
    if (r < 0) beenden();
    if (r == 1) {
        if (speichern_pfad(p) == 0) { scopy(pfad, p, 260); scopy(dokname, name_von(p), 60); geaendert = 0; warn = 0; titel_setzen(); melde_ok("Gespeichert."); }
        else melde("Speichern fehlgeschlagen!");
    }
    d_alles = 1;
}
/* ───────────── Kompilieren: eigenstaendige .ELF erzeugen ───────────── */
#define KBUF_MAX (2u * 1024 * 1024)
#define PBUF_MAX (1u * 1024 * 1024)
#define VORLAGE_MAX (600u * 1024)
static uint8_t* kbuf;
/* Uebersetzt und baut die eigenstaendige .ELF in kbuf (MCRUN.ELF + Bytecode). Rueckgabe Laenge oder -1 (Meldung ist gesetzt). */
static int elf_bauen(void) {
    if (uebersetzen() != 0) return -1;
    int fd = file_open("/Programme/MCRUN.ELF");
    if (fd < 0) { melde("Vorlage \\Programme\\MCRUN.ELF fehlt - Kompilieren nicht moeglich."); d_alles = 1; return -1; }
    int tl = 0;
    for (;;) { int r = file_read(fd, kbuf + tl, VORLAGE_MAX - tl); if (r <= 0) break; tl += r; if ((unsigned)tl >= VORLAGE_MAX) break; }
    file_close(fd);
    if (tl < 64 || kbuf[0] != 0x7F || kbuf[1] != 'E' || kbuf[2] != 'L' || kbuf[3] != 'F' || (unsigned)tl >= VORLAGE_MAX) { melde("Vorlage MCRUN.ELF ist ungueltig."); d_alles = 1; return -1; }
    int bl = mc_export(kbuf + tl, (int)(KBUF_MAX - tl - 12));
    if (bl < 0) { melde("Programm laesst sich nicht exportieren."); d_alles = 1; return -1; }
    uint8_t* t = kbuf + tl + bl;
    mc_wr32(t, (uint32_t)bl);
    static const char mg[8] = { 'M', 'C', 'E', 'X', 'E', '0', '0', '1' };
    for (int i = 0; i < 8; i++) t[4 + i] = (uint8_t)mg[i];
    return tl + bl + 12;
}

static void kompilieren(void) {
    if (laeuft) return;
    int gesamt = elf_bauen();
    if (gesamt < 0) return;

    char p[260]; p[0] = 0;
    sapp(p, "C:\\Programme\\", 260);
    { char nm[40]; scopy(nm, dokname, 40); int n = slen(nm); for (int i = 0; i < n; i++) if (nm[i] == '.') { nm[i] = 0; break; }
      for (int i = 0; nm[i]; i++) { char c = nm[i]; if (c >= 'a' && c <= 'z') c -= 32; if (c == ' ' || c == ':') c = '_'; nm[i] = c; }
      if (!nm[0] || (nm[0] == 'B' && nm[1] == 'E' && nm[2] == 'I')) scopy(nm, "PROGRAMM", 40);
      sapp(p, nm, 260); sapp(p, ".ELF", 260); }
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "Als Programm speichern (.ELF)", "ELF", p);
    if (r < 0) beenden();
    if (r == 1) {
        file_delete(p);
        int ok = file_create(p) == 0;
        if (ok) { int f2 = file_open(p); ok = f2 >= 0; if (ok) { ok = file_write(f2, kbuf, (size_t)gesamt) == gesamt; file_close(f2); } }
        if (ok) { char m[200]; m[0] = 0; sapp(m, "Programm gespeichert: ", 200); sapp(m, p, 200); sapp(m, " (per Doppelklick startbar)", 200); melde_ok(m); }
        else melde("Speichern des Programms fehlgeschlagen!");
    }
    d_alles = 1;
}

/* ───────────── Kompilieren als installierbares Programm (.PKG) ─────────────
 * Wie "Kompilieren", aber das Ergebnis ist ein Programmpaket (kernel/paketfmt.h): Doppelklick im Explorer oeffnet den Installer,
 * das Programm landet unter C:\PROGRAMME(Ix64)\<Name>, steht im Startmenue (Installierte Programme) und in der Software-Liste.
 * Angaben (optional) als Kommentarzeilen ganz oben im Programm:   // Name: Mein Spiel   // Version: 1.2
 *                                                                // Hersteller: ich      // Beschreibung: kurzer Text
 * Ohne Angaben: Name aus dem Dateinamen, Version 1.0, Hersteller MiniC. Rechte: Keine (MiniC-Programme haben keinen Datei-,
 * Netzwerk-, Mikrofon- oder Kamerazugriff). Ehrlich: nicht gepackt (kein LZSS) und ohne Signatur, wie jedes Paket. */
static uint8_t* pbuf;
static char kl_(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
/* Wert einer Kopfzeile "// Schluessel: Wert" in den ersten 16 Zeilen; 1 = gefunden */
static int meta_holen(const char* schl, char* out, int max) {
    int i = 0, zeilen = 0;
    while (i < blen && zeilen < 16) {
        int z0 = i; while (i < blen && buf[i] != '\n') i++;
        int z1 = i; if (i < blen) i++;
        zeilen++;
        int q = z0; while (q < z1 && (buf[q] == ' ' || buf[q] == '\t')) q++;
        if (q + 1 >= z1 || buf[q] != '/' || buf[q + 1] != '/') continue;
        q += 2; while (q < z1 && buf[q] == ' ') q++;
        int k = 0; while (schl[k] && q + k < z1 && kl_(buf[q + k]) == kl_(schl[k])) k++;
        if (schl[k] || q + k >= z1 || buf[q + k] != ':') continue;
        q += k + 1; while (q < z1 && buf[q] == ' ') q++;
        int e = z1; while (e > q && (buf[e - 1] == ' ' || buf[e - 1] == '\r' || buf[e - 1] == '\t')) e--;
        int n = 0; while (q < e && n < max - 1) { out[n++] = buf[q++]; }
        out[n] = 0; return n > 0;
    }
    return 0;
}
static void zeile_ohne_umbruch(char* t) { for (int i = 0; t[i]; i++) if (t[i] == '\n' || t[i] == '\r') t[i] = ' '; }

static void paket_speichern(void) {
    if (laeuft) return;
    int elf_n = elf_bauen();
    if (elf_n < 0) return;
    /* Name: Kopfzeile oder Dateiname; nur erlaubte Zeichen (Buchstaben, Ziffern, Leerzeichen - _ . ( )) */
    char name[32]; name[0] = 0;
    if (!meta_holen("Name", name, 32)) {
        scopy(name, dokname, 32);
        int n = slen(name); for (int i = 0; i < n; i++) if (name[i] == '.') { name[i] = 0; break; }
    }
    { int w = 0; for (int i = 0; name[i] && w < 31; i++) {
          char c = name[i];
          int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' || c == '(' || c == ')' || (c == '.' && w > 0);
          if (ok) name[w++] = c; else if ((unsigned char)c >= 128 || c == ':' || c == '\\' || c == '/') name[w++] = '_';
      }
      name[w] = 0;
      while (w > 0 && (name[w - 1] == ' ' || name[w - 1] == '.')) name[--w] = 0;
      int lead = 0; while (name[lead] == ' ' || name[lead] == '.') lead++;
      if (lead) { int k = 0; while (name[lead + k]) { name[k] = name[lead + k]; k++; } name[k] = 0; }
      if (!name[0] || (name[0] == 'U' && name[1] == 'n' && name[2] == 'b')) scopy(name, "MiniC Programm", 32); }
    char ver[16], her[48], bes[128];
    if (!meta_holen("Version", ver, 16)) scopy(ver, "1.0", 16);
    if (!meta_holen("Hersteller", her, 48)) scopy(her, "MiniC", 48);
    if (!meta_holen("Beschreibung", bes, 128)) scopy(bes, "Mit MiniC erstelltes Programm", 128);
    zeile_ohne_umbruch(ver); zeile_ohne_umbruch(her); zeile_ohne_umbruch(bes);
    /* ELF-Dateiname im Paket: Name in Grossbuchstaben ohne Leerzeichen, max. 20 Zeichen */
    static pkg_info pin;
    uint32_t ges = 0;
    const char* fe = mc_paket_bauen(kbuf, elf_n, name, ver, her, bes, pbuf, PBUF_MAX, &ges, &pin);
    if (fe) { char m[160]; m[0] = 0; sapp(m, "Paket: ", 160); sapp(m, fe, 160); melde(m); d_alles = 1; return; }
    uint8_t* o = pbuf;

    char p[260]; p[0] = 0;
    sapp(p, "C:\\Pakete\\", 260);
    { int n = slen(p); for (int i = 0; name[i] && n < 240; i++) { char c = name[i]; p[n++] = (c == ' ') ? '_' : c; } p[n] = 0; }
    sapp(p, ".PKG", 260);
    int rr = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "Als installierbares Programm speichern (.PKG)", "PKG", p);
    if (rr < 0) beenden();
    if (rr == 1) {
        dir_create("C:\\Pakete");
        file_delete(p);
        int ok = file_create(p) == 0;
        if (ok) { int f2 = file_open(p); ok = f2 >= 0; if (ok) { ok = file_write(f2, o, (size_t)ges) == (int)ges; file_close(f2); } }
        if (ok) {
            char m[240]; m[0] = 0;
            sapp(m, "Paket gespeichert: ", 240); sapp(m, p, 240);
            melde_ok(m);
        } else melde("Speichern des Pakets fehlgeschlagen!");
    }
    d_alles = 1;
}

/* ───────────── Kompilieren als Treiber (.W95D nach C:\TREIBER) ───────────── */
static void treiber_speichern(void) {
    if (laeuft) return;
    if (uebersetzen() != 0) return;
    const char* pe = mc_treiber_pruefen();
    if (pe) {
        char m[200]; m[0] = 0;
        sapp(m, "Treiber: ", 200); sapp(m, pe, 200);
        if (mc_tr_zeile > 0) { sapp(m, " (Zeile ", 200); sappz(m, mc_tr_zeile, 200); sapp(m, ")", 200); fehlerstelle_zeigen(mc_tr_zeile, 0); }
        out_zeile_farbe(m, FARBE_FEHLER); melde(m); d_alles = 1; return;
    }
    char nm[40]; scopy(nm, dokname, 40);
    { int n = slen(nm); for (int i = 0; i < n; i++) if (nm[i] == '.') { nm[i] = 0; break; } }
    for (int i = 0; nm[i]; i++) { char c = nm[i]; if (c >= 'a' && c <= 'z') c -= 32; if (c == ' ' || c == ':' || c == '\\' || c == '-') c = '_'; nm[i] = c; }
    if (!nm[0] || (nm[0] == 'B' && nm[1] == 'E' && nm[2] == 'I')) scopy(nm, "MEINTREIBER", 40);
    nm[15] = 0;                                            /* der Geraete-Manager zeigt 15 Zeichen */
    int gesamt = mc_export_treiber(kbuf, (int)KBUF_MAX, nm, "MiniC");
    if (gesamt < 0) { melde("Treiber ist zu gross (hoechstens 250 KB)."); d_alles = 1; return; }

    char p[260]; p[0] = 0;
    sapp(p, "C:\\TREIBER\\", 260); sapp(p, nm, 260); sapp(p, ".W95D", 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "Als Treiber speichern (.W95D)", "W95D", p);
    if (r < 0) beenden();
    if (r == 1) {
        dir_create("C:\\TREIBER");                           /* Ordner evtl. schon da */
        file_delete(p);
        int ok = file_create(p) == 0;
        if (ok) { int f2 = file_open(p); ok = f2 >= 0; if (ok) { ok = file_write(f2, kbuf, (size_t)gesamt) == gesamt; file_close(f2); } }
        if (ok) { char m[200]; m[0] = 0; sapp(m, "Treiber gespeichert: ", 200); sapp(m, p, 200); sapp(m, " - Systemsteuerung: Eigene Treiber beim naechsten Start laden", 200); melde_ok(m); }
        else melde("Speichern des Treibers fehlgeschlagen!");
    }
    d_alles = 1;
}

static void speichern(void) {
    if (!pfad[0]) { speichern_unter(); return; }
    if (speichern_pfad(pfad) == 0) { geaendert = 0; warn = 0; titel_setzen(); melde_ok("Gespeichert."); }
    else melde("Speichern fehlgeschlagen!");
    d_status = 1;
}
static void laden_dialog(void) {
    if (!verwerfen_ok()) return;
    char p[260]; scopy(p, pfad[0] ? pfad : eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 0, "Programm oeffnen (.MC / .TXT)", "MC;TXT", p);
    if (r < 0) beenden();
    if (r == 1) { const char* f = laden_pfad(p); if (f) melde(f); else melde_ok("Geladen."); }
    d_alles = 1;
}
static void neu_dokument(void) { if (!verwerfen_ok()) return; dokument_setzen("Unbenannt", "", 0, 0); }
static int bsp_idx;
static void beispiel_laden(void) {
    if (!verwerfen_ok()) return;
    const mcb_t* b = &mc_beispiele[bsp_idx];
    char nm[60]; nm[0] = 0; sapp(nm, "Beispiel - ", 60); sapp(nm, b->name, 60);
    dokument_setzen(nm, b->text, slen(b->text), 0);
    bsp_idx = (bsp_idx + 1) % MC_BEISPIELE_N;
    melde_ok("Beispiel geladen - mit Strg+R starten, Strg+B fuer das naechste.");
}

/* ───────────── Hilfefenster ───────────── */
static int hwin = -1, htop; static int hn_lines; static int hstart[200];
#define HB 680
#define HH 480
#define HROWS (HH / 16)
static void hilfe_zeilen(void) { hn_lines = 0; hstart[hn_lines++] = 0; for (int i = 0; mc_hilfe[i]; i++) if (mc_hilfe[i] == '\n' && hn_lines < 199) hstart[hn_lines++] = i + 1; }
static void hilfe_zeichnen(void) {
    if (hwin < 0) return;
    gfx_fill_rect(hwin, 0, 0, HB, HH, COLOR_WHITE);
    for (int r = 0; r < HROWS; r++) {
        int l = htop + r; if (l >= hn_lines) break;
        char t[90]; int n = 0, i = hstart[l];
        while (mc_hilfe[i] && mc_hilfe[i] != '\n' && n < 85) t[n++] = mc_hilfe[i++];
        t[n] = 0;
        uint32_t f = (l == 0 || (t[0] >= 'A' && t[0] <= 'Z' && t[1] >= 'A' && t[1] <= 'Z')) ? COLOR_NAVY : COLOR_BLACK;
        gfx_draw_text(hwin, 8, r * 16, t, f);
    }
    if (hn_lines > HROWS) {
        int th = HH * HROWS / hn_lines; if (th < 16) th = 16;
        int ty = (HH - th) * htop / (hn_lines - HROWS);
        gfx_fill_rect(hwin, HB - 10, 0, 10, HH, rgb(224, 224, 224));
        gfx_fill_rect(hwin, HB - 9, ty, 8, th, COLOR_DARK_GREY);
    }
    gfx_flush();
}
static void hilfe_oeffnen(void) {
    if (hwin >= 0) { hilfe_zeichnen(); return; }
    hilfe_zeilen(); htop = 0;
    hwin = win_create("MiniC - Hilfe", 100, 30, HB + 6, HH + 24);
    if (hwin >= 0) hilfe_zeichnen();
}
static void hilfe_event(struct event* e) {
    if (e->type == EVT_CLOSE) { win_destroy(hwin); hwin = -1; return; }
    if (e->type == EVT_REDRAW) { hilfe_zeichnen(); return; }
    int max = hn_lines > HROWS ? hn_lines - HROWS : 0;
    if (e->type == EVT_SCROLL) htop += e->param1 * 3;
    else if (e->type == EVT_KEY) {
        int c = e->param1;
        if (c == 27) { win_destroy(hwin); hwin = -1; return; }
        if (c == KEY_HOCH) htop--; else if (c == KEY_RUNTER) htop++; else if (c == KEY_POS1) htop = 0; else if (c == KEY_ENDE) htop = max;
        else if (c == ' ') htop += HROWS - 2;
    } else return;
    if (htop < 0) htop = 0;
    if (htop > max) htop = max;
    hilfe_zeichnen();
}

/* ───────────── Syntaxfaerbung und Zeichnen ───────────── */
enum { SC_NORM, SC_KEY, SC_BUILTIN, SC_STR, SC_NUM, SC_COMM, SC_ANZ };
static const uint32_t SCOL[SC_ANZ] = { 0x00000000, 0x00000090, 0x00007070, 0x00A01010, 0x00A000A0, 0x00007000 };

static int block_zustand_bei(int pos) {              /* 1 = vor 'pos' steht man in einem Blockkommentar */
    int in = 0;
    for (int i = 0; i < pos; i++) {
        char c = buf[i];
        if (in) { if (c == '*' && i + 1 < blen && buf[i + 1] == '/') { in = 0; i++; } }
        else if (c == '"') { i++; while (i < pos && buf[i] != '"' && buf[i] != '\n') { if (buf[i] == '\\') i++; i++; } }
        else if (c == '/' && i + 1 < blen && buf[i + 1] == '/') { while (i < pos && buf[i] != '\n') i++; }
        else if (c == '/' && i + 1 < blen && buf[i + 1] == '*') { in = 1; i++; }
    }
    return in;
}
static void zeile_faerben(int a, int e, int* in_block) {   /* lcol[0..e-a) */
    int n = e - a; if (n > 4095) n = 4095;
    int i = 0;
    while (i < n) {
        char c = buf[a + i];
        if (*in_block) {
            lcol[i] = SC_COMM;
            if (c == '*' && i + 1 < n && buf[a + i + 1] == '/') { lcol[i + 1] = SC_COMM; i += 2; *in_block = 0; continue; }
            i++; continue;
        }
        if (c == '/' && i + 1 < n && buf[a + i + 1] == '/') { while (i < n) lcol[i++] = SC_COMM; break; }
        if (c == '/' && i + 1 < n && buf[a + i + 1] == '*') { lcol[i] = lcol[i + 1] = SC_COMM; i += 2; *in_block = 1; continue; }
        if (c == '"') {
            int s = i; i++;
            while (i < n && buf[a + i] != '"') { if (buf[a + i] == '\\') i++; i++; }
            if (i < n) i++;
            if (i > n) i = n;
            for (int k = s; k < i; k++) lcol[k] = SC_STR;
            continue;
        }
        if (c == '\'') {
            int s = i; i++;
            while (i < n && buf[a + i] != '\'') { if (buf[a + i] == '\\') i++; i++; }
            if (i < n) i++;
            if (i > n) i = n;
            for (int k = s; k < i; k++) lcol[k] = SC_NUM;
            continue;
        }
        if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < n && buf[a + i + 1] >= '0' && buf[a + i + 1] <= '9')) {
            int s = i;
            while (i < n && ((buf[a + i] >= '0' && buf[a + i] <= '9') || buf[a + i] == '.' || buf[a + i] == 'x' || buf[a + i] == 'X' || (buf[a + i] >= 'a' && buf[a + i] <= 'f') || (buf[a + i] >= 'A' && buf[a + i] <= 'F'))) i++;
            for (int k = s; k < i; k++) lcol[k] = SC_NUM;
            continue;
        }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
            int s = i;
            while (i < n && ((buf[a + i] >= 'a' && buf[a + i] <= 'z') || (buf[a + i] >= 'A' && buf[a + i] <= 'Z') || buf[a + i] == '_' || (buf[a + i] >= '0' && buf[a + i] <= '9'))) i++;
            int cl = SC_NORM;
            if (mc_ist_keyword(buf + a + s, i - s)) cl = SC_KEY;
            else if (mc_ist_builtin(buf + a + s, i - s)) cl = SC_BUILTIN;
            for (int k = s; k < i; k++) lcol[k] = (uint8_t)cl;
            continue;
        }
        lcol[i++] = SC_NORM;
    }
    for (int k = n; k < e - a && k < 4096; k++) lcol[k] = SC_NORM;
}

#define EX0 (GW + 4)
static int EY, OY, SY;
static int fokus_editor = 1;

static void zeichne_leiste(void);
static void zeichne_editor(void) {
    lines_update();
    gfx_fill_rect(win, 0, EY, GW, EH, rgb(232, 232, 232));
    gfx_fill_rect(win, GW, EY, KLIENT_B - GW, EH, COLOR_WHITE);
    zeiger_bereich(GW, EY, KLIENT_B - GW, EH, ZG_TEXT);
    gfx_draw_line(win, GW - 1, EY, GW - 1, EY + EH - 1, COLOR_DARK_GREY);
    int in_block = block_zustand_bei(lstart[top < nlines ? top : 0]);
    int cl = line_of(cur), sa = sel_a(), sb = sel_b();
    for (int r = 0; r < ROWS; r++) {
        int ln = top + r; if (ln >= nlines) break;
        int y = EY + r * 16, a = lstart[ln], e = line_end(ln);
        if (ln == fehlerzeile) gfx_fill_rect(win, GW, y, KLIENT_B - GW - SBW, 16, rgb(255, 205, 205));
        else if (ln == cl && sa == sb) gfx_fill_rect(win, GW, y, KLIENT_B - GW - SBW, 16, rgb(238, 245, 255));
        if (sa != sb && sb > a && sa <= e) {                          /* Markierung dieser Zeile */
            int s0 = sa > a ? sa - a : 0, s1 = (sb < e ? sb - a : e - a + (sb > e ? 1 : 0));
            s0 -= links_sp; s1 -= links_sp; if (s0 < 0) s0 = 0; if (s1 > COLS) s1 = COLS;
            if (s1 > s0) gfx_fill_rect(win, EX0 + s0 * 8, y, (s1 - s0) * 8, 16, rgb(166, 200, 255));
        }
        zeile_faerben(a, e, &in_block);
        int n = e - a, k = links_sp;
        while (k < n && k < links_sp + COLS) {
            int c0 = lcol[k < 4096 ? k : 4095], s = k; char t[COLS + 2]; int m = 0;
            while (k < n && k < links_sp + COLS && (k < 4096 ? lcol[k] : 0) == c0) { t[m++] = buf[a + k]; k++; }
            t[m] = 0;
            int nur_sp = 1; for (int q = 0; q < m; q++) if (t[q] != ' ') nur_sp = 0;
            if (!nur_sp) gfx_draw_text(win, EX0 + (s - links_sp) * 8, y, t, SCOL[c0]);
        }
        char num[12]; utoa_(num, (uint64_t)(ln + 1));
        gfx_draw_text(win, GW - 6 - slen(num) * 8, y, num, ln == fehlerzeile ? COLOR_RED : rgb(120, 120, 120));
        if (ln == fehlerzeile) gfx_draw_text(win, 2, y, "!", COLOR_RED);
    }
    if (fokus_editor && !laeuft) {                                   /* Schreibmarke */
        int ln = cl, sp = cur - lstart[ln] - links_sp;
        if (ln >= top && ln < top + ROWS && sp >= 0 && sp <= COLS) gfx_fill_rect(win, EX0 + sp * 8, EY + (ln - top) * 16, 2, 16, COLOR_BLACK);
    }
    /* Rollbalken */
    int sx = KLIENT_B - SBW;
    gfx_fill_rect(win, sx, EY, SBW, EH, rgb(224, 224, 224));
    if (nlines > ROWS) {
        int th = EH * ROWS / nlines; if (th < 16) th = 16;
        int ty = (EH - th) * top / (nlines - ROWS);
        gfx_fill_rect(win, sx + 2, EY + ty, SBW - 4, th, COLOR_DARK_GREY);
    } else gfx_fill_rect(win, sx + 2, EY + 2, SBW - 4, EH - 4, rgb(210, 210, 210));
}

static void zeichne_ausgabe(void) {
    gfx_fill_rect(win, 0, OY - OHEAD - 2, KLIENT_B, 2, COLOR_GREY);          /* Luecke zwischen Editor und Ausgabe */
    gfx_fill_rect(win, 0, OY - OHEAD, KLIENT_B, OHEAD, COLOR_NAVY);
    gfx_draw_text(win, 8, OY - OHEAD + 1, laeuft ? (input_modus ? "Ausgabe - warte auf Eingabe (Enter)" : "Ausgabe - Programm laeuft (Esc = Stopp)") : "Ausgabe", COLOR_WHITE);
    gfx_fill_rect(win, 0, OY, KLIENT_B, OH, COLOR_WHITE);
    gfx_draw_bevel(win, 0, OY, KLIENT_B, OH, 0);
    int last = o_last - o_scroll;
    for (int r = OROWS - 1; r >= 0; r--) {
        int idx = ((last - (OROWS - 1 - r)) % OL + OL) % OL;
        int abstand = (OROWS - 1 - r) + o_scroll;                      /* Zeilen hinter der letzten */
        (void)abstand;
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
    if (modus) {
        const char* p = modus == 1 ? "Suchen: " : "Gehe zu Zeile: ";
        gfx_draw_text(win, 8, SY + 4, p, COLOR_BLACK);
        int x = 8 + slen(p) * 8;
        gfx_fill_rect(win, x, SY + 2, 300, 20, COLOR_WHITE);
        gfx_draw_text(win, x + 3, SY + 4, ptext, COLOR_BLACK);
        gfx_fill_rect(win, x + 3 + ptn * 8, SY + 5, 2, 14, COLOR_BLACK);
        gfx_draw_text(win, x + 310, SY + 4, "Enter = OK, Esc = Abbruch", COLOR_DARK_GREY);
        return;
    }
    if (meldung[0]) { gfx_draw_text(win, 8, SY + 4, meldung, meldung_ok ? rgb(0, 110, 0) : rgb(160, 0, 0)); return; }
    char s[160]; s[0] = 0;
    if (laeuft) sapp(s, input_modus ? "Programm wartet auf Ihre Eingabe." : "Programm laeuft ... (Esc oder Knopf Stopp beendet es)", 160);
    else {
        lines_update();
        int ln = line_of(cur);
        sapp(s, "Zeile ", 160); sappz(s, ln + 1, 160); sapp(s, ", Spalte ", 160); sappz(s, cur - lstart[ln] + 1, 160);
        sapp(s, "  |  ", 160); sappz(s, nlines, 160); sapp(s, nlines == 1 ? " Zeile" : " Zeilen", 160);
        sapp(s, "  |  ", 160); sapp(s, dokname, 160); if (geaendert) sapp(s, " *", 160);
    }
    gfx_draw_text(win, 8, SY + 4, s, COLOR_BLACK);
}

/* ───────────── Befehle ───────────── */
static int a_bearb(void) { return !laeuft; }
static int a_start(void) { return !laeuft; }
static int a_stop(void) { return laeuft; }
static const lk_t K[] = {
    { "Neu", 'n', MOD_STRG, 0, a_bearb }, { "Oeffnen", 'o', MOD_STRG, 0, a_bearb }, { "Speichern", 's', MOD_STRG, 0, a_bearb },
    { "Speich. unter", 's', MOD_STRG | MOD_SHIFT, 0, a_bearb },
    LK_TRENNER,
    { "Start", 'r', MOD_STRG, 0, a_start }, { "Stopp", 27, 0, 0, a_stop }, { "Kompilieren", 'k', MOD_STRG, 0, a_start }, { "Treiber", 't', MOD_STRG, 0, a_start }, { "Paket", 'p', MOD_STRG, 0, a_start },
    LK_TRENNER,
    { "Suchen", 'f', MOD_STRG, 0, a_bearb }, { "Weiter", 'g', MOD_STRG, 0, a_bearb }, { "Zeile", 'l', MOD_STRG, 0, a_bearb },
    LK_TRENNER,
    { "Rueck", 'z', MOD_STRG, 0, a_bearb }, { "Wiederh", 'y', MOD_STRG, 0, a_bearb },
    { "Kopieren", 'c', MOD_STRG, 0, a_bearb }, { "Ausschn.", 'x', MOD_STRG, 0, a_bearb }, { "Einfuegen", 'v', MOD_STRG, 0, a_bearb }, { "Alles", 'a', MOD_STRG, 0, a_bearb },
    LK_TRENNER,
    { "Beispiel", 'b', MOD_STRG, 0, a_bearb }, { "Hilfe", 'h', MOD_STRG, 0, 0 }, { "Leeren", 'e', MOD_STRG, 0, 0 },
};

static void zeichne_leiste(void) { leiste_zeichnen(win, K, LK_N(K), KLIENT_B); }

static void strg_befehl(int k, int mod) {
    if (k == 'h') { hilfe_oeffnen(); return; }
    if (k == 'e') { out_leeren(); return; }
    if (laeuft) { if (k == 'r') return; melde("Das Programm laeuft - zuerst mit Esc oder Stopp beenden."); return; }
    switch (k) {
        case 'n': neu_dokument(); break;
        case 'o': laden_dialog(); break;
        case 's': if (mod & MOD_SHIFT) speichern_unter(); else speichern(); break;
        case 'r': run_start(); break;
        case 'k': kompilieren(); break;
        case 't': treiber_speichern(); break;
        case 'p': paket_speichern(); break;
        case 'f': prompt_start(1); break;
        case 'g': suche_weiter(); break;
        case 'l': prompt_start(2); break;
        case 'z': if (hp > 0) { hp--; h_laden(hp); letzte_art = 0; geaendert = 1; titel_setzen(); sichtbar(); d_editor = 1; } else melde("Nichts zum Zuruecknehmen."); break;
        case 'y': if (hp < hn - 1) { hp++; h_laden(hp); letzte_art = 0; geaendert = 1; titel_setzen(); sichtbar(); d_editor = 1; } else melde("Nichts zum Wiederholen."); break;
        case 'c': kopieren(); break;
        case 'x': if (sel_a() != sel_b()) { kopieren(); loeschen_sel(); } else melde("Nichts markiert."); break;
        case 'v': einfuegen_clip(); break;
        case 'a': anker = 0; cur = blen; letzte_art = 0; d_editor = 1; d_status = 1; break;
        case 'b': beispiel_laden(); break;
    }
}

static void editor_taste(int c, int mod) {
    int shift = (mod & MOD_SHIFT) != 0;
    lines_update();
    int ln = line_of(cur), sp = cur - lstart[ln];
    switch (c) {
        case KEY_LINKS:  if (!shift && sel_a() != sel_b()) bewegen(sel_a(), 0, 0); else bewegen(cur - 1, shift, 0); return;
        case KEY_RECHTS: if (!shift && sel_a() != sel_b()) bewegen(sel_b(), 0, 0); else bewegen(cur + 1, shift, 0); return;
        case KEY_HOCH:   if (wunsch < 0) wunsch = sp; zeile_springen(ln - 1, shift, wunsch); return;
        case KEY_RUNTER: if (wunsch < 0) wunsch = sp; zeile_springen(ln + 1, shift, wunsch); return;
        case KEY_POS1: {
            int s = lstart[ln], ein = 0; while (s + ein < blen && buf[s + ein] == ' ') ein++;
            bewegen(cur == s + ein ? s : s + ein, shift, 0); return;
        }
        case KEY_ENDE: bewegen(line_end(ln), shift, 0); return;
        case KEY_ENTF:
            if (sel_a() != sel_b()) loeschen_sel();
            else if (cur < blen) { ersetzen(cur, cur + 1, "", 0); h_nach_edit(2); sichtbar(); }
            return;
        case '\b':
            if (sel_a() != sel_b()) loeschen_sel();
            else if (cur > 0) {
                int n = 1;                                              /* in der Einrueckung gleich 4 Leerzeichen entfernen */
                if (sp > 0 && sp % 4 == 0) { int nur = 1; for (int i = 0; i < sp; i++) if (buf[lstart[ln] + i] != ' ') nur = 0; if (nur) n = 4; }
                ersetzen(cur - n, cur, "", 0); h_nach_edit(2); sichtbar();
            }
            return;
        case '\n': case '\r': enter_tippen(); return;
        case '\t': tab_tippen(shift); return;
    }
    if (c >= 32 && c < 127) zeichen_tippen(c);
}

static void taste(int c, int mod) {
    int k = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (mod & MOD_STRG) {
        if (k == KEY_POS1 || k == KEY_ENDE) { if (!laeuft) bewegen(k == KEY_POS1 ? 0 : blen, (mod & MOD_SHIFT) != 0, 0); return; }
        if (k == KEY_HOCH || k == KEY_RUNTER) { if (!laeuft) { lines_update(); int ln = line_of(cur); zeile_springen(ln + (k == KEY_HOCH ? -ROWS : ROWS), (mod & MOD_SHIFT) != 0, cur - lstart[ln]); } return; }
        strg_befehl(k, mod); return;
    }
    meldung[0] = 0; d_status = 1;
    if (laeuft) {
        if (c == 27) { run_stop("[Programm gestoppt]"); return; }
        if (input_modus) { input_taste(c); return; }
        if (kq_n < 32) { keyq[(kq_a + kq_n) % 32] = c; kq_n++; }
        return;
    }
    if (c == 27) { if (modus) modus = 0; return; }
    if (modus) { prompt_taste(c); return; }
    editor_taste(c, mod);
}

/* ───────────── Maus im Editor ───────────── */
static int ziehen, sb_ziehen;
static int pos_aus_maus(int mx, int my) {
    lines_update();
    int r = (my - EY) / 16; if (my < EY) r = -1;
    int ln = top + r; if (ln < 0) ln = 0;
    if (ln >= nlines) ln = nlines - 1;
    int sp = (mx - EX0 + 4) / 8 + links_sp; if (sp < 0) sp = 0;
    int len = line_end(ln) - lstart[ln]; if (sp > len) sp = len;
    return lstart[ln] + sp;
}
static void sb_setzen(int my) {
    lines_update();
    if (nlines <= ROWS) return;
    int th = EH * ROWS / nlines; if (th < 16) th = 16;
    int v = (my - EY - th / 2) * (nlines - ROWS) / (EH - th);
    if (v < 0) v = 0;
    if (v > nlines - ROWS) v = nlines - ROWS;
    top = v; d_editor = 1;
}
static void klick(int mx, int my) {
    if (my < LH) { int c, m; if (leiste_klick(K, LK_N(K), KLIENT_B, mx, my, &c, &m)) taste(c, m); return; }
    if (laeuft) return;
    if (my >= EY && my < EY + EH) {
        if (mx >= KLIENT_B - SBW) { sb_ziehen = 1; sb_setzen(my); return; }
        if (mx >= GW) {
            int p = pos_aus_maus(mx, my);
            cur = p; if (!(modifiers() & MOD_SHIFT)) anker = p;
            wunsch = -1; letzte_art = 0; ziehen = 1; fokus_editor = 1; sichtbar();
        }
    }
}
static void bewegung(int mx, int my) {
    if (laeuft) return;
    if (!mouse_left_held()) { ziehen = 0; sb_ziehen = 0; return; }
    if (sb_ziehen) { sb_setzen(my); return; }
    if (ziehen) {
        int p = pos_aus_maus(mx, my);
        if (my < EY && top > 0) top--;
        else if (my >= EY + EH) { lines_update(); if (top < nlines - 1) top++; }
        if (p != cur) { cur = p; letzte_art = 0; sichtbar(); }
    }
}

/* ───────────── Hauptprogramm ───────────── */
static void zeichnen_alles(void) {
    zeichne_leiste(); zeichne_editor(); zeichne_ausgabe(); zeichne_status();
    gfx_flush();
}
static void zeichnen_teile(void) {
    if (d_alles) { d_alles = d_editor = d_ausgabe = d_status = d_leiste = 0; zeichnen_alles(); return; }
    if (d_leiste) { zeichne_leiste(); d_leiste = 0; }
    if (d_editor) { zeichne_editor(); d_editor = 0; }
    if (d_ausgabe) { zeichne_ausgabe(); d_ausgabe = 0; }
    if (d_status) { zeichne_status(); d_status = 0; }
    gfx_flush();
}

static void ereignis(struct event* e) {
    if (hwin >= 0 && e->window_id == (uint32_t)hwin) { hilfe_event(e); return; }
    if (cwin >= 0 && e->window_id == (uint32_t)cwin) {
        switch (e->type) {
            case EVT_CLOSE: canvas_schliessen(); if (laeuft) run_stop("[Grafikfenster geschlossen - Programm beendet]"); break;
            case EVT_REDRAW: canvas_zeigen(); break;
            case EVT_KEY: if (!laeuft) { taste(e->param1, e->param2); break; }
                          if (e->param1 == 27 && !(e->param2 & MOD_STRG)) { run_stop("[Programm gestoppt]"); break; }
                          if (laeuft && !input_modus && kq_n < 32) { keyq[(kq_a + kq_n) % 32] = e->param1; kq_n++; } break;
            case EVT_CLICK: mx_ = e->param1; my_ = e->param2; click_offen = 1; break;
            case EVT_MOVE: mx_ = e->param1; my_ = e->param2; break;
        }
        return;
    }
    switch (e->type) {
        case EVT_CLOSE:
            if (geaendert && !warn && !laeuft) { warn = 1; melde("Ungespeichert! Fenster nochmal schliessen = verwerfen."); }
            else beenden();
            break;
        case EVT_REDRAW: d_alles = 1; break;
        case EVT_FOCUS: fokus_editor = 1; d_editor = 1; break;
        case EVT_UNFOCUS: d_editor = 1; break;
        case EVT_KEY: taste(e->param1, e->param2); break;
        case EVT_CLICK: klick(e->param1, e->param2); break;
        case EVT_MOVE: bewegung(e->param1, e->param2); break;
        case EVT_SCROLL: {
            if (laeuft) { o_scroll -= e->param1 * 3; if (o_scroll < 0) o_scroll = 0; d_ausgabe = 1; }
            else { lines_update(); top += e->param1 * 3; if (top > nlines - 1) top = nlines - 1; if (top < 0) top = 0; d_editor = 1; }
            break;
        }
    }
}

void _start(void) {
    LH = leiste_hoehe(K, LK_N(K), KLIENT_B);
    EY = LH; OY = LH + EH + 2 + OHEAD; SY = OY + OH;
    KLIENT_H = SY + STAT_H;
    win = win_create("MiniC", 60, 6, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();

    uint64_t bedarf = (uint64_t)EDCAP * 2 + (uint64_t)HN * EDCAP + (uint64_t)(EDCAP + 2) * 4 + 4096 + (uint64_t)EDCAP
                    + (uint64_t)CANVAS_MAXB * CANVAS_MAXH * 4 + KBUF_MAX + PBUF_MAX + mc_speicherbedarf() + 65536;
    uint8_t* mem = (uint8_t*)sys_alloc((bedarf + 4095) / 4096);
    if (!mem) { gfx_draw_text(win, 10, 10, "Zu wenig Speicher.", COLOR_RED); gfx_flush(); sys_sleep(3000); win_destroy(win); sys_exit(); }
    buf = (char*)mem; mem += EDCAP;
    clip = (char*)mem; mem += EDCAP;
    dpuf = (char*)mem; mem += EDCAP;
    snapb = (char*)mem; mem += (uint64_t)HN * EDCAP;
    lstart = (int*)mem; mem += (uint64_t)(EDCAP + 2) * 4;
    lcol = (uint8_t*)mem; mem += 4096;
    canvas_px = (uint32_t*)mem; mem += (uint64_t)CANVAS_MAXB * CANVAS_MAXH * 4;
    kbuf = mem; mem += KBUF_MAX;
    pbuf = mem; mem += PBUF_MAX;
    mc_init(mem);
    mc.host.out = host_out; mc.host.gfx = host_gfx; mc.host.ticks = ms_ticks;

    out_leeren();
    dokument_setzen("Unbenannt", "", 0, 0);
    {   char a[264];
        if (start_arg(a, 264) > 0) { const char* f = laden_pfad(a); if (f) melde(f); }
        else { const mcb_t* b = &mc_beispiele[0]; dokument_setzen("Unbenannt", b->text, slen(b->text), 0); bsp_idx = 1 % MC_BEISPIELE_N;
               melde_ok("Strg+R = Start, Strg+B = naechstes Beispiel, Strg+H = Hilfe"); }
    }
    struct event e;
    for (;;) {
        if (laeuft && !input_modus) {
            while (evt_poll(&e)) ereignis(&e);
            if (laeuft) run_slice();
            zeichnen_teile();
            if (mc.state == MC_SLEEP || mc.waiting_sleep) sys_sleep(8); else sys_yield();
            continue;
        }
        evt_wait(&e);
        do { ereignis(&e); } while (evt_poll(&e));
        zeichnen_teile();
    }
}
