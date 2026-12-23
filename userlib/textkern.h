/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * textkern.h — Dokumentkern der Win95OS-Textverarbeitung (header-only, ohne OS-Abhaengigkeit,
 * damit er am PC getestet werden kann).
 *
 * Modell: ein Textpuffer tk_t[] (nur ASCII 32..126 und '\n') und ein Formatpuffer tk_a[] mit
 * einem Byte je Zeichen. Der Text endet IMMER mit '\n' (der letzte Absatz-Abschluss).
 *   Zeichen:   Bit0 Fett, Bit1 Kursiv, Bit2 Unterstrichen, Bit3 Gross (16x24-Schrift)
 *   '\n':      Bits 0-3 = Format eines leeren Absatzes, Bits 4-5 = Ausrichtung, Bit 6 = Aufzaehlung
 * Absatzeigenschaften haengen also am abschliessenden '\n'.
 *
 * Rueckgaengig/Wiederholen: zwei Stapel (Arenen) mit "ersetze Bereich"-Datensaetzen; Anwenden eines
 * Satzes erzeugt den Gegen-Satz auf dem anderen Stapel. Tippen/Rueckschritt/Entf werden gebuendelt.
 * Ist ein Stapel voll, wird er geleert (Verlauf weg, Dokument bleibt korrekt).
 *
 * Seitenlayout: Schrift ist dicktengleich (8 bzw. 16 Pixel je Zeichen), Seite 640x905 (A4-Verhaeltnis),
 * Umbruch an Leerzeichen, Zeilen werden nicht ueber Seiten geteilt. Dasselbe Layout geht ins PDF
 * (Courier-Familie, gleiche Zeichenbreite), das Bild stimmt also mit dem Ausdruck ueberein.
 */
#ifndef TEXTKERN_H
#define TEXTKERN_H

#include <stdint.h>
#include <stddef.h>

#define TK_B 1
#define TK_I 2
#define TK_U 4
#define TK_G 8
#define TK_FMT 15
#define TK_AL_MASK 0x30
#define TK_BUL 0x40
enum { TK_LINKS = 0, TK_MITTE = 1, TK_RECHTS = 2, TK_BLOCK = 3 };

#define TK_CAP 300000u
#define TK_SEITE_B 640
#define TK_SEITE_H 905
#define TK_RAND_X 48
#define TK_RAND_Y 56
#define TK_LUECKE 24
#define TK_TEXT_B (TK_SEITE_B - 2 * TK_RAND_X)
#define TK_SEITE_NUTZ (TK_SEITE_H - 2 * TK_RAND_Y)
#define TK_EINZUG 24
#define TK_LEAD 2
#define TK_UCAP (4u << 20)
#define TK_KCAP 262144u
#define TK_PSCRATCH (768u * 1024u)

typedef struct {
    uint32_t s, e;       /* Zeichen [s,e) (e zeigt bei Absatzende auf das '\n') */
    int32_t ay;          /* Oberkante, absolut im Dokument (Seiten untereinander) */
    uint16_t page, h;
    int16_t x;           /* linke Kante des Textes in Seitenkoordinaten */
    int16_t ex, ns;      /* Blocksatz: Zusatzpixel gesamt, Anzahl dehnbarer Leerzeichen */
    uint8_t fl;          /* 1 = letzte Zeile des Absatzes, 2 = erste Zeile, 4 = Aufzaehlung */
} tk_zeile_t;

typedef struct { uint32_t pos, nrem, nins, flag; } tk_hdr_t;

static uint8_t *tk_t, *tk_a;
static uint32_t tk_n, tk_cur, tk_anker, tk_rev;
static uint8_t tk_tipp;
static tk_zeile_t* tk_z;
static uint32_t tk_zn;
static int tk_layout_ok, tk_seiten = 1;
static uint8_t *tk_ua, *tk_ra, *tk_tt, *tk_ta, *tk_kt, *tk_ka, *tk_ps;
static uint32_t tk_uo, tk_ro, tk_kn;
static int tk_merge;
static int tk_verlauf_verloren;

static uint64_t tk_mem_bedarf(void) {
    return (uint64_t)(TK_CAP + 64) * 2 + (uint64_t)(TK_CAP + 64) * sizeof(tk_zeile_t) + 2ull * TK_UCAP +
           2ull * (TK_CAP + 8192) + 2ull * TK_KCAP + TK_PSCRATCH + 4096;
}

