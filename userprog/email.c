/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * email.c — E-Mail-Programm fuer Win95OS (EMAIL.ELF).
 *
 * Verbindet sich ueber IMAP (Abruf) und SMTP (Senden), beides nur mit TLS von der ersten Zeile an (Port 993 / 465).
 * Die Protokolle und das MIME-Lesen/-Bauen stehen in userlib/maillib.h (getestet gegen die Python-E-Mail-Bibliothek
 * und gegen Test-Server). Die Verschluesselung kommt vom Kernel (netz_*).
 *
 * Was es kann:   mehrere Konten, Ordnerliste, Nachrichtenliste, Lesen (Text, HTML als Text), Anhaenge speichern,
 *                Neu / Antworten / Allen antworten / Weiterleiten (mit Anhaengen von der Platte), Loeschen (Papierkorb),
 *                gelesen/ungelesen, Volltextsuche auf dem Server, .EML speichern und oeffnen.
 * Was es nicht kann (steht auch in der Hilfe, F1):
 *                OAuth2 nur fuer Google und Microsoft (eigener Client noetig), keine Bilder/Layout aus HTML, keine Anhaenge beim Weiterleiten.
 *
 * Tasten: jede Taste gibt es auch als Knopf in der Werkzeugleiste (userlib/leiste.h).
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"
#include "maillib.h"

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
int memcmp(const void* x, const void* y, size_t n) {
    const uint8_t* a = (const uint8_t*)x; const uint8_t* b = (const uint8_t*)y;
    for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

/* ───────── Aufteilung ───────── */
#define VW 800
#define AH 480                    /* Hoehe der Arbeitsflaeche unter der Leiste */
#define STAT_H 22
#define FW 168                    /* Breite der Ordnerspalte */
#define LX (FW + 2)               /* Nachrichtenliste: linker Rand */
#define LB (VW - LX)
#define LKOPF 18
#define LZEILEN 8
#define LZ_H 16
#define RY (LKOPF + LZEILEN * LZ_H + 4)   /* Lesebereich: Oberkante (relativ zur Arbeitsflaeche) */
#define RKOPF 84                  /* Kopfzeilen der Nachricht */
#define RTEXT_Y (RY + RKOPF)
#define RTEXT_H (AH - RTEXT_Y)
#define RZEILEN (RTEXT_H / 16)
#define RCOLS ((VW - FW - 2 - 24) / 8)
#define SB WG_ROLLBALKEN_B

static int win, lh, klient_h;
static int g_schliessen;
static int mx_, my_;                         /* letzte Mausposition */

/* ───────── Speicher ───────── */
#define AB_N   (28u << 20)       /* IMAP-Antwortpuffer */
#define RAW_N  (28u << 20)       /* geholte Nachricht (bleibt fuer Anhaenge stehen) */
#define SCR_N  (4u << 20)        /* Arbeitsspeicher MIME */
#define TXT_N  (1u << 20)        /* Text der Nachricht */
#define OUT_N  (26u << 20)       /* gebaute Nachricht zum Senden */
#define ATT_N  (18u << 20)        /* Anhaenge zum Senden */
#define KOPF_MAX 3000
#define LINES_MAX 40000
static uint8_t *ab_p, *raw_p, *scr_p, *out_p, *att_p; static char* txt_p; static ml_kopf* kopf; static int* zl_st;
static size_t raw_n;

/* ───────── Texthilfen ───────── */
static int sl(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void sc(char* d, const char* s, int max) { int i = 0; if (max <= 0) return; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void sa(char* d, const char* s, int max) { int n = sl(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void sz(char* d, long v, int max) { char t[24]; int l = 0; unsigned long u = v < 0 ? (unsigned long)(-v) : (unsigned long)v; if (!u) t[l++] = '0'; while (u) { t[l++] = (char)('0' + u % 10); u /= 10; } if (v < 0) t[l++] = '-'; char o[24]; int p = 0; while (l) o[p++] = t[--l]; o[p] = 0; sa(d, o, max); }
static int kl(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int gl_ci(const char* a, const char* b) { while (*a && *b) { if (kl((uint8_t)*a) != kl((uint8_t)*b)) return 0; a++; b++; } return *a == *b; }
static int beg_ci(const char* s, const char* p) { while (*p) { if (!*s || kl((uint8_t)*s) != kl((uint8_t)*p)) return 0; s++; p++; } return 1; }
static const char* enth_ci(const char* h, const char* n) { int nl = sl(n); for (; *h; h++) if (beg_ci(h, n)) return h; (void)nl; return 0; }
static const char* HEXZ = "0123456789ABCDEF";

static char status[200]; static uint32_t status_t; static int status_fehler;
static void melde(const char* t) { sc(status, t, sizeof status); status_t = (uint32_t)sys_get_ticks(); status_fehler = 0; }
static void melde_f(const char* t) { melde(t); status_fehler = 1; }

/* ───────── Eingabefelder ───────── */
typedef struct { char* b; int cap, n, c, maske; int a; } ed_t;   /* a = Anker der Markierung (-1 = keine) */
static void ed_setzen(ed_t* e, char* b, int cap, int maske) { e->b = b; e->cap = cap; e->n = sl(b); e->c = e->n; e->maske = maske; e->a = -1; }
static int ed_sel(const ed_t* e, int* s, int* t) {
    if (e->a < 0 || e->a == e->c) return 0;
    int x = e->a < e->c ? e->a : e->c, y = e->a < e->c ? e->c : e->a;
    if (y > e->n) y = e->n; if (x >= y) return 0;
    *s = x; *t = y; return 1;
}
static void ed_sel_loeschen(ed_t* e) {
    int s, t; if (!ed_sel(e, &s, &t)) { e->a = -1; return; }
    memmove(e->b + s, e->b + t, (size_t)(e->n - t + 1)); e->n -= t - s; e->c = s; e->a = -1;
}
/* Mausklick/Umschalt+Klick: Schreibmarke auf p, mit Umschalt wird die Markierung erweitert */
static void ed_klick(ed_t* e, int p) { if (modifiers() & MOD_SHIFT) { if (e->a < 0) e->a = e->c; } else e->a = -1; e->c = p; }
/* Rueckgabe 1 = Inhalt veraendert, 2 = nur Schreibmarke bewegt, 0 = nicht behandelt */
static int ed_taste(ed_t* e, int c, int mehrzeilig) {
    int mods = modifiers(), strg = (mods & MOD_STRG) != 0, umsch = (mods & MOD_SHIFT) != 0;
    int ss = 0, st_ = 0, hs = ed_sel(e, &ss, &st_);
    if (strg) {      /* Strg+A/C/X/V mit der systemweiten Zwischenablage (Kennwortfelder: nie kopieren) */
        int k = c >= 'A' && c <= 'Z' ? c + 32 : c;
        if (k == 'a') { e->a = 0; e->c = e->n; return 2; }
        if ((k == 'c' || k == 'x') && !e->maske) {
            if (!hs) return 2;
            char t[8192]; int n = st_ - ss; if (n > 8190) n = 8190;
            for (int i = 0; i < n; i++) t[i] = e->b[ss + i];
            t[n] = 0; zwischenablage_text_setzen(t);
            if (k == 'x') { ed_sel_loeschen(e); return 1; }
            return 2;
        }
        if (k == 'v') {
            char t[8192]; int n = zwischenablage_text_lesen(t, 8190);
            if (n <= 0) return 2;
            t[n] = 0; if (hs) ed_sel_loeschen(e);
            int ver = 0;
            for (int i = 0; i < n && e->n < e->cap - 1; i++) {
                int ch = (unsigned char)t[i];
                if (ch == '\r') continue;
                if (ch == '\n') { if (!mehrzeilig) ch = ' '; }
                else if (ch < 32 || ch == 127) continue;
                memmove(e->b + e->c + 1, e->b + e->c, (size_t)(e->n - e->c + 1));
                e->b[e->c++] = (char)ch; e->n++; ver = 1;
            }
            e->a = -1; return ver ? 1 : 2;
        }
    }
    if (c == KEY_LINKS || c == KEY_RECHTS || c == KEY_POS1 || c == KEY_ENDE) {
        if (!umsch && hs && (c == KEY_LINKS || c == KEY_RECHTS)) { e->c = c == KEY_LINKS ? ss : st_; e->a = -1; return 2; }
        if (umsch) { if (e->a < 0) e->a = e->c; } else e->a = -1;
    } else if (hs && (c == '\b' || c == KEY_ENTF)) { ed_sel_loeschen(e); return 1; }
    else if (hs && ((c >= 32 && c < 256 && c != 127) || (mehrzeilig && (c == '\n' || c == '\r')))) ed_sel_loeschen(e);
    if (c == '\b') { if (e->c > 0) { memmove(e->b + e->c - 1, e->b + e->c, (size_t)(e->n - e->c + 1)); e->c--; e->n--; return 1; } return 2; }
    if (c == KEY_ENTF) { if (e->c < e->n) { memmove(e->b + e->c, e->b + e->c + 1, (size_t)(e->n - e->c)); e->n--; return 1; } return 2; }
    if (c == KEY_LINKS) { if (e->c > 0) e->c--; return 2; }
    if (c == KEY_RECHTS) { if (e->c < e->n) e->c++; return 2; }
    if (c == KEY_POS1) { if (mehrzeilig) { while (e->c > 0 && e->b[e->c - 1] != '\n') e->c--; } else e->c = 0; return 2; }
    if (c == KEY_ENDE) { if (mehrzeilig) { while (e->c < e->n && e->b[e->c] != '\n') e->c++; } else e->c = e->n; return 2; }
    int ok = (c >= 32 && c < 256 && c != 127) || (mehrzeilig && (c == '\n' || c == '\r')) || c == '\t';
    if (!ok) return 0;
    if (c == '\r') c = '\n';
    if (c == '\t') { if (!mehrzeilig) return 0; c = ' '; }
    if (e->n >= e->cap - 1) return 2;
    memmove(e->b + e->c + 1, e->b + e->c, (size_t)(e->n - e->c + 1));
    e->b[e->c++] = (char)c; e->n++;
    return 1;
}

/* Zeilenumbruch: st[i] = Beginn der i-ten Bildschirmzeile. Eine Zeile endet an '\n', bei cols Zeichen (lieber nach einem
 * Leerzeichen). Hat der Text ein '\n' am Ende, gibt es eine leere letzte Zeile. Rueckgabe: Anzahl Zeilen. */
static int umbruch(const char* t, int n, int cols, int* st, int maxl) {
    int nl = 0, i = 0;
    for (;;) {
        if (nl >= maxl) break;
        st[nl++] = i;
        if (i >= n) break;
        int j = i, cnt = 0, lastsp = -1;
        while (j < n && t[j] != '\n' && cnt < cols) { if (t[j] == ' ') lastsp = j; j++; cnt++; }
        if (j < n && t[j] == '\n') { i = j + 1; continue; }          /* harter Zeilenwechsel (bei i == n: leere Schlusszeile) */
        if (j >= n) break;                                           /* Ende des Textes */
        if (lastsp > i) j = lastsp + 1;                              /* weicher Umbruch nach dem Leerzeichen */
        i = j;
    }
    return nl;
}

/* ───────── Zeichenhilfen ───────── */
#define C_GRAU   0x00C0C0C0
#define C_DUNKEL 0x00808080
#define C_BLAU   0x00000080
#define C_UNGEL  0x000000C0
#define C_ZITAT  0x00006060
static void rahmen_ein(int x, int y, int w, int h) { gfx_draw_bevel(win, x, y, w, h, 0); }
static void txtn(int x, int y, const char* s, int maxc, uint32_t farbe) {
    char t[200]; int n = 0;
    if (maxc > 190) maxc = 190;
    while (s[n] && n < maxc) { unsigned char c = (unsigned char)s[n]; t[n] = (c < 32) ? ' ' : (char)c; n++; }
    t[n] = 0;
    if (n) gfx_draw_text(win, x, y, t, farbe);
}
static void txt(int x, int y, const char* s, uint32_t farbe) { txtn(x, y, s, 190, farbe); }
/* Einzeiliges Feld: weisser Kasten, Schreibmarke, waagerechtes Mitlaufen. Kennwoerter als '*'. */
static void feld_zeichnen(int x, int y, int w, ed_t* e, int fokus) {
    gfx_fill_rect(win, x, y, w, 20, COLOR_WHITE); rahmen_ein(x, y, w, 20);
    zeiger_bereich(x, y, w, 20, ZG_TEXT);
    int sicht = (w - 8) / 8; if (sicht < 1) sicht = 1;
    int von = 0; if (e->c > sicht - 1) von = e->c - (sicht - 1);
    char t[200]; int n = 0;
    for (int i = von; i < e->n && n < sicht && n < 190; i++) { unsigned char c = (unsigned char)e->b[i]; t[n++] = e->maske ? '*' : (c < 32 ? ' ' : (char)c); }
    t[n] = 0;
    if (n) gfx_draw_text(win, x + 4, y + 2, t, COLOR_BLACK);
    int s0 = 0, s1 = 0, hs = fokus && ed_sel(e, &s0, &s1);
    if (hs) for (int i = s0; i < s1; i++) {
        if (i < von || i - von >= sicht) continue;
        char g[2] = { e->maske ? '*' : (char)((unsigned char)e->b[i] < 32 ? ' ' : e->b[i]), 0 };
        gfx_fill_rect(win, x + 4 + (i - von) * 8, y + 2, 8, 16, COLOR_NAVY);
        gfx_draw_text(win, x + 4 + (i - von) * 8, y + 2, g, COLOR_WHITE);
    }
    if (fokus && !hs) gfx_fill_rect(win, x + 4 + (e->c - von) * 8, y + 2, 2, 16, COLOR_BLACK);
}
static void knopf(int x, int y, int w, const char* t, int aktiv) { wg_knopf(x, y, (uint32_t)w, WG_KNOPF_H, t, 0, aktiv); }
static int im_rechteck(int px, int py, int x, int y, int w, int h) { return px >= x && px < x + w && py >= y && py < y + h; }
static void grund_zeichnen(void);

/* Ereignis fuer eine eigene Schleife holen. Rueckgabe 0 = Fenster wird geschlossen. */
static int ev_holen(struct event* e) {
    for (;;) {
        if (g_schliessen) return 0;
        if (!evt_wait(e)) continue;
        if (e->type == EVT_CLOSE) { g_schliessen = 1; return 0; }
        if (e->type == EVT_CLICK || e->type == EVT_MOVE) { mx_ = e->param1; my_ = e->param2; }
        return 1;
    }
}

/* ───────── Meldungsfenster ─────────
 * z[] = Textzeilen; fp = optional 32-Byte-Fingerabdruck (zwei Zeilen Hex); b1/b2 = Knopfbeschriftungen (b2 darf 0 sein).
 * Rueckgabe: 1 = b1 (Enter), 0 = b2 oder Esc, -1 = Fenster geschlossen. */
static int dlg_(const char* titel, const char* const* z0, int nz0, const uint8_t* fp, const char* b1, const char* b2) {
    /* lange Zeilen umbrechen (am Leerzeichen, sonst hart) */
    static char wz[24][84]; const char* z[24]; int nz = 0;
    for (int i = 0; i < nz0 && nz < 23; i++) {
        const char* t = z0[i]; int n = sl(t), p = 0;
        if (n == 0) { wz[nz][0] = 0; z[nz] = wz[nz]; nz++; continue; }
        while (p < n && nz < 23) {
            int k = n - p; if (k > 78) { k = 78; int sp = -1; for (int j = 0; j < 78; j++) if (t[p + j] == ' ') sp = j; if (sp > 20) k = sp + 1; }
            for (int j = 0; j < k; j++) wz[nz][j] = t[p + j];
            wz[nz][k] = 0; z[nz] = wz[nz]; nz++; p += k;
        }
    }
    int w = 660, h = 70 + nz * 16 + (fp ? 44 : 0) + 40;
    int x0 = (VW - w) / 2, y0 = (klient_h - h) / 2; if (y0 < 4) y0 = 4;
    int bw1 = sl(b1) * 8 + 24, bw2 = b2 ? sl(b2) * 8 + 24 : 0;
    int by = y0 + h - 36;
    int bx1 = x0 + w - 12 - bw1 - (b2 ? bw2 + 8 : 0), bx2 = x0 + w - 12 - bw2;
    for (;;) {
        grund_zeichnen();
        gfx_fill_rect(win, x0, y0, w, h, C_GRAU); gfx_draw_bevel(win, x0, y0, w, h, 1);
        gfx_fill_rect(win, x0 + 3, y0 + 3, w - 6, 20, C_BLAU); txt(x0 + 8, y0 + 5, titel, COLOR_WHITE);
        int y = y0 + 34;
        for (int i = 0; i < nz; i++, y += 16) txtn(x0 + 14, y, z[i], (w - 28) / 8, COLOR_BLACK);
        if (fp) {
            y += 6;
            for (int zz = 0; zz < 2; zz++) {
                char t[64]; int n = 0;
                for (int i = 0; i < 16; i++) { uint8_t b = fp[zz * 16 + i]; t[n++] = HEXZ[b >> 4]; t[n++] = HEXZ[b & 15]; if (i < 15) t[n++] = ':'; }
                t[n] = 0; txt(x0 + 14, y + zz * 16, t, COLOR_BLACK);
            }
        }
        knopf(bx1, by, bw1, b1, 1); if (b2) knopf(bx2, by, bw2, b2, 1);
        struct event e; if (!ev_holen(&e)) return -1;
        if (e.type == EVT_KEY) { if (e.param1 == '\n' || e.param1 == '\r') return 1; if (e.param1 == 27) return b2 ? 0 : 1; }
        else if (e.type == EVT_CLICK) {
            if (wg_knopf_getroffen(bx1, by, (uint32_t)bw1, WG_KNOPF_H, e.param1, e.param2)) return 1;
            if (b2 && wg_knopf_getroffen(bx2, by, (uint32_t)bw2, WG_KNOPF_H, e.param1, e.param2)) return 0;
        }
    }
}
static char busy_text[120];
static int dlg(const char* titel, const char* const* z, int nz, const uint8_t* fp, const char* b1, const char* b2) {
    char sv[120]; sc(sv, busy_text, sizeof sv); busy_text[0] = 0;
    int r = dlg_(titel, z, nz, fp, b1, b2);
    sc(busy_text, sv, sizeof busy_text);
    return r;
}
static int hinweis(const char* titel, const char* a, const char* b) { const char* z[2] = { a, b }; return dlg(titel, z, b && b[0] ? 2 : 1, 0, "OK", 0); }

/* Einzeilige Eingabe. Rueckgabe 1 = OK, 0 = Abbruch, -1 = geschlossen */
static int dlg_eingabe(const char* titel, const char* frage, char* buf, int cap, int maske) {
    ed_t e; ed_setzen(&e, buf, cap, maske);
    int w = 560, h = 130, x0 = (VW - w) / 2, y0 = (klient_h - h) / 2;
    for (;;) {
        grund_zeichnen();
        gfx_fill_rect(win, x0, y0, w, h, C_GRAU); gfx_draw_bevel(win, x0, y0, w, h, 1);
        gfx_fill_rect(win, x0 + 3, y0 + 3, w - 6, 20, C_BLAU); txt(x0 + 8, y0 + 5, titel, COLOR_WHITE);
        txtn(x0 + 14, y0 + 34, frage, (w - 28) / 8, COLOR_BLACK);
        feld_zeichnen(x0 + 14, y0 + 56, w - 28, &e, 1);
        knopf(x0 + w - 12 - 96 - 8 - 96, y0 + h - 36, 96, "OK", 1); knopf(x0 + w - 12 - 96, y0 + h - 36, 96, "Abbrechen", 1);
        struct event ev; if (!ev_holen(&ev)) return -1;
        if (ev.type == EVT_KEY) {
            if (ev.param1 == '\n' || ev.param1 == '\r') return 1;
            if (ev.param1 == 27) return 0;
            ed_taste(&e, ev.param1, 0);
        } else if (ev.type == EVT_CLICK) {
            if (wg_knopf_getroffen(x0 + w - 12 - 96 - 8 - 96, y0 + h - 36, 96, WG_KNOPF_H, ev.param1, ev.param2)) return 1;
            if (wg_knopf_getroffen(x0 + w - 12 - 96, y0 + h - 36, 96, WG_KNOPF_H, ev.param1, ev.param2)) return 0;
            if (im_rechteck(ev.param1, ev.param2, x0 + 14, y0 + 56, w - 28, 20)) { int c = (ev.param1 - (x0 + 18)) / 8; int von = e.c > (w - 36) / 8 - 1 ? e.c - ((w - 36) / 8 - 1) : 0; c += von; if (c < 0) c = 0; if (c > e.n) c = e.n; ed_klick(&e, c); }
        }
    }
}

/* ───────── Konten ───────── */
#define MAXK 8
typedef struct {
    char name[48], adr[96], user[96], pass[64], ihost[80], shost[80];
    int iport, sport;
    int isec, ssec;                 /* 0 = TLS ab der ersten Zeile, 1 = STARTTLS */
    uint8_t ifp[32], sfp[32]; int ipin, spin;
    char oid[100], osecret[64], oref[200]; int oart;   /* oart: 0 Google, 1 Microsoft */   /* Google-Anmeldung (OAuth2): Client und Aktualisierungs-Token */
} konto_t;
static konto_t KO[MAXK]; static int nko, ako;
static char sitz_pass[MAXK][64];             /* abgefragtes Kennwort (nur fuer diese Sitzung) */

typedef struct { const char* name; const char* doms; const char* ih; int ip; const char* sh; int sp; const char* info; int isec, ssec; } preset_t;
static const preset_t PRE[] = {
    { "Gmail", "gmail.com googlemail.com", "imap.gmail.com", 993, "smtp.gmail.com", 465, "Google nimmt hier nur ein App-Kennwort an, nicht das normale Kennwort.", 0, 0 },
    { "GMX", "gmx.de gmx.net gmx.at gmx.ch gmx.com", "imap.gmx.net", 993, "mail.gmx.net", 465, "Bei GMX muss der Abruf per IMAP/POP3 im Konto freigeschaltet sein.", 0, 0 },
    { "Posteo", "posteo.de posteo.net", "posteo.de", 993, "posteo.de", 465, "", 0, 0 },
    { "mailbox.org", "mailbox.org", "imap.mailbox.org", 993, "smtp.mailbox.org", 465, "", 0, 0 },
    { "T-Online", "t-online.de magenta.de", "secureimap.t-online.de", 993, "securesmtp.t-online.de", 465, "T-Online verlangt ein eigenes E-Mail-Kennwort aus dem Kundencenter.", 0, 0 },
    { "Fastmail", "fastmail.com fastmail.fm", "imap.fastmail.com", 993, "smtp.fastmail.com", 465, "Fastmail verlangt ein App-Kennwort.", 0, 0 },
    { "Yahoo", "yahoo.com yahoo.de ymail.com", "imap.mail.yahoo.com", 993, "smtp.mail.yahoo.com", 465, "Yahoo verlangt ein App-Kennwort.", 0, 0 },
    { "iCloud", "icloud.com me.com mac.com", "imap.mail.me.com", 993, "smtp.mail.me.com", 587, "iCloud verlangt ein App-spezifisches Kennwort (Apple-ID-Seite); Benutzername ist die Adresse.", 0, 1 },
    { "Outlook.com", "outlook.com hotmail.com live.com msn.com outlook.de hotmail.de live.de", "outlook.office365.com", 993, "smtp-mail.outlook.com", 587, "Microsoft-Privatkonten erlauben IMAP und SMTP nur mit der OAuth2-Anmeldung (Knopf \"Mit Microsoft anmelden\").", 0, 1 },
    { "Proton Bridge", "proton.me protonmail.com pm.me protonmail.ch", "127.0.0.1", 1143, "127.0.0.1", 1025, "Die Proton Bridge laeuft auf einem Rechner im Netz, nicht hier: dessen Adresse als Server eintragen und die Bridge fuer das Netz freigeben. Benutzername und Kennwort stehen in der Bridge (nicht das Proton-Kennwort).", 1, 1 },
};
#define NPRE ((int)(sizeof PRE / sizeof PRE[0]))
typedef struct { const char* doms; const char* text; } nichtgehen_t;
static const nichtgehen_t NG[] = {
    { "", "" },
};
static int dom_in(const char* doms, const char* d) {
    int dl = sl(d); if (!dl) return 0;
    const char* p = doms;
    while (*p) {
        int n = 0; while (p[n] && p[n] != ' ') n++;
        if (n == dl) { int ok = 1; for (int i = 0; i < n; i++) if (kl((uint8_t)p[i]) != kl((uint8_t)d[i])) ok = 0; if (ok) return 1; }
        p += n; while (*p == ' ') p++;
    }
    return 0;
}
static const char* adr_domain(const char* a) { const char* at = 0; for (int i = 0; a[i]; i++) if (a[i] == '@') at = a + i + 1; return at ? at : ""; }
static int preset_von_adresse(const char* a) { const char* d = adr_domain(a); for (int i = 0; i < NPRE; i++) if (dom_in(PRE[i].doms, d)) return i; return -1; }
static const char* ng_von_adresse(const char* a) { const char* d = adr_domain(a); for (int i = 0; i < (int)(sizeof NG / sizeof NG[0]); i++) if (dom_in(NG[i].doms, d)) return NG[i].text; return 0; }
static void preset_anwenden(konto_t* k, int i) {
    sc(k->ihost, PRE[i].ih, sizeof k->ihost); k->iport = PRE[i].ip; sc(k->shost, PRE[i].sh, sizeof k->shost); k->sport = PRE[i].sp;
    k->isec = PRE[i].isec; k->ssec = PRE[i].ssec;
    k->ipin = k->spin = 0;
}

/* Konfigurationsdatei C:\EMAIL.CFG (Text). Das Kennwort steht im Klartext darin, sofern es gespeichert wird. */
#define CFG_PFAD "C:\\EMAIL.CFG"
static char cfgbuf[MAXK * 1500 + 64];
static void hex_aus(char* d, const uint8_t* b) { for (int i = 0; i < 32; i++) { d[i * 2] = HEXZ[b[i] >> 4]; d[i * 2 + 1] = HEXZ[b[i] & 15]; } d[64] = 0; }
static int hex_ein(const char* s, uint8_t* b) { for (int i = 0; i < 32; i++) { int h = ml_hex((uint8_t)s[i * 2]), l = ml_hex((uint8_t)s[i * 2 + 1]); if (h < 0 || l < 0) return 0; b[i] = (uint8_t)(h * 16 + l); } return 1; }
static int zahl_aus(const char* s) { int v = 0; while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); if (v > 100000) break; s++; } return v; }
static void konfig_schreiben(void) {
    int n = 0;
    cfgbuf[0] = 0;
    char t[200];
    sa(cfgbuf, "; Win95OS E-Mail. Kennwort und Google-Token stehen hier im Klartext (Kennwort leer = wird beim Verbinden gefragt).\n", sizeof cfgbuf);
    for (int i = 0; i < nko; i++) {
        konto_t* k = &KO[i];
        sa(cfgbuf, "[Konto]\nname=", sizeof cfgbuf); sa(cfgbuf, k->name, sizeof cfgbuf);
        sa(cfgbuf, "\nadresse=", sizeof cfgbuf); sa(cfgbuf, k->adr, sizeof cfgbuf);
        sa(cfgbuf, "\nbenutzer=", sizeof cfgbuf); sa(cfgbuf, k->user, sizeof cfgbuf);
        sa(cfgbuf, "\nkennwort=", sizeof cfgbuf); sa(cfgbuf, k->pass, sizeof cfgbuf);
        if (k->oref[0]) { sa(cfgbuf, "\ngoogle_client=", sizeof cfgbuf); sa(cfgbuf, k->oid, sizeof cfgbuf); sa(cfgbuf, "\ngoogle_secret=", sizeof cfgbuf); sa(cfgbuf, k->osecret, sizeof cfgbuf); sa(cfgbuf, "\ngoogle_token=", sizeof cfgbuf); sa(cfgbuf, k->oref, sizeof cfgbuf); sa(cfgbuf, k->oart ? "\ngoogle_anbieter=microsoft" : "\ngoogle_anbieter=google", sizeof cfgbuf); }
        t[0] = 0; sa(t, "\nimap=", sizeof t); sa(t, k->ihost, sizeof t); sa(t, ":", sizeof t); sz(t, k->iport, sizeof t); sa(cfgbuf, t, sizeof cfgbuf);
        t[0] = 0; sa(t, "\nsmtp=", sizeof t); sa(t, k->shost, sizeof t); sa(t, ":", sizeof t); sz(t, k->sport, sizeof t); sa(cfgbuf, t, sizeof cfgbuf);
        sa(cfgbuf, k->isec ? "\nimap_sicherheit=starttls" : "\nimap_sicherheit=tls", sizeof cfgbuf);
        sa(cfgbuf, k->ssec ? "\nsmtp_sicherheit=starttls" : "\nsmtp_sicherheit=tls", sizeof cfgbuf);
        if (k->ipin) { char h[65]; hex_aus(h, k->ifp); sa(cfgbuf, "\nimap_zertifikat=", sizeof cfgbuf); sa(cfgbuf, h, sizeof cfgbuf); }
        if (k->spin) { char h[65]; hex_aus(h, k->sfp); sa(cfgbuf, "\nsmtp_zertifikat=", sizeof cfgbuf); sa(cfgbuf, h, sizeof cfgbuf); }
        sa(cfgbuf, "\n\n", sizeof cfgbuf);
    }
    t[0] = 0; sa(t, "[Programm]\nletztes=", sizeof t); sz(t, ako, sizeof t); sa(t, "\n", sizeof t); sa(cfgbuf, t, sizeof cfgbuf);
    n = sl(cfgbuf);
    file_delete(CFG_PFAD);
    if (file_create(CFG_PFAD) != 0) { melde_f("Die Konten konnten nicht gespeichert werden (Datei nicht anlegbar)."); return; }
    int fd = file_open(CFG_PFAD); if (fd < 0) { melde_f("Die Konten konnten nicht gespeichert werden."); return; }
    int w = file_write(fd, cfgbuf, (size_t)n); file_close(fd);
    if (w != n) melde_f("Die Konten wurden nur unvollstaendig gespeichert.");
}
static void host_port(const char* v, char* host, int hmax, int* port) {
    int n = sl(v), c = -1; for (int i = 0; i < n; i++) if (v[i] == ':') c = i;
    if (c >= 0) { char t[100]; int k = c < 99 ? c : 99; for (int i = 0; i < k; i++) t[i] = v[i]; t[k] = 0; sc(host, t, hmax); *port = zahl_aus(v + c + 1); }
    else { sc(host, v, hmax); }
}
static void konfig_lesen(void) {
    nko = 0; ako = 0;
    int fd = file_open(CFG_PFAD); if (fd < 0) return;
    int n = file_read(fd, cfgbuf, sizeof cfgbuf - 1); file_close(fd);
    if (n <= 0) return;
    cfgbuf[n] = 0;
    konto_t* k = 0; int p = 0;
    while (p < n) {
        int e = p; while (e < n && cfgbuf[e] != '\n') e++;
        char z[300]; int l = e - p; if (l > 299) l = 299; for (int i = 0; i < l; i++) z[i] = cfgbuf[p + i]; z[l] = 0;
        while (l > 0 && (z[l - 1] == '\r' || z[l - 1] == ' ')) z[--l] = 0;
        p = e + 1;
        if (!z[0] || z[0] == ';') continue;
        if (gl_ci(z, "[Konto]")) { if (nko < MAXK) { k = &KO[nko++]; memset(k, 0, sizeof *k); k->iport = 993; k->sport = 465; } else k = 0; continue; }
        if (gl_ci(z, "[Programm]")) { k = 0; continue; }
        int eq = -1; for (int i = 0; z[i]; i++) if (z[i] == '=') { eq = i; break; }
        if (eq < 0) continue;
        z[eq] = 0; const char* key = z; const char* v = z + eq + 1;
        if (!k) { if (gl_ci(key, "letztes")) ako = zahl_aus(v); continue; }
        if (gl_ci(key, "name")) sc(k->name, v, sizeof k->name);
        else if (gl_ci(key, "adresse")) sc(k->adr, v, sizeof k->adr);
        else if (gl_ci(key, "benutzer")) sc(k->user, v, sizeof k->user);
        else if (gl_ci(key, "kennwort")) sc(k->pass, v, sizeof k->pass);
        else if (gl_ci(key, "google_client")) sc(k->oid, v, sizeof k->oid);
        else if (gl_ci(key, "google_secret")) sc(k->osecret, v, sizeof k->osecret);
        else if (gl_ci(key, "google_token")) sc(k->oref, v, sizeof k->oref);
        else if (gl_ci(key, "google_anbieter")) k->oart = gl_ci(v, "microsoft");
        else if (gl_ci(key, "imap")) host_port(v, k->ihost, sizeof k->ihost, &k->iport);
        else if (gl_ci(key, "smtp")) host_port(v, k->shost, sizeof k->shost, &k->sport);
        else if (gl_ci(key, "imap_sicherheit")) k->isec = gl_ci(v, "starttls");
        else if (gl_ci(key, "smtp_sicherheit")) k->ssec = gl_ci(v, "starttls");
        else if (gl_ci(key, "imap_zertifikat")) { if (sl(v) == 64 && hex_ein(v, k->ifp)) k->ipin = 1; }
        else if (gl_ci(key, "smtp_zertifikat")) { if (sl(v) == 64 && hex_ein(v, k->sfp)) k->spin = 1; }
    }
    if (ako < 0 || ako >= nko) ako = 0;
}

static int oauth_anmelden(konto_t* k);
static int oauth_art_raten(const konto_t* k);
/* Konten bearbeiten (eigener Bildschirm). */
#define NF 8
static void konten_dialog(void) {
    static char fb[NF][100];
    static const char* const LABEL[NF] = { "Name (Absender)", "E-Mail-Adresse", "Benutzername", "Kennwort", "IMAP-Server", "IMAP-Port", "SMTP-Server", "SMTP-Port" };
    ed_t ed[NF]; int sel = nko ? ako : -1, fok = 0, preset_i = 0, geaendert = 0;
    static konto_t arbeit[MAXK]; int na = nko;
    for (int i = 0; i < nko; i++) arbeit[i] = KO[i];
    if (na == 0) { memset(&arbeit[0], 0, sizeof arbeit[0]); arbeit[0].iport = 993; arbeit[0].sport = 465; na = 1; sel = 0; fok = 1; }
    #define AUTOFUELLEN() do { int pi = preset_von_adresse(fb[1]); if (pi >= 0 && !fb[4][0]) { konto_t t = arbeit[sel]; preset_anwenden(&t, pi); arbeit[sel].isec = t.isec; arbeit[sel].ssec = t.ssec; sc(fb[4], t.ihost, 100); fb[5][0] = 0; sz(fb[5], t.iport, 100); sc(fb[6], t.shost, 100); fb[7][0] = 0; sz(fb[7], t.sport, 100); \
                      for (int i = 4; i < 8; i++) ed_setzen(&ed[i], fb[i], i == 5 || i == 7 ? 6 : 96, 0); if (!fb[2][0]) { sc(fb[2], fb[1], 100); ed_setzen(&ed[2], fb[2], 96, 0); } if (!fb[0][0]) { sc(fb[0], PRE[pi].name, 100); ed_setzen(&ed[0], fb[0], 48, 0); } } } while (0)
    #define LADEN() do { if (sel >= 0) { konto_t* k = &arbeit[sel]; char pt[16]; \
        sc(fb[0], k->name, 100); sc(fb[1], k->adr, 100); sc(fb[2], k->user, 100); sc(fb[3], k->pass, 100); sc(fb[4], k->ihost, 100); pt[0] = 0; sz(pt, k->iport, 16); sc(fb[5], pt, 100); \
        sc(fb[6], k->shost, 100); pt[0] = 0; sz(pt, k->sport, 16); sc(fb[7], pt, 100); } else for (int i = 0; i < NF; i++) fb[i][0] = 0; \
        for (int i = 0; i < NF; i++) ed_setzen(&ed[i], fb[i], i == 3 ? 64 : (i == 5 || i == 7 ? 6 : (i == 0 ? 48 : 96)), i == 3); } while (0)
    #define SICHERN() do { if (sel >= 0) { konto_t* k = &arbeit[sel]; \
        if (sl(fb[4]) != sl(k->ihost) || !gl_ci(fb[4], k->ihost) || zahl_aus(fb[5]) != k->iport) k->ipin = 0; \
        if (sl(fb[6]) != sl(k->shost) || !gl_ci(fb[6], k->shost) || zahl_aus(fb[7]) != k->sport) k->spin = 0; \
        sc(k->name, fb[0], sizeof k->name); sc(k->adr, fb[1], sizeof k->adr); sc(k->user, fb[2], sizeof k->user); sc(k->pass, fb[3], sizeof k->pass); \
        sc(k->ihost, fb[4], sizeof k->ihost); k->iport = zahl_aus(fb[5]); sc(k->shost, fb[6], sizeof k->shost); k->sport = zahl_aus(fb[7]); } } while (0)
    LADEN();
    for (;;) {
        gfx_fill_rect(win, 0, 0, VW, klient_h, C_GRAU);
        txt(12, 10, "Konten", COLOR_BLACK);
        gfx_fill_rect(win, 12, 34, 196, 8 * 18 + 4, COLOR_WHITE); rahmen_ein(12, 34, 196, 8 * 18 + 4);
        for (int i = 0; i < na; i++) {
            if (i == sel) gfx_fill_rect(win, 14, 36 + i * 18, 192, 18, C_BLAU);
            txtn(18, 37 + i * 18, arbeit[i].name[0] ? arbeit[i].name : (arbeit[i].adr[0] ? arbeit[i].adr : "(neu)"), 22, i == sel ? COLOR_WHITE : COLOR_BLACK);
        }
        knopf(12, 34 + 8 * 18 + 12, 96, "Neu", na < MAXK); knopf(112, 34 + 8 * 18 + 12, 96, "Entfernen", sel >= 0);
        for (int i = 0; i < NF; i++) {
            int y = 34 + i * 30;
            txt(212, y + 2, LABEL[i], COLOR_BLACK);
            if (sel >= 0) feld_zeichnen(370, y, i == 5 || i == 7 ? 80 : 400, &ed[i], i == fok);
            if (sel >= 0 && (i == 5 || i == 7)) knopf(462, y - 2, 130, (i == 5 ? arbeit[sel].isec : arbeit[sel].ssec) ? "STARTTLS" : "TLS direkt", 1);
        }
        if (sel >= 0) {
            const char* ng = ng_von_adresse(fb[1]); int pi = preset_von_adresse(fb[1]);
            int y = 34 + NF * 30 + 4;
            if (ng) { txt(232, y, "Hinweis:", COLOR_RED); txtn(232, y + 16, ng, 70, COLOR_RED); }
            else if (pi >= 0 && PRE[pi].info[0]) { txt(232, y, PRE[pi].info, C_BLAU); }
            if (!ng && sl(fb[4]) && fb[3][0]) txt(232, y + 34, "Das Kennwort wird unverschluesselt in C:\\EMAIL.CFG gespeichert.", COLOR_BLACK);
            if (!ng && sl(fb[4]) && !fb[3][0]) txt(232, y + 34, "Ohne gespeichertes Kennwort wird beim Verbinden danach gefragt.", COLOR_BLACK);
            const char* zt = arbeit[sel].ipin || arbeit[sel].spin ? "Fuer dieses Konto sind eigene Zertifikate (Fingerabdruck) gespeichert." : "";
            txt(232, y + 52, zt, COLOR_BLACK);
        }
        txt(12, klient_h - 130, "Verbindungen laufen nur verschluesselt: TLS direkt (IMAP 993, SMTP 465) oder STARTTLS (IMAP 143, SMTP 587).", COLOR_BLACK);
        txt(12, klient_h - 112, "Eine Verbindung ohne Verschluesselung gibt es nicht. OAuth2: Google und Microsoft (Knopf).", COLOR_BLACK);
        int by = klient_h - 40;
        knopf(232, by - 34, 290, sel >= 0 && arbeit[sel].oref[0] ? "Anmeldung (OAuth2) entfernen" : (sel >= 0 && oauth_art_raten(&arbeit[sel]) ? "Mit Microsoft anmelden (OAuth2)" : "Mit Google anmelden (OAuth2)"), sel >= 0);
        knopf(232, by, 150, "Anbieter waehlen", sel >= 0); knopf(388, by, 176, "Zertifikate vergessen", sel >= 0); knopf(VW - 12 - 96 - 8 - 110, by, 110, "Abbrechen", 1); knopf(VW - 12 - 96, by, 96, "Fertig", 1);
        struct event e; if (!ev_holen(&e)) return;
        int gibt_ende = 0, gibt_abbruch = 0;
        if (e.type == EVT_KEY) {
            int c = e.param1;
            if (c == 27) gibt_abbruch = 1;
            else if (sel >= 0 && c == '\t') {
                if (fok == 1) AUTOFUELLEN();
                fok = (fok + ((modifiers() & MOD_SHIFT) ? NF - 1 : 1)) % NF;
            }
            else if (sel >= 0 && c == '\n') { if (fok == 1) AUTOFUELLEN(); if (fok < NF - 1) fok++; else gibt_ende = 1; }
            else if (sel >= 0) {
                if (ed_taste(&ed[fok], c, 0) == 1) {
                    geaendert = 1;
                    if (fok == 5 || fok == 7) { int pt = zahl_aus(fb[fok]); int* sec = fok == 5 ? &arbeit[sel].isec : &arbeit[sel].ssec;
                        if (pt == 993 || pt == 465) *sec = 0; else if (pt == 143 || pt == 587 || pt == 1143 || pt == 1025) *sec = 1; }
                }
            }
        } else if (e.type == EVT_CLICK) {
            int cx = e.param1, cy = e.param2;
            for (int i = 0; i < na; i++) if (im_rechteck(cx, cy, 14, 36 + i * 18, 192, 18)) { SICHERN(); sel = i; LADEN(); fok = 0; }
            if (na < MAXK && wg_knopf_getroffen(12, 34 + 8 * 18 + 12, 96, WG_KNOPF_H, cx, cy)) { SICHERN(); memset(&arbeit[na], 0, sizeof arbeit[na]); arbeit[na].iport = 993; arbeit[na].sport = 465; sel = na++; LADEN(); fok = 1; geaendert = 1; }
            if (sel >= 0 && wg_knopf_getroffen(112, 34 + 8 * 18 + 12, 96, WG_KNOPF_H, cx, cy)) {
                for (int i = sel; i < na - 1; i++) arbeit[i] = arbeit[i + 1];
                na--; if (sel >= na) sel = na - 1; LADEN(); geaendert = 1;
            }
            if (sel >= 0 && fok == 1 && !im_rechteck(cx, cy, 370, 34 + 1 * 30, 400, 20)) AUTOFUELLEN();
            if (sel >= 0) for (int i = 0; i < NF; i++) if (im_rechteck(cx, cy, 370, 34 + i * 30, i == 5 || i == 7 ? 80 : 400, 20)) {
                fok = i; int w = i == 5 || i == 7 ? 80 : 400; int sicht = (w - 8) / 8; int von = ed[i].c > sicht - 1 ? ed[i].c - (sicht - 1) : 0;
                int c = (cx - 374) / 8 + von; if (c < 0) c = 0; if (c > ed[i].n) c = ed[i].n; ed_klick(&ed[i], c);
            }
            if (sel >= 0 && wg_knopf_getroffen(232, by, 150, WG_KNOPF_H, cx, cy)) {
                SICHERN(); konto_t* k = &arbeit[sel];
                { int cur = -1; for (int i = 0; i < NPRE; i++) if (gl_ci(PRE[i].ih, k->ihost)) cur = i;
                  int pa = preset_von_adresse(k->adr);
                  preset_i = (cur < 0 && pa >= 0) ? pa : (cur + 1) % NPRE; }
                preset_anwenden(k, preset_i);
                if (!k->name[0]) sc(k->name, PRE[preset_i].name, sizeof k->name);
                if (!k->user[0]) sc(k->user, k->adr, sizeof k->user);
                LADEN(); geaendert = 1;
            }
            if (sel >= 0 && wg_knopf_getroffen(232, by - 34, 290, WG_KNOPF_H, cx, cy)) {
                SICHERN(); konto_t* k = &arbeit[sel];
                if (k->oref[0]) { k->oref[0] = 0; k->oid[0] = 0; k->osecret[0] = 0; geaendert = 1; }
                else {
                    int pa = preset_von_adresse(k->adr);
                    if (oauth_anmelden(k)) {
                        if (!k->ihost[0] && !k->shost[0]) { int gi = pa >= 0 ? pa : 0; if (pa < 0) for (int q = 0; q < NPRE; q++) if (gl_ci(PRE[q].ih, "imap.gmail.com")) gi = q; preset_anwenden(k, gi); }
                        geaendert = 1;
                    }
                }
                LADEN();
            }
            if (sel >= 0 && wg_knopf_getroffen(462, 34 + 5 * 30 - 2, 130, WG_KNOPF_H, cx, cy)) { arbeit[sel].isec = !arbeit[sel].isec; geaendert = 1; }
            if (sel >= 0 && wg_knopf_getroffen(462, 34 + 7 * 30 - 2, 130, WG_KNOPF_H, cx, cy)) { arbeit[sel].ssec = !arbeit[sel].ssec; geaendert = 1; }
            if (sel >= 0 && wg_knopf_getroffen(388, by, 176, WG_KNOPF_H, cx, cy)) { arbeit[sel].ipin = arbeit[sel].spin = 0; geaendert = 1; }
            if (wg_knopf_getroffen(VW - 12 - 96 - 8 - 110, by, 110, WG_KNOPF_H, cx, cy)) gibt_abbruch = 1;
            if (wg_knopf_getroffen(VW - 12 - 96, by, 96, WG_KNOPF_H, cx, cy)) gibt_ende = 1;
        }
        if (gibt_abbruch) {
            if (!geaendert) return;
            const char* z[1] = { "Die Aenderungen an den Konten werden verworfen." };
            int d = dlg("Konten", z, 1, 0, "Verwerfen", "Zurueck"); if (d != 0) return;
        }
        if (gibt_ende) {
            SICHERN();
            int ok = 1;
            for (int i = 0; i < na; i++) {
                konto_t* k = &arbeit[i]; int pa = preset_von_adresse(k->adr);
                if (pa >= 0 && !k->ihost[0] && !k->shost[0]) { preset_anwenden(k, pa); if (!k->name[0]) sc(k->name, PRE[pa].name, sizeof k->name); }
                if (!k->user[0] && k->adr[0]) sc(k->user, k->adr, sizeof k->user);
            }
            for (int i = 0; i < na && ok; i++) {
                if (!arbeit[i].adr[0] || !arbeit[i].ihost[0] || !arbeit[i].shost[0] || arbeit[i].iport <= 0 || arbeit[i].sport <= 0 || arbeit[i].iport > 65535 || arbeit[i].sport > 65535) {
                    sel = i; LADEN(); ok = 0;
                    hinweis("Konten", "Adresse, IMAP-Server, SMTP-Server und beide Ports muessen ausgefuellt sein.", "");
                }
                if (ok && !arbeit[i].user[0]) sc(arbeit[i].user, arbeit[i].adr, sizeof arbeit[i].user);
                if (ok && !arbeit[i].name[0]) sc(arbeit[i].name, arbeit[i].adr, sizeof arbeit[i].name);
            }
            if (ok) for (int i = 0; i < na && ok; i++) {
                konto_t* k = &arbeit[i]; const char* pr = 0;
                if (k->iport == 25 || k->iport == 465 || k->iport == 587) pr = "Der IMAP-Port ist ein SMTP-Port (25, 465 oder 587). Unter IMAP erwartet der Server meist 993 (TLS direkt) oder 143 (STARTTLS).";
                else if (k->sport == 993 || k->sport == 143 || k->sport == 995 || k->sport == 110) pr = "Der SMTP-Port ist ein Port fuer den Postempfang (993, 143, 995 oder 110). Unter SMTP erwartet der Server meist 465 (TLS direkt) oder 587 (STARTTLS).";
                else if (gl_ci(k->ihost, k->shost) == 0 && k->ihost[0] && enth_ci(k->ihost, "smtp") && !enth_ci(k->shost, "smtp")) pr = "Beim IMAP-Server steht ein Name mit \"smtp\", beim SMTP-Server nicht. Sind die beiden Server vertauscht?";
                if (pr) {
                    sel = i; LADEN();
                    const char* z[2] = { pr, "Die Angaben koennen trotzdem gespeichert werden." };
                    int d = dlg("Konten", z, 2, 0, "Trotzdem speichern", "Zurueck");
                    if (d != 0) ok = 0;
                }
            }
            if (!ok) continue;
            for (int i = 0; i < na; i++) KO[i] = arbeit[i];
            nko = na; if (ako >= nko) ako = nko ? nko - 1 : 0;
            if (sel >= 0) ako = sel;
            for (int i = 0; i < MAXK; i++) sitz_pass[i][0] = 0;
            konfig_schreiben();
            return;
        }
    }
    #undef AUTOFUELLEN
    #undef LADEN
    #undef SICHERN
}

