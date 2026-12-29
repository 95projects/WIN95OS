/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * pdf.c — PDF-Betrachter fuer Win95OS.
 *
 * Eigener, vollstaendiger PDF-Leser (Header-Bibliotheken userlib/pdf_*.h): Objekt-/Querverweisleser mit Reparatur,
 * Verschluesselung (RC4 40/128, AES-128/256, Kennwortabfrage), Filter (Flate/LZW/RunLength/ASCII85/Hex/DCT/CCITT),
 * eingebettete Schriften (TrueType, CFF/Type1C, Type1, Type3, CID/Identity-H/V), Ersatzschriften (Liberation/DejaVu),
 * Bilder (Raw/Flate/JPEG/CCITT/JBIG2, Masken, SMask), Verlaeufe (Typ 1-7), Muster, Transparenz, Beschneidung,
 * optionale Ebenen, Anmerkungen (Erscheinungsstroeme), Gliederung, Verweise, Volltextsuche.
 *
 * Alle Tasten gibt es auch als Knoepfe in der Werkzeugleiste (userlib/leiste.h); ein Knopf ruft dieselbe taste()-Funktion
 * auf wie die Tastatur.
 *
 * Tasten:
 *   Strg+O  PDF oeffnen            Strg+S  Ansicht als BMP speichern     Strg+G  Gehe zu Seite
 *   Bild-ab / Bild-auf             naechste / vorige Seite                Pos1 / Ende  erste / letzte Seite
 *   Pfeile  scrollen (am Seitenrand: naechste/vorige Seite)               Leertaste / Rueck  Bildschirm weiter / zurueck
 *   + / -   Zoom                   w  Breite einpassen   f  Seite einpassen   1  100 %
 *   r / l   90 Grad drehen         Strg+F  Suchen        F3 / Shift+F3  naechster / voriger Treffer
 *   g       Gliederung             k  Verweise zeigen    n  Farben umkehren    i  Dokument-Info    F1  Hilfe
 *   Maus: ziehen = verschieben, Rad = scrollen (Strg+Rad = Zoom), Klick auf Verweis = folgen, Doppelklick = Breite <-> 100 %
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"
#define PDF_MIT_JBIG2 1
#include "pdf_doc.h"

/* ───────── Hilfsfunktionen des Laufzeitsystems (ohne libc) ───────── */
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

/* ───────── Fenster / Aufteilung ───────── */
#define VW 800
#define VH 520
#define STAT_H 24
#define KLIENT_B VW
#define SB_B 230                 /* Breite der Gliederung */
#define MARG 96                  /* Rand des Zwischenspeichers um den sichtbaren Bereich */
#define CAPPX ((VW + 2 * MARG) * (VH + 2 * MARG))
#define TXT_CAP 150000
#define HIT_MAX 2048
#define LINK_MAX 512
#define LIMIT_SEK 25

static int win, lh, klient_h;
static int sb_offen;                          /* Gliederung sichtbar */
static int vw_aktuell(void) { return sb_offen ? VW - SB_B : VW; }
static int vx_aktuell(void) { return sb_offen ? SB_B : 0; }

/* Speicher */
static uint8_t* block; static size_t block_n;
static uint8_t* fix_ende;                     /* Anfang des festen Bereichs hinten */
static uint8_t *pfad_op; static double *pfad_pt; static uint8_t *g_op; static double *g_pt; static uint8_t *t_op; static double *t_pt;
static pdf_tz* txt_z; static pdf_trect* hit_r;
static uint32_t* cvbuf; static uint32_t* vp; static uint32_t* pcbuf;
static uint8_t *dat, *pmem, *scr, *arena; static size_t dat_n, pmem_n, scr_n, arena_n;

/* Dokument */
static pdf_doc D; static pdf_rend R; static rscratch SCR;
static int offen_doc;
static char pfad[260]; static uint32_t datei_n;
static int nseiten, pg; static pdf_seite seite;
static char fehler[120];
static pdf_gl GL; static uint8_t gl_offen[4000];
static int gl_vis[4000], gl_nvis, gl_scroll;

/* Ansicht */
static double zoom = 1.3333; static int rot; static int fitmodus = 1;     /* 0 frei, 1 Breite, 2 Seite */
static double pwd, phd;                       /* Seitengroesse in Pixeln bei aktuellem Zoom/Drehung */
static int sx, sy;                            /* linke obere Ecke des Fensterausschnitts in Seitenpixeln */
static int invers, linkvis, info_an, hilfe_an;
static int dirty = 1;

/* Zwischenspeicher der gerenderten Ausschnitt */
static int c_gueltig, c_pg, c_rot, c_x0, c_y0, c_w, c_h; static double c_zoom;
static uint32_t c_warn; static int c_abbruch; static uint32_t c_ms;

/* Verweise / Text / Suche */
static pdf_link* links; static int nlinks; static int hover_link = -1;
static pdf_txt TXT; static int txt_gueltig;
static uint32_t such_q[64]; static int such_n; static char such_text[64];
static int nhit, hit_i; static int hit_pg = -1;
static char meldung[200]; static uint64_t meldung_t;

/* Ereignisse, die waehrend des Renderns eintrafen */
static struct event evq[48]; static int evq_n; static int render_laeuft, schliessen;

/* ───────── kleine Hilfen ───────── */
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void sapp(char* d, const char* s, int max) { int n = slen(d); int i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static int utoa(char* b, uint64_t v) { char t[24]; int l = 0, p = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) b[p++] = t[--l]; b[p] = 0; return p; }
static void sapp_n(char* d, uint64_t v, int max) { char n[24]; utoa(n, v); sapp(d, n, max); }
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static void melde(const char* t) { scopy(meldung, t, 200); meldung_t = sys_get_ticks(); dirty = 1; }
static void utf8_latin1(const char* s, char* out, int max) {
    int o = 0;
    while (*s && o < max - 1) {
        uint32_t c = (uint8_t)*s++;
        if (c >= 0xF0) { s += 3; c = '?'; }
        else if (c >= 0xE0) { uint32_t u = ((c & 15) << 12) | (((uint8_t)s[0] & 63) << 6) | ((uint8_t)s[1] & 63); s += 2; c = u == 0x2013 || u == 0x2014 ? '-' : u == 0x2018 || u == 0x2019 ? '\'' : u == 0x201C || u == 0x201D ? '"' : u == 0x2022 ? '*' : u == 0x20AC ? 0x80 : '?'; }
        else if (c >= 0xC0) { uint32_t u = ((c & 31) << 6) | ((uint8_t)s[0] & 63); s += 1; c = u < 256 ? u : '?'; }
        if (c < 32) c = ' ';
        out[o++] = (char)c;
    }
    out[o] = 0;
}

static uint32_t tick32(void) {
    uint32_t t = (uint32_t)sys_get_ticks();
    if (render_laeuft) {
        static uint32_t letzt;
        if ((uint32_t)(t - letzt) >= 4) {
            letzt = t;
            struct event e;
            while (evt_poll(&e)) {
                if (e.type == EVT_KEY && e.param1 == 27) R.abbruch = 1;
                else if (e.type == EVT_CLOSE) { schliessen = 1; R.abbruch = 1; }
                else if (e.type == EVT_MOVE) { /* verwerfen */ }
                else if (evq_n < 48) evq[evq_n++] = e;
            }
        }
    }
    return t;
}

/* ───────── Speicher aufteilen ───────── */
#define FIX_PFAD ((size_t)PDF_PATHOPS + sizeof(double) * PDF_PATHPTS + 6000 + sizeof(double) * 12000 + 20000 + sizeof(double) * 40000 + 4096)
#define FIX_TXT ((size_t)TXT_CAP * sizeof(pdf_tz) + HIT_MAX * sizeof(pdf_trect) + (size_t)LINK_MAX * sizeof(pdf_link) + 8192)
#define FIX_CV ((size_t)CAPPX * 4 + 4096)
#define FIX_VP ((size_t)VW * VH * 4 + 4096)
#define FIX_PC ((size_t)(1u << 20) * 4 + 4096)
#define FIX_ALLES (FIX_PFAD + FIX_TXT + FIX_CV + FIX_VP + FIX_PC)