static void tk_cp(uint8_t* d, const uint8_t* s, uint32_t n) {
    if (d == s || !n) return;
    if (d < s) for (uint32_t i = 0; i < n; i++) d[i] = s[i];
    else for (uint32_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
}

static void tk_neu(void) {
    tk_n = 1; tk_t[0] = '\n'; tk_a[0] = 0;
    tk_cur = tk_anker = 0; tk_tipp = 0; tk_uo = tk_ro = 0; tk_merge = 0;
    tk_layout_ok = 0; tk_rev++;
}

static void tk_init(void* mem) {
    uint8_t* p = (uint8_t*)mem;
    tk_t = p; p += TK_CAP + 64;
    tk_a = p; p += TK_CAP + 64;
    tk_z = (tk_zeile_t*)p; p += (uint64_t)(TK_CAP + 64) * sizeof(tk_zeile_t);
    tk_ua = p; p += TK_UCAP;
    tk_ra = p; p += TK_UCAP;
    tk_tt = p; p += TK_CAP + 8192;
    tk_ta = p; p += TK_CAP + 8192;
    tk_kt = p; p += TK_KCAP;
    tk_ka = p; p += TK_KCAP;
    tk_ps = p; p += TK_PSCRATCH;
    tk_kn = 0; tk_rev = 0;
    tk_neu();
}

/* ───────────── Auswahl ───────────── */
static uint32_t tk_sel_a(void) { return tk_cur < tk_anker ? tk_cur : tk_anker; }
static uint32_t tk_sel_b(void) { return tk_cur < tk_anker ? tk_anker : tk_cur; }
static int tk_hat_sel(void) { return tk_cur != tk_anker; }
static void tk_bruch(void) { tk_merge = 0; }

/* ───────────── Undo-Stapel ───────────── */
static int tk_push(uint8_t* ar, uint32_t* off, uint32_t pos, uint32_t nrem, uint32_t nins,
                   const uint8_t* t, const uint8_t* a) {
    uint32_t need = 2 * nins + (uint32_t)sizeof(tk_hdr_t);
    if (*off + need > TK_UCAP) { *off = 0; tk_verlauf_verloren = 1; }
    if (need > TK_UCAP) return -1;
    uint8_t* d = ar + *off;
    tk_cp(d, t, nins);
    tk_cp(d + nins, a, nins);
    tk_hdr_t h; h.pos = pos; h.nrem = nrem; h.nins = nins; h.flag = 0;
    tk_cp(d + 2 * nins, (const uint8_t*)&h, (uint32_t)sizeof h);
    *off += need;
    return 0;
}
static tk_hdr_t tk_top(const uint8_t* ar, uint32_t off) {
    tk_hdr_t h; tk_cp((uint8_t*)&h, ar + off - sizeof(tk_hdr_t), (uint32_t)sizeof h); return h;
}

static void tk_roh(uint32_t pos, uint32_t nrem, const uint8_t* nt, const uint8_t* na, uint32_t nins) {
    uint32_t tail = tk_n - (pos + nrem);
    tk_cp(tk_t + pos + nins, tk_t + pos + nrem, tail);
    tk_cp(tk_a + pos + nins, tk_a + pos + nrem, tail);
    tk_cp(tk_t + pos, nt, nins);
    tk_cp(tk_a + pos, na, nins);
    tk_n = tk_n - nrem + nins;
    tk_layout_ok = 0; tk_rev++;
}

/* Bereich ersetzen (mit Verlauf). merge: 0 nein, 1 Tippen, 2 Rueckschritt, 3 Entf. 0 = ok, -1 = voll */
static int tk_edit(uint32_t pos, uint32_t nrem, const uint8_t* nt, const uint8_t* na, uint32_t nins, int merge) {
    if (pos > tk_n - 1) pos = tk_n - 1;
    if (pos + nrem >= tk_n) {
        if (nins > 0 && nt[nins - 1] == '\n') nrem = tk_n - pos;
        else nrem = tk_n - 1 - pos;
    }
    if (!nrem && !nins) return 0;
    if (tk_n - nrem + nins > TK_CAP) return -1;
    tk_ro = 0;
    int gebuendelt = 0;
    if (merge == 1 && tk_merge == 1 && nrem == 0 && tk_uo >= sizeof(tk_hdr_t)) {
        tk_hdr_t h = tk_top(tk_ua, tk_uo);
        if (h.nins == 0 && h.pos + h.nrem == pos) {
            h.nrem += nins;
            tk_cp(tk_ua + tk_uo - sizeof h, (const uint8_t*)&h, (uint32_t)sizeof h);
            gebuendelt = 1;
        }
    } else if ((merge == 2 || merge == 3) && tk_merge == merge && nins == 0 && nrem == 1 && tk_uo >= sizeof(tk_hdr_t)) {
        tk_hdr_t h = tk_top(tk_ua, tk_uo);
        if (h.nrem == 0 && h.nins < 4000 && ((merge == 2 && h.pos == pos + 1) || (merge == 3 && h.pos == pos))) {
            uint32_t k = h.nins, base = tk_uo - (2 * k + (uint32_t)sizeof h);
            uint8_t tmpt[4001], tmpa[4001];
            tk_cp(tmpt, tk_ua + base, k); tk_cp(tmpa, tk_ua + base + k, k);
            tk_uo = base;
            uint8_t nt1[1] = { tk_t[pos] }, na1[1] = { tk_a[pos] };
            if (merge == 2) {
                uint8_t bt[4001], ba[4001];
                bt[0] = nt1[0]; ba[0] = na1[0];
                tk_cp(bt + 1, tmpt, k); tk_cp(ba + 1, tmpa, k);
                tk_push(tk_ua, &tk_uo, pos, 0, k + 1, bt, ba);
            } else {
                tmpt[k] = nt1[0]; tmpa[k] = na1[0];
                tk_push(tk_ua, &tk_uo, pos, 0, k + 1, tmpt, tmpa);
            }
            gebuendelt = 1;
        }
    }
    if (!gebuendelt) {
        tk_push(tk_ua, &tk_uo, pos, nins, nrem, tk_t + pos, tk_a + pos);
        tk_merge = merge;
    }
    tk_roh(pos, nrem, nt, na, nins);
    tk_cur = tk_anker = (pos + nins > tk_n - 1) ? tk_n - 1 : pos + nins;
    return 0;
}

static int tk_undo(int redo) {
    uint8_t* src = redo ? tk_ra : tk_ua; uint32_t* so = redo ? &tk_ro : &tk_uo;
    uint8_t* dst = redo ? tk_ua : tk_ra; uint32_t* dof = redo ? &tk_uo : &tk_ro;
    if (*so < sizeof(tk_hdr_t)) return 0;
    tk_hdr_t h = tk_top(src, *so);
    uint32_t base = *so - (2 * h.nins + (uint32_t)sizeof h);
    if (h.pos + h.nrem > tk_n) { *so = 0; return 0; }
    tk_push(dst, dof, h.pos, h.nins, h.nrem, tk_t + h.pos, tk_a + h.pos);
    tk_roh(h.pos, h.nrem, src + base, src + base + h.nins, h.nins);
    *so = base;
    tk_cur = tk_anker = (h.pos + h.nins > tk_n - 1) ? tk_n - 1 : h.pos + h.nins;
    tk_merge = 0;
    return 1;
}

/* ───────────── Hilfen ───────────── */
static uint32_t tk_absatz_ende(uint32_t p) { while (tk_t[p] != '\n') p++; return p; }   /* Index des '\n' */

static void tk_tipp_neu(void) {
    if (tk_cur > 0 && tk_t[tk_cur - 1] != '\n') tk_tipp = tk_a[tk_cur - 1] & TK_FMT;
    else tk_tipp = tk_a[tk_cur] & TK_FMT;
}

/* ───────────── Bearbeiten ───────────── */
static int tk_sel_loeschen(void) {
    if (!tk_hat_sel()) return 0;
    uint32_t a = tk_sel_a(), b = tk_sel_b();
    tk_edit(a, b - a, 0, 0, 0, 0);
    tk_tipp_neu();
    return 1;
}

static int tk_zeichen(int c) {
    uint8_t t, a;
    if (c == '\n') {
        uint32_t pe = tk_absatz_ende(tk_hat_sel() ? tk_sel_a() : tk_cur);
        t = '\n'; a = (uint8_t)((tk_a[pe] & (TK_AL_MASK | TK_BUL)) | (tk_tipp & TK_G));
    } else {
        if (c < 32 || c > 126) return 0;
        t = (uint8_t)c; a = tk_tipp & TK_FMT;
    }
    int r;
    if (tk_hat_sel()) { uint32_t s = tk_sel_a(); r = tk_edit(s, tk_sel_b() - s, &t, &a, 1, 0); }
    else r = tk_edit(tk_cur, 0, &t, &a, 1, c == '\n' ? 0 : 1);
    return r == 0;
}

static void tk_rueckschritt(void) {
    if (tk_sel_loeschen()) return;
    if (tk_cur > 0) { tk_edit(tk_cur - 1, 1, 0, 0, 0, 2); tk_tipp_neu(); }
}
static void tk_entf(void) {
    if (tk_sel_loeschen()) return;
    if (tk_cur < tk_n - 1) { tk_edit(tk_cur, 1, 0, 0, 0, 3); tk_tipp_neu(); }
}

/* Zeichenformat (Fett/Kursiv/...) auf Auswahl umschalten, ohne Auswahl: fuer den naechsten Text */
static void tk_format(uint8_t flag) {
    if (!tk_hat_sel()) { tk_tipp ^= flag; return; }
    uint32_t a = tk_sel_a(), b = tk_sel_b(), n = b - a;
    int alle = 1, irgend = 0;
    for (uint32_t i = a; i < b; i++) if (tk_t[i] != '\n') { irgend = 1; if (!(tk_a[i] & flag)) { alle = 0; break; } }
    if (!irgend) alle = 0;
    tk_cp(tk_tt, tk_t + a, n); tk_cp(tk_ta, tk_a + a, n);
    for (uint32_t i = 0; i < n; i++) tk_ta[i] = alle ? (uint8_t)(tk_ta[i] & ~flag) : (uint8_t)(tk_ta[i] | flag);
    uint32_t ca = tk_cur, cn = tk_anker;
    tk_edit(a, n, tk_tt, tk_ta, n, 0);
    tk_cur = ca; tk_anker = cn;
}

/* Absatzeigenschaften (Bits der '\n') fuer alle beruehrten Absaetze: erst loeschen, dann setzen */
static void tk_absatz_aendern(uint8_t loeschen, uint8_t setzen) {
    uint32_t a = tk_sel_a(), b = tk_sel_b();
    if (b > a) b--;
    uint32_t t1 = tk_absatz_ende(a), t2 = tk_absatz_ende(b);
    uint32_t n = t2 + 1 - t1;
    tk_cp(tk_tt, tk_t + t1, n); tk_cp(tk_ta, tk_a + t1, n);
    int geaendert = 0;
    for (uint32_t i = 0; i < n; i++) if (tk_tt[i] == '\n') {
        uint8_t v = (uint8_t)((tk_ta[i] & ~loeschen) | setzen);
        if (v != tk_ta[i]) geaendert = 1;
        tk_ta[i] = v;
    }
    if (!geaendert) return;
    uint32_t ca = tk_cur, cn = tk_anker;
    tk_edit(t1, n, tk_tt, tk_ta, n, 0);
    tk_cur = ca; tk_anker = cn;
}
static void tk_ausrichten(int al) { tk_absatz_aendern(TK_AL_MASK, (uint8_t)(al << 4)); }
static int tk_ausrichtung_hier(void) { return (tk_a[tk_absatz_ende(tk_cur)] & TK_AL_MASK) >> 4; }
static int tk_aufzaehlung_hier(void) { return (tk_a[tk_absatz_ende(tk_cur)] & TK_BUL) != 0; }
static void tk_aufzaehlung(void) {
    tk_absatz_aendern(TK_BUL, tk_aufzaehlung_hier() ? 0 : TK_BUL);
}
/* Fett/Kursiv/... am Cursor (fuer die Knopfanzeige) */
static int tk_format_hier(uint8_t flag) {
    if (tk_hat_sel()) {
        int irgend = 0;
        for (uint32_t i = tk_sel_a(); i < tk_sel_b(); i++) if (tk_t[i] != '\n') { irgend = 1; if (!(tk_a[i] & flag)) return 0; }
        return irgend;
    }
    return (tk_tipp & flag) != 0;
}
/* Gross auch fuer leere Absaetze wirksam machen (Zeilenhoehe) */
static void tk_gross_leer(void) {
    if (!tk_hat_sel() && tk_t[tk_cur] == '\n' && (tk_cur == 0 || tk_t[tk_cur - 1] == '\n'))
        tk_absatz_aendern(TK_G, (uint8_t)(tk_tipp & TK_G));
}

/* ───────────── Zwischenablage (nur innerhalb des Programms) ───────────── */
static int tk_kopieren(void) {
    if (!tk_hat_sel()) return 0;
    uint32_t a = tk_sel_a(), n = tk_sel_b() - a;
    if (n > TK_KCAP) n = TK_KCAP;
    tk_cp(tk_kt, tk_t + a, n); tk_cp(tk_ka, tk_a + a, n); tk_kn = n;
    {   /* auch in die systemweite Zwischenablage (als Klartext) */
        uint32_t m = n < 65535u ? n : 65535u; uint8_t sv = tk_kt[m]; tk_kt[m] = 0;
        zwischenablage_text_setzen((const char*)tk_kt); tk_kt[m] = sv;
    }
    return 1;
}
static int tk_ausschneiden(void) { if (!tk_kopieren()) return 0; tk_sel_loeschen(); return 1; }
static char tk_zwpuf[65537];
/* Systemweite Zwischenablage holen: stimmt sie mit der eigenen (formatierten) ueberein, bleibt diese; sonst wird der fremde Text unformatiert uebernommen */
static void tk_zw_holen(void) {
    int n = zwischenablage_text_lesen(tk_zwpuf, 65536);
    if (n <= 0) return;
    uint32_t m = 0;
    for (int i = 0; i < n; i++) if (tk_zwpuf[i] != '\r') tk_zwpuf[m++] = tk_zwpuf[i];
    if (m == tk_kn) { uint32_t i = 0; while (i < m && tk_kt[i] == (uint8_t)tk_zwpuf[i]) i++; if (i == m) return; }
    if (m > TK_KCAP) m = TK_KCAP;
    for (uint32_t i = 0; i < m; i++) { tk_kt[i] = (uint8_t)tk_zwpuf[i]; tk_ka[i] = 0; }
    tk_kn = m;
}
static int tk_einfuegen(void) {
    tk_zw_holen();
    if (!tk_kn) return 0;
    uint32_t s = tk_hat_sel() ? tk_sel_a() : tk_cur, n = tk_hat_sel() ? tk_sel_b() - s : 0;
    if (tk_edit(s, n, tk_kt, tk_ka, tk_kn, 0) != 0) return -1;
    tk_tipp_neu();
    return 1;
}
static void tk_alles(void) { tk_anker = 0; tk_cur = tk_n - 1; }

/* ───────────── Suchen / Ersetzen ───────────── */
static int tk_lc(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int tk_passt(uint32_t i, const char* nd, int nl) {
    if (i + (uint32_t)nl > tk_n) return 0;
    for (int k = 0; k < nl; k++) if (tk_lc(tk_t[i + k]) != tk_lc((unsigned char)nd[k])) return 0;
    return 1;
}
/* erster Treffer ab 'von' (vorwaerts) bzw. davor (rueckwaerts); -1 = keiner */
static int64_t tk_suche(const char* nd, int nl, uint32_t von, int rueck) {
    if (nl <= 0) return -1;
    if (!rueck) { for (uint32_t i = von; i + nl <= tk_n; i++) if (tk_passt(i, nd, nl)) return i; }
    else { for (int64_t i = (int64_t)von - 1; i >= 0; i--) if (tk_passt((uint32_t)i, nd, nl)) return i; }
    return -1;
}
/* alles ersetzen; Rueckgabe = Anzahl, -1 = Dokument wuerde zu gross */
static int tk_ersetzen_alle(const char* nd, int nl, const char* rp, int rl) {
    if (nl <= 0) return 0;
    uint32_t o = 0; int anz = 0;
    for (uint32_t i = 0; i < tk_n;) {
        if (tk_passt(i, nd, nl)) {
            if (o + (uint32_t)rl > TK_CAP + 8000) return -1;
            uint8_t at = tk_a[i] & TK_FMT;
            for (int k = 0; k < rl; k++) { tk_tt[o] = (uint8_t)rp[k]; tk_ta[o] = at; o++; }
            i += (uint32_t)nl; anz++;
        } else { if (o + 1 > TK_CAP + 8000) return -1; tk_tt[o] = tk_t[i]; tk_ta[o] = tk_a[i]; o++; i++; }
    }
    if (!anz) return 0;
    if (o > TK_CAP) return -1;
    uint32_t c = tk_cur; if (c > o - 1) c = o - 1;
    tk_edit(0, tk_n, tk_tt, tk_ta, o, 0);
    tk_cur = tk_anker = c;
    return anz;
}

static void tk_zaehlen(uint32_t* woerter, uint32_t* zeichen) {
    uint32_t w = 0, z = 0; int in = 0;
    for (uint32_t i = 0; i + 1 < tk_n; i++) {
        uint8_t c = tk_t[i];
        if (c != '\n') z++;
        if (c > 32) { if (!in) w++; in = 1; } else in = 0;
    }
    *woerter = w; *zeichen = z;
}

/* ───────────── Layout ───────────── */
static int tk_cw(uint8_t a) { return (a & TK_G) ? 16 : 8; }

static void tk_layout(void) {
    if (tk_layout_ok) return;
    uint32_t zn = 0; int page = 0, y = 0;
    uint32_t ps = 0;
    while (ps < tk_n && zn < TK_CAP + 32) {
        uint32_t pe = ps; while (tk_t[pe] != '\n') pe++;
        uint8_t pa = tk_a[pe];
        int bul = (pa & TK_BUL) != 0, ind = bul ? TK_EINZUG : 0, avail = TK_TEXT_B - ind;
        int al = (pa & TK_AL_MASK) >> 4;
        uint32_t ls = ps; int erste = 1;
        for (;;) {
            int w = 0; uint32_t i = ls, bk = ls, le; int pend = 0;
            for (;;) {
                if (i == pe) { le = pe; pend = 1; break; }
                uint8_t c = tk_t[i]; int cw = tk_cw(tk_a[i]);
                if (c == ' ') { w += cw; i++; bk = i; continue; }
                if (w + cw > avail && i > ls) { le = (bk > ls) ? bk : i; break; }
                w += cw; i++;
            }
            /* Breite ohne nachlaufende Leerzeichen, Hoehe, Leerzeichen zaehlen */
            uint32_t te = le; while (te > ls && tk_t[te - 1] == ' ') te--;
            int tw = 0, hasg = 0, ns = 0;
            for (uint32_t k = ls; k < te; k++) { tw += tk_cw(tk_a[k]); if (tk_a[k] & TK_G) hasg = 1; if (tk_t[k] == ' ') ns++; }
            if (le == ls) hasg = (pa & TK_G) != 0;
            else for (uint32_t k = te; k < le; k++) if (tk_a[k] & TK_G) hasg = 1;
            int h = (hasg ? 24 : 16) + TK_LEAD;
            if (y > 0 && y + h > TK_SEITE_NUTZ) { page++; y = 0; }
            tk_zeile_t* z = &tk_z[zn++];
            z->s = ls; z->e = le; z->page = (uint16_t)page; z->h = (uint16_t)h;
            z->ay = page * (TK_SEITE_H + TK_LUECKE) + TK_RAND_Y + y;
            y += h;
            int x = TK_RAND_X + ind, ex = 0;
            if (al == TK_MITTE) x += (avail - tw) / 2;
            else if (al == TK_RECHTS) x += avail - tw;
            else if (al == TK_BLOCK && !pend && ns > 0 && avail > tw) ex = avail - tw;
            z->x = (int16_t)x; z->ex = (int16_t)ex; z->ns = (int16_t)(ex ? ns : 0);
            z->fl = (uint8_t)((pend ? 1 : 0) | (erste ? 2 : 0) | (bul ? 4 : 0));
            erste = 0;
            if (pend || zn >= TK_CAP + 32) break;
            ls = le;
        }
        ps = pe + 1;
    }
    tk_zn = zn;
    tk_seiten = zn ? tk_z[zn - 1].page + 1 : 1;
    tk_layout_ok = 1;
}

static uint32_t tk_zeile_von_pos(uint32_t pos) {
    tk_layout();
    uint32_t lo = 0, hi = tk_zn;      /* letzte Zeile mit s <= pos */
    while (hi - lo > 1) { uint32_t m = (lo + hi) / 2; if (tk_z[m].s <= pos) lo = m; else hi = m; }
    return lo;
}
static uint32_t tk_zeile_von_y(int32_t ay) {       /* erste Zeile, die unterhalb ay endet */
    tk_layout();
    uint32_t lo = 0, hi = tk_zn;
    while (lo < hi) { uint32_t m = (lo + hi) / 2; if (tk_z[m].ay + tk_z[m].h <= ay) lo = m + 1; else hi = m; }
    return lo < tk_zn ? lo : tk_zn - 1;
}
/* x (Seitenkoordinate) vor Zeichen idx der Zeile zi */
static int tk_x_von(uint32_t zi, uint32_t idx) {
    const tk_zeile_t* z = &tk_z[zi];
    int x = z->x, k = 0;
    int basis = z->ns ? z->ex / z->ns : 0, rest = z->ns ? z->ex % z->ns : 0;
    for (uint32_t i = z->s; i < idx && i < z->e; i++) {
        x += tk_cw(tk_a[i]);
        if (tk_t[i] == ' ' && z->ns && k < z->ns) { x += basis + (k < rest ? 1 : 0); k++; }
    }
    return x;
}
/* naechster Zeichenindex zu Seiten-x in Zeile zi */
static uint32_t tk_pos_von_x(uint32_t zi, int px) {
    const tk_zeile_t* z = &tk_z[zi];
    uint32_t grenze = (z->fl & 1) ? z->e : (z->e > z->s ? z->e - 1 : z->e);
    int x = z->x, k = 0;
    int basis = z->ns ? z->ex / z->ns : 0, rest = z->ns ? z->ex % z->ns : 0;
    for (uint32_t i = z->s; i < grenze; i++) {
        int cw = tk_cw(tk_a[i]);
        if (tk_t[i] == ' ' && z->ns && k < z->ns) { cw += basis + (k < rest ? 1 : 0); k++; }
        if (px < x + cw / 2) return i;
        x += cw;
    }
    return grenze;
}

/* ───────────── Dateiformate ───────────── */
#define TK_DOK_KOPF 12
static const char TK_DOK_MAGIC[8] = { 'W', '9', '5', 'D', 'O', 'K', '1', 0 };

static uint32_t tk_dok_groesse(void) { return TK_DOK_KOPF + 2 * tk_n; }
static uint32_t tk_dok_bauen(uint8_t* out) {
    for (int i = 0; i < 8; i++) out[i] = (uint8_t)TK_DOK_MAGIC[i];
    out[8] = (uint8_t)tk_n; out[9] = (uint8_t)(tk_n >> 8); out[10] = (uint8_t)(tk_n >> 16); out[11] = (uint8_t)(tk_n >> 24);
    tk_cp(out + TK_DOK_KOPF, tk_t, tk_n);
    tk_cp(out + TK_DOK_KOPF + tk_n, tk_a, tk_n);
    return tk_dok_groesse();
}
static const char* tk_dok_lesen(const uint8_t* d, uint32_t len) {
    if (len < TK_DOK_KOPF + 2) return "Keine gueltige DOK-Datei.";
    for (int i = 0; i < 8; i++) if (d[i] != (uint8_t)TK_DOK_MAGIC[i]) return "Keine gueltige DOK-Datei.";
    uint32_t n = d[8] | (d[9] << 8) | (d[10] << 16) | ((uint32_t)d[11] << 24);
    if (n < 1 || n > TK_CAP) return "Dokument zu gross.";
    if (len < TK_DOK_KOPF + 2ull * n) return "Datei ist abgeschnitten.";
    const uint8_t* t = d + TK_DOK_KOPF; const uint8_t* a = t + n;
    if (t[n - 1] != '\n') return "Datei ist beschaedigt.";
    for (uint32_t i = 0; i < n; i++) if (!(t[i] == '\n' || (t[i] >= 32 && t[i] <= 126))) return "Datei ist beschaedigt.";
    tk_neu();
    tk_cp(tk_t, t, n); tk_cp(tk_a, a, n);
    for (uint32_t i = 0; i < n; i++) tk_a[i] &= (t[i] == '\n') ? 0x7F : TK_FMT;
    tk_n = n; tk_cur = tk_anker = 0; tk_layout_ok = 0;
    return 0;
}

/* Reiner Text (UTF-8 -> ASCII: ae oe ue ss, Rest '?') */
static const char* tk_txt_lesen(const uint8_t* d, uint32_t len) {
    tk_neu();
    uint32_t o = 0;
    for (uint32_t i = 0; i < len && o + 2 < TK_CAP; i++) {
        uint8_t c = d[i];
        const char* ers = 0; char one[2] = { 0, 0 };
        if (c == '\r') continue;
        if (c == '\n') { tk_t[o] = '\n'; tk_a[o] = 0; o++; continue; }
        if (c == '\t') ers = "    ";
        else if (c >= 32 && c <= 126) { one[0] = (char)c; ers = one; }
        else if (c == 0xC3 && i + 1 < len) {
            uint8_t d2 = d[++i];
            ers = d2 == 0xA4 ? "ae" : d2 == 0xB6 ? "oe" : d2 == 0xBC ? "ue" : d2 == 0x84 ? "Ae" : d2 == 0x96 ? "Oe" :
                  d2 == 0x9C ? "Ue" : d2 == 0x9F ? "ss" : "?";
        } else if (c >= 0x80 && c < 0xC0) continue;           /* Folgebytes unbekannter UTF-8-Zeichen */
        else if (c >= 0xC0) ers = "?";
        else continue;
        for (int k = 0; ers[k] && o + 2 < TK_CAP; k++) { tk_t[o] = (uint8_t)ers[k]; tk_a[o] = 0; o++; }
    }
    if (o == 0 || tk_t[o - 1] != '\n') { tk_t[o] = '\n'; tk_a[o] = 0; o++; }
    tk_n = o; tk_cur = tk_anker = 0; tk_layout_ok = 0;
    return 0;
}
static uint32_t tk_txt_groesse(void) { return tk_n; }
static uint32_t tk_txt_bauen(uint8_t* out) { tk_cp(out, tk_t, tk_n); return tk_n; }

/* Altes WordPad-Format (.WPD): Kennzeile "WPAD1", je Absatz "L:|M:|R:" + Text mit ~F~ ~K~ ~G~ als Umschalter */
static const char* tk_wpd_lesen(const uint8_t* d, uint32_t len) {
    if (len < 6 || d[0] != 'W' || d[1] != 'P' || d[2] != 'A' || d[3] != 'D' || d[4] != '1') return "Keine gueltige WPD-Datei.";
    tk_neu();
    uint32_t i = 0, o = 0;
    while (i < len && d[i] != '\n') i++;
    if (i < len) i++;
    while (i < len && o + 2 < TK_CAP) {
        int al = TK_LINKS;
        if (d[i] == 'M' || d[i] == 'R' || d[i] == 'L') { al = d[i] == 'M' ? TK_MITTE : d[i] == 'R' ? TK_RECHTS : TK_LINKS; i++; }
        if (i < len && d[i] == ':') i++;
        uint8_t at = 0;
        while (i < len && d[i] != '\n' && o + 2 < TK_CAP) {
            if (d[i] == '~' && i + 2 < len && d[i + 2] == '~' && (d[i + 1] == 'F' || d[i + 1] == 'K' || d[i + 1] == 'G')) {
                at ^= d[i + 1] == 'F' ? TK_B : d[i + 1] == 'K' ? TK_I : TK_G; i += 3; continue;
            }
            if (d[i] >= 32 && d[i] <= 126) { tk_t[o] = d[i]; tk_a[o] = at; o++; }
            i++;
        }
        if (i < len && d[i] == '\n') i++;
        tk_t[o] = '\n'; tk_a[o] = (uint8_t)(al << 4); o++;
    }
    if (o == 0) { tk_t[0] = '\n'; tk_a[0] = 0; o = 1; }
    tk_n = o; tk_cur = tk_anker = 0; tk_layout_ok = 0;
    return 0;
}

/* ───────────── PDF-Export ───────────── */
typedef struct { uint8_t* b; uint32_t n, cap; int fehler; } tk_buf_t;
static void tk_bs(tk_buf_t* o, const char* s) { while (*s) { if (o->n >= o->cap) { o->fehler = 1; return; } o->b[o->n++] = (uint8_t)*s++; } }
static void tk_bc(tk_buf_t* o, char c) { if (o->n >= o->cap) { o->fehler = 1; return; } o->b[o->n++] = (uint8_t)c; }
static void tk_bi(tk_buf_t* o, int64_t v) {
    char t[24]; int k = 0; uint64_t u;
    if (v < 0) { tk_bc(o, '-'); u = (uint64_t)(-v); } else u = (uint64_t)v;
    if (!u) t[k++] = '0';
    while (u) { t[k++] = (char)('0' + u % 10); u /= 10; }
    while (k) tk_bc(o, t[--k]);
}
static void tk_b100(tk_buf_t* o, int64_t v) {         /* Hundertstel -> "12.34" */
    if (v < 0) { tk_bc(o, '-'); v = -v; }
    tk_bi(o, v / 100); tk_bc(o, '.'); tk_bc(o, (char)('0' + (v / 10) % 10)); tk_bc(o, (char)('0' + v % 10));
}
/* Pixel (Seitenkoordinaten) in Hundertstel Punkt: 595.28pt / 640px */
static int64_t tk_pt(int px) { return (int64_t)px * 9301 / 100; }

#define TK_PDF_MAXSEITEN 1500
/* out: Ausgabepuffer (cap Byte). Rueckgabe: Groesse oder -1 (zu gross) */
static int64_t tk_pdf_bauen(uint8_t* out, uint32_t cap) {
    tk_layout();
    if (tk_seiten > TK_PDF_MAXSEITEN) return -1;
    static uint32_t offs[8 + 2 * TK_PDF_MAXSEITEN];
    tk_buf_t o = { out, 0, cap, 0 };
    tk_bs(&o, "%PDF-1.4\n");
    offs[1] = o.n; tk_bs(&o, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    static const char* fn[4] = { "Courier", "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique" };
    for (int f = 0; f < 4; f++) {
        offs[3 + f] = o.n;
        tk_bi(&o, 3 + f); tk_bs(&o, " 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /"); tk_bs(&o, fn[f]);
        tk_bs(&o, " /Encoding /WinAnsiEncoding >>\nendobj\n");
    }
    uint32_t zi = 0;
    for (int pg = 0; pg < tk_seiten; pg++) {
        tk_buf_t c = { tk_ps, 0, TK_PSCRATCH, 0 };
        int lastf = -1, lastsz = -1;
        while (zi < tk_zn && tk_z[zi].page == pg) {
            const tk_zeile_t* z = &tk_z[zi];
            int top = z->ay - pg * (TK_SEITE_H + TK_LUECKE);
            int hasg = 0;
            for (uint32_t k = z->s; k < z->e; k++) if (tk_a[k] & TK_G) hasg = 1;
            if (z->e == z->s) hasg = (tk_a[z->e] & TK_G) != 0;
            int base = top + (hasg ? 18 : 12);
            if ((z->fl & 4) && (z->fl & 2)) {            /* Aufzaehlungspunkt */
                int bo = base - 3 - (hasg ? 4 : 0);
                tk_bs(&c, "0 g "); tk_b100(&c, tk_pt(TK_RAND_X + 8)); tk_bc(&c, ' ');
                tk_b100(&c, tk_pt(TK_SEITE_H) - tk_pt(bo)); tk_bc(&c, ' ');
                tk_b100(&c, tk_pt(5)); tk_bc(&c, ' '); tk_b100(&c, tk_pt(5)); tk_bs(&c, " re f\n");
            }
            /* Laeufe gleichen Formats (ohne nachlaufende Leerzeichen) */
            uint32_t te = z->e; while (te > z->s && tk_t[te - 1] == ' ') te--;
            int basis = z->ns ? z->ex / z->ns : 0, rest = z->ns ? z->ex % z->ns : 0, kk = 0;
            int x = z->x;
            uint32_t i = z->s;
            while (i < te) {
                uint8_t f0 = tk_a[i] & TK_FMT & ~TK_U;
                uint8_t u0 = tk_a[i] & TK_U;
                uint32_t j = i; int x0 = x, w = 0;
                while (j < te && (tk_a[j] & TK_FMT & ~TK_U) == f0 && (tk_a[j] & TK_U) == u0) {
                    int cw = tk_cw(tk_a[j]);
                    if (tk_t[j] == ' ' && z->ns && kk < z->ns) { cw += basis + (kk < rest ? 1 : 0); kk++; }
                    w += cw; j++;
                }
                int fid = ((f0 & TK_B) ? 1 : 0) | ((f0 & TK_I) ? 2 : 0), big = (f0 & TK_G) != 0;
                int sz = big ? 2480 : 1240;
                if (fid != lastf || sz != lastsz) {
                    tk_bs(&c, "BT /F"); tk_bi(&c, fid); tk_bc(&c, ' '); tk_b100(&c, sz); tk_bs(&c, " Tf ET\n"); lastf = fid; lastsz = sz;
                }
                /* Leerzeichen einzeln positionieren ist unnoetig: Zeichenabstand (Tc) gleicht den Blocksatz aus */
                tk_bs(&c, "BT 0 g 1 0 0 1 "); tk_b100(&c, tk_pt(x0)); tk_bc(&c, ' ');
                tk_b100(&c, tk_pt(TK_SEITE_H) - tk_pt(base)); tk_bs(&c, " Tm ");
                tk_b100(&c, z->ns ? (int64_t)basis * 9301 / 100 : 0); tk_bs(&c, " Tw ");
                tk_bc(&c, '(');
                for (uint32_t k = i; k < j; k++) {
                    char ch = (char)tk_t[k];
                    if (ch == '(' || ch == ')' || ch == '\\') tk_bc(&c, '\\');
                    tk_bc(&c, ch);
                }
                tk_bs(&c, ") Tj ET\n");
                if (u0) {
                    tk_bs(&c, "0 g "); tk_b100(&c, tk_pt(x0)); tk_bc(&c, ' ');
                    tk_b100(&c, tk_pt(TK_SEITE_H) - tk_pt(base + 2) - 80); tk_bc(&c, ' ');
                    tk_b100(&c, tk_pt(w)); tk_bs(&c, " 0.80 re f\n");
                }
                x += w; i = j;
            }
            zi++;
        }
        if (c.fehler) return -1;
        offs[7 + 2 * pg] = o.n;
        tk_bi(&o, 7 + 2 * pg); tk_bs(&o, " 0 obj\n<< /Length "); tk_bi(&o, c.n); tk_bs(&o, " >>\nstream\n");
        if (o.n + c.n > o.cap) return -1;
        tk_cp(o.b + o.n, tk_ps, c.n); o.n += c.n;
        tk_bs(&o, "endstream\nendobj\n");
        offs[8 + 2 * pg] = o.n;
        tk_bi(&o, 8 + 2 * pg);
        tk_bs(&o, " 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595.28 841.89] /Contents ");
        tk_bi(&o, 7 + 2 * pg); tk_bs(&o, " 0 R /Resources << /Font << /F0 3 0 R /F1 4 0 R /F2 5 0 R /F3 6 0 R >> >> >>\nendobj\n");
    }
    offs[2] = o.n;
    tk_bs(&o, "2 0 obj\n<< /Type /Pages /Count "); tk_bi(&o, tk_seiten); tk_bs(&o, " /Kids [");
    for (int pg = 0; pg < tk_seiten; pg++) { tk_bi(&o, 8 + 2 * pg); tk_bs(&o, " 0 R "); }
    tk_bs(&o, "] >>\nendobj\n");
    uint32_t xref = o.n; int nobj = 7 + 2 * tk_seiten;
    tk_bs(&o, "xref\n0 "); tk_bi(&o, nobj); tk_bs(&o, "\n0000000000 65535 f \n");
    for (int k = 1; k < nobj; k++) {
        char t[11]; uint32_t v = offs[k];
        for (int q = 9; q >= 0; q--) { t[q] = (char)('0' + v % 10); v /= 10; } t[10] = 0;
        tk_bs(&o, t); tk_bs(&o, " 00000 n \n");
    }
    tk_bs(&o, "trailer\n<< /Size "); tk_bi(&o, nobj); tk_bs(&o, " /Root 1 0 R >>\nstartxref\n"); tk_bi(&o, xref); tk_bs(&o, "\n%%EOF\n");
    if (o.fehler) return -1;
    return o.n;
}

#endif