/* ───────── Netz: Verbindungen, Zustand ───────── */
typedef struct { int h; } nc_t;
static nc_t nci = { -1 }, ncs = { -1 };
static ml_tr TI, TS;
static ml_imap SI;
static ml_smtp SM;
static int imap_ok, imap_gewaehlt;
static uint32_t busy_t0; static int op_abbruch;
static char verb_fehler[260];

static void status_zeichnen(void) {
    int y = klient_h - STAT_H;
    gfx_fill_rect(win, 0, y, VW, STAT_H, C_GRAU); gfx_draw_line(win, 0, y, VW - 1, y, COLOR_WHITE);
    if (busy_text[0]) {
        char t[200]; t[0] = 0; sa(t, busy_text, sizeof t); sa(t, "  (", sizeof t); sz(t, (long)((uint32_t)sys_get_ticks() - busy_t0) / 100, sizeof t); sa(t, " s)  Esc = Abbrechen", sizeof t);
        txtn(6, y + 4, t, 96, COLOR_BLACK);
    } else if (status[0]) {
        txtn(6, y + 4, status, 96, status_fehler ? COLOR_RED : COLOR_BLACK);
    }
}
static void busy_start(const char* t) { sc(busy_text, t, sizeof busy_text); busy_t0 = (uint32_t)sys_get_ticks(); op_abbruch = 0; }
static void busy_ende(void) { busy_text[0] = 0; }