static void fest_zuteilen(void) {
    uint8_t* p = block + block_n - FIX_ALLES;
    fix_ende = p;
    pfad_op = p; p += PDF_PATHOPS; p = (uint8_t*)(((uintptr_t)p + 15) & ~15ULL);
    pfad_pt = (double*)p; p += sizeof(double) * PDF_PATHPTS;
    g_op = p; p += 6000; p = (uint8_t*)(((uintptr_t)p + 15) & ~15ULL);
    g_pt = (double*)p; p += sizeof(double) * 12000;
    t_op = p; p += 20000; p = (uint8_t*)(((uintptr_t)p + 15) & ~15ULL);
    t_pt = (double*)p; p += sizeof(double) * 40000; p += 4096 - 4096;
    p = (uint8_t*)(((uintptr_t)p + 4095) & ~4095ULL);
    txt_z = (pdf_tz*)p; p += (size_t)TXT_CAP * sizeof(pdf_tz);
    hit_r = (pdf_trect*)p; p += HIT_MAX * sizeof(pdf_trect);
    p = (uint8_t*)(((uintptr_t)p + 15) & ~15ULL);
    links = (pdf_link*)p; p += (size_t)LINK_MAX * sizeof(pdf_link);
    p = (uint8_t*)(((uintptr_t)p + 4095) & ~4095ULL);
    cvbuf = (uint32_t*)p; p += (size_t)CAPPX * 4;
    p = (uint8_t*)(((uintptr_t)p + 4095) & ~4095ULL);
    vp = (uint32_t*)p; p += (size_t)VW * VH * 4;
    p = (uint8_t*)(((uintptr_t)p + 4095) & ~4095ULL);
    pcbuf = (uint32_t*)p;
}
/* Veraenderlichen Bereich fuer eine Datei der Groesse f einteilen; 0 = passt nicht */
static int variabel_zuteilen(size_t f) {
    size_t frei = (size_t)(fix_ende - block) & ~4095ULL;
    size_t F = (f + 4095) & ~4095ULL;
    size_t Smin = 6u << 20, Amin = 10u << 20, Pmin = 6u << 20;
    if (F + Pmin + Smin + Amin > frei) return 0;
    size_t P = F * 3 + (6u << 20);
    size_t S = 14u << 20, A = 24u << 20;
    size_t rest = frei - F;
    if (P + S + A > rest) {
        /* erst S und A auf Minimum, dann P */
        S = Smin; A = Amin;
        if (P + S + A > rest) P = rest - S - A;
        else { size_t extra = rest - P - S - A; S += extra / 3; A += extra - extra / 3; }
    }
    P &= ~4095ULL; S &= ~4095ULL; A &= ~4095ULL;
    dat = block; dat_n = F; pmem = dat + F; pmem_n = P; scr = pmem + P; scr_n = S; arena = scr + S; arena_n = A;
    return 1;
}

/* ───────── Dokument ───────── */
static void rend_neu(void) {
    pdf_rend_init(&R, &D, &SCR, arena, arena_n, pfad_op, pfad_pt, g_op, g_pt, t_op, t_pt);
    SCR.base = scr; SCR.cap = scr_n; SCR.pos = 0;
    R.zeit = tick32; R.t_ende = 0;
    R.pc_px = pcbuf; R.pc_cap = (size_t)(1u << 20);
}

static int datei_lesen(const char* p) {
    struct dir_eintrag st;
    if (file_stat(p, &st) != 0) { scopy(fehler, "Datei nicht gefunden.", 120); return -1; }
    if (!variabel_zuteilen(st.groesse)) { scopy(fehler, "Datei zu gross fuer den Arbeitsspeicher.", 120); return -1; }
    int fd = file_open(p);
    if (fd < 0) { scopy(fehler, "Datei konnte nicht geoeffnet werden.", 120); return -1; }
    size_t n = 0;
    for (;;) {
        if (n >= dat_n) break;
        size_t c = dat_n - n; if (c > 65536) c = 65536;
        int r = file_read(fd, dat + n, c);
        if (r <= 0) break;
        n += (size_t)r;
    }
    file_close(fd);
    datei_n = (uint32_t)n;
    return 0;
}

static void eingabe_zeichnen_rahmen(const char* titel, const char* text, int cursor);

static int eingabe(const char* titel, char* buf, int max, int maskiert);

static void gliederung_vis_bauen(void) {
    gl_nvis = 0;
    int sperre_ebene = -1;
    for (int i = 0; i < GL.n; i++) {
        pdf_gl_e* e = &GL.e[i];
        if (sperre_ebene >= 0) { if (e->ebene > sperre_ebene) continue; sperre_ebene = -1; }
        gl_vis[gl_nvis++] = i;
        if (e->hat_kinder && !gl_offen[i]) sperre_ebene = e->ebene;
    }
}

static void seite_oeffnen(int p);
static void ansicht_anpassen(void);

static int doc_oeffnen(const char* p) {
    fehler[0] = 0;
    if (datei_lesen(p) != 0) return -1;
    pdf_seiten_tabelle_vergessen();
    pdf_pw = 0; pdf_pwlen = 0;
    char pw[64]; pw[0] = 0;
    for (int versuch = 0; versuch < 4; versuch++) {
        int ok = pdf_oeffnen(&D, dat, datei_n, pmem, pmem_n);
        if (ok) break;
        if (D.fehler && slen(D.fehler) > 8 && D.fehler[0] == 'D' && D.fehler[1] == 'a' && D.fehler[4] == 'D') {   /* "Das Dokument verlangt ein Kennwort" */
            if (versuch == 3) { scopy(fehler, "Kennwort falsch.", 120); offen_doc = 0; return -1; }
            pw[0] = 0;
            int r = eingabe("Das Dokument ist geschuetzt - Kennwort:", pw, 64, 1);
            if (r <= 0) { scopy(fehler, "Kennwort erforderlich.", 120); offen_doc = 0; return -1; }
            pdf_pw = (const uint8_t*)pw; pdf_pwlen = (size_t)slen(pw);
            pdf_seiten_tabelle_vergessen();
            continue;
        }
        scopy(fehler, D.fehler ? D.fehler : "PDF konnte nicht gelesen werden.", 120);
        offen_doc = 0; return -1;
    }
    /* Kennwort bleibt bis zum Schliessen noetig (Zeichenketten werden beim Lesen entschluesselt, nicht spaeter) */
    nseiten = D.seitenzahl;
    if (nseiten < 1) { scopy(fehler, "Das Dokument enthaelt keine Seiten.", 120); offen_doc = 0; return -1; }
    scopy(pfad, p, 260);
    offen_doc = 1;
    rend_neu();
    gl_scroll = 0;
    for (int i = 0; i < 4000; i++) gl_offen[i] = 0;
    pdf_gliederung_laden(&D, &GL);
    for (int i = 0; i < GL.n; i++) gl_offen[i] = GL.e[i].offen && GL.e[i].ebene < 1;
    gliederung_vis_bauen();
    rot = 0; fitmodus = 1; c_gueltig = 0; such_n = 0; nhit = 0; hit_pg = -1; txt_gueltig = 0;
    seite_oeffnen(0);
    return 0;
}

/* ───────── Seite / Ansicht ───────── */
static void matrix_aktuell(pm_t* m, double z) { *m = pdf_seiten_matrix(&seite, z, rot * 90, &pwd, &phd); }

static void links_laden(void) {
    nlinks = pdf_links_holen(&D, &seite, links, LINK_MAX);
    hover_link = -1;
}

static void scroll_begrenzen(void) {
    int vw = vw_aktuell();
    int maxx = (int)pwd - vw, maxy = (int)phd - VH;
    if (maxx < 0) maxx = 0; if (maxy < 0) maxy = 0;
    if (sx > maxx) sx = maxx; if (sx < 0) sx = 0;
    if (sy > maxy) sy = maxy; if (sy < 0) sy = 0;
}

