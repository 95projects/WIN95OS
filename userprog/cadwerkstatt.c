/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * cadwerkstatt.c — CAD Werkstatt (Paket CADWERKSTATT.PKG). Kern und Grenzen: userlib/werkkern.h.
 *
 * Drei Ansichten: Koerper (3D), Skizze des gewaehlten Merkmals (bemasst, mit Griffen), technische Zeichnung
 * (drei Ansichten nach DIN, Schraegbild, Masse, Schriftfeld; drucken oder als BMP).
 * Links der Verlauf, rechts die Masse des gewaehlten Merkmals. Jede Taste gibt es auch als Knopf.
 */
#include "spiel.h"
#include "w95math.h"
#include "werkimport.h"
#include "leiste.h"
#include "dateidialog.h"
#include "font.h"

/* der Uebersetzer erzeugt diese Aufrufe bei grossen Strukturkopien */
void* memcpy(void* d, const void* q, unsigned long n) { uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)q; while (n--) *a++ = *b++; return d; }

#define LB 176
#define VW 560
#define VH 440
#define RB 200
#define SH 20
#define KB (LB + VW + RB)
#define LH LK_H(3)
#define KH (LH + VH + SH)
#define BW 1120                 /* Zeichenblatt A4 quer */
#define BH 792
#define RUECK 24                /* Rueckgaengig-Schritte */
#define CA_SEITEN 12288         /* 48 MB fuer boolesche Operationen */
#define SELK 3000

enum { A_KOERPER, A_SKIZZE, A_BLATT };

static int win, dirty = 1;
static wk_teil_t T;
static wk_teil_t* rueck;        /* RUECK * 2 Plaetze: zurueck | wieder vor */
static int n_rueck, n_vor;
static uint32_t* bild;          /* VW x VH */
static float* tiefe;
static uint32_t* blatt;         /* BW x BH */
static float* btiefe;
static uint8_t* puffer;         /* Datei-Ausgabe */
#define PUFFER_MAX WK_DATEI_MAX
static D3* selk; static int n_selk;

static int ansicht = A_KOERPER, sel = -1, hilfe, kanten = 1, schieben, fang_nr = 2, punkte_setzen;
static double k_g = 35, k_n = 28, k_s = 5;          /* Drehwinkel, Neigung, Pixel je mm */
static D3 k_z;
static double s_s = 7, s_ox, s_oy;                  /* Skizze: Massstab und Mitte */
static int feld, edit;                              /* gewaehltes Feld, Eingabe laeuft */
static int kante_waehlen, hover_seg = -1;           /* Rundung/Fase: Kante anklicken */
static char etext[16]; static int elen;
static char dname[64] = "TEIL";
static char meldung[96];
static double volumen;
static int mx, my, ziehen, zx, zy, zgriff = -1, zbewegt, punkt_sel = -1, geaendert, schliessen_frage;

static const double FANG[5] = { 0.1, 0.5, 1, 5, 10 };
static const char* const MAT_NAME[3] = { "Stahl", "Aluminium", "Kunststoff PLA" };
static const char* const MAT_KURZ[3] = { "St", "Al", "PLA" };
static const double MAT_DICHTE[3] = { 7.85, 2.70, 1.24 };
static const char* const FORM_NAME[4] = { "Rechteck", "Kreis", "Vieleck", "Freiform" };

/* ───────── kleine Helfer ───────── */
static int an_text(char* z, int p, const char* s) { while (*s) z[p++] = *s++; z[p] = 0; return p; }
static int an_zahl(char* z, int p, double v) { p += w_dtoa(z + p, v, 2, 1); z[p] = 0; return p; }
static void melde(const char* t) { int i = 0; while (t[i] && i < 94) { meldung[i] = t[i]; i++; } meldung[i] = 0; dirty = 1; }
static int in(int x, int y, int w, int h) { return mx >= x && mx < x + w && my >= y && my < y + h; }
static double rasten(double v) { double f = FANG[fang_nr]; return w_floor(v / f + 0.5) * f; }

/* ───────── Berechnen und Verlauf ───────── */
static void umriss_auswahl(void) {
    n_selk = 0;
    if (sel < 0 || sel >= T.n) return;
    const wk_merkmal_t* m = &T.m[sel];
    if (m->art == WK_KANTE) {                     /* der Kantenzug, aus dem letzten Berechnen */
        for (int i = 0; i + 1 < wk_zeig_n && n_selk < SELK; i++, n_selk++) { selk[n_selk * 2] = wk_zeig[i]; selk[n_selk * 2 + 1] = wk_zeig[i + 1]; }
        return;
    }
    int nk = m->art == WK_DREH ? 1 : m->kreis;
    for (int a = 0; a < m->muster; a++) for (int b = 0; b < nk; b++) {
        if (wk_werkzeug(m, a * m->du, a * m->dv, 2 * W_PI * b / nk) != WK_OK) return;
        if (m->durch && m->op == WK_WEG && m->art == WK_HOCH) return;   /* reicht weit hinaus: kein Rahmen */
        for (int i = 0; i < wk_nwk && n_selk < SELK; i++, n_selk++) { selk[n_selk * 2] = wk_wk[i * 2]; selk[n_selk * 2 + 1] = wk_wk[i * 2 + 1]; }
    }
}
static void neu_rechnen(void) {
    wk_zeig_fuer = sel; hover_seg = -1;
    int r = wk_berechne(&T);
    volumen = d_abs(wk_volumen(wk_tri, wk_nt));
    if (r != WK_OK) {
        char z[96]; int p = an_text(z, 0, "Merkmal ");
        p = an_zahl(z, p, wk_fehler_bei + 1);
        an_text(z, p, r == WK_E_PROFIL ? " - Umriss ungueltig" : r == WK_E_GROSS ? " - Mass zu gross" : r == WK_E_ACHSE ? " - Umriss liegt links der Achse" : r == WK_E_KANTE ? " - Kante nicht gefunden" : " - zu verwickelt");
        melde(z);
    } else meldung[0] = 0;
    umriss_auswahl();
    dirty = 1;
}
static void merken(void) {                       /* vor jeder Aenderung */
    if (n_rueck == RUECK) { for (int i = 1; i < RUECK; i++) rueck[i - 1] = rueck[i]; n_rueck--; }
    rueck[n_rueck++] = T; n_vor = 0; geaendert = 1; schliessen_frage = 0;
}
static void zurueck(void) {
    if (!n_rueck) { melde("Nichts zurueckzunehmen"); return; }
    rueck[RUECK + n_vor++] = T; T = rueck[--n_rueck]; geaendert = 1;
    if (sel >= T.n) sel = T.n - 1;
    neu_rechnen();
}
static void wieder(void) {
    if (!n_vor) { melde("Nichts zu wiederholen"); return; }
    rueck[n_rueck++] = T; T = rueck[RUECK + --n_vor]; geaendert = 1;
    if (sel >= T.n) sel = T.n - 1;
    neu_rechnen();
}