/* Waehrend einer Netzoperation: Ereignisse bedienen (Schliessen, Esc), Statusleiste auffrischen. 1 = abbrechen */
static int net_tick(void) {
    struct event e; int abb = 0;
    while (evt_poll(&e)) {
        if (e.type == EVT_CLOSE) { g_schliessen = 1; abb = 1; }
        else if (e.type == EVT_KEY && e.param1 == 27) abb = 1;
        else if (e.type == EVT_REDRAW) { grund_zeichnen(); }
        else if (e.type == EVT_CLICK || e.type == EVT_MOVE) { mx_ = e.param1; my_ = e.param2; }
    }
    status_zeichnen();
    sys_sleep(3);
    if (abb) op_abbruch = 1;
    return op_abbruch;
}
static int nc_senden(void* c, const void* b, int n) { int r = netz_senden(((nc_t*)c)->h, b, n); return r; }
static int nc_lesen(void* c, void* b, int m) { if (m > 16384) m = 16384; int r = netz_lesen(((nc_t*)c)->h, b, m); return r < 0 ? -1 : r; }
static int nc_warten(void* c) { (void)c; return net_tick(); }
static uint32_t nc_jetzt(void* c) { (void)c; return (uint32_t)sys_get_ticks() * 10u; }
static void tr_vorbereiten(ml_tr* t, nc_t* c) { memset(t, 0, sizeof *t); t->senden = nc_senden; t->lesen = nc_lesen; t->warten = nc_warten; t->jetzt = nc_jetzt; t->c = c; t->timeout_ms = 45000; }

/* Fehlerfenster: kurzer Satz, technische Einzelheiten hinter "Details >>" */
static void fehler_zeigen(const char* titel, const char* kurz, const char* details) {
    const char* z[1] = { kurz };
    if (!details || !details[0]) { dlg(titel, z, 1, 0, "OK", 0); return; }
    int r = dlg(titel, z, 1, 0, "OK", "Details >>");
    if (r != 0) return;
    const char* zz[5]; char tmp[4][90]; int nz = 0, p = 0, dn = sl(details);
    while (p < dn && nz < 4) { int k = dn - p; if (k > 80) k = 80; for (int i = 0; i < k; i++) tmp[nz][i] = details[p + i]; tmp[nz][k] = 0; zz[nz] = tmp[nz]; nz++; p += k; }
    dlg("Details", zz, nz, 0, "OK", 0);
}