static void zoom_begrenzen(void) {
    double bw = (rot & 1) ? seite.box[3] - seite.box[1] : seite.box[2] - seite.box[0];
    double mx = 20000.0 / (bw > 1 ? bw : 1);
    if (zoom > mx) zoom = mx;
    if (zoom > 16.0) zoom = 16.0;
    if (zoom < 0.08) zoom = 0.08;
}

static void ansicht_anpassen(void) {
    double bw = (seite.rot + rot * 90.0 == 0) ? 0 : 0; (void)bw;
    int r = (((int)seite.rot + rot * 90) % 360 + 360) % 360;
    double w = seite.box[2] - seite.box[0], h = seite.box[3] - seite.box[1];
    if (r == 90 || r == 270) { double t = w; w = h; h = t; }
    int vw = vw_aktuell();
    if (fitmodus == 1) zoom = ((double)vw - 16) / w;
    else if (fitmodus == 2) { double zx = ((double)vw - 16) / w, zy = ((double)VH - 16) / h; zoom = zx < zy ? zx : zy; }
    zoom_begrenzen();
    pm_t m; matrix_aktuell(&m, zoom);
    scroll_begrenzen();
}

static void seite_oeffnen(int p) {
    if (p < 0) p = 0; if (p >= nseiten) p = nseiten - 1;
    if (!pdf_seite_holen(&D, p, &seite)) { melde("Seite nicht lesbar."); return; }
    pg = p;
    links_laden();
    txt_gueltig = 0; nhit = 0; hit_pg = -1;
    ansicht_anpassen();
    sx = 0; sy = 0; scroll_begrenzen();
    c_gueltig = 0; dirty = 1;
}

/* Text der aktuellen Seite (Seitenpixel bei Zoom 1) */
static void text_laden(void) {
    if (txt_gueltig) return;
    pm_t m1 = pdf_seiten_matrix(&seite, 1.0, rot * 90, &(double){0}, &(double){0});
    TXT.z = txt_z; TXT.cap = TXT_CAP; TXT.n = 0;
    SCR.pos = 0; R.zeit = tick32; R.t_ende = tick32() + 100 * 8;
    pdf_seite_text(&R, &seite, m1, &TXT);
    R.t_ende = 0;
    txt_gueltig = 1;
}
static int treffer_seite(void) {
    text_laden();
    int tr = 0;
    nhit = pdf_text_suchen(&TXT, such_q, such_n, hit_r, HIT_MAX, &tr);
    hit_pg = pg;
    return nhit;
}

/* ───────── Rendern ───────── */
static void ausschnitt_rendern(void) {
    int vw = vw_aktuell();
    int x0 = sx - MARG, y0 = sy - MARG;
    int x1 = sx + vw + MARG, y1 = sy + VH + MARG;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > (int)pwd) x1 = (int)pwd; if (y1 > (int)phd) y1 = (int)phd;
    if (x1 < x0 + 1) x1 = x0 + 1; if (y1 < y0 + 1) y1 = y0 + 1;
    int w = x1 - x0, h = y1 - y0;
    if ((size_t)w * h > CAPPX) { h = (int)(CAPPX / w); }
    rcanvas cv; cv.px = cvbuf; cv.w = w; cv.h = h; cv.ox = x0; cv.oy = y0;
    for (size_t i = 0; i < (size_t)w * h; i++) cvbuf[i] = 0xFFFFFFFFu;
    pm_t m; matrix_aktuell(&m, zoom);
    SCR.pos = 0; R.abbruch = 0; R.t_ende = tick32() + 100 * LIMIT_SEK; R.zeit = tick32;
    uint32_t t0 = (uint32_t)sys_get_ticks();
    render_laeuft = 1;
    pdf_seite_zeichnen(&R, &seite, &cv, m);
    render_laeuft = 0;
    c_ms = ((uint32_t)sys_get_ticks() - t0) * 10;
    c_warn = R.warn; c_abbruch = R.abbruch; R.t_ende = 0;
    c_gueltig = 1; c_pg = pg; c_rot = rot; c_zoom = zoom; c_x0 = x0; c_y0 = y0; c_w = w; c_h = h;
}

static void cache_sichern(void) {
    int vw = vw_aktuell();
    int ok = c_gueltig && c_pg == pg && c_rot == rot && c_zoom == zoom;
    if (ok) {
        int x1 = imin(sx + vw, (int)pwd), y1 = imin(sy + VH, (int)phd);
        if (sx < c_x0 || sy < c_y0 || x1 > c_x0 + c_w || y1 > c_y0 + c_h) ok = 0;
    }
    if (ok) return;
    /* Hinweis "Rendere ..." */
    gfx_fill_rect(win, 0, lh + VH, VW, STAT_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, lh + VH, VW, STAT_H, 0);
    gfx_draw_text(win, 8, lh + VH + 4, "Seite wird gezeichnet ... (Esc = abbrechen)", COLOR_BLACK);
    gfx_flush();
    ausschnitt_rendern();
}


/* ───────── Drucken: alle Seiten in ca. 150 dpi zeichnen und an den Druckdialog des Systems abgeben ───────── */
#define DR_DPI 150
#define DR_MAXSEITEN 120
static uint32_t* dr_puf; static size_t dr_cap;
static void drucken(void) {
    if (!offen_doc) return;
    int sav_pg = pg, sav_sx = sx, sav_sy = sy;
    if (!pdf_seite_holen(&D, 0, &seite)) { melde("Seite nicht lesbar."); return; }
    double z = (double)DR_DPI / 72.0, w0, h0;
    pm_t m0 = pdf_seiten_matrix(&seite, z, 0, &w0, &h0); (void)m0;
    int W = (int)w0, H = (int)h0;
    if (W < 16 || H < 16) { melde("Seitengroesse ungueltig."); seite_oeffnen(sav_pg); return; }
    /* nicht groesser als 4 Mio. Pixel je Seite (A4 mit 150 dpi: 2,2 Mio.) */
    while ((size_t)W * H > 4000000u) { z *= 0.9; pdf_seiten_matrix(&seite, z, 0, &w0, &h0); W = (int)w0; H = (int)h0; }
    size_t bytes = (size_t)W * H * 4;
    if (dr_cap < bytes) { size_t pg4 = (bytes + 4095) / 4096; dr_puf = (uint32_t*)sys_alloc(pg4); dr_cap = dr_puf ? pg4 * 4096 : 0; }
    if (!dr_puf) { melde("Nicht genug Speicher zum Drucken."); seite_oeffnen(sav_pg); return; }
    int n = nseiten < DR_MAXSEITEN ? nseiten : DR_MAXSEITEN;
    const char* nm = pfad; for (const char* t = pfad; *t; t++) if (*t == '\\' || *t == '/') nm = t + 1;
    if (druck_beginnen(*nm ? nm : "PDF-Dokument", W, H, n) != 0) { melde("Drucken nicht moeglich."); seite_oeffnen(sav_pg); return; }
    int fertig = 0;
    for (int i = 0; i < n; i++) {
        char t[80]; scopy(t, "Seite ", 80); { char nb[16]; utoa(nb, (uint64_t)(i + 1)); sapp(t, nb, 80); sapp(t, " von ", 80); utoa(nb, (uint64_t)n); sapp(t, nb, 80); sapp(t, " wird fuer den Druck gezeichnet ...", 80); }
        gfx_fill_rect(win, 0, lh + VH, VW, STAT_H, COLOR_GREY);
        gfx_draw_bevel(win, 0, lh + VH, VW, STAT_H, 0);
        gfx_draw_text(win, 8, lh + VH + 4, t, COLOR_BLACK);
        gfx_flush();
        if (!pdf_seite_holen(&D, i, &seite)) { for (size_t k = 0; k < (size_t)W * H; k++) dr_puf[k] = 0xFFFFFFFFu; }
        else {
            double pw1, ph1;
            double zi = z;
            pdf_seiten_matrix(&seite, zi, 0, &pw1, &ph1);
            if (pw1 > W || ph1 > H) { double a = (double)W / pw1, b = (double)H / ph1; zi = z * (a < b ? a : b); }
            pm_t m = pdf_seiten_matrix(&seite, zi, 0, &pw1, &ph1);
            for (size_t k = 0; k < (size_t)W * H; k++) dr_puf[k] = 0xFFFFFFFFu;
            rcanvas cv; cv.px = dr_puf; cv.w = W; cv.h = H; cv.ox = 0; cv.oy = 0;
            SCR.pos = 0; R.abbruch = 0; R.t_ende = tick32() + 100 * LIMIT_SEK; R.zeit = tick32;
            render_laeuft = 1;
            pdf_seite_zeichnen(&R, &seite, &cv, m);
            render_laeuft = 0; R.t_ende = 0;
        }
        if (druck_seite(dr_puf, H) != 0) break;
        fertig++;
    }
    c_gueltig = 0;
    seite_oeffnen(sav_pg); sx = sav_sx; sy = sav_sy; scroll_begrenzen();
    if (fertig == n && pdf_pwlen == 0 && dat && datei_n > 16) druck_original(dat, (uint32_t)datei_n);   /* ohne Kennwort: Drucker mit PDF-Annahme bekommt das Original */
    if (fertig == n) druck_oeffnen(); else melde("Drucken abgebrochen: zu wenig Speicher.");
    dirty = 1;
}