static void skizze_einpassen(void);
static void einpassen(void) {
    D3 lo, hi; wk_grenzen(&lo, &hi);
    k_z = d3((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2);
    D3 d = d_sub(hi, lo); double r = w_sqrt(d_dot(d, d));
    k_s = r > 1e-6 ? (VH - 60) / r : 5;
    skizze_einpassen();
}
static void skizze_einpassen(void) {
    s_ox = s_oy = 0; s_s = 7;
    if (sel >= 0 && sel < T.n) {
        double x[WK_PROFIL], y[WK_PROFIL]; int n = wk_umriss(&T.m[sel], x, y);
        if (n) {
            double a = x[0], b = x[0], c = y[0], e = y[0];
            for (int i = 1; i < n; i++) { if (x[i] < a) a = x[i]; if (x[i] > b) b = x[i]; if (y[i] < c) c = y[i]; if (y[i] > e) e = y[i]; }
            s_ox = (a + b) / 2; s_oy = (c + e) / 2;
            double s1 = (VW - 140) / (b - a + 1e-3), s2 = (VH - 120) / (e - c + 1e-3);
            s_s = s1 < s2 ? s1 : s2; if (s_s > 40) s_s = 40; if (s_s < 0.05) s_s = 0.05;
        }
    }
    dirty = 1;
}

/* ───────── Zeichnen in einen Bildspeicher ───────── */
typedef struct { uint32_t* px; float* z; int w, h; D3 r, u, f, c; double s, cx, cy; } sicht_t;

static inline void punkt(sicht_t* s, int x, int y, uint32_t f) { if (x >= 0 && y >= 0 && x < s->w && y < s->h) s->px[y * s->w + x] = f; }
static void linie(sicht_t* s, double x0, double y0, double x1, double y1, uint32_t f, int strich) {
    double dx = x1 - x0, dy = y1 - y0; double l = d_abs(dx) > d_abs(dy) ? d_abs(dx) : d_abs(dy);
    if (l > 20000) return;
    int n = (int)l + 1;
    for (int i = 0; i <= n; i++) if (!strich || (i / strich) % 2 == 0) punkt(s, (int)(x0 + dx * i / n + 0.5), (int)(y0 + dy * i / n + 0.5), f);
}
static void text_in(sicht_t* s, int x, int y, const char* t, uint32_t f) {
    for (int i = 0; t[i]; i++) {
        const uint8_t* g = font_get_glyph(t[i]);
        for (int zy_ = 0; zy_ < 16; zy_++) for (int b = 0; b < 8; b++) if (g[zy_] & (0x80 >> b)) punkt(s, x + i * 8 + b, y + zy_, f);
    }
}
static inline void proj(const sicht_t* s, D3 p, double* x, double* y, double* d) {
    D3 q = d_sub(p, s->c);
    *x = s->cx + d_dot(q, s->r) * s->s; *y = s->cy - d_dot(q, s->u) * s->s; *d = d_dot(q, s->f);
}
static void dreiecke(sicht_t* s, int farbig) {
    D3 licht = d3(-s->f.x + 0.45 * s->u.x - 0.3 * s->r.x, -s->f.y + 0.45 * s->u.y - 0.3 * s->r.y, -s->f.z + 0.45 * s->u.z - 0.3 * s->r.z);
    double ll = w_sqrt(d_dot(licht, licht));
    for (int i = 0; i < wk_nt; i++) {
        double l; D3 n = wk_normale(wk_tri[i*3], wk_tri[i*3+1], wk_tri[i*3+2], &l);
        if (d_dot(n, s->f) > 1e-9) continue;              /* Rueckseite */
        double x[3], y[3], d[3];
        for (int k = 0; k < 3; k++) proj(s, wk_tri[i*3+k], &x[k], &y[k], &d[k]);
        double fl = (x[1]-x[0]) * (y[2]-y[0]) - (x[2]-x[0]) * (y[1]-y[0]);
        if (d_abs(fl) < 1e-9) continue;
        double hell = d_dot(n, licht) / ll; if (hell < 0) hell = 0;
        int g = (int)(70 + 160 * hell); if (g > 235) g = 235;
        static const uint8_t TON[6][3] = { {100,82,55}, {60,95,65}, {100,62,58}, {85,70,100}, {55,92,100}, {96,92,52} };
        uint32_t farbe = (uint32_t)((g * 88 / 100) << 16 | (g * 94 / 100) << 8 | (g + 18));
        if (wk_von[i]) { const uint8_t* t = TON[(wk_von[i] - 1) % 6]; int h = g + 20; farbe = (uint32_t)((h * t[0] / 100) << 16 | (h * t[1] / 100) << 8 | (h * t[2] / 100)); }
        double a = x[0], b = x[0], c = y[0], e = y[0];
        for (int k = 1; k < 3; k++) { if (x[k] < a) a = x[k]; if (x[k] > b) b = x[k]; if (y[k] < c) c = y[k]; if (y[k] > e) e = y[k]; }
        if (b < 0 || e < 0 || a >= s->w || c >= s->h) continue;
        int x0 = a < 0 ? 0 : (int)a, x1 = b >= s->w - 1 ? s->w - 1 : (int)b + 1, y0 = c < 0 ? 0 : (int)c, y1 = e >= s->h - 1 ? s->h - 1 : (int)e + 1;
        double inv = 1.0 / fl;
        /* Tiefe ist ueber der Bildebene linear */
        double dx1 = ((d[1]-d[0]) * (y[2]-y[0]) - (d[2]-d[0]) * (y[1]-y[0])) * inv;
        double dy1 = ((d[2]-d[0]) * (x[1]-x[0]) - (d[1]-d[0]) * (x[2]-x[0])) * inv;
        for (int py = y0; py <= y1; py++) {
            double fy = py + 0.0;
            for (int px = x0; px <= x1; px++) {
                double fx = px + 0.0;
                double w0 = ((x[1]-fx) * (y[2]-fy) - (x[2]-fx) * (y[1]-fy)) * inv;
                double w1 = ((x[2]-fx) * (y[0]-fy) - (x[0]-fx) * (y[2]-fy)) * inv;
                if (w0 < -0.001 || w1 < -0.001 || w0 + w1 > 1.001) continue;
                float tz = (float)(d[0] + dx1 * (fx - x[0]) + dy1 * (fy - y[0]));
                int o = py * s->w + px;
                if (tz < s->z[o]) { s->z[o] = tz; if (farbig) s->px[o] = farbe; }
            }
        }
    }
}
/* Linie mit Tiefentest; verdeckte Teile in farbe_hinten gestrichelt (0 = weglassen) */
static void kante3(sicht_t* s, D3 a, D3 b, uint32_t vorn, uint32_t hinten, int dick) {
    double x0, y0, d0, x1, y1, d1;
    proj(s, a, &x0, &y0, &d0); proj(s, b, &x1, &y1, &d1);
    double dx = x1 - x0, dy = y1 - y0; double l = d_abs(dx) > d_abs(dy) ? d_abs(dx) : d_abs(dy);
    if (l > 20000) return;
    int n = (int)l + 1;
    double tol = 2.2 / s->s;
    for (int i = 0; i <= n; i++) {
        double t = (double)i / n;
        int x = (int)(x0 + dx * t + 0.5), y = (int)(y0 + dy * t + 0.5);
        if (x < 1 || y < 1 || x >= s->w - 1 || y >= s->h - 1) continue;
        float zmax = -1e30f;
        for (int v = -1; v <= 1; v++) for (int u = -1; u <= 1; u++) { float z = s->z[(y + v) * s->w + x + u]; if (z > zmax) zmax = z; }
        if (d0 + (d1 - d0) * t <= zmax + tol) { punkt(s, x, y, vorn); if (dick) { punkt(s, x + 1, y, vorn); punkt(s, x, y + 1, vorn); } }
        else if (hinten && (i / 5) % 2 == 0 && s->px[y * s->w + x] != vorn) punkt(s, x, y, hinten);
    }
}
static void koerperkanten(sicht_t* s, uint32_t vorn, uint32_t hinten, int dick) {
    for (int i = 0; i < wk_nk; i++) {
        const wk_kn_t* k = &wk_kn[i];
        double n12 = (double)k->n1[0] * k->n2[0] + (double)k->n1[1] * k->n2[1] + (double)k->n1[2] * k->n2[2];
        double a = k->n1[0] * s->f.x + k->n1[1] * s->f.y + k->n1[2] * s->f.z;
        double b = k->n2[0] * s->f.x + k->n2[1] * s->f.y + k->n2[2] * s->f.z;
        if (n12 >= 0.93 && !((a < -1e-6) != (b < -1e-6))) continue;   /* weder scharf noch Umriss */
        kante3(s, k->a, k->b, vorn, hinten, dick);
    }
}
static void kamera(sicht_t* s, double gier, double neig) {
    double g = gier / 180 * W_PI, n = neig / 180 * W_PI;
    D3 e = d3(w_cos(n) * w_sin(g), -w_cos(n) * w_cos(g), w_sin(n));
    s->f = d3(-e.x, -e.y, -e.z);
    s->r = d3(w_cos(g), w_sin(g), 0);
    s->u = d_cross(s->r, s->f);
}

static void zeichne_koerper(void) {
    sicht_t s = { bild, tiefe, VW, VH, {0}, {0}, {0}, k_z, k_s, VW / 2.0, VH / 2.0 };
    kamera(&s, k_g, k_n);
    for (int y = 0; y < VH; y++) { int g = 244 - y * 60 / VH; for (int x = 0; x < VW; x++) { bild[y * VW + x] = (uint32_t)((g - 14) << 16 | (g - 4) << 8 | (g + 8)); tiefe[y * VW + x] = 1e30f; } }
    dreiecke(&s, 1);
    /* Grundraster in der Ebene z = 0 */
    double schritt = k_s > 12 ? 5 : k_s > 2.5 ? 10 : k_s > 0.5 ? 50 : 200;
    for (int i = -10; i <= 10; i++) {
        uint32_t f = i ? 0x00A8B4C4 : 0x00606878;
        kante3(&s, d3(i * schritt, -10 * schritt, 0), d3(i * schritt, 10 * schritt, 0), f, 0, 0);
        kante3(&s, d3(-10 * schritt, i * schritt, 0), d3(10 * schritt, i * schritt, 0), f, 0, 0);
    }
    if (kanten) koerperkanten(&s, 0x00101828, 0, 0);
    for (int i = 0; i < n_selk; i++) {
        double x0, y0, d0, x1, y1, d1; proj(&s, selk[i*2], &x0, &y0, &d0); proj(&s, selk[i*2+1], &x1, &y1, &d1);
        linie(&s, x0, y0, x1, y1, 0x00D02020, 0);
    }
    if (kante_waehlen && hover_seg >= 0) for (int i = 0; i < ket_m; i++) {
        double x0, y0, d0, x1, y1, d1; proj(&s, ket_p[i], &x0, &y0, &d0); proj(&s, ket_p[i + 1], &x1, &y1, &d1);
        for (int v = -1; v <= 1; v++) { linie(&s, x0 + v, y0, x1 + v, y1, 0x00FF8000, 0); linie(&s, x0, y0 + v, x1, y1 + v, 0x00FF8000, 0); }
    }
    /* Achsenkreuz unten links */
    for (int a = 0; a < 3; a++) {
        D3 v = d3(a == 0, a == 1, a == 2);
        double x = 34 + d_dot(v, s.r) * 24, y = VH - 34 - d_dot(v, s.u) * 24;
        uint32_t f = a == 0 ? 0x00C01818 : a == 1 ? 0x00108018 : 0x001830C0;
        linie(&s, 34, VH - 34, x, y, f, 0);
        text_in(&s, (int)x - 4 + (x > 34 ? 4 : -4), (int)y - 8, a == 0 ? "X" : a == 1 ? "Y" : "Z", f);
    }
}

/* ───────── Skizze ───────── */
static inline double sk_x(double a) { return VW / 2.0 + (a - s_ox) * s_s; }
static inline double sk_y(double b) { return VH / 2.0 - (b - s_oy) * s_s; }
static inline double sk_a(int x) { return s_ox + (x - VW / 2.0) / s_s; }
static inline double sk_b(int y) { return s_oy - (y - VH / 2.0) / s_s; }
static void in_ebene(int ebene, D3 p, double* a, double* b) {
    if (ebene == 1) { *a = p.x; *b = p.z; } else if (ebene == 2) { *a = p.y; *b = p.z; } else { *a = p.x; *b = p.y; }
}
/* Griffe: Position in Skizzen-Koordinaten. Rueckgabe: Anzahl. 0 = Mitte (verschieben) */
static int griffe(const wk_merkmal_t* m, double* a, double* b) {
    int n = 0;
    a[n] = m->u; b[n] = m->v; n++;
    if (m->form == WK_RECHTECK) for (int i = 0; i < 4; i++) { a[n] = m->u + (i == 1 || i == 2 ? 1 : -1) * m->b / 2; b[n] = m->v + (i >= 2 ? 1 : -1) * m->h / 2; n++; }
    else if (m->form == WK_KREIS || m->form == WK_VIELECK) { a[n] = m->u + m->b / 2; b[n] = m->v; n++; }
    else for (int i = 0; i < m->np; i++) { a[n] = m->u + m->p[i][0]; b[n] = m->v + m->p[i][1]; n++; }
    return n;
}
/* Masszahlen in der Skizze: Rechtecke zum Anklicken. art: 'b' Breite/Durchmesser, 'h' Hoehe */
static int mz_x[2], mz_y[2], mz_w[2], mz_n; static char mz_art[2];
static void masszahl(sicht_t* s, int x, int y, const char* t, char art) {
    int w = 0; while (t[w]) w++; w *= 8;
    for (int v = -1; v < 17; v++) for (int u = -3; u < w + 3; u++) punkt(s, x + u, y + v, 0x00FFFFFF);
    text_in(s, x, y, t, 0x001040A0);
    if (art && mz_n < 2) { mz_x[mz_n] = x - 3; mz_y[mz_n] = y - 1; mz_w[mz_n] = w + 6; mz_art[mz_n] = art; mz_n++; }
}
static void pfeilmass(sicht_t* s, double x0, double y0, double x1, double y1, uint32_t f) {
    linie(s, x0, y0, x1, y1, f, 0);
    double dx = x1 - x0, dy = y1 - y0, l = w_sqrt(dx * dx + dy * dy); if (l < 12) return;
    dx /= l; dy /= l;
    for (int e = 0; e < 2; e++) {
        double px = e ? x1 : x0, py = e ? y1 : y0, v = e ? -1 : 1;
        linie(s, px, py, px + v * dx * 8 - dy * 3, py + v * dy * 8 + dx * 3, f, 0);
        linie(s, px, py, px + v * dx * 8 + dy * 3, py + v * dy * 8 - dx * 3, f, 0);
    }
}
static void zeichne_skizze(void) {
    sicht_t s = { bild, tiefe, VW, VH, {0}, {0}, {0}, {0}, 1, 0, 0 };
    mz_n = 0;
    for (int i = 0; i < VW * VH; i++) bild[i] = 0x00FBFBF6;
    double r = FANG[fang_nr]; while (r * s_s < 9) r *= 10;
    for (double a = w_floor(sk_a(0) / r) * r; a <= sk_a(VW); a += r) linie(&s, sk_x(a), 0, sk_x(a), VH, 0x00E4E4EC, 0);
    for (double b = w_floor(sk_b(VH) / r) * r; b <= sk_b(0); b += r) linie(&s, 0, sk_y(b), VW, sk_y(b), 0x00E4E4EC, 0);
    linie(&s, sk_x(0), 0, sk_x(0), VH, 0x00909098, 0);
    linie(&s, 0, sk_y(0), VW, sk_y(0), 0x00909098, 0);
    if (sel < 0 || sel >= T.n) { text_in(&s, 20, 20, "?", 0); return; }
    const wk_merkmal_t* m = &T.m[sel];
    for (int i = 0; i < wk_nk; i++) {       /* der Koerper, blass, zur Orientierung */
        double a0, b0, a1, b1; in_ebene(m->ebene, wk_kn[i].a, &a0, &b0); in_ebene(m->ebene, wk_kn[i].b, &a1, &b1);
        const wk_kn_t* k = &wk_kn[i];
        if (k->n1[0]*k->n2[0] + k->n1[1]*k->n2[1] + k->n1[2]*k->n2[2] < 0.93f) linie(&s, sk_x(a0), sk_y(b0), sk_x(a1), sk_y(b1), 0x00C0C4CC, 0);
    }
    if (m->art == WK_DREH) linie(&s, sk_x(0), 0, sk_x(0), VH, 0x00C02020, 9);
    static double x[WK_PROFIL], y[WK_PROFIL], ax[WK_PROFIL], ay[WK_PROFIL];
    int n = wk_umriss(m, x, y);
    if (n) {
        int nr = n;
        int rund = m->art == WK_HOCH && m->ecke > 0 && m->form != WK_KREIS;
        if (rund) nr = wk_ecken(x, y, n, m->ecke, m->ecke_fase, m->ecke_fase ? 1 : 5, ax, ay);
        if (!rund || !nr) { nr = n; for (int i = 0; i < n; i++) { ax[i] = x[i]; ay[i] = y[i]; } }
        int nk = m->art == WK_DREH ? 1 : m->kreis;
        for (int a = m->muster - 1; a >= 0; a--) for (int b = nk - 1; b >= 0; b--) {
            double t = 2 * W_PI * b / nk, c = w_cos(t), sn = w_sin(t);
            for (int i = 0; i < nr; i++) {
                int j = (i + 1) % nr;
                double p0 = ax[i] + a * m->du, q0 = ay[i] + a * m->dv, p1 = ax[j] + a * m->du, q1 = ay[j] + a * m->dv;
                linie(&s, sk_x(p0 * c - q0 * sn), sk_y(p0 * sn + q0 * c), sk_x(p1 * c - q1 * sn), sk_y(p1 * sn + q1 * c), a || b ? 0x007090C0 : 0x001030A0, a || b ? 4 : 0);
            }
        }
        double l = x[0], rr = x[0], u = y[0], o = y[0];
        for (int i = 1; i < n; i++) { if (x[i] < l) l = x[i]; if (x[i] > rr) rr = x[i]; if (y[i] < u) u = y[i]; if (y[i] > o) o = y[i]; }
        char z[32]; int p;
        uint32_t mf = 0x001040A0;
        if (m->form == WK_KREIS || m->form == WK_VIELECK) {
            pfeilmass(&s, sk_x(m->u - m->b / 2), sk_y(m->v), sk_x(m->u + m->b / 2), sk_y(m->v), mf);
            z[0] = (char)0xD8; z[1] = ' '; z[2] = 0; an_zahl(z, 2, m->b);
            masszahl(&s, (int)sk_x(m->u) - 20, (int)sk_y(m->v) - 20, z, 'b');
        } else {
            int yy = (int)sk_y(u) + 22; if (yy > VH - 20) yy = VH - 20;
            int xx = (int)sk_x(l) - 22; if (xx < 60) xx = 60;
            linie(&s, sk_x(l), sk_y(u), sk_x(l), yy + 4, mf, 0); linie(&s, sk_x(rr), sk_y(u), sk_x(rr), yy + 4, mf, 0);
            pfeilmass(&s, sk_x(l), yy, sk_x(rr), yy, mf);
            z[0] = 0; an_zahl(z, 0, rr - l);
            masszahl(&s, (int)((sk_x(l) + sk_x(rr)) / 2) - 12, yy - 8, z, m->form == WK_RECHTECK ? 'b' : 0);
            linie(&s, sk_x(l), sk_y(u), xx - 4, sk_y(u), mf, 0); linie(&s, sk_x(l), sk_y(o), xx - 4, sk_y(o), mf, 0);
            pfeilmass(&s, xx, sk_y(u), xx, sk_y(o), mf);
            z[0] = 0; an_zahl(z, 0, o - u);
            masszahl(&s, xx - 36, (int)((sk_y(u) + sk_y(o)) / 2) - 8, z, m->form == WK_RECHTECK ? 'h' : 0);
        }
        if (rund && m->form == WK_RECHTECK) {
            p = an_text(z, 0, m->ecke_fase ? "C " : "R "); an_zahl(z, p, m->ecke);
            masszahl(&s, (int)sk_x(rr) + 8, (int)sk_y(o) - 20, z, 0);
        }
    }
    double ga[WK_MAXP + 6], gb[WK_MAXP + 6]; int ng = griffe(m, ga, gb);
    for (int i = 0; i < ng; i++) {
        int px = (int)sk_x(ga[i]), py = (int)sk_y(gb[i]);
        uint32_t f = i && m->form == WK_FREI && i - 1 == punkt_sel ? 0x00D02020 : i ? 0x001030A0 : 0x00208030;
        for (int v = -4; v <= 4; v++) for (int u = -4; u <= 4; u++) punkt(&s, px + u, py + v, (u == -4 || u == 4 || v == -4 || v == 4) ? f : 0x00FFFFFF);
    }
    char z[24]; int p = an_text(z, 0, "X "); p = an_zahl(z, p, rasten(sk_a(mx - LB))); p = an_text(z, p, "  Y "); an_zahl(z, p, rasten(sk_b(my - LH)));
    if (in(LB, LH, VW, VH)) text_in(&s, 8, VH - 18, z, 0x00404050);
}

/* ───────── Technische Zeichnung ───────── */
static const double MASSSTAEBE[] = { 20, 10, 5, 2, 1, 0.5, 0.2, 0.1, 0.05, 0.02, 0.01 };
static void rahmen(sicht_t* s, int x0, int y0, int x1, int y1) {
    linie(s, x0, y0, x1, y0, 0, 0); linie(s, x1, y0, x1, y1, 0, 0); linie(s, x1, y1, x0, y1, 0, 0); linie(s, x0, y1, x0, y0, 0, 0);
}
static void mass_w(sicht_t* s, double x0, double x1, double yk, double y, double wert) {
    char z[24]; z[0] = 0; an_zahl(z, 0, wert);
    linie(s, x0, yk, x0, y + 4, 0, 0); linie(s, x1, yk, x1, y + 4, 0, 0);
    pfeilmass(s, x0, y, x1, y, 0);
    int w = 0; while (z[w]) w++;
    text_in(s, (int)((x0 + x1) / 2) - w * 4, (int)y - 17, z, 0);
}
static void mass_h(sicht_t* s, double y0, double y1, double xk, double x, double wert) {
    char z[24]; z[0] = 0; an_zahl(z, 0, wert);
    linie(s, xk, y0, x - 4, y0, 0, 0); linie(s, xk, y1, x - 4, y1, 0, 0);
    pfeilmass(s, x, y0, x, y1, 0);
    int w = 0; while (z[w]) w++;
    text_in(s, (int)x - w * 8 - 4, (int)((y0 + y1) / 2) - 8, z, 0);
}
static void zeichne_blatt(void) {
    sicht_t s = { blatt, btiefe, BW, BH, {0}, {0}, {0}, {0}, 1, 0, 0 };
    for (int i = 0; i < BW * BH; i++) blatt[i] = 0x00FFFFFF;
    rahmen(&s, 20, 20, BW - 20, BH - 20);
    D3 lo, hi; wk_grenzen(&lo, &hi);
    D3 d = d_sub(hi, lo), c = d3((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2);
    double ppm = BW / 297.0;                     /* Pixel je mm auf dem Blatt */
    double ms = MASSSTAEBE[10];
    for (int i = 0; i < 11; i++) {
        double k = MASSSTAEBE[i] * ppm;
        /* Vorne + Links nebeneinander, Vorne + Oben untereinander, mit Platz fuer Masse */
        if ((d.x + d.y) * k <= BW - 470 && (d.z + d.y) * k <= BH - 260 && d.x * k <= 520 && d.y * k <= 300) { ms = MASSSTAEBE[i]; break; }
    }
    double k = ms * ppm;
    if (!wk_nt) return;
    double fx = 120 + d.x * k / 2, fy = 80 + d.z * k / 2;                       /* Mitte Vorderansicht */
    double oy = fy + d.z * k / 2 + 100 + d.y * k / 2;                           /* Draufsicht darunter (DIN) */
    double lx = fx + d.x * k / 2 + 140 + d.y * k / 2;                           /* Ansicht von links rechts daneben */
    for (int a = 0; a < 3; a++) {
        sicht_t v = s; v.c = c; v.s = k; v.cx = a == 2 ? lx : fx; v.cy = a == 1 ? oy : fy;
        if (a == 0) kamera(&v, 0, 0); else if (a == 1) kamera(&v, 0, 90); else kamera(&v, -90, 0);
        for (int i = 0; i < BW * BH; i++) btiefe[i] = 1e30f;
        dreiecke(&v, 0);
        koerperkanten(&v, 0x00000000, kanten ? 0x00707070 : 0, 1);
        /* Mittenkreuze und Durchmesser der Kreise, die man in dieser Ansicht von oben sieht */
        for (int f = 0; f < T.n; f++) {
            const wk_merkmal_t* m = &T.m[f];
            if (m->aus || m->art != WK_HOCH || m->form != WK_KREIS) continue;
            if (!((a == 0 && m->ebene == 1) || (a == 1 && m->ebene == 0) || (a == 2 && m->ebene == 2))) continue;
            int erstes = 1;
            for (int q = 0; q < m->muster; q++) for (int b = 0; b < m->kreis; b++) {
                double t = 2 * W_PI * b / m->kreis, pa = m->u + q * m->du, pb = m->v + q * m->dv;
                D3 p = wk_raum(m->ebene, pa * w_cos(t) - pb * w_sin(t), pa * w_sin(t) + pb * w_cos(t), m->w);
                double x, y, z; proj(&v, p, &x, &y, &z);
                double r = m->b / 2 * k + 5;
                linie(&v, x - r, y, x + r, y, 0x00404040, 7); linie(&v, x, y - r, x, y + r, 0x00404040, 7);
                if (erstes) {
                    char zt[32]; int pz = 0;
                    if (m->muster * m->kreis > 1) { pz = an_zahl(zt, pz, m->muster * m->kreis); pz = an_text(zt, pz, "x "); }
                    zt[pz++] = (char)0xD8; zt[pz++] = ' '; zt[pz] = 0; an_zahl(zt, pz, m->b);
                    double ex = x + m->b / 2 * k * 0.7 + 22, ey = y - m->b / 2 * k * 0.7 - 22;
                    linie(&v, x + m->b / 2 * k * 0.707, y - m->b / 2 * k * 0.707, ex, ey, 0, 0);
                    text_in(&v, (int)ex + 2, (int)ey - 14, zt, 0);
                    erstes = 0;
                }
            }
        }
    }
    mass_w(&s, fx - d.x * k / 2, fx + d.x * k / 2, fy + d.z * k / 2, fy + d.z * k / 2 + 34, d.x);
    mass_h(&s, fy - d.z * k / 2, fy + d.z * k / 2, fx - d.x * k / 2, fx - d.x * k / 2 - 34, d.z);
    mass_h(&s, oy - d.y * k / 2, oy + d.y * k / 2, fx - d.x * k / 2, fx - d.x * k / 2 - 34, d.y);
    mass_w(&s, lx - d.y * k / 2, lx + d.y * k / 2, fy + d.z * k / 2, fy + d.z * k / 2 + 34, d.y);
    {   /* Schraegbild, in den freien Platz rechts unten eingepasst */
        sicht_t v = s; v.c = c; v.cx = BW - 230; v.cy = BH - 300;
        double r = w_sqrt(d_dot(d, d)); v.s = r > 1e-6 ? 270 / r : 1;
        kamera(&v, 35, 30);
        if (v.cx - 140 > lx + d.y * k / 2 || v.cy - 140 > fy + d.z * k / 2 + 60) {
            for (int i = 0; i < BW * BH; i++) btiefe[i] = 1e30f;
            dreiecke(&v, 0);
            koerperkanten(&v, 0x00000000, 0, 0);
        }
    }
    /* Schriftfeld */
    int x0 = BW - 340, y0 = BH - 120;
    rahmen(&s, x0, y0, BW - 20, BH - 20);
    linie(&s, x0, y0 + 34, BW - 20, y0 + 34, 0, 0); linie(&s, x0, y0 + 67, BW - 20, y0 + 67, 0, 0);
    linie(&s, x0 + 160, y0 + 34, x0 + 160, BH - 20, 0, 0);
    text_in(&s, x0 + 10, y0 + 10, dname, 0);
    char z[48]; int p = 0; z[0] = 0;
    p = an_text(z, p, "M ");
    if (ms >= 1) { p = an_zahl(z, p, ms); an_text(z, p, " : 1"); } else { p = an_text(z, p, "1 : "); an_zahl(z, p, 1 / ms); }
    text_in(&s, x0 + 10, y0 + 43, z, 0);
    text_in(&s, x0 + 170, y0 + 43, "mm    DIN A4", 0);
    p = an_text(z, 0, MAT_KURZ[T.material]); p = an_text(z, p, "  "); p = an_zahl(z, p, volumen / 1000 * MAT_DICHTE[T.material]); an_text(z, p, " g");
    text_in(&s, x0 + 10, y0 + 76, z, 0);
    p = 0; z[0] = 0; p = an_zahl(z, p, volumen / 1000); an_text(z, p, " cm\xB3");
    text_in(&s, x0 + 170, y0 + 76, z, 0);
}
/* Blatt verkleinert in die Zeichenflaeche (Mittelwert, damit duenne Linien bleiben) */
static void blatt_zeigen(void) {
    int h = VW * BH / BW, oben = (VH - h) / 2;
    for (int i = 0; i < VW * VH; i++) bild[i] = 0x00808890;
    for (int y = 0; y < h; y++) for (int x = 0; x < VW; x++) {
        int r = 0, g = 0, b = 0;
        for (int v = 0; v < 2; v++) for (int u = 0; u < 2; u++) { uint32_t p = blatt[(2 * y + v) * BW + 2 * x + u]; r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; }
        bild[(y + oben) * VW + x] = (uint32_t)((r / 4) << 16 | (g / 4) << 8 | (b / 4));
    }
}

/* ───────── Felder rechts ───────── */
enum { F_EBENE, F_LAGE, F_WIRKUNG, F_X, F_Y, F_B, F_H, F_D, F_ECKEN, F_TIEFE, F_DURCH, F_WINKEL, F_ECKE, F_ECKART, F_OBEN, F_UNTEN, F_KANTART, F_MUSTER, F_DU, F_DV, F_KREIS, F_MASS, F_RX, F_RY, F_RZ, F_SKAL };
static const char* const FELD_NAME[] = { "Ebene", "Lage", "Wirkung", "Mitte X", "Mitte Y", "Breite", "Hoehe", "Durchm.", "Ecken", "Tiefe", "Durch alles", "Winkel",
                                         "Eckmass", "Eckenart", "Kante oben", "Kante unten", "Kantenart", "Anzahl", "Abstand X", "Abstand Y", "Im Kreis", "Mass", "Drehung X", "Drehung Y", "Drehung Z", "Massstab %" };
static int felder[24], n_felder;
static void felder_bauen(void) {
    n_felder = 0;
    if (sel < 0 || sel >= T.n) return;
    const wk_merkmal_t* m = &T.m[sel];
    #define F(x) felder[n_felder++] = (x)
    if (m->art >= WK_KANTE && ansicht == A_SKIZZE) ansicht = A_KOERPER;
    if (m->art == WK_KANTE) { F(F_MASS); F(F_KANTART); }
    else if (m->art == WK_NETZ) { F(F_WIRKUNG); F(F_X); F(F_Y); F(F_LAGE); F(F_RX); F(F_RY); F(F_RZ); F(F_SKAL); }
    else {
    F(F_EBENE); F(F_LAGE); F(F_WIRKUNG); F(F_X); F(F_Y);
    if (m->form == WK_RECHTECK) { F(F_B); F(F_H); }
    if (m->form == WK_KREIS || m->form == WK_VIELECK) F(F_D);
    if (m->form == WK_VIELECK) F(F_ECKEN);
    if (m->art == WK_DREH) F(F_WINKEL);
    else {
        if (!(m->op == WK_WEG && m->durch)) F(F_TIEFE);
        if (m->op == WK_WEG) F(F_DURCH);
        if (m->form != WK_KREIS) { F(F_ECKE); if (m->ecke > 0) F(F_ECKART); }
        if (!(m->op == WK_WEG && m->durch)) { F(F_OBEN); F(F_UNTEN); if (m->oben > 0 || m->unten > 0) F(F_KANTART); }
        F(F_MUSTER); if (m->muster > 1) { F(F_DU); F(F_DV); }
        F(F_KREIS);
    }
    }
    #undef F
    if (feld >= n_felder) feld = n_felder - 1;
    if (feld < 0) feld = 0;
}
static int feld_wahl(int f) { return f == F_EBENE || f == F_WIRKUNG || f == F_DURCH || f == F_ECKART || f == F_KANTART; }
static double feld_wert(const wk_merkmal_t* m, int f) {
    switch (f) {
        case F_LAGE: return m->w; case F_X: return m->u; case F_Y: return m->v; case F_B: case F_D: return m->b; case F_H: return m->h;
        case F_ECKEN: return m->ecken; case F_TIEFE: return m->tiefe; case F_WINKEL: return m->winkel; case F_ECKE: return m->ecke;
        case F_OBEN: return m->oben; case F_UNTEN: return m->unten; case F_MUSTER: return m->muster; case F_DU: return m->du; case F_DV: return m->dv;
        case F_KREIS: return m->kreis;
        case F_MASS: return m->ecke; case F_RX: return m->p[1][0]; case F_RY: return m->p[1][1]; case F_RZ: return m->p[2][0]; case F_SKAL: return m->b;
    }
    return 0;
}
static void feld_setzen(wk_merkmal_t* m, int f, double v) {
    switch (f) {
        case F_LAGE: m->w = v; break; case F_X: m->u = v; break; case F_Y: m->v = v; break; case F_B: case F_D: m->b = v; break; case F_H: m->h = v; break;
        case F_ECKEN: m->ecken = (int16_t)wk_klemm(v, 3, 24); break; case F_TIEFE: m->tiefe = v; break; case F_WINKEL: m->winkel = v; break;
        case F_ECKE: m->ecke = v; break; case F_OBEN: m->oben = v; break; case F_UNTEN: m->unten = v; break;
        case F_MUSTER: m->muster = (int16_t)wk_klemm(v, 1, 24); break; case F_DU: m->du = v; break; case F_DV: m->dv = v; break;
        case F_KREIS: m->kreis = (int16_t)wk_klemm(v, 1, 36); break;
        case F_MASS: m->ecke = v; break; case F_RX: m->p[1][0] = wk_klemm(v, -360, 360); break; case F_RY: m->p[1][1] = wk_klemm(v, -360, 360); break;
        case F_RZ: m->p[2][0] = wk_klemm(v, -360, 360); break; case F_SKAL: m->b = v; break;
    }
    wk_pruefe(m);
}
/* + oder - auf einem Feld (Wahlfelder: weiterschalten) */
static void feld_schritt(int i, int dir) {
    if (sel < 0 || i < 0 || i >= n_felder) return;
    wk_merkmal_t* m = &T.m[sel]; int f = felder[i];
    merken();
    if (f == F_EBENE) m->ebene = (uint8_t)((m->ebene + (dir > 0 ? 1 : 2)) % 3);
    else if (f == F_WIRKUNG) { int n = m->art == WK_NETZ ? 4 : 3; m->op = (uint8_t)((m->op + (dir > 0 ? 1 : n - 1)) % n); }
    else if (f == F_DURCH) m->durch = !m->durch;
    else if (f == F_ECKART) m->ecke_fase = !m->ecke_fase;
    else if (f == F_KANTART) m->kante_fase = !m->kante_fase;
    else {
        double s = f == F_ECKEN || f == F_MUSTER || f == F_KREIS ? 1 : f == F_WINKEL || (f >= F_RX && f <= F_RZ) ? 15 : f == F_SKAL ? 5 : FANG[fang_nr];
        feld_setzen(m, f, feld_wert(m, f) + dir * s);
    }
    neu_rechnen(); felder_bauen();
}
static void edit_start(int i) {
    if (sel < 0 || i < 0 || i >= n_felder) return;
    feld = i;
    if (feld_wahl(felder[i])) { feld_schritt(i, 1); return; }
    edit = 1; elen = 0; etext[0] = 0; dirty = 1;
}
static void edit_ende(int uebernehmen) {
    if (!edit) return;
    edit = 0; dirty = 1;
    if (!uebernehmen || !elen || sel < 0) return;
    for (int i = 0; i < elen; i++) if (etext[i] == ',') etext[i] = '.';
    const char* ende; double v = w_strtod_ex(etext, &ende, 0);
    if (ende == etext || *ende) { melde("Keine Zahl"); return; }
    merken(); feld_setzen(&T.m[sel], felder[feld], v); neu_rechnen(); felder_bauen();
}

/* ───────── Merkmale ───────── */
static void waehle(int i) { edit_ende(1); sel = i; punkt_sel = -1; punkte_setzen = 0; felder_bauen(); if (sel >= 0 && T.m[sel].art == WK_KANTE) neu_rechnen(); else umriss_auswahl(); if (ansicht == A_SKIZZE) skizze_einpassen(); dirty = 1; }
static void neues_merkmal(int art, int form) {
    if (T.n >= WK_MAXM) { melde("Keine weiteren Merkmale moeglich"); return; }
    merken();
    D3 lo, hi; wk_haupt_grenzen(&lo, &hi);
    wk_merkmal_t* m = &T.m[T.n];
    wk_neu(m, art, form);
    if (art == WK_HOCH && wk_haupt_nt) {   /* Vorschlag: auf der Oberseite; Kreis bohrt, alles andere kommt dazu */
        m->w = hi.z;
        if (form == WK_KREIS) { m->op = WK_WEG; m->tiefe = 5; }
    }
    T.n++; sel = T.n - 1; punkt_sel = -1; feld = 0;
    neu_rechnen(); felder_bauen(); if (ansicht == A_SKIZZE) skizze_einpassen();
}
static void loeschen(void) {
    if (sel < 0 || sel >= T.n) return;
    if (ansicht == A_SKIZZE && T.m[sel].form == WK_FREI && punkt_sel >= 0 && punkt_sel < T.m[sel].np) {
        wk_merkmal_t* m = &T.m[sel];
        if (m->np <= 3) { melde("Ein Umriss braucht drei Punkte"); return; }
        merken();
        for (int i = punkt_sel; i < m->np - 1; i++) { m->p[i][0] = m->p[i+1][0]; m->p[i][1] = m->p[i+1][1]; }
        m->np--; punkt_sel = -1; neu_rechnen(); return;
    }
    merken();
    for (int i = sel; i < T.n - 1; i++) T.m[i] = T.m[i + 1];
    T.n--; if (sel >= T.n) sel = T.n - 1;
    neu_rechnen(); felder_bauen();
}
static void verschieben_im_verlauf(int dir) {
    int j = sel + dir;
    if (sel < 0 || j < 0 || j >= T.n) return;
    merken();
    static wk_merkmal_t h; h = T.m[sel]; T.m[sel] = T.m[j]; T.m[j] = h; sel = j;
    neu_rechnen(); felder_bauen();
}
static void kopieren(void) {
    if (sel < 0 || T.n >= WK_MAXM) return;
    merken();
    for (int i = T.n; i > sel + 1; i--) T.m[i] = T.m[i - 1];
    T.m[sel + 1] = T.m[sel]; T.m[sel + 1].u += 10; T.m[sel + 1].v += 10; T.n++; sel++;
    neu_rechnen(); felder_bauen();
}
static void an_aus(void) { if (sel < 0) return; merken(); T.m[sel].aus = !T.m[sel].aus; neu_rechnen(); }

/* ───────── Dateien ───────── */
static int datei_schreiben(const char* pfad, const uint8_t* buf, uint64_t n) {
    file_delete(pfad);
    if (file_create(pfad) != 0) return -1;
    int fd = file_open(pfad);
    if (fd < 0) return -1;
    uint64_t pos = 0;
    while (pos < n) {
        uint64_t c = n - pos; if (c > 32768) c = 32768;
        int w = file_write(fd, buf + pos, (size_t)c);
        if (w <= 0) { file_close(fd); return -1; }
        pos += (uint64_t)w;
    }
    file_close(fd);
    return 0;
}
static void name_aus(const char* pfad) {
    int a = 0, e = 0; for (int i = 0; pfad[i]; i++) if (pfad[i] == '\\') a = i + 1;
    while (pfad[a + e] && e < 60) e++;
    int p = e; while (p > 0 && pfad[a + p] != '.') p--;
    if (p > 0) e = p;
    for (int i = 0; i < e; i++) dname[i] = pfad[a + i];
    dname[e] = 0;
}
static int fragen(int speichern, const char* titel, const char* ext, char* pfad) {
    int p = an_text(pfad, 0, eigene_ordner());
    if (speichern) { p = an_text(pfad, p, "\\"); p = an_text(pfad, p, dname); p = an_text(pfad, p, "."); an_text(pfad, p, ext); }
    int r = datei_dialog(win, KB, KH, speichern, titel, ext, pfad);
    if (r < 0) { win_destroy(win); sys_exit(); }
    dirty = 1;
    return r;
}
static int laden(const char* pfad) {
    int fd = file_open(pfad);
    if (fd < 0) return -1;
    uint32_t n = 0;
    for (;;) { if (n >= PUFFER_MAX - 32768) break; int r = file_read(fd, puffer + n, 32768); if (r <= 0) break; n += (uint32_t)r; }
    file_close(fd);
    static wk_teil_t neu;
    if (wk_laden(&neu, puffer, n) != 0) return -2;
    merken(); T = neu; sel = T.n - 1; geaendert = 0; feld = 0;
    name_aus(pfad); neu_rechnen(); felder_bauen(); einpassen();
    return 0;
}
static void oeffnen(void) {
    char p[260];
    if (fragen(0, "Oeffnen", "CWS", p) != 1) return;
    int r = laden(p);
    melde(r == 0 ? "Datei geoeffnet" : r == -1 ? "Datei nicht gefunden" : "Keine gueltige CAD-Datei");
}
static void speichern(void) {
    char p[260];
    if (fragen(1, "Speichern", "CWS", p) != 1) return;
    uint32_t n = wk_speichern(&T, puffer, PUFFER_MAX);
    if (!n) { melde("Teil ist zu gross zum Speichern"); return; }
    if (datei_schreiben(p, puffer, n) != 0) { melde("Speichern fehlgeschlagen"); return; }
    name_aus(p); geaendert = 0; melde("Gespeichert");
}
static void stl(void) {
    if (!wk_nt) { melde("Kein Koerper vorhanden"); return; }
    char p[260];
    if (fragen(1, "Als STL speichern", "STL", p) != 1) return;
    uint32_t n = 84 + 50 * (uint32_t)wk_nt;
    for (uint32_t i = 0; i < n; i++) puffer[i] = 0;
    an_text((char*)puffer, 0, "Win95OS CAD Werkstatt, mm");
    for (int i = 0; i < 4; i++) puffer[80 + i] = (uint8_t)((uint32_t)wk_nt >> (8 * i));
    for (int i = 0; i < wk_nt; i++) {
        double l; D3 nn = wk_normale(wk_tri[i*3], wk_tri[i*3+1], wk_tri[i*3+2], &l);
        D3 v[4] = { nn, wk_tri[i*3], wk_tri[i*3+1], wk_tri[i*3+2] };
        uint8_t* z = puffer + 84 + 50 * (uint32_t)i;
        for (int k = 0; k < 4; k++) {
            double w[3] = { v[k].x, v[k].y, v[k].z };
            for (int c = 0; c < 3; c++) { union { float f; uint32_t u; } q; q.f = (float)w[c]; for (int b = 0; b < 4; b++) z[k * 12 + c * 4 + b] = (uint8_t)(q.u >> (8 * b)); }
        }
    }
    melde(datei_schreiben(p, puffer, n) == 0 ? "STL gespeichert" : "Speichern fehlgeschlagen");
}
static void bmp(void) {
    char p[260];
    if (fragen(1, "Zeichnung als BMP speichern", "BMP", p) != 1) return;
    zeichne_blatt();
    uint32_t zeile = (BW * 3 + 3) & ~3u, n = 54 + zeile * BH;
    for (uint32_t i = 0; i < 54; i++) puffer[i] = 0;
    puffer[0] = 'B'; puffer[1] = 'M'; puffer[10] = 54; puffer[14] = 40; puffer[26] = 1; puffer[28] = 24;
    uint32_t w[3] = { n, BW, BH }; int off[3] = { 2, 18, 22 };
    for (int k = 0; k < 3; k++) for (int i = 0; i < 4; i++) puffer[off[k] + i] = (uint8_t)(w[k] >> (8 * i));
    for (int y = 0; y < BH; y++) {
        uint8_t* z = puffer + 54 + (uint32_t)(BH - 1 - y) * zeile;
        for (int x = 0; x < BW; x++) { uint32_t c = blatt[y * BW + x]; z[x*3] = (uint8_t)c; z[x*3+1] = (uint8_t)(c >> 8); z[x*3+2] = (uint8_t)(c >> 16); }
        for (uint32_t i = BW * 3; i < zeile; i++) z[i] = 0;
    }
    melde(datei_schreiben(p, puffer, n) == 0 ? "Zeichnung gespeichert" : "Speichern fehlgeschlagen");
}
static void drucken(void) {
    if (!wk_nt) { melde("Kein Koerper vorhanden"); return; }
    zeichne_blatt();
    if (druck_bild(dname, blatt, BW, BH) != 0) melde("Drucken nicht moeglich");
    dirty = 1;
}
static void neu_teil(void) {
    if (T.n) merken();
    T.n = 0; sel = -1; an_text(dname, 0, "TEIL"); geaendert = 0; neu_rechnen(); felder_bauen(); einpassen(); ansicht = A_KOERPER;
    if (n_rueck) melde("Neues Teil (Rueckg. holt das alte zurueck)");
}

/* ───────── Kante anklicken ───────── */
/* naechste sichtbare scharfe Kante unter dem Zeiger (vx, vy in der Zeichenflaeche), -1 = keine */
static int kante_treffer(int vx, int vy, D3* punkt_auf) {
    sicht_t s = { bild, tiefe, VW, VH, {0}, {0}, {0}, k_z, k_s, VW / 2.0, VH / 2.0 };
    kamera(&s, k_g, k_n);
    int best = -1; double bd = 8, bz = 1e30;
    for (int i = 0; i < wk_nk; i++) {
        if (!wk_scharf(i)) continue;
        double x0, y0, d0, x1, y1, d1; proj(&s, wk_kn[i].a, &x0, &y0, &d0); proj(&s, wk_kn[i].b, &x1, &y1, &d1);
        double dx = x1 - x0, dy = y1 - y0, l = dx * dx + dy * dy;
        double t = l > 1e-9 ? ((vx - x0) * dx + (vy - y0) * dy) / l : 0;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        double ex = x0 + dx * t - vx, ey = y0 + dy * t - vy, ab = w_sqrt(ex * ex + ey * ey), z = d0 + (d1 - d0) * t;
        if (ab > bd + 0.5 || (ab > bd - 0.5 && z > bz)) continue;
        int px = (int)(x0 + dx * t + 0.5), py = (int)(y0 + dy * t + 0.5);
        if (px < 1 || py < 1 || px >= VW - 1 || py >= VH - 1) continue;
        float zmax = -1e30f;
        for (int v = -1; v <= 1; v++) for (int u = -1; u <= 1; u++) { float q = tiefe[(py + v) * VW + px + u]; if (q > zmax) zmax = q; }
        if (z > zmax + 2.2 / s.s) continue;          /* verdeckt */
        best = i; bd = ab; bz = z;
        if (punkt_auf) *punkt_auf = wk_plus(wk_kn[i].a, wk_mal(d_sub(wk_kn[i].b, wk_kn[i].a), t));
    }
    return best;
}
static int kante_am_hauptkoerper(int s) {
    for (int i = 0; i < wk_haupt_nt; i++) for (int k = 0; k < 3; k++) {
        D3 a = wk_tri[i * 3 + k], b = wk_tri[i * 3 + (k + 1) % 3];
        if (wk_nah(a, wk_kn[s].a) && wk_nah(b, wk_kn[s].b)) return 1;
    }
    return 0;
}
static int kante_nehmen(int vx, int vy) {
    D3 p; int s = kante_treffer(vx, vy, &p);
    if (s < 0) return 0;
    if (!kante_am_hauptkoerper(s)) { melde("Diese Kante gehoert zu einem eigenen Teil"); return 1; }
    if (T.n >= WK_MAXM) { melde("Keine weiteren Merkmale moeglich"); return 1; }
    D3 r = d_sub(wk_kn[s].b, wk_kn[s].a);
    merken();
    wk_merkmal_t* m = &T.m[T.n];
    wk_neu(m, WK_HOCH, WK_RECHTECK); m->art = WK_KANTE; m->ecke = 2;
    wk_kante_merken(m, p, r);
    T.n++; sel = T.n - 1; feld = 0; kante_waehlen = 0;
    neu_rechnen(); felder_bauen();
    return 1;
}
static void kante_modus(void) {
    if (kante_waehlen) { kante_waehlen = 0; meldung[0] = 0; return; }
    if (!wk_haupt_nt) { melde("Kein Koerper vorhanden"); return; }
    kante_waehlen = 1; hover_seg = -1; ansicht = A_KOERPER; punkte_setzen = 0;
    melde("Kante anklicken (Esc: abbrechen)");
}

/* ───────── Importieren und Teile einfuegen ───────── */
static int imp_eigen, imp_neu, imp_offen;
static int netz_anhaengen(const char* name, const D3* t, int n) {
    if (T.n >= WK_MAXM) return -1;
    int offen = wk_offene_raender(t, n);
    int ab = wk_pool_dazu(t, n);
    if (ab < 0) return -1;
    wk_merkmal_t* m = &T.m[T.n];
    wk_netz_neu(m, ab, n, name);
    m->op = imp_eigen ? WK_EIGEN : WK_DAZU;
    if (offen) imp_offen = 1;
    T.n++; imp_neu++;
    return 0;
}
static int endet(const char* s, const char* e) {
    int a = 0, b = 0; while (s[a]) a++; while (e[b]) b++;
    if (a < b) return 0;
    for (int i = 0; i < b; i++) { char c = s[a - b + i]; if (c >= 'a' && c <= 'z') c = (char)(c - 32); if (c != e[i]) return 0; }
    return 1;
}
static void einlesen(int als_teil) {
    char p[260];
    if (fragen(0, als_teil ? "Teil einfuegen" : "Importieren", "STL;CAD;CWS", p) != 1) return;
    int fd = file_open(p);
    if (fd < 0) { melde("Datei nicht gefunden"); return; }
    uint32_t len = 0;
    for (;;) { if (len >= PUFFER_MAX - 32769) { file_close(fd); melde("Datei ist zu gross"); return; } int r = file_read(fd, puffer + len, 32768); if (r <= 0) break; len += (uint32_t)r; }
    file_close(fd);
    puffer[len] = 0;
    char alt_name[64]; an_text(alt_name, 0, dname); name_aus(p);
    char name[24]; { int i = 0; while (i < 23 && dname[i]) { name[i] = dname[i]; i++; } name[i] = 0; }
    an_text(dname, 0, alt_name);
    D3 lo0, hi0; wk_grenzen(&lo0, &hi0); int hatte = wk_nt, vorher = T.n;
    merken();
    imp_eigen = als_teil; imp_neu = 0; imp_offen = 0;
    const char* fehler = 0;
    if (endet(p, ".CAD")) {
        int r = wk_cadelf_lesen(puffer, len, wk_w, WK_MAXW, netz_anhaengen);
        if (r < 0) fehler = r == -1 ? "Keine gueltige CAD-Datei" : "Netz ist zu gross";
    } else if (endet(p, ".CWS")) {
        static wk_teil_t fremd;
        if (wk_laden(&fremd, puffer, len) != 0) fehler = "Keine gueltige CAD-Datei";
        else {
            int r = wk_berechne(&fremd);
            if (r != WK_OK || !wk_nt || wk_nt > WK_MAXW) fehler = wk_nt > WK_MAXW ? "Netz ist zu gross" : "Das Teil laesst sich nicht berechnen";
            else if (netz_anhaengen(name, wk_tri, wk_nt) != 0) fehler = "Kein Platz fuer weitere Netze";
        }
    } else {
        int n = wk_stl_lesen(puffer, len, wk_w, WK_MAXW);
        if (n < 0) fehler = n == -1 ? "Keine gueltige STL-Datei" : "Netz ist zu gross";
        else if (netz_anhaengen(name, wk_w, n) != 0) fehler = "Kein Platz fuer weitere Netze";
    }
    if (!imp_neu) {
        n_rueck--; neu_rechnen(); felder_bauen();
        melde(fehler ? fehler : "Die Datei enthaelt nichts");
        return;
    }
    if (als_teil && hatte) {             /* neben das Vorhandene stellen, nicht hinein */
        D3 lo, hi; int erst = 1;
        for (int f = vorher; f < T.n; f++) {
            int n = wk_netz_dreiecke(&T.m[f], wk_w, WK_MAXW);
            for (int i = 0; i < n * 3; i++) {
                D3 q = wk_w[i];
                if (erst) { lo = hi = q; erst = 0; }
                if (q.x < lo.x) lo.x = q.x;
                if (q.x > hi.x) hi.x = q.x;
            }
        }
        if (!erst) for (int f = vorher; f < T.n; f++) T.m[f].u = wk_klemm(w_floor(hi0.x - lo.x + 11), -WK_GRENZE, WK_GRENZE);
    }
    sel = T.n - 1; feld = 0; kante_waehlen = 0;
    ansicht = A_KOERPER;
    neu_rechnen(); felder_bauen(); einpassen();
    if (fehler) melde(fehler);
    else if (imp_offen) melde("Netz ist nicht geschlossen: Rechnen kann scheitern");
    else if (!meldung[0]) melde("Eingefuegt");
}

/* ───────── Leiste und Knoepfe ───────── */
static void taste(int c, int mod);
static int an_iso(void) { return ansicht == A_KOERPER && k_g == 35 && k_n == 28; }
static int an_kanten(void) { return kanten; }
static int an_skizze(void) { return ansicht == A_SKIZZE; }
static int an_blatt(void) { return ansicht == A_BLATT; }
static int an_schieben(void) { return schieben; }
static int an_hilfe(void) { return hilfe; }
static int an_punkte(void) { return punkte_setzen; }
static int an_kante(void) { return kante_waehlen; }
static int kann_punkte(void) { return ansicht == A_SKIZZE && sel >= 0 && T.m[sel].form == WK_FREI; }
static const lk_t K[] = {
    {"Neu", 'n', MOD_STRG, 0, 0}, {"Oeffnen", 'o', MOD_STRG, 0, 0}, {"Speichern", 's', MOD_STRG, 0, 0}, {"Drucken", 'p', MOD_STRG, 0, 0},
    {"STL", 'e', MOD_STRG, 0, 0}, {"BMP", 'b', MOD_STRG, 0, 0}, LK_TRENNER,
    {"Rueckg.", 'z', MOD_STRG, 0, 0}, {"Wiederh.", 'y', MOD_STRG, 0, 0}, LK_TRENNER,
    {"Rechteck", '1', 0, 0, 0}, {"Kreis", '2', 0, 0, 0}, {"Vieleck", '3', 0, 0, 0}, {"Freiform", '4', 0, 0, 0}, {"Drehteil", '5', 0, 0, 0}, LK_TRENNER,
    {"Iso", 'i', 0, an_iso, 0}, {"Vorne", 'v', 0, 0, 0}, {"Oben", 't', 0, 0, 0}, {"Rechts", 'r', 0, 0, 0}, {"Alles", 'a', 0, 0, 0}, {"Kanten", 'k', 0, an_kanten, 0}, LK_TRENNER,
    {"<", KEY_LINKS, 0, 0, 0}, {">", KEY_RECHTS, 0, 0, 0}, {"^", KEY_HOCH, 0, 0, 0}, {"v", KEY_RUNTER, 0, 0, 0}, {"Schieben", 'w', 0, an_schieben, 0},
    {"Zoom+", 'x', 0, 0, 0}, {"Zoom-", 'c', 0, 0, 0}, LK_TRENNER,
    {"Skizze", 'q', 0, an_skizze, 0}, {"Punkte", 'j', 0, an_punkte, kann_punkte}, {"Zeichnung", 'l', 0, an_blatt, 0}, LK_TRENNER,
    {"Material", 'm', 0, 0, 0}, {"Fang", 'g', 0, 0, 0}, {"Hilfe (H)", 'h', 0, an_hilfe, 0}, LK_TRENNER,
    {"Kante runden", '6', 0, an_kante, 0}, {"Importieren", '7', 0, 0, 0}, {"Teil einfuegen", '8', 0, 0, 0},
};
/* Knoepfe unter dem Verlauf */
static const struct { const char* t; int code, x, w; int zeile; } VK[] = {
    { "Hoch (O)", 'o', 4, 82, 0 }, { "Runter (U)", 'u', 90, 82, 0 },
    { "Aus/An (F)", 'f', 4, 82, 1 }, { "Kopie (D)", 'd', 90, 82, 1 },
    { "Loeschen", KEY_ENTF, 4, 168, 2 },
};
#define VK_Y (LH + 300)
#define ZEILEN 14

/* ───────── Alles zeichnen ───────── */
static int verlauf_start(void) { return sel >= ZEILEN ? sel - ZEILEN + 1 : 0; }
static const char* merkmal_name(const wk_merkmal_t* m) {
    if (m->art == WK_DREH) return "Drehteil";
    if (m->art == WK_KANTE) return m->kante_fase ? "Fase" : "Rundung";
    if (m->art == WK_NETZ) {
        static char z[15]; const char* q = (const char*)&m->p[4][0];
        int i = 0; while (i < 14 && q[i]) { z[i] = q[i]; i++; } z[i] = 0;
        return z;
    }
    return FORM_NAME[m->form];
}
static void zeichne_verlauf(void) {
    gfx_fill_rect(win, 0, LH, LB, VH, COLOR_GREY);
    gfx_draw_text(win, 6, LH + 4, "Verlauf", COLOR_BLACK);
    gfx_fill_rect(win, 3, LH + 22, LB - 6, ZEILEN * 18 + 4, COLOR_WHITE);
    gfx_draw_bevel(win, 3, LH + 22, LB - 6, ZEILEN * 18 + 4, 0);
    if (!T.n) { gfx_draw_text(win, 8, LH + 28, "leer: Knopf", COLOR_DARK_GREY); gfx_draw_text(win, 8, LH + 46, "Rechteck (1)", COLOR_DARK_GREY); }
    for (int r = 0, i = verlauf_start(); r < ZEILEN && i < T.n; r++, i++) {
        const wk_merkmal_t* m = &T.m[i];
        int y = LH + 24 + r * 18;
        uint32_t f = m->aus ? COLOR_DARK_GREY : wk_fehler_bei == i ? COLOR_RED : COLOR_BLACK;
        if (i == sel) { gfx_fill_rect(win, 5, y, LB - 10, 18, 0x00000080); f = COLOR_WHITE; }
        char z[8]; z[0] = 0; an_zahl(z, 0, i + 1);
        gfx_draw_text(win, 8, y + 1, z, f);
        gfx_draw_text(win, 32, y + 1, merkmal_name(m), f);
        gfx_draw_text(win, LB - 22, y + 1, m->aus ? "o" : m->art == WK_KANTE ? " " : m->op == WK_DAZU ? "+" : m->op == WK_WEG ? "-" : m->op == WK_EIGEN ? "=" : "&", f);
    }
    wg_fenster_setzen(win);
    for (int i = 0; i < 5; i++) wg_knopf(VK[i].x, VK_Y + VK[i].zeile * 24, (uint32_t)VK[i].w, 22, VK[i].t, 0, sel >= 0);
    char z[48]; int p;
    int y = VK_Y + 76;
    D3 lo, hi; wk_grenzen(&lo, &hi);
    z[0] = 0; p = an_zahl(z, 0, hi.x - lo.x); p = an_text(z, p, " x "); p = an_zahl(z, p, hi.y - lo.y); p = an_text(z, p, " x "); an_zahl(z, p, hi.z - lo.z);
    gfx_draw_text(win, 6, y, z, COLOR_BLACK);
    z[0] = 0; p = an_zahl(z, 0, volumen / 1000); an_text(z, p, " cm\xB3");
    gfx_draw_text(win, 6, y + 16, z, COLOR_BLACK);
    z[0] = 0; p = an_zahl(z, 0, volumen / 1000 * MAT_DICHTE[T.material]); an_text(z, p, " g");
    gfx_draw_text(win, 6, y + 32, z, COLOR_BLACK);
    gfx_draw_text(win, 6, y + 48, MAT_NAME[T.material], COLOR_DARK_GREY);
}
#define RX (LB + VW)
#define FY (LH + 24)
static void zeichne_felder(void) {
    gfx_fill_rect(win, RX, LH, RB, VH, COLOR_GREY);
    if (sel < 0) { gfx_draw_text(win, RX + 8, LH + 4, "Kein Merkmal", COLOR_DARK_GREY); return; }
    const wk_merkmal_t* m = &T.m[sel];
    gfx_draw_text(win, RX + 8, LH + 4, merkmal_name(m), COLOR_BLACK);
    wg_fenster_setzen(win);
    for (int i = 0; i < n_felder; i++) {
        int f = felder[i], y = FY + i * 20;
        gfx_draw_text(win, RX + 4, y + 2, FELD_NAME[f], i == feld ? 0x00000080 : COLOR_BLACK);
        if (feld_wahl(f)) {
            const char* t = f == F_EBENE ? (m->ebene == 0 ? "Oben (XY)" : m->ebene == 1 ? "Vorne (XZ)" : "Seite (YZ)")
                          : f == F_WIRKUNG ? (m->op == WK_DAZU ? "Dazu" : m->op == WK_WEG ? "Abziehen" : m->op == WK_GEMEINSAM ? "Schnitt" : "Eigenes Teil")
                          : f == F_DURCH ? (m->durch ? "Ja" : "Nein")
                          : (f == F_ECKART ? m->ecke_fase : m->kante_fase) ? "Fase" : "Rund";
            wg_knopf(RX + 96, y, 100, 19, t, 0, 1);
        } else {
            gfx_fill_rect(win, RX + 96, y, 62, 18, COLOR_WHITE);
            gfx_draw_bevel(win, RX + 96, y, 62, 18, 0);
            char z[24]; z[0] = 0;
            if (edit && i == feld) { int p = an_text(z, 0, etext); an_text(z, p, "_"); }
            else an_zahl(z, 0, feld_wert(m, f));
            int l = 0; while (z[l]) l++;
            gfx_draw_text(win, RX + 99, y + 1, l > 7 ? z + l - 7 : z, COLOR_BLACK);
            wg_knopf(RX + 160, y, 18, 19, "-", 0, 1);
            wg_knopf(RX + 179, y, 18, 19, "+", 0, 1);
        }
    }
}
static const char* const HILFE[] = {
    "CAD Werkstatt - Hilfe (H oder Klick: schliessen)", "",
    "1-5: Rechteck, Kreis, Vieleck, Freiform, Drehteil dazufuegen.",
    "6: Kante runden oder fasen (Kante im Koerper anklicken).",
    "7: STL, CAD.ELF-Szene oder Teil importieren (verrechnet).",
    "8: Teil einfuegen (Baugruppe, bleibt eigenstaendig).",
    "Masse rechts anklicken, Zahl tippen, Enter. Mausrad: Schritt.",
    "Tab: naechstes Mass, +/-: aendern, Enter: eingeben.",
    "Q: Skizze - Griffe ziehen, Masszahl anklicken.",
    "J: Punkt setzen (Freiform), Entf: Punkt loeschen.",
    "L: Zeichnung. Strg+P drucken, Strg+B als Bild, Strg+E STL.",
    "Ziehen: drehen. W: verschieben statt drehen. X/C, Rad: Zoom.",
    "Bild hoch/runter: Merkmal waehlen. O/U: im Verlauf schieben.",
    "I Iso, V vorne, T oben, R rechts, A alles, K Kanten.",
    "M: Material, G: Fangschritt. Strg+Z / Strg+Y: zurueck/vor.",
    "Masse in Millimetern.",
};
static void zeiger_melden(void) {
    if (hilfe) return;
    for (int i = 0; i < T.n - verlauf_start() && i < ZEILEN; i++) zeiger_bereich(5, LH + 24 + i * 18, LB - 10, 18, ZG_HAND);
    if (sel >= 0) for (int i = 0; i < 5; i++) zeiger_bereich(VK[i].x, VK_Y + VK[i].zeile * 24, VK[i].w, 22, ZG_HAND);
    if (sel >= 0) for (int i = 0; i < n_felder; i++) {
        if (feld_wahl(felder[i])) zeiger_bereich(RX + 96, FY + i * 20, 100, 19, ZG_HAND);
        else { zeiger_bereich(RX + 96, FY + i * 20, 62, 18, ZG_TEXT); zeiger_bereich(RX + 160, FY + i * 20, 37, 19, ZG_HAND); }
    }
    int form = ZG_PFEIL;
    if (ansicht == A_KOERPER) form = ziehen || schieben ? ZG_VERSCHIEBEN : !kante_waehlen ? ZG_PFEIL : hover_seg >= 0 ? ZG_HAND : ZG_FADENKREUZ;
    else if (ansicht == A_SKIZZE && sel >= 0) {
        form = punkte_setzen ? ZG_FADENKREUZ : ziehen ? ZG_VERSCHIEBEN : ZG_PFEIL;
        if (!punkte_setzen) {
            double a[WK_MAXP + 6], b[WK_MAXP + 6]; int n = griffe(&T.m[sel], a, b);
            for (int i = 0; i < n; i++) if (in(LB + (int)sk_x(a[i]) - 6, LH + (int)sk_y(b[i]) - 6, 13, 13)) form = i ? ZG_HAND : ZG_VERSCHIEBEN;
            for (int i = 0; i < mz_n; i++) if (in(LB + mz_x[i], LH + mz_y[i], mz_w[i], 18)) form = ZG_TEXT;
        }
    }
    zeiger_bereich(LB, LH, VW, VH, form);
}
static void alles(void) {
    gfx_fill_rect(win, 0, 0, KB, LH, COLOR_GREY);
    leiste_zeichnen(win, K, LK_N(K), KB);
    zeichne_verlauf();
    zeichne_felder();
    if (ansicht == A_KOERPER) zeichne_koerper();
    else if (ansicht == A_SKIZZE) zeichne_skizze();
    else { zeichne_blatt(); blatt_zeigen(); }
    gfx_blit(win, LB, LH, VW, VH, bild);
    gfx_fill_rect(win, 0, LH + VH, KB, SH, COLOR_GREY);
    gfx_draw_text(win, 6, LH + VH + 2, dname, COLOR_BLACK);
    if (geaendert) gfx_draw_text(win, 6 + 8 * 18, LH + VH + 2, "geaendert", COLOR_DARK_GREY);
    gfx_draw_text(win, 6 + 8 * 28 + 4, LH + VH + 2, meldung, COLOR_BLACK);   /* rechts neben "geaendert" */
    char z[24]; z[0] = 0; an_zahl(z, 0, FANG[fang_nr]);
    gfx_draw_text(win, RX + 8, LH + VH + 2, "Fang", COLOR_BLACK);
    gfx_draw_text(win, RX + 56, LH + VH + 2, z, COLOR_BLACK);
    if (hilfe) {
        int n = (int)(sizeof HILFE / sizeof HILFE[0]);
        gfx_fill_rect(win, LB + 10, LH + 20, VW - 20, n * 18 + 16, COLOR_GREY);
        gfx_draw_bevel(win, LB + 10, LH + 20, VW - 20, n * 18 + 16, 1);
        for (int i = 0; i < n; i++) if (HILFE[i][0]) gfx_draw_text(win, LB + 20, LH + 28 + i * 18, HILFE[i], COLOR_BLACK);
    }
    zeiger_melden();
}

/* ───────── Eingaben ───────── */
static void zoomen(double f) {
    if (ansicht == A_SKIZZE) { s_s = wk_klemm(s_s * f, 0.05, 200); } else k_s = wk_klemm(k_s * f, 0.05, 200);
    dirty = 1;
}
static void drehen(int dx, int dy) {   /* dreht oder verschiebt, je nach "Schieben" */
    if (ansicht == A_SKIZZE) { s_ox -= dx * 12 / s_s; s_oy += dy * 12 / s_s; }
    else if (schieben) { sicht_t s = {0}; kamera(&s, k_g, k_n); double m = 12 / k_s;
        k_z.x += (-dx * s.r.x + dy * s.u.x) * m; k_z.y += (-dx * s.r.y + dy * s.u.y) * m; k_z.z += (-dx * s.r.z + dy * s.u.z) * m; }
    else { k_g -= dx * 6; k_n = wk_klemm(k_n + dy * 6, -90, 90); }
    dirty = 1;
}
static void taste(int c, int mod) {
    dirty = 1;
    if (edit) {
        if (c == '\n' || c == '\r') edit_ende(1);
        else if (c == 27) edit_ende(0);
        else if (c == '\b') { if (elen) etext[--elen] = 0; }
        else if (c == '\t') { edit_ende(1); if (n_felder) edit_start((feld + 1) % n_felder); }
        else if (((c >= '0' && c <= '9') || c == '.' || c == ',' || c == '-') && elen < 10) { etext[elen++] = (char)c; etext[elen] = 0; }
        return;
    }
    if (hilfe) { hilfe = 0; return; }
    int lc = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (mod & MOD_STRG) {
        if (c > 0 && c < 27 && c != '\b' && c != '\t' && c != '\n') lc = c + 'a' - 1;
        if (lc == 'n') neu_teil(); else if (lc == 'o') oeffnen(); else if (lc == 's') speichern(); else if (lc == 'p') drucken();
        else if (lc == 'e') stl(); else if (lc == 'b') bmp(); else if (lc == 'z') zurueck(); else if (lc == 'y') wieder();
        return;
    }
    switch (c) {
        case KEY_LINKS: drehen(-1, 0); return; case KEY_RECHTS: drehen(1, 0); return;
        case KEY_HOCH: drehen(0, -1); return; case KEY_RUNTER: drehen(0, 1); return;
        case KEY_ENTF: case '\b': loeschen(); return;
        case 0x0B: if (sel > 0) waehle(sel - 1); return;          /* Bild hoch */
        case 0x0C: if (sel < T.n - 1) waehle(sel + 1); return;    /* Bild runter */
        case '\t': if (n_felder) feld = (feld + 1) % n_felder; return;
        case '\n': case '\r': if (punkte_setzen) { punkte_setzen = 0; neu_rechnen(); felder_bauen(); } else edit_start(feld); return;
        case 27: if (kante_waehlen) { kante_waehlen = 0; meldung[0] = 0; } else if (punkte_setzen) { punkte_setzen = 0; zurueck(); } else if (ansicht != A_KOERPER) ansicht = A_KOERPER; else waehle(-1); return;
    }
    switch (lc) {
        case '1': neues_merkmal(WK_HOCH, WK_RECHTECK); break;
        case '2': neues_merkmal(WK_HOCH, WK_KREIS); break;
        case '3': neues_merkmal(WK_HOCH, WK_VIELECK); break;
        case '4': neues_merkmal(WK_HOCH, WK_FREI); break;
        case '5': neues_merkmal(WK_DREH, WK_FREI); break;
        case '6': kante_modus(); break;
        case '7': einlesen(0); break;
        case '8': einlesen(1); break;
        case '+': feld_schritt(feld, 1); break; case '-': feld_schritt(feld, -1); break;
        case 'i': ansicht = A_KOERPER; k_g = 35; k_n = 28; break;
        case 'v': ansicht = A_KOERPER; k_g = 0; k_n = 0; break;
        case 't': ansicht = A_KOERPER; k_g = 0; k_n = 90; break;
        case 'r': ansicht = A_KOERPER; k_g = 90; k_n = 0; break;
        case 'a': einpassen(); break;
        case 'k': kanten = !kanten; break;
        case 'w': schieben = !schieben; break;
        case 'x': zoomen(1.25); break; case 'c': zoomen(0.8); break;
        case 'q': if (ansicht == A_SKIZZE) { ansicht = A_KOERPER; punkte_setzen = 0; } else if (sel >= 0 && T.m[sel].art >= WK_KANTE) melde("Dieses Merkmal hat keine Skizze"); else if (sel >= 0) { ansicht = A_SKIZZE; einpassen(); } else melde("Erst ein Merkmal waehlen"); break;
        case 'l': ansicht = ansicht == A_BLATT ? A_KOERPER : A_BLATT; punkte_setzen = 0; break;
        case 'j':
            if (!kann_punkte()) { melde("Punkte: nur in der Skizze einer Freiform"); break; }
            if (punkte_setzen) { punkte_setzen = 0; neu_rechnen(); }
            else { merken(); punkte_setzen = 1; T.m[sel].np = 0; punkt_sel = -1; melde("Punkte anklicken, Enter: fertig, Esc: zurueck"); }
            break;
        case 'm': merken(); T.material = (T.material + 1) % 3; break;
        case 'g': fang_nr = (fang_nr + 1) % 5; break;
        case 'h': hilfe = 1; break;
        case 'o': verschieben_im_verlauf(-1); break; case 'u': verschieben_im_verlauf(1); break;
        case 'f': an_aus(); break; case 'd': kopieren(); break;
    }
}
static void klick(void) {
    dirty = 1;
    if (hilfe) { hilfe = 0; return; }
    int c, m;
    if (my < LH) { edit_ende(1); if (leiste_klick(K, LK_N(K), KB, mx, my, &c, &m)) taste(c, m); return; }
    if (mx < LB) {
        edit_ende(1);
        for (int i = 0; i < 5; i++) if (sel >= 0 && wg_knopf_getroffen(VK[i].x, VK_Y + VK[i].zeile * 24, (uint32_t)VK[i].w, 22, mx, my)) { taste(VK[i].code, 0); return; }
        if (my >= LH + 24 && my < LH + 24 + ZEILEN * 18) { int i = verlauf_start() + (my - LH - 24) / 18; if (i < T.n) waehle(i); }
        return;
    }
    if (mx >= RX) {
        int i = (my - FY) / 20;
        if (my < FY || i >= n_felder || sel < 0) { edit_ende(1); return; }
        int war = edit && i == feld;
        if (!war) edit_ende(1);
        feld = i;
        if (feld_wahl(felder[i])) { if (mx >= RX + 96) feld_schritt(i, 1); }
        else if (mx >= RX + 179) { edit_ende(1); feld_schritt(i, 1); }
        else if (mx >= RX + 160) { edit_ende(1); feld_schritt(i, -1); }
        else if (mx >= RX + 96 && !war) edit_start(i);
        return;
    }
    if (my >= LH + VH) return;
    edit_ende(1);
    if (ansicht == A_KOERPER) {
        if (kante_waehlen && kante_nehmen(mx - LB, my - LH)) return;
        ziehen = 1; zx = mx; zy = my; return;
    }
    if (ansicht != A_SKIZZE || sel < 0) return;
    wk_merkmal_t* w = &T.m[sel];
    int vx = mx - LB, vy = my - LH;
    if (punkte_setzen) {
        double a = rasten(sk_a(vx)) - w->u, b = rasten(sk_b(vy)) - w->v;
        if (w->np >= 3 && d_abs(sk_x(w->p[0][0] + w->u) - vx) < 7 && d_abs(sk_y(w->p[0][1] + w->v) - vy) < 7) { punkte_setzen = 0; neu_rechnen(); return; }
        if (w->np < WK_MAXP) { w->p[w->np][0] = a; w->p[w->np][1] = b; w->np++; }
        return;
    }
    for (int i = 0; i < mz_n; i++) if (vx >= mz_x[i] && vx < mz_x[i] + mz_w[i] && vy >= mz_y[i] && vy < mz_y[i] + 18) {
        for (int f = 0; f < n_felder; f++)
            if ((mz_art[i] == 'b' && (felder[f] == F_B || felder[f] == F_D)) || (mz_art[i] == 'h' && felder[f] == F_H)) { edit_start(f); return; }
    }
    double a[WK_MAXP + 6], b[WK_MAXP + 6]; int n = griffe(w, a, b);
    punkt_sel = -1; zgriff = -1;
    for (int i = n - 1; i >= 0; i--) if (d_abs(sk_x(a[i]) - vx) < 7 && d_abs(sk_y(b[i]) - vy) < 7) { zgriff = i; break; }
    if (zgriff > 0 && w->form == WK_FREI) punkt_sel = zgriff - 1;
    if (zgriff < 0 && w->form == WK_FREI && w->np < WK_MAXP) {   /* Klick auf eine Strecke: Punkt einfuegen */
        for (int i = 0; i < w->np; i++) {
            int j = (i + 1) % w->np;
            double x0 = sk_x(w->u + w->p[i][0]), y0 = sk_y(w->v + w->p[i][1]), x1 = sk_x(w->u + w->p[j][0]), y1 = sk_y(w->v + w->p[j][1]);
            double dx = x1 - x0, dy = y1 - y0, l = dx * dx + dy * dy; if (l < 100) continue;
            double t = ((vx - x0) * dx + (vy - y0) * dy) / l;
            if (t < 0.15 || t > 0.85 || d_abs((vx - x0) * dy - (vy - y0) * dx) / w_sqrt(l) > 4) continue;
            merken();
            for (int q = w->np; q > i + 1; q--) { w->p[q][0] = w->p[q-1][0]; w->p[q][1] = w->p[q-1][1]; }
            w->p[i+1][0] = rasten(sk_a(vx)) - w->u; w->p[i+1][1] = rasten(sk_b(vy)) - w->v; w->np++;
            zgriff = i + 2; punkt_sel = i + 1; ziehen = 1; zbewegt = 1; zx = mx; zy = my;
            return;
        }
    }
    ziehen = 1; zbewegt = 0; zx = mx; zy = my;
}
static void bewegung(void) {
    if (ziehen && !mouse_left_held()) {
        ziehen = 0;
        if (ansicht == A_SKIZZE && zgriff >= 0 && zbewegt) neu_rechnen();
        zgriff = -1; dirty = 1; return;
    }
    if (ansicht == A_SKIZZE) dirty = 1;
    if (!ziehen && kante_waehlen && ansicht == A_KOERPER) {
        int s = in(LB, LH, VW, VH) ? kante_treffer(mx - LB, my - LH, 0) : -1;
        if (s != hover_seg) { hover_seg = s; if (s >= 0) wk_kette(s); dirty = 1; }
    }
    if (!ziehen) return;
    int dx = mx - zx, dy = my - zy;
    if (!dx && !dy) return;
    if (ansicht == A_KOERPER) {
        if (schieben || (modifiers() & MOD_SHIFT)) {
            sicht_t s = {0}; kamera(&s, k_g, k_n);
            k_z.x += (-dx * s.r.x + dy * s.u.x) / k_s; k_z.y += (-dx * s.r.y + dy * s.u.y) / k_s; k_z.z += (-dx * s.r.z + dy * s.u.z) / k_s;
        } else { k_g -= dx * 0.6; k_n = wk_klemm(k_n + dy * 0.6, -90, 90); }
        zx = mx; zy = my;
    } else if (ansicht == A_SKIZZE && sel >= 0) {
        wk_merkmal_t* w = &T.m[sel];
        if (zgriff < 0) { s_ox -= dx / s_s; s_oy += dy / s_s; zx = mx; zy = my; dirty = 1; return; }
        if (!zbewegt) { if (d_abs(dx) + d_abs(dy) < 3) return; merken(); zbewegt = 1; }
        double a = rasten(sk_a(mx - LB)), b = rasten(sk_b(my - LH));
        if (zgriff == 0) { w->u = a; w->v = b; }
        else if (w->form == WK_RECHTECK) { w->b = 2 * d_abs(a - w->u); w->h = 2 * d_abs(b - w->v); }
        else if (w->form == WK_KREIS || w->form == WK_VIELECK) w->b = 2 * d_abs(a - w->u);
        else { w->p[zgriff - 1][0] = a - w->u; w->p[zgriff - 1][1] = b - w->v; }
        wk_pruefe(w);
    }
    dirty = 1;
}

void _start(void) {
    win = win_create("CAD Werkstatt", 30, 10, KB + 6, KH + 24);
    if (win < 0) sys_exit();
    uint64_t sb = (uint64_t)VW * VH * 4, bb = (uint64_t)BW * BH * 4;
    uint64_t rb = (uint64_t)sizeof(wk_teil_t) * RUECK * 2;
    uint64_t gesamt = WK_SPEICHER + 2 * sb + 2 * bb + rb + PUFFER_MAX + (uint64_t)SELK * 2 * sizeof(D3) + 4096;
    uint8_t* mem = (uint8_t*)sys_alloc((gesamt + 4095) / 4096);
    uint8_t* ca = (uint8_t*)sys_alloc(CA_SEITEN);
    if (!mem || !ca) {
        gfx_fill_rect(win, 0, 0, KB, KH, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Kein Speicher fuer das CAD.", COLOR_RED);
        gfx_flush();
        struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }
    uint8_t* z = mem;
    wk_speicher(z); z += (WK_SPEICHER + 15) & ~15ULL;
    bild = (uint32_t*)z; z += sb; tiefe = (float*)z; z += sb;
    blatt = (uint32_t*)z; z += bb; btiefe = (float*)z; z += bb;
    rueck = (wk_teil_t*)z; z += (rb + 15) & ~15ULL;
    selk = (D3*)z; z += (uint64_t)SELK * 2 * sizeof(D3);
    puffer = z;
    csg_arena(ca, (uint64_t)CA_SEITEN * 4096);

    {   /* Anfang: ein kleines Beispielteil, damit man sofort etwas sieht; "Neu" leert es */
        wk_merkmal_t* m = &T.m[0]; wk_neu(m, WK_HOCH, WK_RECHTECK); m->b = 80; m->h = 50; m->tiefe = 12; m->ecke = 8;
        m = &T.m[1]; wk_neu(m, WK_HOCH, WK_KREIS); m->w = 12; m->b = 28; m->tiefe = 14; m->oben = 2;
        m = &T.m[2]; wk_neu(m, WK_HOCH, WK_KREIS); m->op = WK_WEG; m->w = 26; m->b = 14; m->durch = 1;
        m = &T.m[3]; wk_neu(m, WK_HOCH, WK_KREIS); m->op = WK_WEG; m->w = 12; m->b = 7; m->durch = 1; m->u = -30; m->muster = 2; m->du = 60;
        T.n = 4; sel = 0;
    }
    neu_rechnen(); felder_bauen(); einpassen();
    { char a[264]; if (start_arg(a, 264) > 0) { int r = laden(a); n_rueck = 0; if (r) melde("Datei konnte nicht geoeffnet werden"); } }

    struct event e;
    int laeuft = 1;
    while (laeuft) {
        if (dirty) { alles(); dirty = 0; }
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) {
                if (geaendert && !schliessen_frage) { schliessen_frage = 1; melde("Nicht gespeichert. Noch einmal schliessen: verwerfen"); }
                else laeuft = 0;
            }
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) { mx = e.param1; my = e.param2; klick(); }
            else if (e.type == EVT_MOVE) { int alt_in = in(LB, LH, VW, VH); mx = e.param1; my = e.param2; bewegung(); if (alt_in != in(LB, LH, VW, VH)) dirty = 1; }
            else if (e.type == EVT_SCROLL && !hilfe) {
                if (mx >= RX && sel >= 0 && my >= FY && (my - FY) / 20 < n_felder) { edit_ende(1); feld = (my - FY) / 20; feld_schritt(feld, e.param1 < 0 ? 1 : -1); }
                else for (int d = e.param1; d; d += d < 0 ? 1 : -1) zoomen(d < 0 ? 1.15 : 1 / 1.15);
            }
        } while (laeuft && evt_poll(&e));
        if (ziehen && !mouse_left_held()) bewegung();
    }
    win_destroy(win);
    sys_exit();
}