static uint32_t ipv4_aus(const char* s) {
    uint32_t b[4]; int n = 0, i = 0;
    while (n < 4) {
        if (s[i] < '0' || s[i] > '9') return 0;
        uint32_t v = 0; int d = 0; while (s[i] >= '0' && s[i] <= '9') { v = v * 10 + (uint32_t)(s[i] - '0'); i++; if (++d > 3) return 0; }
        if (v > 255) return 0; b[n++] = v;
        if (n < 4) { if (s[i] != '.') return 0; i++; }
    }
    if (s[i]) return 0;
    return b[0] | (b[1] << 8) | (b[2] << 16) | (b[3] << 24);     /* Byte 0 = erstes Oktett */
}
static int tls_aufbau(const char* host, int port, const uint8_t* pin, uint32_t ip, uint8_t* fp, int pruef) {
    int r = -1;
    for (int v = 0; v < 25; v++) {
        r = pruef == 2 ? netz_klartext_start(ip, port, ip ? 0 : host) : pruef ? netz_verbinden_pruef_start(port, host) : netz_verbinden_start(ip, port, pin, ip ? 0 : host);
        if (r != -4) break;
        if (net_tick()) return -100;
        sys_sleep(200);
    }
    if (r < 0) { sc(verb_fehler, r == -4 ? "Das Netz ist gerade mit einer anderen Verbindung beschaeftigt." : "Die Verbindung konnte nicht gestartet werden.", sizeof verb_fehler); return -1; }
    for (;;) {
        int s = netz_verbinden_status(fp, op_abbruch);
        if (s != -9) return (op_abbruch && s < 0) ? -100 : s;
        net_tick();
    }
}
static void fehler_von(int h, int pruef, const char* host, int port) {
    char t[260]; t[0] = 0;
    if (h == -3) sc(t, "Keine Netzwerk-Adresse gesetzt (Systemsteuerung Netzwerk oder DHCP).", sizeof t);
    else if (h == -5) { sa(t, "Der Name \"", sizeof t); sa(t, host, sizeof t); sa(t, "\" konnte nicht aufgeloest werden.", sizeof t); }
    else {
        int art = pruef ? (netz_fehler() & 255) : 1;
        sa(t, host, sizeof t); sa(t, ":", sizeof t); sz(t, port, sizeof t);
        if (art == 1 || !pruef) sa(t, pruef ? ": TCP-Verbindung nicht moeglich (Server oder Port nicht erreichbar)." : ": Verbindung fehlgeschlagen (Server nicht erreichbar, kein TLS oder falsches Zertifikat).", sizeof t);
        else if (art == 3) sa(t, ": kein TLS (Handshake fehlgeschlagen).", sizeof t);
        else if (art == 4) sa(t, ": keine Antwort.", sizeof t);
        else if (art == 5) sa(t, ": nicht genug Speicher fuer die Verbindung.", sizeof t);
        else if (art == 6) sa(t, ": alle Verbindungsplaetze sind belegt.", sizeof t);
        else sa(t, ": Verbindung fehlgeschlagen.", sizeof t);
    }
    sc(verb_fehler, t, sizeof verb_fehler);
}
/* Fragt, ob dem Zertifikat vertraut werden soll. flags = Zertifikats-Flags (0 = IP-Adresse ohne Namenspruefung) */
static int zert_frage(const char* host, int flags, const uint8_t* fp, const char* was) {
    char z0[100], z1[100], z2[100], z3[100]; const char* z[6]; int nz = 0;
    z0[0] = 0; sa(z0, was, sizeof z0); sa(z0, "-Server ", sizeof z0); sa(z0, host, sizeof z0); sa(z0, ":", sizeof z0);
    z[nz++] = z0;
    if (!flags) z[nz++] = "Fuer eine IP-Adresse gibt es keine Namenspruefung; das Zertifikat kann nicht geprueft werden.";
    else {
        if (flags & 1) z[nz++] = "Das Zertifikat ist abgelaufen.";
        if (flags & 4) { z1[0] = 0; sa(z1, "Der Name im Zertifikat passt nicht zu \"", sizeof z1); sa(z1, host, sizeof z1); sa(z1, "\".", sizeof z1); z[nz++] = z1; }
        if (flags & 8) z[nz++] = "Der Aussteller des Zertifikats ist nicht bekannt.";
        if (flags & 0x200) z[nz++] = "Das Zertifikat ist noch nicht gueltig.";
        if (nz == 1) z[nz++] = "Das Zertifikat konnte nicht geprueft werden.";
    }
    z2[0] = 0; sc(z2, "Bei \"Vertrauen\" wird dieser Fingerabdruck im Konto gespeichert; danach wird nur noch er geprueft.", sizeof z2);
    z3[0] = 0; sc(z3, "Fingerabdruck (SHA-256) des Zertifikats:", sizeof z3);
    z[nz++] = z2; z[nz++] = z3;
    return dlg("Zertifikat nicht pruefbar", z, nz, fp, "Vertrauen", "Abbrechen");
}
/* Handle >= 0, sonst < 0 (verb_fehler gesetzt; -100 = abgebrochen). *pin/fp gehoeren dem Konto; *geaendert = 1, wenn sie sich aenderten. */
static int verbinden(const char* host, int port, uint8_t* fp, int* pin, const char* was, int* geaendert) {
    uint32_t ip = ipv4_aus(host);
    for (int runde = 0; runde < 3; runde++) {
        uint8_t gm[32]; int h;
        if (*pin) {
            h = tls_aufbau(host, port, fp, ip, gm, 0);
            if (h >= 0 || h == -100) return h;
            if (h == -2) {
                const char* z[5] = { "Das Zertifikat des Servers weicht vom gespeicherten Fingerabdruck ab.", "Das kann ein erneuertes Zertifikat sein oder eine andere Gegenstelle als beim letzten Mal.",
                                     "Bei \"Vertrauen\" wird der neue Fingerabdruck gespeichert:", 0, 0 };
                int r = dlg("Zertifikat hat sich geaendert", z, 3, gm, "Vertrauen", "Abbrechen");
                if (r == 1) { memcpy(fp, gm, 32); *geaendert = 1; continue; }
                sc(verb_fehler, "Verbindung abgebrochen: Das Zertifikat weicht vom gespeicherten ab.", sizeof verb_fehler); return -100;
            }
            fehler_von(h, 0, host, port); return -1;
        }
        if (ip) {
            h = tls_aufbau(host, port, 0, ip, gm, 0);
            if (h < 0) { if (h == -100) return h; fehler_von(h, 0, host, port); return -1; }
            netz_schliessen(h);
            if (zert_frage(host, 0, gm, was) == 1) { memcpy(fp, gm, 32); *pin = 1; *geaendert = 1; continue; }
            sc(verb_fehler, "Verbindung abgebrochen.", sizeof verb_fehler); return -100;
        }
        h = tls_aufbau(host, port, 0, 0, gm, 1);
        if (h >= 0 || h == -100) return h;
        int f = netz_fehler();
        if ((f & 255) == 2) {
            int h2 = tls_aufbau(host, port, 0, 0, gm, 0);
            if (h2 >= 0) {
                netz_schliessen(h2);
                if (zert_frage(host, f >> 8, gm, was) == 1) { memcpy(fp, gm, 32); *pin = 1; *geaendert = 1; continue; }
                sc(verb_fehler, "Verbindung abgebrochen: Zertifikat nicht akzeptiert.", sizeof verb_fehler); return -100;
            }
            if (h2 == -100) return h2;
        }
        fehler_von(h, 1, host, port); return -1;
    }
    sc(verb_fehler, "Verbindung nicht zustande gekommen.", sizeof verb_fehler);
    return -1;
}

/* ───────── STARTTLS ─────────
 * Erst nur TCP (Klartext, nur die Begruessung und STARTTLS), dann TLS auf derselben Verbindung. Die Entscheidung ueber das Zertifikat
 * faellt im Handshake (Rueckruf st_cb, vom Protokoll aufgerufen):
 *   - Konto hat einen gespeicherten Fingerabdruck, oder der Server ist eine IP-Adresse: Handshake ohne Kettenpruefung, Fingerabdruck wird
 *     verglichen, bei Abweichung/Erstkontakt gefragt;
 *   - sonst Kette + Hostname. Scheitert das am Zertifikat, wird die Sitzung noch einmal im Messmodus aufgebaut und dann gefragt. */
typedef struct { const char* host; int port; uint8_t* fp; int* pin; const char* was; int* geaendert; nc_t* nc; ml_tr* tr; int messen, erneut, abbruch, flags; } st_t;
static st_t st_ctx;
static int hoch_aufbau(int h, int pruef, const char* host, uint8_t* fp) {
    int r = -1;
    for (int v = 0; v < 25; v++) {
        r = netz_hochstufen_start(h, pruef, 0, host);
        if (r != -4) break;
        if (net_tick()) return -100;
        sys_sleep(200);
    }
    if (r < 0) { sc(verb_fehler, "Die Umstellung auf TLS konnte nicht gestartet werden.", sizeof verb_fehler); return -1; }
    for (;;) {
        int s = netz_verbinden_status(fp, op_abbruch);
        if (s != -9) return (op_abbruch && s < 0) ? -100 : s;
        net_tick();
    }
}
static int st_cb(void* c) {
    (void)c; st_t* S = &st_ctx; uint8_t gm[32]; memset(gm, 0, sizeof gm);
    uint32_t ip = ipv4_aus(S->host);
    int messen = *S->pin || ip || S->messen;
    int h = S->nc->h;
    int r = hoch_aufbau(h, messen ? 0 : 1, S->host, gm);
    if (r < 0) {
        S->nc->h = -1;                                   /* der Kernel hat die Verbindung bei Fehlern schon geschlossen */
        if (r == -100) { S->abbruch = 1; sc(S->tr->fehler, "Abgebrochen.", sizeof S->tr->fehler); return -1; }
        if (!messen && (netz_fehler() & 255) == 2) { S->erneut = 1; S->flags = netz_fehler() >> 8; }
        fehler_von(r, !messen, S->host, S->port);
        sc(S->tr->fehler, verb_fehler, sizeof S->tr->fehler);
        return -1;
    }
    if (!messen) return 0;                               /* Kette und Name geprueft */
    if (*S->pin) {
        if (memcmp(gm, S->fp, 32) == 0) return 0;
        const char* z[5] = { "Das Zertifikat des Servers weicht vom gespeicherten Fingerabdruck ab.", "Das kann ein erneuertes Zertifikat sein oder eine andere Gegenstelle als beim letzten Mal.",
                             "Bei \"Vertrauen\" wird der neue Fingerabdruck gespeichert:", 0, 0 };
        if (dlg("Zertifikat hat sich geaendert", z, 3, gm, "Vertrauen", "Abbrechen") == 1) { memcpy(S->fp, gm, 32); *S->geaendert = 1; return 0; }
    } else {
        if (zert_frage(S->host, ip ? 0 : S->flags, gm, S->was) == 1) { memcpy(S->fp, gm, 32); *S->pin = 1; *S->geaendert = 1; return 0; }
    }
    netz_schliessen(S->nc->h); S->nc->h = -1; S->abbruch = 1;
    sc(S->tr->fehler, "Verbindung abgebrochen: Zertifikat nicht akzeptiert.", sizeof S->tr->fehler);
    return -1;
}
/* Handle (nur TCP) oder < 0 (verb_fehler gesetzt; -100 = abgebrochen). tr ist danach fuer STARTTLS vorbereitet. */
static int verbinden_st(const char* host, int port, uint8_t* fp, int* pin, const char* was, int* geaendert, ml_tr* tr, nc_t* nc, int messen) {
    uint8_t gm[32]; memset(gm, 0, sizeof gm);
    int h = tls_aufbau(host, port, 0, ipv4_aus(host), gm, 2);
    if (h < 0) { if (h != -100) fehler_von(h, 0, host, port); return h == -100 ? -100 : -1; }
    nc->h = h; tr_vorbereiten(tr, nc);
    tr->starttls = 1; tr->hochstufen = st_cb;
    int erneut_alt = st_ctx.erneut, flags_alt = st_ctx.flags;
    memset(&st_ctx, 0, sizeof st_ctx);
    st_ctx.host = host; st_ctx.port = port; st_ctx.fp = fp; st_ctx.pin = pin; st_ctx.was = was; st_ctx.geaendert = geaendert; st_ctx.nc = nc; st_ctx.tr = tr; st_ctx.messen = messen;
    if (messen) st_ctx.flags = flags_alt;
    (void)erneut_alt;
    return h;
}

/* ───────── Google-Anmeldung (OAuth2, XOAUTH2) ─────────
 * Ablauf: Der Browser oeffnet die Google-Anmeldeseite; die Weiterleitung nach http://127.0.0.1 wird vom System abgefangen (kein
 * lauschender Anschluss). Mit dem Code wird bei oauth2.googleapis.com ein Aktualisierungs-Token geholt, das im Konto steht.
 * Vor jeder Verbindung wird daraus ein kurzlebiges Zugriffstoken; IMAP/SMTP melden sich damit per XOAUTH2 an.
 * Gebraucht wird ein OAuth-Client (Typ "Desktop-App") aus der eigenen Google Cloud Console. */