/* ───────── Anzeige ───────── */
static void vp_bauen(void) {
    int vw = vw_aktuell();
    uint32_t bg = invers ? 0x00202020 : 0x00707070;
    for (int i = 0; i < vw * VH; i++) vp[i] = bg;
    if (!offen_doc) return;
    cache_sichern();
    int px0 = (int)pwd < vw ? (vw - (int)pwd) / 2 : -sx;
    int py0 = (int)phd < VH ? (VH - (int)phd) / 2 : -sy;
    int pw = (int)pwd, ph = (int)phd;
    /* Schatten + Rand */
    for (int y = imax(py0 + 4, 0); y < imin(py0 + ph + 4, VH); y++) for (int x = imax(px0 + 4, 0); x < imin(px0 + pw + 4, vw); x++) vp[y * vw + x] = invers ? 0x00101010 : 0x00505050;
    for (int y = imax(py0, 0); y < imin(py0 + ph, VH); y++) {
        int pyy = y - py0;
        if (pyy < c_y0 || pyy >= c_y0 + c_h) continue;
        const uint32_t* src = cvbuf + (size_t)(pyy - c_y0) * c_w;
        for (int x = imax(px0, 0); x < imin(px0 + pw, vw); x++) {
            int pxx = x - px0;
            if (pxx < c_x0 || pxx >= c_x0 + c_w) continue;
            uint32_t c = src[pxx - c_x0] & 0xFFFFFF;
            vp[y * vw + x] = invers ? (c ^ 0xFFFFFF) : c;
        }
    }
    /* Suchtreffer */
    if (nhit > 0 && hit_pg == pg) {
        for (int i = 0; i < nhit; i++) {
            int x0 = (int)(hit_r[i].x0 * zoom) + px0, x1 = (int)(hit_r[i].x1 * zoom) + px0 + 1, y0 = (int)(hit_r[i].y0 * zoom) + py0, y1 = (int)(hit_r[i].y1 * zoom) + py0 + 1;
            x0 = imax(x0, 0); y0 = imax(y0, 0); x1 = imin(x1, vw); y1 = imin(y1, VH);
            for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
                uint32_t c = vp[y * vw + x];
                uint32_t r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
                if (i == hit_i) { r = r * 255 / 255; g = g * 150 / 255; b = b * 40 / 255; if (r < 200) r = 200; }
                else { b = b * 60 / 255; }
                vp[y * vw + x] = (r << 16) | (g << 8) | b;
            }
        }
    }
    /* Verweisrahmen */
    if (linkvis || hover_link >= 0) {
        pm_t m; matrix_aktuell(&m, zoom);
        for (int i = 0; i < nlinks; i++) {
            if (!linkvis && i != hover_link) continue;
            double X[4], Y[4];
            pm_pt(&m, links[i].r[0], links[i].r[1], &X[0], &Y[0]); pm_pt(&m, links[i].r[2], links[i].r[3], &X[1], &Y[1]);
            int x0 = (int)imin((int)X[0], (int)X[1]) + px0, x1 = imax((int)X[0], (int)X[1]) + px0, y0 = imin((int)Y[0], (int)Y[1]) + py0, y1 = imax((int)Y[0], (int)Y[1]) + py0;
            uint32_t col = i == hover_link ? 0x00FF4000 : 0x000060FF;
            for (int x = imax(x0, 0); x <= imin(x1, vw - 1); x++) { if (y0 >= 0 && y0 < VH) vp[y0 * vw + x] = col; if (y1 >= 0 && y1 < VH) vp[y1 * vw + x] = col; }
            for (int y = imax(y0, 0); y <= imin(y1, VH - 1); y++) { if (x0 >= 0 && x0 < vw) vp[y * vw + x0] = col; if (x1 >= 0 && x1 < vw) vp[y * vw + x1] = col; }
        }
    }
}

static void textbox(int x, int y, const char* t) {
    int w = slen(t) * 8 + 8;
    gfx_fill_rect(win, x, y, w, 20, 0x00FFFFE1);
    gfx_draw_rect(win, x, y, w, 20, COLOR_BLACK);
    gfx_draw_text(win, x + 4, y + 2, t, COLOR_BLACK);
}

static int k_ok(void) { return offen_doc; }
static int k_mehr(void) { return offen_doc && nseiten > 1; }
static int k_info(void) { return info_an; }
static int k_gl(void) { return sb_offen; }
static int k_lk(void) { return linkvis; }
static int k_inv(void) { return invers; }
static int k_sw(void) { return offen_doc && such_n > 0; }
static int k_gl_da(void) { return offen_doc && GL.n > 0; }
static const lk_t KNOEPFE[] = {
    { "Oeffnen", 'o', MOD_STRG, 0, 0 }, { "BMP", 's', MOD_STRG, 0, k_ok }, { "Drucken", 'p', MOD_STRG, 0, k_ok }, { "Info", 'i', 0, k_info, k_ok }, { "Hilfe", 0x0E, 0, 0, 0 },
    LK_TRENNER,
    { "|<", KEY_POS1, 0, 0, k_mehr }, { "<", 0x0B, 0, 0, k_mehr }, { ">", 0x0C, 0, 0, k_mehr }, { ">|", KEY_ENDE, 0, 0, k_mehr }, { "Gehe zu", 'g', MOD_STRG, 0, k_mehr },
    LK_TRENNER,
    { "+", '+', 0, 0, k_ok }, { "-", '-', 0, 0, k_ok }, { "Breite", 'w', 0, 0, k_ok }, { "Seite", 'f', 0, 0, k_ok }, { "100%", '1', 0, 0, k_ok },
    LK_TRENNER,
    { "Rechts", 'r', 0, 0, k_ok }, { "Links", 'l', 0, 0, k_ok },
    LK_TRENNER,
    { "Suchen", 'f', MOD_STRG, 0, k_ok }, { "Weiter", 0x10, 0, 0, k_sw }, { "Zurueck", 0x10, MOD_SHIFT, 0, k_sw },
    LK_TRENNER,
    { "Gliederung", 'g', 0, k_gl, k_gl_da }, { "Verweise", 'k', 0, k_lk, k_ok }, { "Invers", 'n', 0, k_inv, k_ok },
};
#define NK LK_N(KNOEPFE)