#define MS_HOST "login.microsoftonline.com"
#define MS_TOKEN "/consumers/oauth2/v2.0/token"
#define MS_SCOPE "https://outlook.office.com/IMAP.AccessAsUser.All https://outlook.office.com/SMTP.Send offline_access"
static int oauth_art_raten(const konto_t* k) {
    if (enth_ci(k->ihost, "outlook") || enth_ci(k->ihost, "office365") || enth_ci(k->ihost, "hotmail")) return 1;
    int pi = preset_von_adresse(k->adr); if (pi >= 0 && gl_ci(PRE[pi].name, "Outlook.com")) return 1;
    return 0;
}
static char o_tok[MAXK][600]; static uint32_t o_ab[MAXK]; static char o_pw[620];
static void urlkod(char* d, int cap, const char* s) {
    int n = sl(d);
    for (; *s && n < cap - 4; s++) {
        uint8_t c = (uint8_t)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') d[n++] = (char)c;
        else { d[n++] = '%'; d[n++] = HEXZ[c >> 4]; d[n++] = HEXZ[c & 15]; }
    }
    d[n] = 0;
}
static void urldek(char* d, int cap, const char* s, int len) {
    int n = 0;
    for (int i = 0; i < len && n < cap - 1; i++) {
        if (s[i] == '%' && i + 2 < len + 0 + 1 && ml_hex((uint8_t)s[i + 1]) >= 0 && ml_hex((uint8_t)s[i + 2]) >= 0) { d[n++] = (char)(ml_hex((uint8_t)s[i + 1]) * 16 + ml_hex((uint8_t)s[i + 2])); i += 2; }
        else if (s[i] == '+') d[n++] = ' ';
        else d[n++] = s[i];
    }
    d[n] = 0;
}
/* Wert von name=... in einer Adresse/einem Formular (? oder & davor), URL-dekodiert. 1 = gefunden */
static int abfrage_wert(const char* url, const char* name, char* out, int cap) {
    int nl = sl(name);
    for (const char* p = url; *p; p++) {
        if ((p == url || p[-1] == '?' || p[-1] == '&') && beg_ci(p, name) && p[nl] == '=') {
            const char* v = p + nl + 1; int l = 0; while (v[l] && v[l] != '&' && v[l] != '#') l++;
            urldek(out, cap, v, l); return 1;
        }
    }
    out[0] = 0; return 0;
}
/* Zeichenkette oder Zahl zu "key" in einem JSON-Text. 1 = gefunden */
static int json_wert(const char* j, const char* key, char* out, int cap) {
    char k[48]; k[0] = '"'; k[1] = 0; sa(k, key, sizeof k); sa(k, "\"", sizeof k);
    const char* p = enth_ci(j, k); if (!p) { out[0] = 0; return 0; }
    p += sl(k); while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') { out[0] = 0; return 0; }
    p++; while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    int n = 0;
    if (*p == '"') { p++; while (*p && *p != '"' && n < cap - 1) { if (*p == '\\' && p[1]) p++; out[n++] = *p++; } }
    else while (*p && *p != ',' && *p != '}' && *p != ' ' && *p != '\r' && *p != '\n' && n < cap - 1) out[n++] = *p++;
    out[n] = 0; return 1;
}
/* HTTPS-POST (HTTP/1.0, Verbindung wird vom Server geschlossen). 1 = Antwort gelesen (Status in *status), 0 = Fehler (verb_fehler), -100 = abgebrochen */
static int https_post(const char* host, const char* pfad, const char* body, char* out, int cap, int* status) {
    uint8_t fp[32]; int pin = 0, gea = 0; memset(fp, 0, sizeof fp);
    int h = verbinden(host, 443, fp, &pin, "Google", &gea);
    if (h < 0) return h == -100 ? -100 : 0;
    nc_t c; c.h = h; ml_tr t; tr_vorbereiten(&t, &c);
    char kopf[420]; kopf[0] = 0; sa(kopf, "POST ", sizeof kopf); sa(kopf, pfad, sizeof kopf); sa(kopf, " HTTP/1.0\r\nHost: ", sizeof kopf); sa(kopf, host, sizeof kopf);
    sa(kopf, "\r\nContent-Type: application/x-www-form-urlencoded\r\nAccept: application/json\r\nConnection: close\r\nContent-Length: ", sizeof kopf); sz(kopf, sl(body), sizeof kopf); sa(kopf, "\r\n\r\n", sizeof kopf);
    if (ml_tr_text(&t, kopf) || ml_tr_text(&t, body)) { netz_schliessen(h); sc(verb_fehler, t.fehler[0] ? t.fehler : "Senden fehlgeschlagen.", sizeof verb_fehler); return 0; }
    int n = 0;
    for (;;) { int b = ml_tr_byte(&t); if (b < 0) break; if (n < cap - 1) out[n++] = (char)b; }
    out[n] = 0; netz_schliessen(h);
    if (t.abbruch) return -100;
    *status = 0; if (n > 12 && beg_ci(out, "HTTP/")) { const char* sp = out; while (*sp && *sp != ' ') sp++; *status = zahl_aus(sp + 1); }
    if (!*status) { sc(verb_fehler, t.fehler[0] ? t.fehler : "Keine Antwort von Google.", sizeof verb_fehler); return 0; }
    return 1;
}
static const char* json_koerper(const char* a) { const char* p = enth_ci(a, "\r\n\r\n"); return p ? p + 4 : a; }
static void google_fehler(const char* titel, const char* kurz, const char* antwort) {
    char e[100], d[160], det[300]; det[0] = 0;
    const char* j = json_koerper(antwort);
    if (json_wert(j, "error", e, sizeof e)) { sa(det, e, sizeof det); }
    if (json_wert(j, "error_description", d, sizeof d)) { sa(det, ": ", sizeof det); sa(det, d, sizeof det); }
    if (!det[0]) sa(det, antwort, sizeof det);
    fehler_zeigen(titel, kurz, det);
}
static uint32_t o_zufall = 0;
static void o_zufall_text(char* d, int n) {
    static const char Z[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~";
    o_zufall ^= (uint32_t)sys_get_ticks() * 2654435761u + 0x9E3779B9u;
    for (int i = 0; i < n; i++) { o_zufall = o_zufall * 1664525u + 1013904223u + (uint32_t)sys_get_ticks(); d[i] = Z[(o_zufall >> 16) % (sizeof Z - 1)]; }
    d[n] = 0;
}
/* Zugriffstoken fuer das aktive Konto bereithalten; liefert "\x01token" oder 0 */
static const char* oauth_token_holen(void) {
    konto_t* k = &KO[ako]; uint32_t jetzt = (uint32_t)sys_get_ticks();
    if (!(o_tok[ako][0] && (int32_t)(o_ab[ako] - jetzt) > 6000)) {
        busy_start("Hole Zugriffstoken von Google ...");
        static char body[700], ant[3000];
        body[0] = 0; sa(body, "grant_type=refresh_token&client_id=", sizeof body); urlkod(body, sizeof body, k->oid);
        if (k->osecret[0]) { sa(body, "&client_secret=", sizeof body); urlkod(body, sizeof body, k->osecret); }
        if (k->oart) { sa(body, "&scope=", sizeof body); urlkod(body, sizeof body, MS_SCOPE); }
        sa(body, "&refresh_token=", sizeof body); urlkod(body, sizeof body, k->oref);
        int st = 0, r = k->oart ? https_post(MS_HOST, MS_TOKEN, body, ant, sizeof ant, &st) : https_post("oauth2.googleapis.com", "/token", body, ant, sizeof ant, &st);
        busy_ende();
        if (r == -100) { melde_f("Abgebrochen."); return 0; }
        if (r != 1) { fehler_zeigen(k->oart ? "Microsoft-Anmeldung" : "Google-Anmeldung", "Die Verbindung zum Anmeldedienst ist nicht zustande gekommen.", verb_fehler); return 0; }
        const char* j = json_koerper(ant); char tok[600], ex[16];
        if (st != 200 || !json_wert(j, "access_token", tok, sizeof tok) || !tok[0]) {
            google_fehler(k->oart ? "Microsoft-Anmeldung" : "Google-Anmeldung", "Der Anbieter hat kein Zugriffstoken ausgegeben. Moeglicherweise ist die Anmeldung abgelaufen oder widerrufen; sie laesst sich im Konten-Fenster erneuern.", ant);
            return 0;
        }
        { char nrt[200]; if (json_wert(j, "refresh_token", nrt, sizeof nrt) && nrt[0] && !gl_ci(nrt, k->oref)) { sc(k->oref, nrt, sizeof k->oref); konfig_schreiben(); } }
        int s = 3000; if (json_wert(j, "expires_in", ex, sizeof ex) && zahl_aus(ex) > 60) s = zahl_aus(ex);
        sc(o_tok[ako], tok, sizeof o_tok[ako]); o_ab[ako] = jetzt + (uint32_t)s * 100u;
    }
    o_pw[0] = 1; o_pw[1] = 0; sa(o_pw, o_tok[ako], sizeof o_pw);
    return o_pw;
}
/* Anmeldung bei Google fuer ein Konto (im Konten-Fenster). 1 = Aktualisierungs-Token gespeichert */
static int oauth_anmelden(konto_t* k) {
    if (!k->adr[0]) { hinweis("Anmeldung", "Zuerst die E-Mail-Adresse eintragen.", ""); return 0; }
    int ms = oauth_art_raten(k);
    const char* tit = ms ? "Microsoft-Anmeldung" : "Google-Anmeldung";
    const char* redir = ms ? "http://localhost:8765/" : "http://127.0.0.1:8765/";
    const char* fang = ms ? "http://localhost" : "http://127.0.0.1";
    if (!k->oid[0] || (!ms && !k->osecret[0])) {
        const char* zg[4] = { "Die Anmeldung braucht einen OAuth-Client aus der eigenen Google Cloud Console:", "Typ \"Desktop-App\", Bereich https://mail.google.com/ (Gmail-API/IMAP).",
                              "Client-ID und Client-Secret werden gleich abgefragt und im Konto gespeichert.", "Ohne eigenen Client gibt es diese Anmeldung nicht." };
        const char* zm[4] = { "Die Anmeldung braucht eine App-Registrierung im eigenen Azure-Portal (Microsoft Entra):", "Konten: auch persoenliche Microsoft-Konten; Plattform \"Mobil/Desktop\", Weiterleitung http://localhost;",
                              "oeffentlicher Client (kein Secret). Die Anwendungs-(Client-)ID wird gleich abgefragt und im Konto gespeichert.", "Ohne eigene Registrierung gibt es diese Anmeldung nicht." };
        if (dlg(tit, ms ? zm : zg, 4, 0, "Weiter", "Abbrechen") != 0) return 0;
    }
    if (dlg_eingabe(tit, ms ? "Anwendungs-(Client-)ID:" : "Client-ID:", k->oid, sizeof k->oid, 0) != 1 || !k->oid[0]) return 0;
    if (!ms) { if (dlg_eingabe(tit, "Client-Secret:", k->osecret, sizeof k->osecret, 1) != 1 || !k->osecret[0]) return 0; }
    else k->osecret[0] = 0;
    static char url[1100], erg[2300], state[24], ver[64], ant[3000], body[1100];
    o_zufall_text(state, 20); o_zufall_text(ver, 60);
    url[0] = 0; sa(url, ms ? "https://login.microsoftonline.com/consumers/oauth2/v2.0/authorize?response_type=code&response_mode=query&client_id=" : "https://accounts.google.com/o/oauth2/v2/auth?response_type=code&client_id=", sizeof url); urlkod(url, sizeof url, k->oid);
    sa(url, "&redirect_uri=", sizeof url); urlkod(url, sizeof url, redir);
    sa(url, "&scope=", sizeof url); urlkod(url, sizeof url, ms ? MS_SCOPE : "https://mail.google.com/");
    if (!ms) sa(url, "&access_type=offline&prompt=consent", sizeof url);
    sa(url, "&state=", sizeof url); sa(url, state, sizeof url);
    sa(url, "&code_challenge_method=plain&code_challenge=", sizeof url); sa(url, ver, sizeof url);
    sa(url, "&login_hint=", sizeof url); urlkod(url, sizeof url, k->adr);
    oauth_ende();
    if (oauth_start(url, fang) != 0) { hinweis(tit, "Der Browser konnte nicht geoeffnet werden.", ""); return 0; }
    busy_start("Warte auf die Anmeldung im Browser");
    int r = -1;
    uint32_t t0 = (uint32_t)sys_get_ticks();
    for (;;) {
        r = oauth_ergebnis(erg, sizeof erg);
        if (r >= 0) break;
        if (net_tick()) { oauth_ende(); busy_ende(); melde_f("Abgebrochen."); return 0; }
        if ((uint32_t)sys_get_ticks() - t0 > 60000u) { oauth_ende(); busy_ende(); hinweis(tit, "Es kam innerhalb von 10 Minuten keine Antwort von der Anmeldeseite.", ""); return 0; }
    }
    oauth_ende();
    char code[1100], st2[40], fe[160];
    if (abfrage_wert(erg, "error", fe, sizeof fe)) { busy_ende(); hinweis(tit, "Der Anbieter hat die Anmeldung nicht abgeschlossen:", fe); return 0; }
    abfrage_wert(erg, "state", st2, sizeof st2);
    if (!abfrage_wert(erg, "code", code, sizeof code) || !code[0] || !gl_ci(st2, state)) { busy_ende(); hinweis(tit, "Die Antwort der Anmeldeseite enthielt keinen passenden Code.", ""); return 0; }
    busy_start("Hole Token ...");
    body[0] = 0; sa(body, "grant_type=authorization_code&code=", sizeof body); urlkod(body, sizeof body, code);
    sa(body, "&client_id=", sizeof body); urlkod(body, sizeof body, k->oid);
    if (!ms) { sa(body, "&client_secret=", sizeof body); urlkod(body, sizeof body, k->osecret); }
    else { sa(body, "&scope=", sizeof body); urlkod(body, sizeof body, MS_SCOPE); }
    sa(body, "&redirect_uri=", sizeof body); urlkod(body, sizeof body, redir); sa(body, "&code_verifier=", sizeof body); sa(body, ver, sizeof body);
    int stt = 0; r = ms ? https_post(MS_HOST, MS_TOKEN, body, ant, sizeof ant, &stt) : https_post("oauth2.googleapis.com", "/token", body, ant, sizeof ant, &stt);
    busy_ende();
    if (r == -100) { melde_f("Abgebrochen."); return 0; }
    if (r != 1) { fehler_zeigen(tit, "Die Verbindung zum Anmeldedienst ist nicht zustande gekommen.", verb_fehler); return 0; }
    const char* j = json_koerper(ant); char rt[200];
    if (stt != 200 || !json_wert(j, "refresh_token", rt, sizeof rt) || !rt[0]) {
        google_fehler(tit, stt == 200 ? "Der Anbieter hat kein Aktualisierungs-Token ausgegeben." : "Der Anbieter hat den Code nicht angenommen.", ant);
        return 0;
    }
    k->oart = ms;
    sc(k->oref, rt, sizeof k->oref); k->pass[0] = 0;
    if (!k->user[0]) sc(k->user, k->adr, sizeof k->user);
    for (int i = 0; i < MAXK; i++) { o_tok[i][0] = 0; o_ab[i] = 0; }
    melde("Anmeldung gespeichert.");
    return 1;
}

/* Kennwort des aktiven Kontos; fragt, wenn keins gespeichert ist. 0 = abgebrochen */
static const char* pass_holen(void) {
    konto_t* k = &KO[ako];
    if (k->oref[0]) return oauth_token_holen();
    if (k->pass[0]) return k->pass;
    if (sitz_pass[ako][0]) return sitz_pass[ako];
    char q[200]; q[0] = 0; sa(q, "Kennwort fuer ", sizeof q); sa(q, k->user, sizeof q); sa(q, " (", sizeof q); sa(q, k->ihost, sizeof q); sa(q, "):", sizeof q);
    char b[64]; b[0] = 0;
    if (dlg_eingabe("Kennwort", q, b, sizeof b, 1) != 1 || !b[0]) return 0;
    sc(sitz_pass[ako], b, 64); return sitz_pass[ako];
}

/* ───────── IMAP-Sitzung ───────── */
static ml_ordner OR[64]; static int nor, ord_sel = -1, ord_papier = -1, ord_gesendet = -1, ord_posteingang = 0, ist_gmail;
static int nk, sel, lscroll, erste_seq, exists_n, such_modus; static char such_text[100];

static void trennen(void) {
    if (nci.h >= 0) { netz_schliessen(nci.h); nci.h = -1; }
    imap_ok = 0; imap_gewaehlt = 0;
}
static int ist_name(const char* n, const char* const* liste) { for (int i = 0; liste[i]; i++) if (gl_ci(n, liste[i])) return 1; return 0; }
static const char* const N_PAPIER[] = { "Trash", "Papierkorb", "Deleted Items", "Deleted Messages", "INBOX.Trash", "INBOX.Papierkorb", "[Gmail]/Trash", "[Gmail]/Papierkorb", "Geloeschte Elemente", 0 };
static const char* const N_GESENDET[] = { "Sent", "Gesendet", "INBOX.Sent", "INBOX.Gesendet", "Sent Items", "Sent Messages", "Gesendete Elemente", "Gesendete Objekte", "[Gmail]/Sent Mail", "[Gmail]/Gesendet", 0 };

static void imap_fehler(const char* kurz, const char* roh) { busy_ende(); fehler_zeigen("E-Mail", kurz, roh); }
static int imap_verbinden(void) {
    if (imap_ok) return 1;
    if (nko == 0) return 0;
    konto_t* k = &KO[ako];
    const char* pw = pass_holen(); if (!pw) return 0;
    char t[140]; t[0] = 0; sa(t, "Verbinde mit ", sizeof t); sa(t, k->ihost, sizeof t); sa(t, " ...", sizeof t);
    busy_start(t);
    int geaendert = 0, flags_merk = 0;
    for (int v = 0;; v++) {
        int h;
        if (k->isec) h = verbinden_st(k->ihost, k->iport, k->ifp, &k->ipin, "IMAP", &geaendert, &TI, &nci, v);
        else { h = verbinden(k->ihost, k->iport, k->ifp, &k->ipin, "IMAP", &geaendert); if (h >= 0) { nci.h = h; tr_vorbereiten(&TI, &nci); } }
        if (v > 0) st_ctx.flags = flags_merk;
        if (h < 0) { if (geaendert) konfig_schreiben(); if (h != -100) imap_fehler("Die Verbindung zum IMAP-Server ist nicht zustande gekommen.", verb_fehler); else { busy_ende(); melde_f("Abgebrochen."); } return 0; }
        busy_start("Melde an ...");
        if (ml_imap_start(&SI, &TI, ab_p, AB_N)) break;
        if (k->isec && st_ctx.abbruch) { trennen(); busy_ende(); melde_f("Abgebrochen."); if (geaendert) konfig_schreiben(); return 0; }
        flags_merk = st_ctx.flags;
        int erneut = k->isec && st_ctx.erneut && v == 0;
        trennen();
        if (erneut) continue;
        if (geaendert) konfig_schreiben();
        {
            const char* m = k->isec ? "Die Verbindung zum IMAP-Server mit STARTTLS ist nicht zustande gekommen." : "Der Server hat nicht wie ein IMAP-Server geantwortet.";
            if (SI.fehler[0]=='2' && SI.fehler[1]=='2' && SI.fehler[2]=='0') m = "Auf dem IMAP-Port hat sich ein SMTP-Server gemeldet (Begruessung 220). Moeglicherweise sind Server oder Port bei IMAP und SMTP vertauscht.";
            else if (beg_ci(SI.fehler, "+OK")) m = "Auf dem IMAP-Port hat sich ein POP3-Server gemeldet (Begruessung +OK). Moeglicherweise ist der Port falsch.";
            imap_fehler(m, SI.fehler);
        }
        return 0;
    }
    if (geaendert) konfig_schreiben();
    int r = ml_imap_anmelden(&SI, k->user, pw);
    if (r != 1) {
        trennen(); sitz_pass[ako][0] = 0; o_ab[ako] = 0; o_tok[ako][0] = 0;
        imap_fehler(r == 0 ? "Der Server hat die Anmeldung abgelehnt." : "Die Verbindung wurde bei der Anmeldung unterbrochen.", SI.fehler);
        return 0;
    }
    ist_gmail = enth_ci(SI.caps, "X-GM-EXT-1") != 0;
    busy_start("Lade Ordnerliste ...");
    nor = ml_imap_ordner(&SI, OR, 64);
    if (nor <= 0) { int n0 = nor; trennen(); nor = 0; imap_fehler(n0 == 0 ? "Der Server meldet keine Ordner." : "Die Ordnerliste konnte nicht geladen werden.", SI.fehler); return 0; }
    ord_papier = ord_gesendet = -1; ord_posteingang = 0;
    for (int i = 0; i < nor; i++) {
        if (OR[i].attr & ML_A_NOSELECT) continue;
        if ((OR[i].attr & ML_A_INBOX) || gl_ci(OR[i].name, "INBOX")) ord_posteingang = i;
        if ((OR[i].attr & ML_A_TRASH) && ord_papier < 0) ord_papier = i;
        if ((OR[i].attr & ML_A_SENT) && ord_gesendet < 0) ord_gesendet = i;
    }
    for (int i = 0; i < nor; i++) {
        if (OR[i].attr & ML_A_NOSELECT) continue;
        if (ord_papier < 0 && ist_name(OR[i].name, N_PAPIER)) ord_papier = i;
        if (ord_gesendet < 0 && ist_name(OR[i].name, N_GESENDET)) ord_gesendet = i;
    }
    imap_ok = 1; imap_gewaehlt = 0; busy_ende();
    return 1;
}
static void kopf_sortieren(void) {
    for (int i = 1; i < nk; i++) { ml_kopf t = kopf[i]; int j = i - 1; while (j >= 0 && kopf[j].uid > t.uid) { kopf[j + 1] = kopf[j]; j--; } kopf[j + 1] = t; }
}
/* Verbindung + gewaehlten Ordner sicherstellen */
static int imap_bereit(void) {
    if (!imap_verbinden()) return 0;
    if (!imap_gewaehlt && ord_sel >= 0) {
        busy_start("Oeffne Ordner ...");
        int r = ml_imap_waehlen(&SI, OR[ord_sel].name);
        busy_ende();
        if (r != 1) { if (r < 0) trennen(); imap_fehler("Der Ordner liess sich nicht oeffnen.", SI.fehler[0] ? SI.fehler : TI.fehler); return 0; }
        imap_gewaehlt = 1;
    }
    return 1;
}

/* ───────── Nachricht (Lesebereich) ───────── */
static int m_gek8;
static ml_nachricht M; static int m_ok, m_di = -1, rl_n, rl_scroll; static char m_quelle[260];
static void nachricht_leeren(void) { m_ok = 0; m_di = -1; rl_n = 0; rl_scroll = 0; m_quelle[0] = 0; memset(&M, 0, sizeof M); }
static void nachricht_zeigen_roh(int gekuerzt) {
    memset(&M, 0, sizeof M);
    ml_nachricht_lesen(raw_p, raw_n, &M, txt_p, TXT_N, scr_p, SCR_N);
    if (M.text_n < TXT_N) txt_p[M.text_n] = 0;
    m_gek8 = gekuerzt;
    m_ok = 1;
    rl_n = umbruch(M.text, (int)M.text_n, RCOLS, zl_st, LINES_MAX); rl_scroll = 0;
}
static void liste_laden(int mehr);
static int kopf_von_di(int di) { return nk - 1 - di; }

static void ordner_oeffnen(int idx) {
    if (idx < 0 || idx >= nor) return;
    if (OR[idx].attr & ML_A_NOSELECT) { melde_f("Dieser Eintrag ist nur ein Sammelordner."); return; }
    if (!imap_verbinden()) return;
    ord_sel = idx; imap_gewaehlt = 0; such_modus = 0; nachricht_leeren();
    liste_laden(0);
}
/* mehr = 0: neueste laden; 1: aeltere vor die vorhandenen */
static void liste_laden(int mehr) {
    if (ord_sel < 0) return;
    for (int versuch = 0; versuch < 2; versuch++) {
        if (!imap_bereit()) return;
        busy_start("Lade Nachrichten ...");
        if (!mehr || !imap_gewaehlt) { int r = ml_imap_waehlen(&SI, OR[ord_sel].name); if (r != 1) { if (r < 0) { trennen(); continue; } imap_fehler("Der Ordner liess sich nicht oeffnen.", SI.fehler); return; } imap_gewaehlt = 1; }
        else { /* Anzahl auffrischen */ int r = ml_imap_waehlen(&SI, OR[ord_sel].name); if (r != 1) { if (r < 0) { trennen(); continue; } imap_fehler("Der Ordner liess sich nicht oeffnen.", SI.fehler); return; } }
        exists_n = (int)SI.exists;
        char set[40];
        if (!mehr) {
            such_modus = 0;
            if (exists_n <= 0) { nk = 0; sel = -1; lscroll = 0; erste_seq = 1; busy_ende(); return; }
            int lo = exists_n > 150 ? exists_n - 149 : 1;
            set[0] = 0; sz(set, lo, sizeof set); sa(set, ":", sizeof set); sz(set, exists_n, sizeof set);
            int n = ml_imap_kopfzeilen(&SI, set, 0, kopf, KOPF_MAX);
            if (n == -1) { trennen(); continue; }
            if (n < 0) { imap_fehler("Die Nachrichtenliste konnte nicht geladen werden.", SI.fehler); return; }
            nk = n; kopf_sortieren(); erste_seq = nk ? (int)kopf[0].seq : lo; sel = nk ? 0 : -1; lscroll = 0;
        } else {
            if (erste_seq <= 1) { busy_ende(); melde("Es gibt keine aelteren Nachrichten in diesem Ordner."); return; }
            if (nk >= KOPF_MAX - 160) { busy_ende(); melde_f("Mehr Nachrichten passen nicht in die Liste."); return; }
            int hi = erste_seq - 1, lo = hi > 150 ? hi - 149 : 1;
            set[0] = 0; sz(set, lo, sizeof set); sa(set, ":", sizeof set); sz(set, hi, sizeof set);
            int n = ml_imap_kopfzeilen(&SI, set, 0, kopf + nk, KOPF_MAX - nk);
            if (n == -1) { trennen(); continue; }
            if (n < 0) { imap_fehler("Die aelteren Nachrichten konnten nicht geladen werden.", SI.fehler); return; }
            nk += n; kopf_sortieren(); erste_seq = lo;
            /* aeltere Eintraege liegen hinten in der Anzeige: die Anzeige-Indizes der vorhandenen bleiben */
        }
        busy_ende(); return;
    }
}
static void suche_ausfuehren(const char* text) {
    if (ord_sel < 0) return;
    for (int versuch = 0; versuch < 2; versuch++) {
        if (!imap_bereit()) return;
        busy_start("Suche auf dem Server ...");
        static char uids[1400];
        int n = ml_imap_suchen(&SI, text, uids, sizeof uids, 150);
        if (n == -1) { trennen(); continue; }
        if (n < 0) { imap_fehler("Die Suche wurde vom Server abgelehnt.", SI.fehler); return; }
        if (n == 0) { busy_ende(); melde("Nichts gefunden."); return; }
        int r = ml_imap_kopfzeilen(&SI, uids, 1, kopf, KOPF_MAX);
        if (r == -1) { trennen(); continue; }
        if (r < 0) { imap_fehler("Die Treffer konnten nicht geladen werden.", SI.fehler); return; }
        nk = r; kopf_sortieren(); sel = nk ? 0 : -1; lscroll = 0; such_modus = 1; sc(such_text, text, sizeof such_text); nachricht_leeren();
        busy_ende();
        char t[80]; t[0] = 0; sz(t, nk, sizeof t); sa(t, " Treffer.", sizeof t); melde(t);
        return;
    }
}
/* Nachricht di (Anzeigeindex) vom Server holen und anzeigen */
static void nachricht_laden(int di) {
    if (di < 0 || di >= nk) return;
    ml_kopf* K = &kopf[kopf_von_di(di)];
    for (int versuch = 0; versuch < 2; versuch++) {
        if (!imap_bereit()) return;
        busy_start("Lade Nachricht ...");
        const uint8_t* raw; size_t rn; int gek = 0;
        int r = ml_imap_holen(&SI, K->uid, 26u << 20, &raw, &rn, &gek);
        if (r == -1) { trennen(); continue; }
        if (r != 1) { imap_fehler("Die Nachricht konnte nicht geholt werden.", SI.fehler); return; }
        if (rn > RAW_N) rn = RAW_N;
        memcpy(raw_p, raw, rn); raw_n = rn;
        nachricht_zeigen_roh(gek); m_di = di; m_quelle[0] = 0;
        if (!(K->flags & ML_F_SEEN)) { if (ml_imap_flags(&SI, K->uid, 1, "\\Seen") == 1) K->flags |= ML_F_SEEN; }
        busy_ende();
        return;
    }
}

/* ───────── Dateien ───────── */
static int datei_lesen(const char* pfad, uint8_t* ziel, size_t max, size_t* n) {
    struct dir_eintrag st;
    if (file_stat(pfad, &st) != 0) return -1;
    if (st.groesse > max) return -2;
    int fd = file_open(pfad); if (fd < 0) return -1;
    size_t got = 0;
    while (got < st.groesse) { int r = file_read(fd, ziel + got, st.groesse - got > 65536 ? 65536 : st.groesse - got); if (r <= 0) break; got += (size_t)r; }
    file_close(fd);
    if (got != st.groesse) return -1;
    *n = got; return 0;
}
static int datei_schreiben(const char* pfad, const uint8_t* d, size_t n) {
    file_delete(pfad);
    if (file_create(pfad) != 0) return -1;
    int fd = file_open(pfad); if (fd < 0) return -1;
    size_t o = 0;
    while (o < n) { size_t k = n - o > 65536 ? 65536 : n - o; if (file_write(fd, d + o, k) != (int)k) { file_close(fd); return -1; } o += k; }
    file_close(fd);
    return 0;
}
/* Dateiname fuer FAT (8.3, Grossbuchstaben) aus beliebigem Namen */
static void name83(const char* in, char* out, int max) {
    int s = 0; for (int i = 0; in[i]; i++) if (in[i] == '/' || in[i] == '\\') s = i + 1;
    int dot = -1; for (int i = s; in[i]; i++) if (in[i] == '.') dot = i;
    char b[12], e[5]; int nb = 0, ne = 0;
    int ende = dot >= 0 ? dot : sl(in);
    for (int i = s; i < ende && nb < 8; i++) { int c = (uint8_t)in[i]; if (c >= 'a' && c <= 'z') c -= 32; if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) { if (c == ' ' || c == '.') c = '_'; else if (c >= 128) c = '_'; else continue; } b[nb++] = (char)c; }
    if (dot >= 0) for (int i = dot + 1; in[i] && ne < 3; i++) { int c = (uint8_t)in[i]; if (c >= 'a' && c <= 'z') c -= 32; if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) continue; e[ne++] = (char)c; }
    if (!nb) { sc(b, "ANHANG", 12); nb = 6; } else b[nb] = 0;
    b[nb] = 0; e[ne] = 0;
    sc(out, "C:\\", max); sa(out, b, max); if (ne) { sa(out, ".", max); sa(out, e, max); }
}
static void groesse_text(char* d, uint64_t n, int max) {
    d[0] = 0;
    if (n < 10240) { sz(d, (long)n, max); sa(d, " B", max); }
    else if (n < (10u << 20)) { sz(d, (long)(n >> 10), max); sa(d, " KB", max); }
    else { sz(d, (long)(n >> 20), max); sa(d, " MB", max); }
}

/* ───────── Hauptansicht: Zeichnen ───────── */
static int modus;           /* 0 = Postfach, 1 = Schreiben */
static int dirty, pend_load, fscroll;
static int drag_ziel, drag_versatz;

static int hat_nachricht(void) { return m_ok; }
static int a_auswahl(void) { return sel >= 0 && sel < nk; }
static int a_server(void) { return a_auswahl() && nko > 0; }
static int a_anhang(void) { return m_ok && M.n_anh > 0; }
static int a_suche(void) { return such_modus; }
static const lk_t KM[] = {
    { "Abrufen", 'r', MOD_STRG, 0, 0 }, { "Neu", 'n', MOD_STRG, 0, 0 },
    { "Antworten", 'a', MOD_STRG, 0, hat_nachricht }, { "Allen", 'e', MOD_STRG, 0, hat_nachricht }, { "Weiterleiten", 'w', MOD_STRG, 0, hat_nachricht },
    { "Loeschen", KEY_ENTF, 0, 0, a_server }, { "Ungelesen", 'u', MOD_STRG, 0, a_server },
    LK_TRENNER,
    { "Suchen", 'f', MOD_STRG, a_suche, 0 }, { "Mehr", 'm', MOD_STRG, 0, 0 },
    { "Anhaenge", 't', MOD_STRG, 0, a_anhang }, { "Speichern", 's', MOD_STRG, 0, hat_nachricht }, { "Oeffnen", 'o', MOD_STRG, 0, 0 },
    LK_TRENNER,
    { "Konten", 'k', MOD_STRG, 0, 0 }, { "Hilfe", KEY_F1, 0, 0, 0 },
};
#define NKM LK_N(KM)

static void haupt_zeichnen(void) {
    int y0 = lh;
    gfx_fill_rect(win, 0, 0, VW, klient_h, C_GRAU);
    leiste_zeichnen(win, KM, NKM, VW);
    /* Ordnerspalte */
    gfx_fill_rect(win, 0, y0, FW, AH, COLOR_WHITE); rahmen_ein(0, y0, FW, AH);
    {
        char t[100]; t[0] = 0; sc(t, nko ? (KO[ako].name[0] ? KO[ako].name : KO[ako].adr) : "(kein Konto)", sizeof t);
        gfx_fill_rect(win, 2, y0 + 2, FW - 4, 18, C_DUNKEL); txtn(6, y0 + 3, t, (FW - 16) / 8, COLOR_WHITE);
        int fz = (AH - 24) / 16;
        if (!imap_ok && nor == 0) { txtn(6, y0 + 28, nko ? "Nicht verbunden." : "Kein Konto:", 20, COLOR_DARK_GREY); txtn(6, y0 + 44, nko ? "Strg+R verbindet." : "Strg+K richtet", 20, COLOR_DARK_GREY); if (!nko) txtn(6, y0 + 60, "eines ein.", 20, COLOR_DARK_GREY); }
        for (int i = 0; i < fz && i + fscroll < nor; i++) {
            int fi = i + fscroll; int yy = y0 + 24 + i * 16;
            if (fi == ord_sel) gfx_fill_rect(win, 2, yy, FW - 4, 16, C_BLAU);
            uint32_t col = (fi == ord_sel) ? COLOR_WHITE : ((OR[fi].attr & ML_A_NOSELECT) ? COLOR_DARK_GREY : COLOR_BLACK);
            txtn(6, yy, OR[fi].anzeige, (FW - 12) / 8, col);
        }
    }
    /* Nachrichtenliste */
    gfx_fill_rect(win, LX, y0, LB, LKOPF, C_DUNKEL);
    txtn(LX + 18, y0 + 1, such_modus ? "Von  (Suchergebnis)" : "Von", 20, COLOR_WHITE); txt(LX + 18 + 160, y0 + 1, "Betreff", COLOR_WHITE); txt(LX + 18 + 160 + 288, y0 + 1, "Datum", COLOR_WHITE);
    gfx_fill_rect(win, LX, y0 + LKOPF, LB - SB, LZEILEN * LZ_H + 4, COLOR_WHITE); rahmen_ein(LX, y0 + LKOPF, LB - SB, LZEILEN * LZ_H + 4);
    for (int r = 0; r < LZEILEN; r++) {
        int di = lscroll + r; if (di >= nk) break;
        ml_kopf* K = &kopf[kopf_von_di(di)]; int yy = y0 + LKOPF + 2 + r * LZ_H;
        int ungelesen = !(K->flags & ML_F_SEEN);
        uint32_t fg = di == sel ? COLOR_WHITE : (ungelesen ? C_UNGEL : COLOR_BLACK);
        if (di == sel) gfx_fill_rect(win, LX + 2, yy, LB - SB - 4, LZ_H, C_BLAU);
        txt(LX + 4, yy, ungelesen ? "*" : (K->flags & ML_F_ANSWERED ? "<" : " "), fg);
        txtn(LX + 18, yy, K->von, 20, fg); txtn(LX + 18 + 160, yy, K->betreff, 35, fg); txtn(LX + 18 + 160 + 288, yy, K->datum, 17, fg);
    }
    wg_rollbalken_zeichnen(LX + LB - SB, y0 + LKOPF, LZEILEN * LZ_H + 4, nk, LZEILEN, lscroll);
    if (nk == 0) txt(LX + 10, y0 + LKOPF + 8, ord_sel >= 0 ? "Keine Nachrichten in diesem Ordner." : (nko ? "Strg+R ruft die Nachrichten ab." : ""), COLOR_DARK_GREY);
    /* Lesebereich */
    int ry = y0 + RY;
    gfx_fill_rect(win, LX, ry, LB, AH - RY, COLOR_WHITE); rahmen_ein(LX, ry, LB, AH - RY);
    if (m_ok) {
        int vx = LX + 78, vc = (LB - 78 - 8) / 8;
        txt(LX + 6, ry + 4, "Von:", C_DUNKEL); txtn(vx, ry + 4, M.von, vc, COLOR_BLACK);
        txt(LX + 6, ry + 20, "An:", C_DUNKEL); txtn(vx, ry + 20, M.an, vc, COLOR_BLACK);
        txt(LX + 6, ry + 36, "Datum:", C_DUNKEL); txtn(vx, ry + 36, M.datum, vc, COLOR_BLACK);
        txt(LX + 6, ry + 52, "Betreff:", C_DUNKEL); txtn(vx, ry + 52, M.betreff, vc, COLOR_BLACK);
        char t[200]; t[0] = 0;
        if (m_quelle[0]) { sa(t, "Datei: ", sizeof t); sa(t, m_quelle, sizeof t); txt(LX + 6, ry + 68, t, C_DUNKEL); }
        else if (M.n_anh > 0) {
            for (int i = 0; i < M.n_anh; i++) { if (i) sa(t, ", ", sizeof t); sa(t, M.anh[i].name[0] ? M.anh[i].name : "(ohne Namen)", sizeof t); }
            txt(LX + 6, ry + 68, "Anhang:", C_DUNKEL); txtn(vx, ry + 68, t, vc, C_BLAU);
        } else { if (M.ist_html) txt(LX + 6, ry + 68, "Der Text wurde aus HTML umgewandelt; Bilder und Layout werden nicht gezeigt.", C_DUNKEL); }
        gfx_draw_line(win, LX + 2, ry + RKOPF - 2, LX + LB - 3, ry + RKOPF - 2, C_DUNKEL);
        int by = ry + RKOPF;
        for (int r = 0; r < RZEILEN; r++) {
            int li = rl_scroll + r; if (li >= rl_n) break;
            int a = zl_st[li], e = (li + 1 < rl_n) ? zl_st[li + 1] : (int)M.text_n;
            while (e > a && (M.text[e - 1] == '\n' || M.text[e - 1] == '\r')) e--;
            char z[200]; int n = 0; for (int i = a; i < e && n < RCOLS && n < 190; i++) z[n++] = M.text[i];
            z[n] = 0;
            txtn(LX + 6, by + r * 16, z, RCOLS, z[0] == '>' ? C_ZITAT : COLOR_BLACK);
        }
        wg_rollbalken_zeichnen(LX + LB - SB - 2, by, (uint32_t)(RZEILEN * 16), rl_n, RZEILEN, rl_scroll);
        { const char* gt = m_gek8 ? "[Die Nachricht ist laenger als 26 MB; nur der Anfang wird gezeigt.]" : (M.gekuerzt & 1) ? "[Die Nachricht ist unvollstaendig: ihr Ende fehlt.]" : (M.gekuerzt & 2) ? "[Teile der Nachricht wurden wegen ihrer Groesse weggelassen.]" : 0;
          if (gt) txt(LX + 6, ry + AH - RY - 18, gt, COLOR_RED); }
    } else if (m_di >= 0 || sel >= 0) {
        txt(LX + 10, ry + 10, "Eine Nachricht auswaehlen (Enter oeffnet sie).", COLOR_DARK_GREY);
    }
    status_zeichnen();
    if (nko > 0 && !busy_text[0]) {
        char t[100]; t[0] = 0; sa(t, KO[ako].adr, sizeof t); if (ord_sel >= 0) { sa(t, "  |  ", sizeof t); sz(t, nk, sizeof t); sa(t, such_modus ? " Treffer" : " geladen", sizeof t); if (!such_modus) { sa(t, " von ", sizeof t); sz(t, exists_n, sizeof t); } }
        int n = sl(t); txtn(VW - n * 8 - 6, klient_h - STAT_H + 4, t, n, COLOR_BLACK);
    }
}

/* ───────── Schreiben ───────── */
#define C_TEXT_CAP (1 << 20)
static char c_an[256], c_cc[256], c_bcc[256], c_bet[200]; static char* c_text;
static ed_t ced[5]; static int cfok, cscroll;
static char c_antwort_id[200], c_refs[320];
static struct { char pfad[260]; char name[84]; uint32_t n; } c_anh[8]; static int c_nanh;
static int lhc;                                   /* Leistenhoehe im Schreiben-Modus */
#define CCOLS ((VW - 16 - SB - 8) / 8)
static int cl_st[8192];
static int a_cs(void) { return c_nanh > 0; }
static const lk_t KC[] = {
    { "Senden", '\n', MOD_STRG, 0, 0 }, LK_TRENNER, { "Anhang", 't', MOD_STRG, 0, 0 }, { "Anhang weg", 'd', MOD_STRG, 0, a_cs }, LK_TRENNER, { "Abbrechen", 27, 0, 0, 0 },
};
#define NKC LK_N(KC)
#define CFY(i) (lhc + 6 + (i) * 26)
#define CBODY_Y (lhc + 6 + 4 * 26 + 24)
#define CBODY_H (klient_h - STAT_H - CBODY_Y - 4)
#define CZEILEN (CBODY_H / 16)

static void schreiben_zeichnen(void) {
    gfx_fill_rect(win, 0, 0, VW, klient_h, C_GRAU);
    leiste_zeichnen(win, KC, NKC, VW);
    static const char* const L[4] = { "An:", "Cc:", "Bcc:", "Betreff:" };
    for (int i = 0; i < 4; i++) { txt(8, CFY(i) + 2, L[i], COLOR_BLACK); feld_zeichnen(80, CFY(i), VW - 88, &ced[i], cfok == i); }
    {   char t[300]; t[0] = 0; sa(t, "Anhaenge: ", sizeof t);
        if (!c_nanh) sa(t, "keine", sizeof t);
        for (int i = 0; i < c_nanh; i++) { char g[24]; groesse_text(g, c_anh[i].n, sizeof g); if (i) sa(t, ", ", sizeof t); sa(t, c_anh[i].name, sizeof t); sa(t, " (", sizeof t); sa(t, g, sizeof t); sa(t, ")", sizeof t); }
        txtn(8, CFY(4) - 2 + 2, t, (VW - 16) / 8, COLOR_BLACK);
    }
    int by = CBODY_Y;
    gfx_fill_rect(win, 8, by, VW - 16 - SB, CBODY_H, COLOR_WHITE); rahmen_ein(8, by, VW - 16 - SB, CBODY_H);
    ed_t* e = &ced[4];
    int nl = umbruch(e->b, e->n, CCOLS, cl_st, 8192);
    int cl = 0; for (int i = 0; i < nl; i++) if (cl_st[i] <= e->c) cl = i;
    if (cfok == 4) { if (cl < cscroll) cscroll = cl; if (cl >= cscroll + CZEILEN) cscroll = cl - CZEILEN + 1; }
    if (cscroll > nl - 1) cscroll = nl - 1; if (cscroll < 0) cscroll = 0;
    for (int r = 0; r < CZEILEN; r++) {
        int li = cscroll + r; if (li >= nl) break;
        int a = cl_st[li], en = li + 1 < nl ? cl_st[li + 1] : e->n;
        while (en > a && e->b[en - 1] == '\n') en--;
        char z[200]; int n = 0; for (int i = a; i < en && n < CCOLS && n < 190; i++) z[n++] = e->b[i]; z[n] = 0;
        txtn(12, by + 3 + r * 16, z, CCOLS, e->b[a] == '>' ? C_ZITAT : COLOR_BLACK);
        int s0 = 0, s1 = 0;
        if (cfok == 4 && ed_sel(e, &s0, &s1))
            for (int i = a; i < en && i - a < CCOLS && i - a < 190; i++)
                if (i >= s0 && i < s1) {
                    char g[2] = { (char)((unsigned char)e->b[i] < 32 ? ' ' : e->b[i]), 0 };
                    gfx_fill_rect(win, 12 + (i - a) * 8, by + 3 + r * 16, 8, 16, COLOR_NAVY);
                    gfx_draw_text(win, 12 + (i - a) * 8, by + 3 + r * 16, g, COLOR_WHITE);
                }
    }
    if (cfok == 4 && !ed_sel(e, &(int){0}, &(int){0}) && cl >= cscroll && cl < cscroll + CZEILEN) gfx_fill_rect(win, 12 + (e->c - cl_st[cl]) * 8, by + 3 + (cl - cscroll) * 16, 2, 16, COLOR_BLACK);
    wg_rollbalken_zeichnen(VW - 8 - SB, by, (uint32_t)CBODY_H, nl, CZEILEN, cscroll);
    status_zeichnen();
}

static void grund_zeichnen(void) { if (modus == 1) schreiben_zeichnen(); else haupt_zeichnen(); }