static void gliederung_zeichnen(void) {
    int x = 0, y0 = lh, h = VH;
    gfx_fill_rect(win, x, y0, SB_B, h, 0x00FFFFFF);
    gfx_draw_line(win, SB_B - 1, y0, SB_B - 1, y0 + h - 1, COLOR_DARK_GREY);
    int zeilen = h / 16;
    if (GL.n == 0) { gfx_draw_text(win, 8, y0 + 8, "Keine Gliederung", COLOR_DARK_GREY); return; }
    for (int i = 0; i < zeilen; i++) {
        int vi = gl_scroll + i; if (vi >= gl_nvis) break;
        pdf_gl_e* e = &GL.e[gl_vis[vi]];
        int ex = 4 + e->ebene * 12, ey = y0 + i * 16;
        if (e->hat_kinder) gfx_draw_text(win, ex, ey, gl_offen[gl_vis[vi]] ? "-" : "+", COLOR_BLUE);
        char t[64]; utf8_latin1(e->titel, t, 64);
        int maxz = (SB_B - ex - 20) / 8; if (maxz < 1) maxz = 1; if (maxz < 63) t[maxz] = 0;
        gfx_draw_text(win, ex + 12, ey, t, e->seite == pg ? COLOR_BLUE : COLOR_BLACK);
    }
}

static void status_zeichnen(void) {
    gfx_fill_rect(win, 0, lh + VH, VW, STAT_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, lh + VH, VW, STAT_H, 0);
    char s[200]; s[0] = 0;
    if (meldung[0] && sys_get_ticks() - meldung_t < 500) scopy(s, meldung, 200);
    else if (offen_doc) {
        sapp(s, "Seite ", 200); sapp_n(s, (uint64_t)(pg + 1), 200); sapp(s, "/", 200); sapp_n(s, (uint64_t)nseiten, 200);
        sapp(s, "  |  ", 200); sapp_n(s, (uint64_t)(zoom * 75.0 + 0.5), 200); sapp(s, "%", 200);
        if (rot) { sapp(s, "  |  ", 200); sapp_n(s, (uint64_t)(rot * 90), 200); sapp(s, " Grad", 200); }
        if (nhit > 0 && hit_pg == pg) { sapp(s, "  |  Treffer ", 200); sapp_n(s, (uint64_t)(hit_i + 1), 200); sapp(s, "/", 200); sapp_n(s, (uint64_t)nhit, 200); }
        if (hover_link >= 0) {
            pdf_link* L = &links[hover_link];
            sapp(s, "  |  ", 200);
            if (L->art == LK_URI) { sapp(s, L->uri, 200); }
            else if (L->art == LK_SEITE) { sapp(s, "Seite ", 200); sapp_n(s, (uint64_t)(L->seite + 1), 200); }
            else sapp(s, "Seitenwechsel", 200);
        } else {
            if (c_abbruch) sapp(s, "  |  abgebrochen", 200);
            if (c_warn & PW_ZEIT) sapp(s, "  |  Zeitlimit", 200);
            if (c_warn & PW_JPX) sapp(s, "  |  JPEG2000-Bild nicht darstellbar", 200);
            else if (c_warn & PW_JBIG2) sapp(s, "  |  JBIG2-Bild fehlerhaft/nicht darstellbar", 200);
            else if (c_warn & PW_SPEICHER) sapp(s, "  |  Speicher knapp", 200);
            else if (c_warn & PW_BILD) sapp(s, "  |  Bild fehlerhaft", 200);
            else if (c_warn & PW_SCHRIFT) sapp(s, "  |  Schrift ersetzt", 200);
        }
    } else scopy(s, fehler[0] ? fehler : "Kein Dokument geladen", 200);
    gfx_draw_text(win, 8, lh + VH + 4, s, COLOR_BLACK);
}

static void info_zeichnen(void) {
    int x = vx_aktuell() + 8, y = lh + 8;
    char t[200], u[160], v[160];
    scopy(t, "Datei:    ", 200); { int p = slen(pfad), q = p; while (q > 0 && pfad[q - 1] != '\\') q--; sapp(t, pfad + q, 200); } textbox(x, y, t); y += 22;
    scopy(t, "Groesse:  ", 200); sapp_n(t, (datei_n + 1023) / 1024, 200); sapp(t, " KB, ", 200); sapp_n(t, (uint64_t)nseiten, 200); sapp(t, " Seiten", 200); textbox(x, y, t); y += 22;
    pdf_info_feld(&D, "Title", u, 160); utf8_latin1(u, v, 160); if (v[0]) { scopy(t, "Titel:    ", 200); sapp(t, v, 200); textbox(x, y, t); y += 22; }
    pdf_info_feld(&D, "Author", u, 160); utf8_latin1(u, v, 160); if (v[0]) { scopy(t, "Autor:    ", 200); sapp(t, v, 200); textbox(x, y, t); y += 22; }
    pdf_info_feld(&D, "Producer", u, 160); utf8_latin1(u, v, 160); if (v[0]) { scopy(t, "Erzeugt:  ", 200); sapp(t, v, 200); textbox(x, y, t); y += 22; }
    pdf_info_feld(&D, "Creator", u, 160); utf8_latin1(u, v, 160); if (v[0]) { scopy(t, "Programm: ", 200); sapp(t, v, 200); textbox(x, y, t); y += 22; }
    pdf_info_feld(&D, "CreationDate", u, 160); if (u[0]) {
        scopy(t, "Datum:    ", 200);
        const char* q = u; if (q[0] == 'D' && q[1] == ':') q += 2;
        int ok = 1; for (int i = 0; i < 8; i++) if (q[i] < '0' || q[i] > '9') ok = 0;
        if (ok) {   /* D:JJJJMMTThhmmss -> TT.MM.JJJJ hh:mm */
            char f[24]; int o = 0;
            f[o++] = q[6]; f[o++] = q[7]; f[o++] = '.'; f[o++] = q[4]; f[o++] = q[5]; f[o++] = '.';
            for (int i = 0; i < 4; i++) f[o++] = q[i];
            if (q[8] >= '0' && q[8] <= '9' && q[9] >= '0' && q[9] <= '9' && q[10] >= '0' && q[10] <= '9' && q[11] >= '0' && q[11] <= '9') { f[o++] = ' '; f[o++] = q[8]; f[o++] = q[9]; f[o++] = ':'; f[o++] = q[10]; f[o++] = q[11]; }
            f[o] = 0; sapp(t, f, 200);
        } else sapp(t, u, 200);
        textbox(x, y, t); y += 22; }
    scopy(t, "Seite:    ", 200);
    { double w = (seite.box[2] - seite.box[0]) * 25.4 / 72.0, h = (seite.box[3] - seite.box[1]) * 25.4 / 72.0; sapp_n(t, (uint64_t)(w + 0.5), 200); sapp(t, " x ", 200); sapp_n(t, (uint64_t)(h + 0.5), 200); sapp(t, " mm", 200); }
    textbox(x, y, t); y += 22;
    scopy(t, "Schutz:   ", 200); sapp(t, D.krypto > 0 ? (D.krypto == 1 ? "RC4 (verschluesselt)" : D.krypto == 2 ? "AES-128 (verschluesselt)" : "AES-256 (verschluesselt)") : "keiner", 200); textbox(x, y, t); y += 22;
    if (D.repariert) { textbox(x, y, "Hinweis:  Querverweise wurden repariert"); y += 22; }
    scopy(t, "Zeichnen: ", 200); sapp_n(t, c_ms, 200); sapp(t, " ms", 200); textbox(x, y, t);
}
static void hilfe_zeichnen(void) {
    static const char* const Z[] = {
        "Strg+O Oeffnen   Strg+S Ansicht als BMP   Strg+G Gehe zu Seite   F1 Hilfe",
        "Bild-ab/-auf naechste/vorige Seite   Pos1/Ende erste/letzte Seite",
        "Pfeile scrollen (am Rand: Seitenwechsel)   Leertaste/Rueck Bildschirm weiter/zurueck",
        "+ / -  Zoom   w Breite   f Seite einpassen   1 = 100 %   Strg+Rad Zoom",
        "r / l  Drehen   n Farben umkehren   k Verweise zeigen   g Gliederung   i Info",
        "Strg+F Suchen   F3 / Shift+F3 naechster / voriger Treffer   Esc Treffer loeschen",
        "Maus: ziehen = verschieben   Klick auf Verweis = folgen   Doppelklick = Breite <-> 100 %",
    };
    int x = 40, y = lh + 40, w = 720, h = 24 + 7 * 20 + 16;
    gfx_fill_rect(win, x, y, w, h, 0x00FFFFE1); gfx_draw_rect(win, x, y, w, h, COLOR_BLACK);
    gfx_draw_text(win, x + 8, y + 6, "Tastenbelegung (jede Taste gibt es auch als Knopf)", COLOR_BLACK);
    for (int i = 0; i < 7; i++) gfx_draw_text(win, x + 8, y + 30 + i * 20, Z[i], COLOR_BLACK);
}