static void entwurf_leer(void) {
    c_an[0] = c_cc[0] = c_bcc[0] = c_bet[0] = 0; c_text[0] = 0; c_antwort_id[0] = 0; c_refs[0] = 0; c_nanh = 0;
    ed_setzen(&ced[0], c_an, sizeof c_an, 0); ed_setzen(&ced[1], c_cc, sizeof c_cc, 0); ed_setzen(&ced[2], c_bcc, sizeof c_bcc, 0);
    ed_setzen(&ced[3], c_bet, sizeof c_bet, 0); ed_setzen(&ced[4], c_text, C_TEXT_CAP, 0);
    cfok = 0; cscroll = 0;
}
static void zitat_anhaengen(const char* pre) {
    int cap = C_TEXT_CAP - 8;
    int n = sl(c_text);
    int p = 0, tn = (int)M.text_n;
    while (p < tn && n < cap - 4) {
        int e = p; while (e < tn && M.text[e] != '\n') e++;
        if (pre[0]) { c_text[n++] = '>'; c_text[n++] = ' '; if (M.text[p] == '>') n--; }
        for (int i = p; i < e && n < cap; i++) if (M.text[i] != '\r') c_text[n++] = M.text[i];
        c_text[n++] = '\n'; p = e + 1;
    }
    c_text[n] = 0;
}
/* art: 0 neu, 1 antworten, 2 allen antworten, 3 weiterleiten */
static void neue_nachricht(int art) {
    if (nko == 0) { melde_f("Zuerst ein Konto einrichten (Strg+K)."); return; }
    entwurf_leer();
    if (art > 0) {
        if (!m_ok) return;
        const char* pre = art == 3 ? "Fwd: " : "Re: ";
        if (!beg_ci(M.betreff, art == 3 ? "Fwd:" : "Re:") && !(art == 3 && beg_ci(M.betreff, "Weitergeleitet:"))) sa(c_bet, pre, sizeof c_bet);
        sa(c_bet, M.betreff, sizeof c_bet);
        if (art == 1 || art == 2) {
            sc(c_an, M.antwort_an[0] ? M.antwort_an : M.von, sizeof c_an);
            sc(c_antwort_id, M.msgid, sizeof c_antwort_id); sc(c_refs, M.references, sizeof c_refs);
            if (art == 2) {
                static char ad[24][128]; int n = ml_adressen(M.an, ad, 12); n += ml_adressen(M.cc, ad + n, 24 - n);
                for (int i = 0; i < n; i++) {
                    if (gl_ci(ad[i], KO[ako].adr)) continue;
                    int dup = 0; char ra[128]; ra[0] = 0;
                    { char tt[1][128]; if (ml_adressen(c_an, tt, 1) >= 1) sc(ra, tt[0], sizeof ra); }
                    if (gl_ci(ad[i], ra)) dup = 1;
                    if (dup) continue;
                    if (c_cc[0]) sa(c_cc, ", ", sizeof c_cc);
                    sa(c_cc, ad[i], sizeof c_cc);
                }
            }
            sc(c_text, "\n\nAm ", C_TEXT_CAP); sa(c_text, M.datum, C_TEXT_CAP); sa(c_text, " schrieb ", C_TEXT_CAP); sa(c_text, M.von, C_TEXT_CAP); sa(c_text, ":\n", C_TEXT_CAP);
            zitat_anhaengen("> ");
        } else {
            sc(c_text, "\n\n---------- Weitergeleitete Nachricht ----------\nVon: ", C_TEXT_CAP); sa(c_text, M.von, C_TEXT_CAP);
            sa(c_text, "\nDatum: ", C_TEXT_CAP); sa(c_text, M.datum, C_TEXT_CAP); sa(c_text, "\nBetreff: ", C_TEXT_CAP); sa(c_text, M.betreff, C_TEXT_CAP);
            sa(c_text, "\nAn: ", C_TEXT_CAP); sa(c_text, M.an, C_TEXT_CAP);
            if (M.n_anh > 0) { sa(c_text, "\n[Anhaenge der Originalnachricht sind nicht dabei:", C_TEXT_CAP); for (int i = 0; i < M.n_anh; i++) { sa(c_text, " ", C_TEXT_CAP); sa(c_text, M.anh[i].name, C_TEXT_CAP); } sa(c_text, "]", C_TEXT_CAP); }
            sa(c_text, "\n\n", C_TEXT_CAP);
            zitat_anhaengen("");
        }
        ed_setzen(&ced[0], c_an, sizeof c_an, 0); ed_setzen(&ced[1], c_cc, sizeof c_cc, 0); ed_setzen(&ced[3], c_bet, sizeof c_bet, 0);
        ed_setzen(&ced[4], c_text, C_TEXT_CAP, 0); ced[4].c = 0;
        cfok = art == 3 ? 0 : 4;
    }
    modus = 1; dirty = 1;
}
static void anhang_hinzu(void) {
    if (c_nanh >= 8) { melde_f("Mehr als 8 Anhaenge sind nicht moeglich."); return; }
    char p[260]; sc(p, "C:\\", sizeof p);
    int r = datei_dialog(win, VW, klient_h, 0, "Anhang waehlen", "", p);
    if (r < 0) { g_schliessen = 1; return; }
    if (r != 1) return;
    struct dir_eintrag st;
    if (file_stat(p, &st) != 0) { melde_f("Die Datei ist nicht lesbar."); return; }
    uint64_t summe = st.groesse; for (int i = 0; i < c_nanh; i++) summe += c_anh[i].n;
    if (summe > ATT_N) { melde_f("Die Anhaenge duerfen zusammen hoechstens 18 MB gross sein."); return; }
    sc(c_anh[c_nanh].pfad, p, 260);
    int s = 0; for (int i = 0; p[i]; i++) if (p[i] == '\\' || p[i] == '/') s = i + 1;
    sc(c_anh[c_nanh].name, p + s, 84); c_anh[c_nanh].n = st.groesse; c_nanh++;
}

/* ───────── Senden ───────── */
static void senden_ausfuehren(void) {
    konto_t* k = &KO[ako];
    static char empf[32][128]; int ne = 0;
    ne += ml_adressen(c_an, empf + ne, 32 - ne); ne += ml_adressen(c_cc, empf + ne, 32 - ne); ne += ml_adressen(c_bcc, empf + ne, 32 - ne);
    if (ne == 0) { hinweis("Senden", "Es ist keine gueltige Empfaengeradresse eingetragen (Feld An, Cc oder Bcc).", "Eine Adresse braucht ein @."); return; }
    if (!c_bet[0]) {
        const char* z[1] = { "Der Betreff ist leer." };
        if (dlg("Senden", z, 1, 0, "Trotzdem senden", "Zurueck") != 1) return;
    }
    /* Anhaenge einlesen */
    static ml_sende_anhang sa_[8]; size_t off = 0;
    for (int i = 0; i < c_nanh; i++) {
        size_t n = 0; int r = datei_lesen(c_anh[i].pfad, att_p + off, ATT_N - off, &n);
        if (r != 0) { char t[200]; t[0] = 0; sa(t, "Die Datei ", sizeof t); sa(t, c_anh[i].pfad, sizeof t); sa(t, r == -2 ? " ist zu gross." : " liess sich nicht lesen.", sizeof t); hinweis("Senden", t, ""); return; }
        sa_[i].name = c_anh[i].name; sa_[i].daten = att_p + off; sa_[i].n = n; off += n;
    }
    ml_entwurf E; memset(&E, 0, sizeof E);
    E.von_name = gl_ci(k->name, k->adr) ? "" : k->name; E.von_adr = k->adr; E.an = c_an; E.cc = c_cc; E.betreff = c_bet; E.text = c_text;
    E.antwort_msgid = c_antwort_id; E.references = c_refs; E.anh = sa_; E.n_anh = c_nanh;
    datum_zeit(&E.jahr, &E.mon, &E.tag, &E.std, &E.min, &E.sek);
    E.zufall = (uint32_t)sys_get_ticks() * 2654435761u + (uint32_t)(E.sek * 977 + E.min * 61);
    size_t len = ml_bauen(&E, out_p, OUT_N);
    if (!len) { hinweis("Senden", "Die Nachricht ist zu gross (Text und Anhaenge zusammen).", ""); return; }
    const char* pw = pass_holen(); if (!pw) return;
    char t[140]; t[0] = 0; sa(t, "Verbinde mit ", sizeof t); sa(t, k->shost, sizeof t); sa(t, " ...", sizeof t);
    busy_start(t);
    int geaendert = 0, r = -1, flags_merk = 0;
    for (int v = 0;; v++) {
        int h;
        if (k->ssec) h = verbinden_st(k->shost, k->sport, k->sfp, &k->spin, "SMTP", &geaendert, &TS, &ncs, v);
        else { h = verbinden(k->shost, k->sport, k->sfp, &k->spin, "SMTP", &geaendert); if (h >= 0) { ncs.h = h; tr_vorbereiten(&TS, &ncs); } }
        if (v > 0) st_ctx.flags = flags_merk;
        if (h < 0) { if (geaendert) konfig_schreiben(); busy_ende(); if (h != -100) fehler_zeigen("Senden", "Die Verbindung zum SMTP-Server ist nicht zustande gekommen.", verb_fehler); else melde_f("Senden abgebrochen."); return; }
        busy_start("Sende Nachricht ...");
        r = ml_smtp_senden(&SM, &TS, "win95os.local", k->user, pw, k->adr, empf, ne, out_p, len);
        if (r == 1 || !(k->ssec && st_ctx.erneut && v == 0 && !st_ctx.abbruch)) break;
        flags_merk = st_ctx.flags;
        if (ncs.h >= 0) { netz_schliessen(ncs.h); ncs.h = -1; }
    }
    if (geaendert) konfig_schreiben();
    if (k->ssec && st_ctx.abbruch) { if (ncs.h >= 0) { netz_schliessen(ncs.h); ncs.h = -1; } busy_ende(); melde_f("Senden abgebrochen."); return; }
    if (ncs.h >= 0) { netz_schliessen(ncs.h); ncs.h = -1; }
    busy_ende();
    if (r != 1) {
        char d[260]; d[0] = 0;
        if (r == 0) { sa(d, "Antwort des Servers (Code ", sizeof d); sz(d, SM.code, sizeof d); sa(d, "): ", sizeof d); sa(d, SM.fehler, sizeof d); }
        else sa(d, SM.fehler[0] ? SM.fehler : TS.fehler, sizeof d);
        if (r == 0 && SM.code == 535) { sitz_pass[ako][0] = 0; o_ab[ako] = 0; o_tok[ako][0] = 0; }
        fehler_zeigen("Senden", r == 0 ? "Der Server hat die Nachricht nicht angenommen." : "Die Verbindung wurde waehrend des Sendens unterbrochen; ob die Nachricht angekommen ist, ist nicht bekannt.", d);
        return;
    }
    const char* zusatz = "";
    if (ist_gmail && imap_ok) zusatz = " Gmail legt die Kopie unter Gesendet selbst ab.";
    else if (imap_ok && ord_gesendet >= 0) {
        busy_start("Lege Kopie unter Gesendet ab ...");
        int ar = ml_imap_ablegen(&SI, OR[ord_gesendet].name, "\\Seen", out_p, len);
        busy_ende();
        if (ar == -1) {   /* Verbindung inzwischen vom Server beendet (Leerlauf): einmal neu verbinden */
            trennen();
            if (imap_verbinden()) { busy_start("Lege Kopie unter Gesendet ab ..."); ar = ml_imap_ablegen(&SI, OR[ord_gesendet].name, "\\Seen", out_p, len); busy_ende(); if (ar == -1) trennen(); }
        }
        zusatz = ar == 1 ? " Kopie unter Gesendet abgelegt." : " Die Kopie unter Gesendet konnte nicht abgelegt werden.";
    } else zusatz = " Es wurde keine Kopie unter Gesendet abgelegt.";
    char m[200]; m[0] = 0; sa(m, "Gesendet an ", sizeof m); sz(m, ne, sizeof m); sa(m, ne == 1 ? " Empfaenger." : " Empfaenger.", sizeof m); sa(m, zusatz, sizeof m);
    melde(m);
    modus = 0; dirty = 1;
}

/* ───────── Aktionen im Postfach ───────── */
static void loeschen_ausfuehren(void) {
    if (!a_auswahl() || nko == 0 || m_quelle[0]) return;
    ml_kopf* K = &kopf[kopf_von_di(sel)];
    int endgueltig = ord_papier < 0 || ord_sel == ord_papier;
    char z0[160], z1[160]; z0[0] = 0; sa(z0, "Nachricht: ", sizeof z0); sa(z0, K->betreff[0] ? K->betreff : "(ohne Betreff)", sizeof z0);
    z1[0] = 0;
    if (endgueltig) sc(z1, ord_sel == ord_papier ? "Sie wird endgueltig vom Server geloescht." : "Es gibt keinen Papierkorb-Ordner; sie wird endgueltig vom Server geloescht.", sizeof z1);
    else { sa(z1, "Sie wird in den Ordner \"", sizeof z1); sa(z1, OR[ord_papier].anzeige, sizeof z1); sa(z1, "\" verschoben.", sizeof z1); }
    const char* z[2] = { z0, z1 };
    if (dlg("Loeschen", z, 2, 0, "Loeschen", "Abbrechen") != 1) return;
    for (int versuch = 0; versuch < 2; versuch++) {
        if (!imap_bereit()) return;
        busy_start("Loesche ...");
        int r = ml_imap_loeschen(&SI, K->uid, endgueltig ? 0 : OR[ord_papier].name);
        if (r == -1) { trennen(); continue; }
        busy_ende();
        if (r != 1) { fehler_zeigen("Loeschen", "Der Server hat das Loeschen abgelehnt.", SI.fehler); return; }
        nachricht_leeren();
        liste_laden(0);
        melde("Geloescht.");
        return;
    }
}
static void gelesen_umschalten(void) {
    if (!a_auswahl() || nko == 0 || m_quelle[0]) return;
    ml_kopf* K = &kopf[kopf_von_di(sel)];
    int war = (K->flags & ML_F_SEEN) != 0;
    for (int versuch = 0; versuch < 2; versuch++) {
        if (!imap_bereit()) return;
        busy_start("Setze Markierung ...");
        int r = ml_imap_flags(&SI, K->uid, war ? 0 : 1, "\\Seen");
        busy_ende();
        if (r == -1) { trennen(); continue; }
        if (r != 1) { fehler_zeigen("Markierung", "Der Server hat die Markierung abgelehnt.", SI.fehler); return; }
        if (war) K->flags &= (uint8_t)~ML_F_SEEN; else K->flags |= ML_F_SEEN;
        return;
    }
}
static void suchen_dialog(void) {
    if (nko == 0 || ord_sel < 0) { melde_f("Zuerst einen Ordner oeffnen (Strg+R)."); return; }
    if (such_modus) { such_modus = 0; nachricht_leeren(); liste_laden(0); return; }
    char b[100]; sc(b, such_text, sizeof b);
    int r = dlg_eingabe("Suchen", "Text in Absender, Betreff oder Nachricht (Suche auf dem Server):", b, sizeof b, 0);
    if (r == 1 && b[0]) suche_ausfuehren(b);
}
static void abrufen(void) {
    if (nko == 0) { melde_f("Kein Konto eingerichtet (Strg+K)."); return; }
    if (!imap_ok) {
        if (!imap_verbinden()) return;
        ordner_oeffnen(ord_posteingang);
        return;
    }
    if (ord_sel < 0) { ordner_oeffnen(ord_posteingang); return; }
    nachricht_leeren(); such_modus = 0; imap_gewaehlt = 0;
    liste_laden(0);
}
static void konto_wechseln(int neu) {
    if (neu < 0 || neu >= nko || neu == ako) return;
    trennen(); nor = 0; ord_sel = -1; nk = 0; sel = -1; lscroll = 0; such_modus = 0; nachricht_leeren(); ako = neu; fscroll = 0;
    konfig_schreiben();
    abrufen();
}
static void anhaenge_dialog(void) {
    if (!m_ok || M.n_anh == 0) return;
    int s = 0;
    for (;;) {
        grund_zeichnen();
        int w = 660, h = 70 + M.n_anh * 18 + 20, x0 = (VW - w) / 2, y0 = (klient_h - h) / 2; if (y0 < 4) y0 = 4;
        gfx_fill_rect(win, x0, y0, w, h, C_GRAU); gfx_draw_bevel(win, x0, y0, w, h, 1);
        gfx_fill_rect(win, x0 + 3, y0 + 3, w - 6, 20, C_BLAU); txt(x0 + 8, y0 + 5, "Anhaenge", COLOR_WHITE);
        gfx_fill_rect(win, x0 + 10, y0 + 30, w - 20, M.n_anh * 18 + 4, COLOR_WHITE); rahmen_ein(x0 + 10, y0 + 30, w - 20, M.n_anh * 18 + 4);
        for (int i = 0; i < M.n_anh; i++) {
            int yy = y0 + 32 + i * 18; if (i == s) gfx_fill_rect(win, x0 + 12, yy, w - 24, 18, C_BLAU);
            char g[24], t[200]; groesse_text(g, M.anh[i].rumpf_n * 3 / 4, sizeof g);
            t[0] = 0; sa(t, M.anh[i].name[0] ? M.anh[i].name : "(ohne Namen)", sizeof t); sa(t, "   ", sizeof t); sa(t, M.anh[i].typ, sizeof t); sa(t, "   ca. ", sizeof t); sa(t, g, sizeof t);
            txtn(x0 + 16, yy + 1, t, (w - 32) / 8, i == s ? COLOR_WHITE : COLOR_BLACK);
        }
        int by = y0 + h - 34;
        int kx_oe = x0 + w - 12 - 100 - 8 - 120 - 8 - 100;
        knopf(kx_oe, by, 100, "Oeffnen", 1);
        knopf(x0 + w - 12 - 120 - 8 - 100, by, 120, "Speichern", 1); knopf(x0 + w - 12 - 100, by, 100, "Schliessen", 1);
        struct event e; if (!ev_holen(&e)) return;
        int tun = 0;
        if (e.type == EVT_KEY) {
            if (e.param1 == 27) return;
            if (e.param1 == KEY_HOCH && s > 0) s--;
            else if (e.param1 == KEY_RUNTER && s < M.n_anh - 1) s++;
            else if (e.param1 == '\n' || e.param1 == '\r') tun = 1;
            else if (e.param1 == 'o' || e.param1 == 'O') tun = 2;
        } else if (e.type == EVT_CLICK) {
            for (int i = 0; i < M.n_anh; i++) if (im_rechteck(e.param1, e.param2, x0 + 12, y0 + 32 + i * 18, w - 24, 18)) s = i;
            if (wg_knopf_getroffen(kx_oe, by, 100, WG_KNOPF_H, e.param1, e.param2)) tun = 2;
            if (wg_knopf_getroffen(x0 + w - 12 - 120 - 8 - 100, by, 120, WG_KNOPF_H, e.param1, e.param2)) tun = 1;
            if (wg_knopf_getroffen(x0 + w - 12 - 100, by, 100, WG_KNOPF_H, e.param1, e.param2)) return;
        }
        if (tun == 2) {   /* Oeffnen: Kopie im TEMP-Ordner, dann mit dem zugeordneten Programm (wie ein Doppelklick) */
            char t[260], p[260], n83[40];
            if (temp_ordner(t, sizeof t) <= 0) { melde_f("Der TEMP-Ordner ist nicht verfuegbar."); return; }
            name83(M.anh[s].name, n83, sizeof n83);
            sc(p, t, sizeof p); sa(p, "\\", sizeof p); sa(p, n83 + 3, sizeof p);   /* n83 = "C:\\NAME.EXT" */
            size_t n = ml_anhang_dek(&M.anh[s], out_p, OUT_N);
            file_delete(p);
            if (datei_schreiben(p, out_p, n) != 0) { melde_f("Der Anhang liess sich nicht in den TEMP-Ordner schreiben."); return; }
            int r = datei_mit_programm_oeffnen(p);
            char m[300]; m[0] = 0;
            if (r == 0) { sa(m, "Geoeffnet (Kopie in ", sizeof m); sa(m, p, sizeof m); sa(m, ")", sizeof m); melde(m); }
            else if (r == -2) melde_f("Keine Berechtigung, die Datei zu oeffnen.");
            else melde_f("Die Datei liess sich nicht oeffnen.");
            return;
        }
        if (tun) {
            char p[260]; name83(M.anh[s].name, p, sizeof p);
            int r = datei_dialog(win, VW, klient_h, 1, "Anhang speichern", "", p);
            if (r < 0) { g_schliessen = 1; return; }
            if (r == 1) {
                size_t n = ml_anhang_dek(&M.anh[s], out_p, OUT_N);
                if (datei_schreiben(p, out_p, n) == 0) { char t[200]; t[0] = 0; sa(t, "Gespeichert: ", sizeof t); sa(t, p, sizeof t); melde(t); }
                else melde_f("Speichern fehlgeschlagen.");
                return;
            }
        }
    }
}
static void eml_speichern(void) {
    if (!m_ok) return;
    char p[260]; sc(p, "C:\\NACHRICH.EML", sizeof p);
    int r = datei_dialog(win, VW, klient_h, 1, "Nachricht speichern", "EML", p);
    if (r < 0) { g_schliessen = 1; return; }
    if (r != 1) return;
    if (datei_schreiben(p, raw_p, raw_n) == 0) { char t[200]; t[0] = 0; sa(t, "Gespeichert: ", sizeof t); sa(t, p, sizeof t); melde(t); }
    else melde_f("Speichern fehlgeschlagen.");
}
static void eml_oeffnen_pfad(const char* p) {
    size_t n = 0; int r = datei_lesen(p, raw_p, RAW_N, &n);
    if (r != 0) { hinweis("Oeffnen", r == -2 ? "Die Datei ist groesser als 10 MB." : "Die Datei liess sich nicht lesen.", p); return; }
    raw_n = n; nachricht_zeigen_roh(0); sc(m_quelle, p, sizeof m_quelle); m_di = -1;
}
static void eml_oeffnen(void) {
    char p[260]; sc(p, "C:\\", sizeof p);
    int r = datei_dialog(win, VW, klient_h, 0, "E-Mail-Datei oeffnen", "EML", p);
    if (r < 0) { g_schliessen = 1; return; }
    if (r == 1) eml_oeffnen_pfad(p);
}
static void hilfe(void) {
    const char* z[] = {
        "Strg+R Abrufen   Strg+N Neu   Strg+A Antworten   Strg+E Allen antworten   Strg+W Weiterleiten",
        "Entf Loeschen   Strg+U gelesen/ungelesen   Strg+F Suchen   Strg+M aeltere laden   Strg+T Anhaenge",
        "Strg+S Nachricht als .EML   Strg+O .EML oeffnen   Strg+K Konten   Pfeile hoch/runter Auswahl",
        "Anhaenge: Oeffnen (O) legt eine Kopie in den TEMP-Ordner und oeffnet sie mit dem zugeordneten Programm",
        "Leertaste / Rueck blaettert im Text, Mausrad rollt Liste bzw. Text, Klick auf Kontoname wechselt.",
        "Schreiben: Tab naechstes Feld, Strg+Enter Senden, Strg+T Anhang, Strg+D Anhang entfernen, Esc Abbrechen.",
        "",
        "Verbindung: je Konto TLS direkt (993/465) oder STARTTLS (143/587); einstellbar unter Strg+K.",
        "Nicht moeglich: Bilder/Layout in HTML-Mails,",
        "Anhaenge beim Weiterleiten, Entwuerfe speichern, Regeln, Kalender, Adressbuch.",
        "Gmail, Yahoo, Fastmail, iCloud: nur mit App-Kennwort. Proton: nur ueber die Proton Bridge im Netz.",
        "Das Kennwort steht in C:\\EMAIL.CFG im Klartext,",
        "wenn es gespeichert wird; sonst wird beim Verbinden danach gefragt.",
        "Ein unbekanntes Zertifikat wird erst nach Rueckfrage akzeptiert; gespeichert wird dessen Fingerabdruck.",
        "Der Verbindungsaufbau und jede Antwort des Servers haben ein Zeitlimit von 45 Sekunden; Esc bricht ab.",
    };
    dlg("E-Mail - Hilfe", z, (int)(sizeof z / sizeof z[0]), 0, "Schliessen", 0);
}

/* ───────── Tasten ───────── */
static void liste_sichtbar(void) {
    if (sel < lscroll) lscroll = sel;
    if (sel >= lscroll + LZEILEN) lscroll = sel - LZEILEN + 1;
    int mx = nk - LZEILEN; if (mx < 0) mx = 0;
    if (lscroll > mx) lscroll = mx; if (lscroll < 0) lscroll = 0;
}
static void rl_begrenzen(void) { int mx = rl_n - RZEILEN; if (mx < 0) mx = 0; if (rl_scroll > mx) rl_scroll = mx; if (rl_scroll < 0) rl_scroll = 0; }
static void auswahl_setzen(int di) {
    if (nk == 0) return;
    if (di < 0) di = 0; if (di >= nk) di = nk - 1;
    if (di == sel) return;
    sel = di; liste_sichtbar(); pend_load = 1;
}

static void taste_haupt(int c, int mod) {
    int strg = (mod & MOD_STRG) != 0;
    int lc = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    dirty = 1;
    if (strg) {
        switch (lc) {
        case 'r': abrufen(); break;
        case 'n': neue_nachricht(0); break;
        case 'a': neue_nachricht(1); break;
        case 'e': neue_nachricht(2); break;
        case 'w': neue_nachricht(3); break;
        case 'u': gelesen_umschalten(); break;
        case 'f': suchen_dialog(); break;
        case 'm': if (such_modus) melde("Im Suchergebnis gibt es kein \"Mehr\"."); else liste_laden(1); break;
        case 't': anhaenge_dialog(); break;
        case 's': eml_speichern(); break;
        case 'o': eml_oeffnen(); break;
        case 'k': { trennen(); nor = 0; ord_sel = -1; nk = 0; sel = -1; nachricht_leeren(); konten_dialog(); if (ako >= nko) ako = 0; break; }
        }
        return;
    }
    if (c == KEY_F1) { hilfe(); return; }
    if (c == KEY_ENTF) { loeschen_ausfuehren(); return; }
    if (c == KEY_HOCH) auswahl_setzen(sel - 1);
    else if (c == KEY_RUNTER) auswahl_setzen(sel + 1);
    else if (c == KEY_POS1) auswahl_setzen(0);
    else if (c == KEY_ENDE) auswahl_setzen(nk - 1);
    else if (c == '\n' || c == '\r') { if (a_auswahl()) { pend_load = 0; nachricht_laden(sel); } }
    else if (c == ' ') { rl_scroll += RZEILEN - 1; rl_begrenzen(); }
    else if (c == '\b') { rl_scroll -= RZEILEN - 1; rl_begrenzen(); }
}
static void taste_schreiben(int c, int mod) {
    int strg = (mod & MOD_STRG) != 0, shift = (mod & MOD_SHIFT) != 0;
    int lc = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    dirty = 1;
    if (strg) {
        if (c == '\n' || c == '\r') { senden_ausfuehren(); return; }
        if (lc == 't') { anhang_hinzu(); return; }
        if (lc == 'd') { if (c_nanh > 0) c_nanh--; return; }
        return;
    }
    if (c == 27) {
        if (c_text[0] || c_an[0] || c_bet[0]) { const char* z[1] = { "Die Nachricht wird nicht gesendet und nicht gespeichert." }; if (dlg("Verwerfen", z, 1, 0, "Verwerfen", "Zurueck") != 1) return; }
        modus = 0; return;
    }
    if (c == '\t') { cfok = (cfok + (shift ? 4 : 1)) % 5; return; }
    ed_t* e = &ced[cfok];
    if (cfok < 4) {
        if (c == '\n' || c == '\r') { cfok = (cfok + 1) % 5; return; }
        if (c == KEY_HOCH) { if (cfok > 0) cfok--; return; }
        if (c == KEY_RUNTER) { cfok++; return; }
        ed_taste(e, c, 0); return;
    }
    if (c == KEY_HOCH || c == KEY_RUNTER) {
        int nl = umbruch(e->b, e->n, CCOLS, cl_st, 8192), cl = 0;
        for (int i = 0; i < nl; i++) if (cl_st[i] <= e->c) cl = i;
        int col = e->c - cl_st[cl], t = cl + (c == KEY_RUNTER ? 1 : -1);
        if (t < 0) { cfok = 3; return; }
        if (t >= nl) return;
        int le = (t + 1 < nl) ? cl_st[t + 1] - 1 : e->n;
        if (le < cl_st[t]) le = cl_st[t];
        int np = cl_st[t] + col; if (np > le) np = le;
        if (modifiers() & MOD_SHIFT) { if (e->a < 0) e->a = e->c; } else e->a = -1;
        e->c = np; return;
    }
    ed_taste(e, c, 1);
}

/* ───────── Mausbedienung ───────── */
static void klick_haupt(int x, int y) {
    int c, m;
    dirty = 1;
    if (y < lh) { if (leiste_klick(KM, NKM, VW, x, y, &c, &m)) taste_haupt(c, m); return; }
    int y0 = lh;
    if (x < FW) {
        if (y < y0 + 22) { if (nko > 1) konto_wechseln((ako + 1) % nko); return; }
        int fi = (y - (y0 + 24)) / 16 + fscroll;
        if (y >= y0 + 24 && fi >= 0 && fi < nor) ordner_oeffnen(fi);
        return;
    }
    int lbx = LX + LB - SB;
    if (x >= lbx && y >= y0 + LKOPF && y < y0 + LKOPF + LZEILEN * LZ_H + 4) {
        int pos = lscroll;
        if (wg_rollbalken_klick(lbx, y0 + LKOPF, LZEILEN * LZ_H + 4, nk, LZEILEN, 1, &pos, &drag_versatz, x, y)) { lscroll = pos; drag_ziel = drag_versatz >= 0 ? 1 : 0; liste_sichtbar(); int mx = nk - LZEILEN; if (mx < 0) mx = 0; if (lscroll > mx) lscroll = mx; }
        return;
    }
    if (y >= y0 + LKOPF && y < y0 + LKOPF + LZEILEN * LZ_H + 4 && x >= LX) {
        int r = (y - (y0 + LKOPF + 2)) / LZ_H; int di = lscroll + r;
        if (r >= 0 && di < nk) {
            static uint32_t letzt_t; static int letzt_di = -1;
            uint32_t jetzt = (uint32_t)sys_get_ticks();
            int doppel = (di == letzt_di && jetzt - letzt_t < 40);
            letzt_t = jetzt; letzt_di = di;
            sel = di; pend_load = 1;
            if (doppel) { pend_load = 0; nachricht_laden(sel); }
        }
        return;
    }
    int ry = y0 + RY;
    if (y >= ry && y < ry + AH - RY && m_ok) {
        int by = ry + RKOPF, rbx = LX + LB - SB - 2;
        if (x >= rbx && y >= by) {
            int pos = rl_scroll;
            if (wg_rollbalken_klick(rbx, by, (uint32_t)(RZEILEN * 16), rl_n, RZEILEN, 1, &pos, &drag_versatz, x, y)) { rl_scroll = pos; rl_begrenzen(); drag_ziel = drag_versatz >= 0 ? 2 : 0; }
            return;
        }
        if (y >= ry + 64 && y < ry + 84 && M.n_anh > 0 && !m_quelle[0]) anhaenge_dialog();
    }
}
static void bewegung_haupt(int x, int y) {
    if (!drag_ziel) return;
    if (!mouse_left_held()) { drag_ziel = 0; return; }
    if (drag_ziel == 1) { lscroll = wg_rollbalken_ziehen(y - (lh + LKOPF), LZEILEN * LZ_H + 4, nk, LZEILEN, drag_versatz, y); int mx = nk - LZEILEN; if (mx < 0) mx = 0; if (lscroll > mx) lscroll = mx; if (lscroll < 0) lscroll = 0; }
    else { rl_scroll = wg_rollbalken_ziehen(y - (lh + RY + RKOPF), RZEILEN * 16, rl_n, RZEILEN, drag_versatz, y); rl_begrenzen(); }
    (void)x; dirty = 1;
}
static void klick_schreiben(int x, int y) {
    int c, m;
    dirty = 1;
    if (y < lhc) { if (leiste_klick(KC, NKC, VW, x, y, &c, &m)) taste_schreiben(c, m); return; }
    for (int i = 0; i < 4; i++) if (im_rechteck(x, y, 80, CFY(i), VW - 88, 20)) {
        cfok = i; int sicht = (VW - 88 - 8) / 8; int von = ced[i].c > sicht - 1 ? ced[i].c - (sicht - 1) : 0;
        int p = (x - 84) / 8 + von; if (p < 0) p = 0; if (p > ced[i].n) p = ced[i].n; ed_klick(&ced[i], p); return;
    }
    if (im_rechteck(x, y, 8, CBODY_Y, VW - 16 - SB, CBODY_H)) {
        cfok = 4; ed_t* e = &ced[4];
        int nl = umbruch(e->b, e->n, CCOLS, cl_st, 8192);
        int li = cscroll + (y - CBODY_Y - 3) / 16; if (li < 0) li = 0; if (li >= nl) li = nl - 1;
        int le = (li + 1 < nl) ? cl_st[li + 1] - 1 : e->n; if (le < cl_st[li]) le = cl_st[li];
        int p = cl_st[li] + (x - 12) / 8; if (p < cl_st[li]) p = cl_st[li]; if (p > le) p = le;
        ed_klick(e, p); return;
    }
    if (x >= VW - 8 - SB && y >= CBODY_Y && y < CBODY_Y + CBODY_H) {
        int nl = umbruch(ced[4].b, ced[4].n, CCOLS, cl_st, 8192), pos = cscroll, vers;
        if (wg_rollbalken_klick(VW - 8 - SB, CBODY_Y, (uint32_t)CBODY_H, nl, CZEILEN, 1, &pos, &vers, x, y)) cscroll = pos;
    }
}
static void rad(int rasten, int mod) {
    (void)mod; dirty = 1;
    if (modus == 1) { cscroll += rasten * 3; if (cscroll < 0) cscroll = 0; return; }
    if (mx_ >= LX && my_ >= lh + LKOPF && my_ < lh + RY) { lscroll += rasten * 3; int mx = nk - LZEILEN; if (mx < 0) mx = 0; if (lscroll > mx) lscroll = mx; if (lscroll < 0) lscroll = 0; }
    else if (mx_ < FW) { fscroll += rasten * 3; int mx = nor - (AH - 24) / 16; if (mx < 0) mx = 0; if (fscroll > mx) fscroll = mx; if (fscroll < 0) fscroll = 0; }
    else { rl_scroll += rasten * 3; rl_begrenzen(); }
}

/* ───────── Start ───────── */
void _start(void) {
    lh = leiste_hoehe(KM, NKM, VW); lhc = leiste_hoehe(KC, NKC, VW);
    klient_h = lh + AH + STAT_H;
    win = win_create("E-Mail", 10, 4, VW + 6, klient_h + 24);
    if (win < 0) sys_exit();
    wg_fenster_setzen(win);
    size_t gesamt = (size_t)AB_N + RAW_N + SCR_N + TXT_N + OUT_N + ATT_N + (size_t)KOPF_MAX * sizeof(ml_kopf) + (size_t)LINES_MAX * sizeof(int) + C_TEXT_CAP + 4096;
    uint8_t* blk = (uint8_t*)sys_alloc((gesamt + 4095) / 4096);
    if (!blk) {
        gfx_fill_rect(win, 0, 0, VW, klient_h, C_GRAU); gfx_draw_text(win, 10, 10, "Kein Speicher fuer das E-Mail-Programm.", COLOR_RED);
        gfx_flush(); struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }
    ab_p = blk; blk += AB_N; raw_p = blk; blk += RAW_N; scr_p = blk; blk += SCR_N; txt_p = (char*)blk; blk += TXT_N; out_p = blk; blk += OUT_N; att_p = blk; blk += ATT_N;
    kopf = (ml_kopf*)blk; blk += (size_t)KOPF_MAX * sizeof(ml_kopf); zl_st = (int*)blk; blk += (size_t)LINES_MAX * sizeof(int); c_text = (char*)blk;
    nci.h = -1; ncs.h = -1;
    entwurf_leer(); nachricht_leeren(); sel = -1;
    konfig_lesen();
    char arg[264]; int hat_arg = start_arg(arg, 264) > 0;
    modus = 0; dirty = 1;
    grund_zeichnen(); gfx_flush();
    if (nko == 0) {
        const char* z[3] = { "Es ist noch kein E-Mail-Konto eingerichtet.", "Das Konto-Fenster nimmt Adresse, Server und Kennwort auf; Anbieter wie Gmail, GMX oder Posteo sind vorbelegt.", "Es werden nur Server mit TLS auf Port 993 (IMAP) und 465 (SMTP) unterstuetzt." };
        if (dlg("E-Mail", z, 3, 0, "Konto einrichten", "Spaeter") == 1) konten_dialog();
    }
    if (hat_arg) eml_oeffnen_pfad(arg);
    if (nko > 0 && !hat_arg && !g_schliessen) abrufen();
    struct event e;
    while (!g_schliessen) {
        if (dirty) { dirty = 0; grund_zeichnen(); }
        if (!evt_wait(&e)) continue;
        do {
            if (e.type == EVT_CLOSE) { g_schliessen = 1; break; }
            if (e.type == EVT_KEY) { if (modus == 1) taste_schreiben(e.param1, e.param2); else taste_haupt(e.param1, e.param2); }
            else if (e.type == EVT_CLICK) { mx_ = e.param1; my_ = e.param2; if (modus == 1) klick_schreiben(e.param1, e.param2); else klick_haupt(e.param1, e.param2); }
            else if (e.type == EVT_MOVE) { mx_ = e.param1; my_ = e.param2; if (modus == 0) bewegung_haupt(e.param1, e.param2); }
            else if (e.type == EVT_SCROLL) rad(e.param1, e.param2);
            else if (e.type == EVT_REDRAW) dirty = 1;
            if (g_schliessen) break;
        } while (evt_poll(&e));
        if (pend_load && !g_schliessen) { pend_load = 0; if (modus == 0) nachricht_laden(sel); dirty = 1; }
    }
    trennen();
    win_destroy(win);
    sys_exit();
}