static void alles_zeichnen(void) {
    vp_bauen();
    zeiger_bereich(vx_aktuell(), lh, vw_aktuell(), VH, ZG_TEXT);
    gfx_blit(win, vx_aktuell(), lh, vw_aktuell(), VH, vp);
    if (sb_offen) gliederung_zeichnen();
    leiste_zeichnen(win, KNOEPFE, NK, KLIENT_B);
    if (!offen_doc) {
        const char* t = fehler[0] ? fehler : "Knopf Oeffnen oder Strg+O: PDF-Datei oeffnen";
        int w = slen(t) * 8;
        gfx_draw_text(win, (VW - w) / 2, lh + VH / 2 - 8, t, fehler[0] ? rgb(255, 160, 160) : COLOR_GREY);
    }
    if (offen_doc && info_an) info_zeichnen();
    if (hilfe_an) hilfe_zeichnen();
    status_zeichnen();
}

/* ───────── Eingabe-Dialog ───────── */
static void eingabe_zeichnen_rahmen(const char* titel, const char* text, int cursor) {
    int w = 520, h = 100, x = (VW - w) / 2, y = lh + VH / 2 - 40;
    gfx_fill_rect(win, x, y, w, h, COLOR_GREY); gfx_draw_bevel(win, x, y, w, h, 1);
    gfx_draw_text(win, x + 10, y + 8, titel, COLOR_BLACK);
    gfx_fill_rect(win, x + 10, y + 30, w - 20, 22, COLOR_WHITE); gfx_draw_bevel(win, x + 10, y + 30, w - 20, 22, 0);
    gfx_draw_text(win, x + 14, y + 34, text, COLOR_BLACK);
    gfx_fill_rect(win, x + 14 + cursor * 8, y + 34, 2, 14, COLOR_BLACK);
    wg_fenster_setzen(win);
    wg_knopf(x + w - 210, y + 62, 90, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + w - 110, y + 62, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}
/* 1 = Enter, 0 = Esc, -1 = Fenster geschlossen */
static int eingabe(const char* titel, char* buf, int max, int maskiert) {
    int n = slen(buf);
    for (;;) {
        alles_zeichnen();
        char sh[80]; int k = n; if (k > 60) k = 60;
        if (maskiert) { for (int i = 0; i < k; i++) sh[i] = '*'; sh[k] = 0; }
        else { const char* b = buf + (n - k); int i; for (i = 0; i < k; i++) sh[i] = b[i]; sh[k] = 0; }
        eingabe_zeichnen_rahmen(titel, sh, k);
        gfx_flush();
        struct event e;
        if (!evt_wait(&e)) continue;
        if (e.type == EVT_CLOSE) { schliessen = 1; return -1; }
        if (e.type == EVT_CLICK) {
            int dx = (VW - 520) / 2, dy = lh + VH / 2 - 40;
            if (wg_knopf_getroffen(dx + 310, dy + 62, 90, WG_KNOPF_H, e.param1, e.param2)) return 1;
            if (wg_knopf_getroffen(dx + 410, dy + 62, 100, WG_KNOPF_H, e.param1, e.param2)) return 0;
        }
        if (e.type == EVT_KEY) {
            int c = e.param1;
            if (c == 27) return 0;
            if (c == '\n' || c == '\r') return 1;
            if (c == '\b') { if (n > 0) buf[--n] = 0; }
            else if (c >= 32 && c < 256 && n < max - 1) { buf[n++] = (char)c; buf[n] = 0; }
        }
    }
}

/* ───────── Navigation ───────── */
static void zu_seite(int p, int ans_ende) {
    if (!offen_doc) return;
    if (p < 0) p = 0; if (p >= nseiten) p = nseiten - 1;
    int alt_nhit = nhit; (void)alt_nhit;
    int such = such_n > 0;
    seite_oeffnen(p);
    if (ans_ende) { sy = (int)phd; scroll_begrenzen(); }
    if (such) { treffer_seite(); hit_i = 0; }
    dirty = 1;
}
static void zu_ziel(int p, int has_top, double top) {
    zu_seite(p, 0);
    if (has_top) {
        pm_t m; matrix_aktuell(&m, zoom);
        double x, y; pm_pt(&m, 0, top, &x, &y);
        sy = (int)y - 12; scroll_begrenzen();
    }
}
static void zoom_setzen(double z, int ankerx, int ankery) {   /* Anker: Punkt im Ausschnitt, der stehen bleibt */
    if (!offen_doc) return;
    double fx = ((double)(sx + ankerx) - ((int)pwd < vw_aktuell() ? -(vw_aktuell() - (int)pwd) / 2.0 : 0)) / (pwd > 0 ? pwd : 1);
    double fy = ((double)(sy + ankery) - ((int)phd < VH ? -(VH - (int)phd) / 2.0 : 0)) / (phd > 0 ? phd : 1);
    zoom = z; fitmodus = 0; zoom_begrenzen();
    pm_t m; matrix_aktuell(&m, zoom);
    sx = (int)(fx * pwd) - ankerx; sy = (int)(fy * phd) - ankery;
    scroll_begrenzen(); dirty = 1;
}
static void scrollen(int dx, int dy) {
    if (!offen_doc) return;
    int vw = vw_aktuell();
    int maxy = (int)phd - VH; if (maxy < 0) maxy = 0;
    int maxx = (int)pwd - vw; if (maxx < 0) maxx = 0;
    if (dy > 0 && sy >= maxy) { if (pg + 1 < nseiten) zu_seite(pg + 1, 0); return; }
    if (dy < 0 && sy <= 0) { if (pg > 0) zu_seite(pg - 1, 1); return; }
    sx += dx; sy += dy; scroll_begrenzen(); dirty = 1;
}
static void treffer_zeigen(void) {
    if (nhit <= 0 || hit_pg != pg) return;
    int vw = vw_aktuell();
    int cx = (int)((hit_r[hit_i].x0 + hit_r[hit_i].x1) / 2 * zoom), cy = (int)((hit_r[hit_i].y0 + hit_r[hit_i].y1) / 2 * zoom);
    if ((int)pwd > vw) sx = cx - vw / 2;
    if ((int)phd > VH) sy = cy - VH / 2;
    scroll_begrenzen(); dirty = 1;
}
static int abbruch_taste(void) {
    struct event e;
    while (evt_poll(&e)) {
        if (e.type == EVT_KEY && e.param1 == 27) return 1;
        if (e.type == EVT_CLOSE) { schliessen = 1; return 1; }
    }
    return 0;
}
static void suche_weiter(int richtung) {
    if (!offen_doc || such_n <= 0) return;
    if (hit_pg != pg) { treffer_seite(); hit_i = richtung > 0 ? 0 : nhit - 1; }
    else hit_i += richtung;
    if (nhit > 0 && hit_i >= 0 && hit_i < nhit) { treffer_zeigen(); return; }
    /* naechste Seite mit Treffern */
    int start = pg;
    for (int k = 1; k <= nseiten; k++) {
        int p = ((start + richtung * k) % nseiten + nseiten) % nseiten;
        char t[80]; scopy(t, "Suche: Seite ", 80); sapp_n(t, (uint64_t)(p + 1), 80); sapp(t, " ... (Esc = Abbruch)", 80);
        gfx_fill_rect(win, 0, lh + VH, VW, STAT_H, COLOR_GREY); gfx_draw_bevel(win, 0, lh + VH, VW, STAT_H, 0); gfx_draw_text(win, 8, lh + VH + 4, t, COLOR_BLACK); gfx_flush();
        if (abbruch_taste()) { melde("Suche abgebrochen."); return; }
        seite_oeffnen(p);
        if (treffer_seite() > 0) { hit_i = richtung > 0 ? 0 : nhit - 1; treffer_zeigen(); return; }
    }
    melde("Nicht gefunden.");
}
static void suchen_dialog(void) {
    if (!offen_doc) return;
    char t[64]; scopy(t, such_text, 64);
    int r = eingabe("Suchen nach:", t, 60, 0);
    dirty = 1;
    if (r < 0) return;
    if (r == 0 || !t[0]) { such_n = 0; nhit = 0; hit_pg = -1; return; }
    scopy(such_text, t, 64);
    uint32_t cps[64]; int n = pdf_utf8_cps(t, cps, 63);
    /* Latin-1 -> Codepunkte steht schon richtig (Eingabe liefert 0..255) */
    {   int o = 0; for (int i = 0; i < slen(t) && o < 63; i++) cps[o++] = (uint8_t)t[i]; n = o; }
    for (int i = 0; i < n; i++) such_q[i] = pdf_fold(cps[i]);
    such_n = n;
    hit_pg = -1; nhit = 0; hit_i = 0;
    if (treffer_seite() > 0) { hit_i = 0; treffer_zeigen(); }
    else { hit_i = -1; suche_weiter(1); }
}
static void gehe_zu_dialog(void) {
    if (!offen_doc) return;
    char t[16]; t[0] = 0;
    int r = eingabe("Gehe zu Seite:", t, 12, 0);
    dirty = 1;
    if (r <= 0) return;
    int v = 0; for (int i = 0; t[i]; i++) if (t[i] >= '0' && t[i] <= '9') v = v * 10 + (t[i] - '0');
    if (v >= 1) zu_seite(v - 1, 0);
}

/* Ansicht als BMP */
static int als_bmp_speichern(const char* p) {
    int vw = vw_aktuell(), dw = vw, dh = VH;
    uint32_t stride = ((uint32_t)dw * 3 + 3) & ~3u;
    uint64_t gesamt = 54 + (uint64_t)stride * dh;
    file_delete(p);
    if (file_create(p) != 0) return -1;
    int fd = file_open(p); if (fd < 0) return -1;
    uint8_t kopf[54]; for (int i = 0; i < 54; i++) kopf[i] = 0;
    kopf[0] = 'B'; kopf[1] = 'M';
    kopf[2] = (uint8_t)gesamt; kopf[3] = (uint8_t)(gesamt >> 8); kopf[4] = (uint8_t)(gesamt >> 16); kopf[5] = (uint8_t)(gesamt >> 24);
    kopf[10] = 54; kopf[14] = 40; kopf[18] = (uint8_t)dw; kopf[19] = (uint8_t)(dw >> 8); kopf[22] = (uint8_t)dh; kopf[23] = (uint8_t)(dh >> 8); kopf[26] = 1; kopf[28] = 24;
    if (file_write(fd, kopf, 54) != 54) { file_close(fd); return -1; }
    static uint8_t zeile[VW * 3 + 4];
    for (int y = dh - 1; y >= 0; y--) {
        for (uint32_t i = 0; i < stride; i++) zeile[i] = 0;
        for (int x = 0; x < dw; x++) { uint32_t c = vp[y * vw + x]; zeile[x * 3] = (uint8_t)c; zeile[x * 3 + 1] = (uint8_t)(c >> 8); zeile[x * 3 + 2] = (uint8_t)(c >> 16); }
        if (file_write(fd, zeile, stride) != (int)stride) { file_close(fd); return -1; }
    }
    file_close(fd);
    return 0;
}
static void bmp_dialog(void) {
    if (!offen_doc) return;
    char p[260]; scopy(p, pfad, 260);
    { int q = slen(p); while (q > 0 && p[q - 1] != '.' && p[q - 1] != '\\') q--; if (q > 0 && p[q - 1] == '.') { p[q] = 0; sapp(p, "BMP", 260); } }
    vp_bauen();
    int r = datei_dialog(win, KLIENT_B, klient_h, 1, "Ansicht als BMP speichern", "BMP", p);
    if (r < 0) { schliessen = 1; return; }
    if (r == 1) melde(als_bmp_speichern(p) == 0 ? "Gespeichert." : "Speichern fehlgeschlagen.");
    dirty = 1;
}
static void oeffnen_dialog(void) {
    char p[260]; scopy(p, pfad[0] ? pfad : eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, klient_h, 0, "PDF oeffnen", "PDF", p);
    if (r < 0) { schliessen = 1; return; }
    dirty = 1;
    if (r == 1) { if (doc_oeffnen(p) != 0) melde(fehler); }
}

/* ───────── Tasten ───────── */
static void taste(int c, int mod) {
    int strg = (mod & MOD_STRG) != 0, shift = (mod & MOD_SHIFT) != 0;
    int lc = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    dirty = 1;
    if (hilfe_an) { hilfe_an = 0; return; }
    if (strg) {
        if (lc == 'o') oeffnen_dialog();
        else if (lc == 's') bmp_dialog();
        else if (lc == 'p') drucken();
        else if (lc == 'f') suchen_dialog();
        else if (lc == 'g') gehe_zu_dialog();
        return;
    }
    int schritt = shift ? 240 : 60;
    switch (c) {
    case 27: nhit = 0; hit_pg = -1; hilfe_an = 0; info_an = 0; return;
    case KEY_F1: hilfe_an = 1; return;
    case 0x10: suche_weiter(shift ? -1 : 1); return;        /* F3 */
    case 0x0C: zu_seite(pg + 1, 0); return;
    case 0x0B: zu_seite(pg - 1, 0); return;
    case KEY_POS1: zu_seite(0, 0); return;
    case KEY_ENDE: zu_seite(nseiten - 1, 0); return;
    case ' ': scrollen(0, VH - 40); return;
    case '\b': scrollen(0, -(VH - 40)); return;
    case KEY_HOCH: scrollen(0, -schritt); return;
    case KEY_RUNTER: scrollen(0, schritt); return;
    case KEY_LINKS: if ((int)pwd > vw_aktuell()) scrollen(-schritt, 0); else zu_seite(pg - 1, 0); return;
    case KEY_RECHTS: if ((int)pwd > vw_aktuell()) scrollen(schritt, 0); else zu_seite(pg + 1, 0); return;
    }
    if (!offen_doc) return;
    switch (lc) {
    case '+': case '=': zoom_setzen(zoom * 1.25, vw_aktuell() / 2, VH / 2); break;
    case '-': case '_': zoom_setzen(zoom / 1.25, vw_aktuell() / 2, VH / 2); break;
    case 'w': fitmodus = 1; ansicht_anpassen(); sx = 0; scroll_begrenzen(); break;
    case 'f': fitmodus = 2; ansicht_anpassen(); sx = 0; sy = 0; scroll_begrenzen(); break;
    case '0': fitmodus = 2; ansicht_anpassen(); sx = 0; sy = 0; scroll_begrenzen(); break;
    case '1': zoom_setzen(96.0 / 72.0, vw_aktuell() / 2, VH / 2); break;
    case 'r': rot = (rot + 1) & 3; txt_gueltig = 0; nhit = 0; hit_pg = -1; c_gueltig = 0; if (fitmodus) ansicht_anpassen(); else { pm_t m; matrix_aktuell(&m, zoom); } sx = 0; sy = 0; scroll_begrenzen(); links_laden(); if (such_n) { treffer_seite(); hit_i = 0; } break;
    case 'l': rot = (rot + 3) & 3; txt_gueltig = 0; nhit = 0; hit_pg = -1; c_gueltig = 0; if (fitmodus) ansicht_anpassen(); else { pm_t m; matrix_aktuell(&m, zoom); } sx = 0; sy = 0; scroll_begrenzen(); links_laden(); if (such_n) { treffer_seite(); hit_i = 0; } break;
    case 'i': info_an = !info_an; break;
    case 'n': invers = !invers; break;
    case 'k': linkvis = !linkvis; break;
    case 'g': if (GL.n > 0) { sb_offen = !sb_offen; if (fitmodus) ansicht_anpassen(); scroll_begrenzen(); c_gueltig = 0; } else melde("Dieses Dokument hat keine Gliederung."); break;
    }
}

/* ───────── Maus ───────── */
static int drag, drag_x, drag_y, drag_sx, drag_sy, drag_bewegt;
static uint64_t letzter_klick; static int letzt_x, letzt_y;

static int link_an(int mx, int my) {     /* mx,my im Ausschnitt */
    if (!offen_doc) return -1;
    int vw = vw_aktuell();
    int px0 = (int)pwd < vw ? (vw - (int)pwd) / 2 : -sx;
    int py0 = (int)phd < VH ? (VH - (int)phd) / 2 : -sy;
    pm_t m; matrix_aktuell(&m, zoom);
    for (int i = nlinks - 1; i >= 0; i--) {
        double X0, Y0, X1, Y1;
        pm_pt(&m, links[i].r[0], links[i].r[1], &X0, &Y0); pm_pt(&m, links[i].r[2], links[i].r[3], &X1, &Y1);
        int x0 = (int)(X0 < X1 ? X0 : X1) + px0, x1 = (int)(X0 < X1 ? X1 : X0) + px0, y0 = (int)(Y0 < Y1 ? Y0 : Y1) + py0, y1 = (int)(Y0 < Y1 ? Y1 : Y0) + py0;
        if (mx >= x0 && mx <= x1 && my >= y0 && my <= y1) return i;
    }
    return -1;
}
static void link_folgen(int i) {
    pdf_link* L = &links[i];
    if (L->art == LK_SEITE) zu_ziel(L->seite, L->has_top, L->top);
    else if (L->art == LK_URI) { char t[200]; scopy(t, "Adresse: ", 200); sapp(t, L->uri, 200); sapp(t, "  (im Browser eingeben)", 200); melde(t); }
    else if (L->art == LK_NAMED) { if (L->named == 1) zu_seite(pg + 1, 0); else if (L->named == 2) zu_seite(pg - 1, 0); else if (L->named == 3) zu_seite(0, 0); else if (L->named == 4) zu_seite(nseiten - 1, 0); }
}
static void gl_klick(int x, int y) {
    int vi = gl_scroll + (y - lh) / 16;
    if (vi < 0 || vi >= gl_nvis) return;
    int i = gl_vis[vi]; pdf_gl_e* e = &GL.e[i];
    int ex = 4 + e->ebene * 12;
    if (e->hat_kinder && x >= ex - 2 && x < ex + 10) { gl_offen[i] = !gl_offen[i]; gliederung_vis_bauen(); return; }
    if (e->seite >= 0) zu_ziel(e->seite, e->has_top, e->top);
}

static void klick(int x, int y) {
    if (hilfe_an) { hilfe_an = 0; dirty = 1; return; }
    if (y < lh) {
        int c, m;
        if (leiste_klick(KNOEPFE, NK, KLIENT_B, x, y, &c, &m)) taste(c, m);
        dirty = 1; return;
    }
    y -= lh;
    if (y >= VH) return;
    if (sb_offen && x < SB_B) { gl_klick(x, y + lh); dirty = 1; return; }
    x -= vx_aktuell();
    if (!offen_doc) return;
    int li = link_an(x, y);
    if (li >= 0) { link_folgen(li); dirty = 1; return; }
    uint64_t t = sys_get_ticks();
    if (t - letzter_klick < 40 && x - letzt_x < 6 && letzt_x - x < 6 && y - letzt_y < 6 && letzt_y - y < 6) {
        if (fitmodus == 1) zoom_setzen(96.0 / 72.0, x, y); else { fitmodus = 1; ansicht_anpassen(); sx = 0; scroll_begrenzen(); }
        letzter_klick = 0; dirty = 1; return;
    }
    letzter_klick = t; letzt_x = x; letzt_y = y;
    drag = 1; drag_x = x; drag_y = y; drag_sx = sx; drag_sy = sy; drag_bewegt = 0;
}
static void bewegung(int x, int y) {
    if (y < lh || !offen_doc) return;
    y -= lh; x -= vx_aktuell();
    if (drag) {
        if (!mouse_left_held()) { drag = 0; }
        else {
            sx = drag_sx - (x - drag_x); sy = drag_sy - (y - drag_y); scroll_begrenzen(); dirty = 1; return;
        }
    }
    int li = (x >= 0 && y >= 0 && y < VH) ? link_an(x, y) : -1;
    if (li != hover_link) { hover_link = li; dirty = 1; }
}

static void rad(int rasten, int mod, int mx, int my) {
    if (!offen_doc) return;
    if (sb_offen && mx < SB_B && my >= lh) {
        gl_scroll += rasten * 3; int maxs = gl_nvis - VH / 16; if (maxs < 0) maxs = 0; if (gl_scroll > maxs) gl_scroll = maxs; if (gl_scroll < 0) gl_scroll = 0;
        dirty = 1; return;
    }
    if (mod & MOD_STRG) { for (int d = rasten; d < 0; d++) zoom_setzen(zoom * 1.2, vw_aktuell() / 2, VH / 2); for (int d = rasten; d > 0; d--) zoom_setzen(zoom / 1.2, vw_aktuell() / 2, VH / 2); return; }
    if (mod & MOD_SHIFT) { sx += rasten * 60; scroll_begrenzen(); dirty = 1; return; }
    scrollen(0, rasten * 60);
}

/* ───────── Start ───────── */
static void ereignis(struct event* e, int* laeuft) {
    if (e->type == EVT_CLOSE) *laeuft = 0;
    else if (e->type == EVT_REDRAW) dirty = 1;
    else if (e->type == EVT_KEY) taste(e->param1, e->param2);
    else if (e->type == EVT_CLICK) klick(e->param1, e->param2);
    else if (e->type == EVT_MOVE) bewegung(e->param1, e->param2);
    else if (e->type == EVT_SCROLL) { rad(e->param1, e->param2, 0, lh + 1); }
}

void _start(void) {
    pdf_stack_min = (uintptr_t)__builtin_frame_address(0) - 40 * 1024;   /* 64-KB-Stapel: rekursive PDF-Funktionen brechen rechtzeitig ab */
    lh = leiste_hoehe(KNOEPFE, NK, KLIENT_B);
    klient_h = lh + VH + STAT_H;
    win = win_create("PDF-Betrachter", 10, 4, KLIENT_B + 6, klient_h + 24);
    if (win < 0) sys_exit();
    static const uint64_t versuche[4] = { 92ULL << 20, 64ULL << 20, 48ULL << 20, 40ULL << 20 };
    for (int i = 0; i < 4 && !block; i++) {
        if (versuche[i] < FIX_ALLES + (24ULL << 20)) continue;
        block = (uint8_t*)sys_alloc(versuche[i] / 4096); block_n = (size_t)versuche[i];
    }
    if (!block) {
        gfx_fill_rect(win, 0, 0, KLIENT_B, klient_h, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Kein Speicher fuer den PDF-Betrachter.", COLOR_RED);
        gfx_flush();
        struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }
    fest_zuteilen();
    {   char a[264];
        if (start_arg(a, 264) > 0) {
            int dr = (a[0] == '*' && a[1] == 'P' && a[2] == ' ');   /* Explorer: "Drucken" */
            if (doc_oeffnen(dr ? a + 3 : a) != 0) melde(fehler); else if (dr) drucken();
        }
    }
    struct event e;
    int laeuft = 1;
    while (laeuft && !schliessen) {
        if (evq_n > 0) { e = evq[0]; for (int i = 1; i < evq_n; i++) evq[i - 1] = evq[i]; evq_n--; }
        else evt_wait(&e);
        do {
            ereignis(&e, &laeuft);
            if (!laeuft || schliessen) break;
            if (evq_n > 0) { e = evq[0]; for (int i = 1; i < evq_n; i++) evq[i - 1] = evq[i]; evq_n--; continue; }
        } while (evt_poll(&e));
        if (dirty && laeuft && !schliessen) { dirty = 0; alles_zeichnen(); }
    }
    win_destroy(win);
    sys_exit();
}
