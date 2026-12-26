/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
/* Druckauftraege aus Seitenbildern (Nov 2026).
 *
 * Der Aufrufer liefert die Seiten nacheinander als Bild (0x00RRGGBB). Daraus wird je nach Ziel
 *   - PDF mit einem Bild je Seite ("Als PDF speichern", Netzwerkdrucker mit PDF),
 *   - PWG-Raster oder Apple-URF (IPP Everywhere / AirPrint), JPEG (ein Auftrag je Seite),
 *   - PCL-Raster (USB-Drucker oder Port 9100).
 * Ziel: Druckerliste (drucker_liste.h) oder der USB-Drucker. Optionen (Kopien, Duplex, Farbe, Papier, Ausrichtung, Seitenbereich)
 * setzt der Druckdialog ueber druck_optionen_setzen(); ohne Aufruf gelten die Vorgaben (1 Kopie, Farbe, A4 hoch, alle Seiten). */
#include "druckauftrag.h"
#include "pdf_schreiben.h"
#include "jpeg_schreiben.h"
#include "drucker_ipp.h"
#include "drucker_usb.h"
#include "drucker_liste.h"
#include "config.h"
#include "netdev.h"
#include "tcp.h"
#include "ip.h"
#include "heap.h"
#include "string.h"
#include "font.h"
#include "text.h"
#include "wfont.h"
#include "timer.h"

static void dm(char* m, int max, const char* t) { int i = 0; while (t[i] && i < max - 1) { m[i] = t[i]; i++; } if (max > 0) m[i] = 0; }

/* ─── Zustand: Optionen und Ziel ─── */
static struct druck_opt g_o; static int g_o_da;
static int g_ziel = DV_ZIEL_STANDARD;
static const uint8_t* g_roh; static uint32_t g_roh_n;   /* Originaldokument (PDF) des laufenden Auftrags, 0 = keins */
void druck_optionen_setzen(const struct druck_opt* o) { if (o) { g_o = *o; g_o_da = 1; } else g_o_da = 0; }
void druck_ziel_waehlen(int idx) { g_ziel = idx; }
static void opt_holen(struct druck_opt* o) { if (g_o_da) *o = g_o; else druck_opt_vorgabe(o); if (o->kopien < 1) o->kopien = 1; }
/* Seitenraster fuer Aufloesung dpi: Pixel, Punkt, Papiername */
static void seitenmass(const struct druck_opt* o, int dpi, int* pw, int* ph, int* ptw, int* pth, const char** name) {
    int b, h; druck_papier_mass(o->papier, &b, &h, name);
    if (o->quer) { int t = b; b = h; h = t; }
    *pw = (int)(((int64_t)dpi * b + 1270) / 2540); *ph = (int)(((int64_t)dpi * h + 1270) / 2540);
    *ptw = (int)(((int64_t)b * 72 + 1270) / 2540); *pth = (int)(((int64_t)h * 72 + 1270) / 2540);
}

/* ─── Seitenbereich und Graustufen vor dem Erzeugen ─── */
struct wrap { druck_seite_fn fn; void* ctx; int ab; int grau; };
static int wrap_seite(void* c, int nr, uint32_t* px, int w, int h) {
    struct wrap* d = (struct wrap*)c;
    int sh = d->fn(d->ctx, nr + d->ab, px, w, h);
    if (sh > 0 && d->grau)
        for (int i = 0; i < w * sh; i++) { uint32_t p = px[i]; uint32_t l = (((p >> 16) & 255) * 77 + ((p >> 8) & 255) * 150 + (p & 255) * 29) >> 8; px[i] = (l << 16) | (l << 8) | l; }
    return sh;
}

/* ─── Seite auf Papier einpassen (Rand 10 mm, seitentreu, oben ausgerichtet, bilinear) ─── */
struct fit { const uint32_t* px; int w, sh, pw, ph, dw, ch, x0, y0; int32_t* xi; uint8_t* xw; };
static int fit_init(struct fit* f, const uint32_t* px, int w, int sh, int dpi, int pw, int ph) {
    memset(f, 0, sizeof *f);
    int mx = dpi * 100 / 254;
    int cw = pw - 2 * mx, ch = (int)((int64_t)sh * cw / w), dw = cw;
    if (cw < 8 || ph - 2 * mx < 8) { mx = 0; cw = pw; ch = (int)((int64_t)sh * cw / w); dw = cw; }
    if (ch > ph - 2 * mx) { ch = ph - 2 * mx; dw = (int)((int64_t)w * ch / sh); }
    if (ch < 1) ch = 1;
    if (dw < 1) dw = 1;
    f->px = px; f->w = w; f->sh = sh; f->pw = pw; f->ph = ph; f->dw = dw; f->ch = ch;
    f->x0 = mx + (cw - dw) / 2; f->y0 = mx;
    f->xi = (int32_t*)kmalloc((size_t)dw * sizeof(int32_t));
    f->xw = (uint8_t*)kmalloc((size_t)dw);
    if (!f->xi || !f->xw) { if (f->xi) kfree(f->xi); if (f->xw) kfree(f->xw); f->xi = 0; f->xw = 0; return -1; }
    for (int x = 0; x < dw; x++) {
        int64_t sx = ((int64_t)(2 * x + 1) * w * 32768) / dw - 32768; if (sx < 0) sx = 0;
        int ix = (int)(sx >> 16); if (ix > w - 1) ix = w - 1;
        f->xi[x] = ix; f->xw[x] = (uint8_t)((sx & 0xFFFF) >> 8);
    }
    return 0;
}
static void fit_frei(struct fit* f) { if (f->xi) kfree(f->xi); if (f->xw) kfree(f->xw); f->xi = 0; f->xw = 0; }
/* Zeile dy der Seite (pw Pixel) nach row: farbe = 3 Byte je Pixel, sonst 1 Byte Grau */
static void fit_zeile(const struct fit* f, int dy, uint8_t* row, int farbe) {
    int bpp = farbe ? 3 : 1;
    memset(row, 255, (size_t)f->pw * (size_t)bpp);
    if (dy < f->y0 || dy >= f->y0 + f->ch) return;
    int64_t sy = ((int64_t)(2 * (dy - f->y0) + 1) * f->sh * 32768) / f->ch - 32768; if (sy < 0) sy = 0;
    int iy = (int)(sy >> 16); if (iy > f->sh - 1) iy = f->sh - 1;
    int iy1 = iy + 1 < f->sh ? iy + 1 : iy; int wy = (int)((sy & 0xFFFF) >> 8);
    const uint32_t* r0 = f->px + (size_t)iy * (size_t)f->w; const uint32_t* r1 = f->px + (size_t)iy1 * (size_t)f->w;
    for (int x = 0; x < f->dw; x++) {
        int ix = f->xi[x], ix1 = ix + 1 < f->w ? ix + 1 : ix, wx = f->xw[x];
        uint32_t a = r0[ix], b = r0[ix1], d = r1[ix], e = r1[ix1];
        int c3[3];
        for (int k = 0; k < 3; k++) {
            int sft = 16 - 8 * k;
            int pa = (int)((a >> sft) & 255), pb = (int)((b >> sft) & 255), pd = (int)((d >> sft) & 255), pe = (int)((e >> sft) & 255);
            int top = (pa * (256 - wx) + pb * wx) >> 8, bot = (pd * (256 - wx) + pe * wx) >> 8;
            c3[k] = (top * (256 - wy) + bot * wy) >> 8;
        }
        uint8_t* o = row + (size_t)(f->x0 + x) * (size_t)bpp;
        if (farbe) { o[0] = (uint8_t)c3[0]; o[1] = (uint8_t)c3[1]; o[2] = (uint8_t)c3[2]; }
        else o[0] = (uint8_t)((c3[0] * 77 + c3[1] * 150 + c3[2] * 29) >> 8);
    }
}

/* Querformat fuer Raster und JPEG: diese Formate beschreiben das Blatt immer so, wie es eingezogen wird (hochkant, PWG 5102.4) --
 * drehen muss der Absender. Ein quer liegendes Seitenbild druckten Drucker als leeres Blatt.
 * f ist fuer das QUERE Blatt eingerichtet (f->pw > f->ph); hier entsteht Zeile y des hochkanten Blatts (f->ph Pixel breit,
 * f->pw Zeilen), Inhalt 90 Grad gegen den Uhrzeigersinn gedreht (wie IPP "landscape"). */
static void fit_zeile_gedreht(const struct fit* f, int y, uint8_t* row, int farbe) {
    int bpp = farbe ? 3 : 1;
    memset(row, 255, (size_t)f->ph * (size_t)bpp);
    int x = f->pw - 1 - y - f->x0;                   /* Spalte im Bild auf dem queren Blatt */
    if (x < 0 || x >= f->dw) return;
    int ix = f->xi[x], ix1 = ix + 1 < f->w ? ix + 1 : ix, wx = f->xw[x];
    for (int dy = f->y0; dy < f->y0 + f->ch && dy < f->ph; dy++) {
        int64_t sy = ((int64_t)(2 * (dy - f->y0) + 1) * f->sh * 32768) / f->ch - 32768; if (sy < 0) sy = 0;
        int iy = (int)(sy >> 16); if (iy > f->sh - 1) iy = f->sh - 1;
        int iy1 = iy + 1 < f->sh ? iy + 1 : iy; int wy = (int)((sy & 0xFFFF) >> 8);
        const uint32_t* r0 = f->px + (size_t)iy * (size_t)f->w; const uint32_t* r1 = f->px + (size_t)iy1 * (size_t)f->w;
        uint32_t a = r0[ix], b = r0[ix1], d = r1[ix], e = r1[ix1];
        int c3[3];
        for (int k = 0; k < 3; k++) {
            int sft = 16 - 8 * k;
            int pa = (int)((a >> sft) & 255), pb = (int)((b >> sft) & 255), pd = (int)((d >> sft) & 255), pe = (int)((e >> sft) & 255);
            int top = (pa * (256 - wx) + pb * wx) >> 8, bot = (pd * (256 - wx) + pe * wx) >> 8;
            c3[k] = (top * (256 - wy) + bot * wy) >> 8;
        }
        uint8_t* o = row + (size_t)dy * (size_t)bpp;
        if (farbe) { o[0] = (uint8_t)c3[0]; o[1] = (uint8_t)c3[1]; o[2] = (uint8_t)c3[2]; }
        else o[0] = (uint8_t)((c3[0] * 77 + c3[1] * 150 + c3[2] * 29) >> 8);
    }
}

/* ─── PDF ─── */
int druck_pdf_erzeugen(int seiten, int w, int h, druck_seite_fn fn, void* ctx, uint8_t** pdf, uint32_t* n) {
    *pdf = 0; *n = 0;
    if (seiten <= 0 || w <= 0 || h <= 0) return -1;
    uint32_t* px = (uint32_t*)kmalloc((size_t)w * (size_t)h * 4);
    if (!px) return -1;
    struct pdf_bau b;
    if (pdf_bild_beginnen(&b) != 0) { kfree(px); return -1; }
    for (int s = 0; s < seiten; s++) {
        int sh = fn(ctx, s, px, w, h);
        if (sh <= 0) break;
        if (pdf_bild_seite(&b, px, w, sh) != 0) { kfree(px); pdf_bild_verwerfen(&b); return -1; }
    }
    kfree(px);
    int len = pdf_bild_ende(&b);
    if (len < 0) return -1;
    *pdf = b.buf; *n = (uint32_t)len;
    return 0;
}

/* ─── PWG-Raster (image/pwg-raster, PWG 5102.4) und Apple-URF (image/urf) ───
 * PWG: "RaS2", je Seite ein 1796-Byte-Kopf (cups_page_header2_t, Big Endian). URF: "UNIRAST\0", Seitenzahl, je Seite ein 32-Byte-Kopf.
 * Zeilen sind in beiden gleich: Wiederholungszaehler (n-1 gleiche Zeilen), dann Pixel im PackBits-Schema. */
#define PWG_MAX_BYTES (400u * 1024u * 1024u)
struct pwg { uint8_t* p; uint32_t n, cap; int fehler; };
static void pwg_platz(struct pwg* c, uint32_t mehr) {
    if (c->fehler || c->n + mehr <= c->cap) return;
    uint32_t neu = c->cap ? c->cap : 1048576; while (neu < c->n + mehr) neu *= 2;
    if (neu > PWG_MAX_BYTES + 1048576u) { c->fehler = 1; return; }
    uint8_t* q = (uint8_t*)kmalloc(neu); if (!q) { c->fehler = 1; return; }
    if (c->p) { memcpy(q, c->p, c->n); kfree(c->p); }
    c->p = q; c->cap = neu;
}
static void pwg_b(struct pwg* c, uint8_t b) { pwg_platz(c, 1); if (!c->fehler) c->p[c->n++] = b; }
static void pwg_mem(struct pwg* c, const uint8_t* m, uint32_t k) { pwg_platz(c, k); if (!c->fehler) { memcpy(c->p + c->n, m, k); c->n += k; } }
static void be32(uint8_t* h, int off, uint32_t v) { h[off] = (uint8_t)(v >> 24); h[off + 1] = (uint8_t)(v >> 16); h[off + 2] = (uint8_t)(v >> 8); h[off + 3] = (uint8_t)v; }
static void pwg_kopf(struct pwg* c, int dpi, int pw, int ph, int ptw, int pth, const char* pname, int farbe, int duplex, int quer) {
    static uint8_t h[1796];
    memset(h, 0, sizeof h);
    memcpy(h, "PwgRaster", 9);                 /* MediaClass */
    memcpy(h + 192, "Auto", 4);                /* OutputType = PrintContentType */
    be32(h, 272, duplex ? 1 : 0);              /* Duplex */
    be32(h, 276, (uint32_t)dpi); be32(h, 280, (uint32_t)dpi);              /* HWResolution */
    be32(h, 352, (uint32_t)ptw); be32(h, 356, (uint32_t)pth);              /* PageSize in Punkt */
    be32(h, 368, duplex == 2 ? 1 : 0);         /* Tumble */
    be32(h, 372, (uint32_t)pw); be32(h, 376, (uint32_t)ph);                /* cupsWidth/-Height */
    be32(h, 384, 8); be32(h, 388, farbe ? 24 : 8);                         /* BitsPerColor/-Pixel */
    be32(h, 392, (uint32_t)(pw * (farbe ? 3 : 1)));                        /* BytesPerLine */
    be32(h, 396, 0);                                                       /* chunky */
    be32(h, 400, farbe ? 19 : 18);                                         /* sRGB / sGray */
    be32(h, 420, farbe ? 3 : 1);                                           /* NumColors */
    be32(h, 456, 1); be32(h, 460, 1);                                      /* Cross-/FeedTransform */
    be32(h, 472, (uint32_t)pw); be32(h, 476, (uint32_t)ph);                /* ImageBox rechts/unten */
    be32(h, 480, 0xFFFFFF);                                                /* AlternatePrimary */
    { int k = 0; while (pname[k] && k < 63) { h[1732 + k] = (uint8_t)pname[k]; k++; } }   /* cupsPageSizeName */
    (void)quer;
    pwg_mem(c, h, sizeof h);
}
static void urf_kopf(struct pwg* c, int dpi, int pw, int ph, int farbe, int duplex, int qual) {
    uint8_t h[32]; memset(h, 0, sizeof h);
    h[0] = farbe ? 24 : 8; h[1] = farbe ? 1 : 0;                            /* Bits je Pixel, Farbraum (1 = sRGB, 0 = sGray) */
    h[2] = (uint8_t)(duplex == 1 ? 2 : duplex == 2 ? 3 : 1);                /* 1 einseitig, 2 lange, 3 kurze Kante */
    h[3] = (uint8_t)(qual >= 3 && qual <= 5 ? qual : 4);
    be32(h, 12, (uint32_t)pw); be32(h, 16, (uint32_t)ph); be32(h, 20, (uint32_t)dpi);
    pwg_mem(c, h, sizeof h);
}
static int pwg_gleich(const uint8_t* a, const uint8_t* b, int bpp) { for (int i = 0; i < bpp; i++) if (a[i] != b[i]) return 0; return 1; }
static void pwg_zeile(struct pwg* c, const uint8_t* row, int pw, int bpp, int rep) {
    pwg_b(c, (uint8_t)(rep - 1));
    int i = 0;
    while (i < pw && !c->fehler) {
        int r = 1;
        while (i + r < pw && r < 128 && pwg_gleich(row + (size_t)(i + r) * bpp, row + (size_t)i * bpp, bpp)) r++;
        if (r >= 2) { pwg_b(c, (uint8_t)(r - 1)); pwg_mem(c, row + (size_t)i * bpp, (uint32_t)bpp); i += r; continue; }
        int j = i + 1;                                                    /* Einzelpixel sammeln, bis wieder zwei gleiche kommen */
        while (j < pw && j - i < 128 && !(j + 1 < pw && pwg_gleich(row + (size_t)j * bpp, row + (size_t)(j + 1) * bpp, bpp))) j++;
        int k = j - i;
        if (k == 1) { pwg_b(c, 0); pwg_mem(c, row + (size_t)i * bpp, (uint32_t)bpp); }
        else { pwg_b(c, (uint8_t)(257 - k)); pwg_mem(c, row + (size_t)i * bpp, (uint32_t)(k * bpp)); }
        i = j;
    }
}
/* pw x ph: das Blatt in Leserichtung (quer: pw > ph); geschrieben wird es immer hochkant */
static int raster_seite(struct pwg* c, const uint32_t* px, int w, int sh, int dpi, int pw, int ph, int farbe, int quer) {
    int bpp = farbe ? 3 : 1;
    int ob = quer ? ph : pw, oh = quer ? pw : ph;              /* Ausgabe: Breite, Hoehe */
    struct fit f;
    uint8_t* row = (uint8_t*)kmalloc((size_t)ob * (size_t)bpp);
    uint8_t* prev = (uint8_t*)kmalloc((size_t)ob * (size_t)bpp);
    if (!row || !prev || fit_init(&f, px, w, sh, dpi, pw, ph) != 0) { if (row) kfree(row); if (prev) kfree(prev); return -1; }
    int rep = 0;
    for (int dy = 0; dy < oh && !c->fehler; dy++) {
        if (quer) fit_zeile_gedreht(&f, dy, row, farbe); else fit_zeile(&f, dy, row, farbe);
        if (rep > 0 && rep < 256 && memcmp(row, prev, (size_t)ob * (size_t)bpp) == 0) rep++;
        else { if (rep > 0) pwg_zeile(c, prev, ob, bpp, rep); memcpy(prev, row, (size_t)ob * (size_t)bpp); rep = 1; }
    }
    if (rep > 0) pwg_zeile(c, prev, ob, bpp, rep);
    kfree(row); kfree(prev); fit_frei(&f);
    return c->fehler ? -1 : 0;
}
/* urf = 1: Apple-URF statt PWG. 0 = ok (*buf mit kfree freigeben), -1 = zu wenig Speicher / zu gross */
static int raster_erzeugen(int urf, int seiten, int w, int h, druck_seite_fn fn, void* ctx, int dpi, int farbe, uint8_t** buf, uint32_t* n) {
    *buf = 0; *n = 0;
    if (seiten <= 0 || w <= 0 || h <= 0 || dpi < 72 || dpi > 1200) return -1;
    struct druck_opt o; opt_holen(&o);
    int pw, ph, ptw, pth; const char* pname;
    seitenmass(&o, dpi, &pw, &ph, &ptw, &pth, &pname);
    uint32_t* px = (uint32_t*)kmalloc((size_t)w * (size_t)h * 4);
    if (!px) return -1;
    struct pwg c = { 0, 0, 0, 0 };
    if (urf) { pwg_mem(&c, (const uint8_t*)"UNIRAST\0", 8); uint8_t z[4] = { 0, 0, 0, 0 }; pwg_mem(&c, z, 4); }
    else pwg_mem(&c, (const uint8_t*)"RaS2", 4);
    int ist = 0;
    for (int s = 0; s < seiten && !c.fehler; s++) {
        int sh = fn(ctx, s, px, w, h);
        if (sh <= 0) break;
        int ob = o.quer ? ph : pw, oh = o.quer ? pw : ph;          /* Kopf: immer das hochkante Blatt */
        if (urf) urf_kopf(&c, dpi, ob, oh, farbe, o.duplex, o.qualitaet);
        else pwg_kopf(&c, dpi, ob, oh, o.quer ? pth : ptw, o.quer ? ptw : pth, pname, farbe, o.duplex, 0);
        if (raster_seite(&c, px, w, sh, dpi, pw, ph, farbe, o.quer) != 0) break;
        ist++;
    }
    kfree(px);
    if (c.fehler || ist == 0) { if (c.p) kfree(c.p); return -1; }
    if (urf) be32(c.p, 8, (uint32_t)ist);
    *buf = c.p; *n = c.n;
    return 0;
}
int druck_pwg_erzeugen(int seiten, int w, int h, druck_seite_fn fn, void* ctx, int dpi, int farbe, uint8_t** buf, uint32_t* n) {
    return raster_erzeugen(0, seiten, w, h, fn, ctx, dpi, farbe, buf, n);
}
int druck_urf_erzeugen(int seiten, int w, int h, druck_seite_fn fn, void* ctx, int dpi, int farbe, uint8_t** buf, uint32_t* n) {
    return raster_erzeugen(1, seiten, w, h, fn, ctx, dpi, farbe, buf, n);
}

/* ─── JPEG: eine Seite (nr) als ganzes Papierblatt ─── */
struct jz { struct fit f; int farbe; int quer; };
static void jz_zeile(void* c, int y, uint8_t* z) { struct jz* j = (struct jz*)c; if (j->quer) fit_zeile_gedreht(&j->f, y, z, j->farbe); else fit_zeile(&j->f, y, z, j->farbe); }
static int druck_jpeg_seite(int nr, int w, int h, druck_seite_fn fn, void* ctx, int dpi, int farbe, uint8_t** buf, uint32_t* n) {
    *buf = 0; *n = 0;
    struct druck_opt o; opt_holen(&o);
    int pw, ph, ptw, pth; const char* pname;
    seitenmass(&o, dpi, &pw, &ph, &ptw, &pth, &pname);
    uint32_t* px = (uint32_t*)kmalloc((size_t)w * (size_t)h * 4);
    if (!px) return -1;
    int sh = fn(ctx, nr, px, w, h);
    if (sh <= 0) { kfree(px); return -2; }
    struct jz j; j.farbe = farbe; j.quer = o.quer;
    if (fit_init(&j.f, px, w, sh, dpi, pw, ph) != 0) { kfree(px); return -1; }
    int r = jpeg_kodieren(o.quer ? ph : pw, o.quer ? pw : ph, !farbe, dpi, jz_zeile, &j, buf, n);
    fit_frei(&j.f); kfree(px);
    return r;
}

/* ─── PCL-Raster (USB-Drucker, Port 9100): schwarz/weiss, 150 dpi, geordnetes Dithering ─── */
struct pcl { uint8_t* p; uint32_t n, cap; int fehler; };
static void pcl_platz(struct pcl* c, uint32_t mehr) {
    if (c->fehler || c->n + mehr <= c->cap) return;
    uint32_t neu = c->cap ? c->cap * 2 : 262144; while (neu < c->n + mehr) neu *= 2;
    uint8_t* q = (uint8_t*)kmalloc(neu); if (!q) { c->fehler = 1; return; }
    if (c->p) { memcpy(q, c->p, c->n); kfree(c->p); }
    c->p = q; c->cap = neu;
}
static void pcl_s(struct pcl* c, const char* s) { uint32_t l = (uint32_t)strlen(s); pcl_platz(c, l); if (c->fehler) return; memcpy(c->p + c->n, s, l); c->n += l; }
static void pcl_z(struct pcl* c, uint32_t v) { char t[12]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); char r[12]; int i = 0; while (k) r[i++] = t[--k]; r[i] = 0; pcl_s(c, r); }
static const uint8_t bayer4[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

static int pcl_erzeugen(int seiten, int w, int h, druck_seite_fn fn, void* ctx, uint8_t** buf, uint32_t* n, char* m, int max) {
    *buf = 0; *n = 0;
    struct druck_opt o; opt_holen(&o);
    const int dpi = 150;
    int pw, ph, ptw, pth; const char* pname;
    seitenmass(&o, dpi, &pw, &ph, &ptw, &pth, &pname);
    uint32_t* px = (uint32_t*)kmalloc((size_t)w * (size_t)h * 4);
    int bpz = (pw + 7) / 8;
    uint8_t* zeile = (uint8_t*)kmalloc((size_t)bpz);
    uint8_t* grau = (uint8_t*)kmalloc((size_t)pw);
    if (!px || !zeile || !grau) { if (px) kfree(px); if (zeile) kfree(zeile); if (grau) kfree(grau); dm(m, max, "Zu wenig Arbeitsspeicher fuer den Druckauftrag."); return -1; }
    struct pcl c = { 0, 0, 0, 0 };
    pcl_s(&c, "\x1B" "E");                                        /* Reset */
    pcl_s(&c, "\x1B&l"); pcl_z(&c, (uint32_t)(o.papier == 0 ? 26 : o.papier == 1 ? 25 : o.papier == 2 ? 2 : 3)); pcl_s(&c, "A");   /* Papierformat */
    pcl_s(&c, o.quer ? "\x1B&l1O" : "\x1B&l0O");                  /* Ausrichtung */
    pcl_s(&c, o.duplex == 1 ? "\x1B&l1S" : o.duplex == 2 ? "\x1B&l2S" : "\x1B&l0S");   /* Duplex */
    int ist = 0;
    for (int s = 0; s < seiten && !c.fehler; s++) {
        int sh = fn(ctx, s, px, w, h);
        if (sh <= 0) break;
        struct fit f;
        if (fit_init(&f, px, w, sh, dpi, pw, ph) != 0) { c.fehler = 1; break; }
        if (s > 0) pcl_s(&c, "\x0C");                              /* Seitenvorschub */
        pcl_s(&c, "\x1B*t150R");                                   /* 150 dpi */
        pcl_s(&c, "\x1B*r"); pcl_z(&c, (uint32_t)pw); pcl_s(&c, "S");   /* Breite des Rasters */
        pcl_s(&c, "\x1B*p0x0Y");                                   /* oben links im bedruckbaren Bereich */
        pcl_s(&c, "\x1B*r1A");                                     /* Raster ab der Cursorposition */
        for (int y = 0; y < ph && !c.fehler; y++) {
            fit_zeile(&f, y, grau, 0);
            memset(zeile, 0, (size_t)bpz);
            int letzte = -1;
            for (int x = 0; x < pw; x++)
                if (grau[x] < bayer4[y & 3][x & 3] * 16 + 8) { zeile[x >> 3] |= (uint8_t)(0x80 >> (x & 7)); letzte = x >> 3; }
            int nb = letzte + 1;                                   /* leere Enden weglassen */
            pcl_s(&c, "\x1B*b"); pcl_z(&c, (uint32_t)nb); pcl_s(&c, "W");
            pcl_platz(&c, (uint32_t)nb); if (!c.fehler && nb > 0) { memcpy(c.p + c.n, zeile, (size_t)nb); c.n += (uint32_t)nb; }
        }
        fit_frei(&f);
        pcl_s(&c, "\x1B*rB");                                      /* Raster Ende */
        ist++;
    }
    pcl_s(&c, "\x0C\x1B" "E");
    kfree(grau); kfree(zeile); kfree(px);
    if (c.fehler || ist == 0) { if (c.p) kfree(c.p); dm(m, max, "Zu wenig Arbeitsspeicher fuer den Druckauftrag."); return -1; }
    *buf = c.p; *n = c.n;
    return 0;
}
static int senden_usb(int seiten, int w, int h, druck_seite_fn fn, void* ctx, int kopien, char* m, int max) {
    uint8_t* b; uint32_t n;
    if (pcl_erzeugen(seiten, w, h, fn, ctx, &b, &n, m, max) != 0) return -1;
    char f[96];
    for (int k = 0; k < kopien; k++) if (usb_drucker_roh_senden(b, (int)n, f, sizeof f) != 0) { kfree(b); dm(m, max, f); return -1; }
    kfree(b);
    dm(m, max, "Druckauftrag an den USB-Drucker gesendet.");
    return 0;
}
/* Port 9100 (JetDirect/"Raw"): die PCL-Daten gehen unveraendert ueber TCP */
static int senden_9100(const struct dv_drucker* d, int seiten, int w, int h, druck_seite_fn fn, void* ctx, int kopien, char* m, int max) {
    uint8_t ip[4];
    if (!ip_aus_string(d->ip, ip)) { dm(m, max, "Ungueltige Drucker-Adresse."); return -1; }
    struct netdev* dev = netdev_default();
    if (!dev) { dm(m, max, "Kein Netzwerkgeraet gefunden. Drucken braucht eine Netzwerkkarte."); return -1; }
    uint8_t* b; uint32_t n;
    if (pcl_erzeugen(seiten, w, h, fn, ctx, &b, &n, m, max) != 0) return -1;
    tcp_handle t = tcp_verbinden(dev, ip, 9100, 500);
    if (t < 0) { kfree(b); dm(m, max, "Drucker nicht erreichbar (Port 9100)."); return -1; }
    int ok = 1;
    for (int k = 0; k < kopien && ok; k++)
        for (uint32_t o = 0; o < n && ok; ) { uint16_t l = (uint16_t)((n - o) > 32768 ? 32768 : (n - o)); if (tcp_senden(t, b + o, l, 1500) != (int)l) ok = 0; o += l; }
    tcp_schliessen(t, 500);
    kfree(b);
    if (!ok) { dm(m, max, "Die Verbindung zum Drucker brach waehrend des Sendens ab."); return -1; }
    dm(m, max, "Druckauftrag an den Drucker gesendet (Port 9100).");
    return 0;
}

/* ─── Netzwerkdrucker (IPP) ───
 * Format nach den Angaben des Druckers: PWG-Raster (Pflichtformat von IPP Everywhere), sonst PDF, Apple-URF, JPEG. Ein Format aus der
 * Druckerliste (Format=) hat Vorrang. Lehnt der Drucker mit "Dokumentformat nicht unterstuetzt" (0x040A) ab, geht es mit dem
 * naechsten angebotenen Format weiter. */
static const char* fmt_name(int f) { return f == DV_FORMAT_PDF ? "PDF" : f == DV_FORMAT_PWG ? "PWG-Raster" : f == DV_FORMAT_URF ? "Apple-URF" : "JPEG"; }
static int ipp_bilder_senden(struct netdev* dev, const struct dv_drucker* d, const struct druck_opt* o,
                             int seiten, int w, int h, druck_seite_fn fn, void* ctx, char* m, int max) {
    struct ipp_formate f;
    ipp_formate_lesen(dev, d->ip, d->port, d->pfad, &f);
    int kand[4], nk = 0;
    if (d->format >= DV_FORMAT_PDF && d->format <= DV_FORMAT_JPEG) kand[nk++] = d->format;
    else if (!f.ok) kand[nk++] = DV_FORMAT_PDF;                      /* Abfrage ging nicht: wie bisher PDF */
    else {
        if (f.pwg) kand[nk++] = DV_FORMAT_PWG;
        if (f.pdf) kand[nk++] = DV_FORMAT_PDF;
        if (f.urf) kand[nk++] = DV_FORMAT_URF;
        if (f.jpeg) kand[nk++] = DV_FORMAT_JPEG;
    }
    if (nk == 0) {
        char t[160]; int k = 0; const char* a = "Der Drucker nimmt nur: ";
        while (*a && k < 100) t[k++] = *a++;
        for (int i = 0; f.liste[i] && k < (int)sizeof t - 40; i++) t[k++] = f.liste[i];
        a = " - diese Formate kann Win95OS nicht erzeugen."; while (*a && k < (int)sizeof t - 1) t[k++] = *a++;
        t[k] = 0; dm(m, max, t); return -1;
    }
    /* Unveraendertes PDF-Dokument und PDF-faehiger Drucker: das Original senden (scharfer Text, kleiner Auftrag).
     * Seitenbereich, Kopien, Duplex, Farbe und Papier gehen als IPP-Attribute mit. */
    if (g_roh && f.ok && f.pdf && (d->format == DV_FORMAT_AUTO || d->format == DV_FORMAT_PDF)) {
        char fehler0[96]; struct druck_opt o0 = *o;
        ipp_optionen_setzen(&o0);
        if (o->von > 0 || o->bis > 0) ipp_seitenbereich_setzen(o->von > 0 ? o->von : 1, o->bis > 0 ? o->bis : 9999);
        int r0 = ipp_drucken_pdf(dev, d->ip, d->port, d->pfad, (uint8_t*)g_roh, g_roh_n, fehler0, sizeof fehler0);
        ipp_seitenbereich_setzen(0, 0);
        ipp_optionen_setzen(0);
        if (r0 == 0) {
            char t[120]; int k = 0; const char* a = "Druckauftrag an \"";
            while (*a) t[k++] = *a++;
            for (int i = 0; d->name[i] && k < 60; i++) t[k++] = d->name[i];
            a = "\" gesendet (PDF-Original)"; while (*a && k < 118) t[k++] = *a++;
            t[k] = 0; dm(m, max, t); return 0;
        }
        if (ipp_letzter_status() != 0x040A) { dm(m, max, fehler0); return -1; }
        /* Drucker lehnt das Original ab: weiter mit Seitenbildern */
    }
    int dpi = f.ok ? f.dpi : 300;
    int farbe = o->farbe ? 1 : 0;
    if (f.ok && f.pwg && !f.srgb8 && f.sgray8) farbe = 0;            /* nur Graustufen angeboten */
    char fehler[96];
    struct druck_opt oo = *o;
    for (int ver = 0; ver < nk; ver++) {
        int fm = kand[ver], r = -1;
        struct druck_opt oa = oo;
        if (fm != DV_FORMAT_PDF) oa.quer = 0;     /* Raster/JPEG sind schon gedreht: dem Drucker "hochkant" sagen */
        ipp_optionen_setzen(&oa);
        if (fm == DV_FORMAT_PWG || fm == DV_FORMAT_URF) {
            uint8_t* buf; uint32_t n;
            if (raster_erzeugen(fm == DV_FORMAT_URF, seiten, w, h, fn, ctx, dpi, farbe, &buf, &n) != 0) { ipp_optionen_setzen(0); dm(m, max, "Zu wenig Arbeitsspeicher fuer den Druckauftrag (Raster)."); return -1; }
            r = ipp_drucken_daten(dev, d->ip, d->port, d->pfad, fm == DV_FORMAT_URF ? "image/urf" : "image/pwg-raster", buf, n, fehler, sizeof fehler);
            kfree(buf);
        } else if (fm == DV_FORMAT_PDF) {
            uint8_t* pdf; uint32_t n; int b, hh; const char* pn;
            druck_papier_mass(o->papier, &b, &hh, &pn);
            if (o->quer) { int t = b; b = hh; hh = t; }
            pdf_bild_seitenformat((int)(((int64_t)b * 72 + 1270) / 2540), (int)(((int64_t)hh * 72 + 1270) / 2540));
            int er = druck_pdf_erzeugen(seiten, w, h, fn, ctx, &pdf, &n);
            pdf_bild_seitenformat(0, 0);
            if (er != 0) { ipp_optionen_setzen(0); dm(m, max, "Zu wenig Arbeitsspeicher fuer den Druckauftrag."); return -1; }
            r = ipp_drucken_pdf(dev, d->ip, d->port, d->pfad, pdf, n, fehler, sizeof fehler);
            kfree(pdf);
        } else {   /* JPEG: ein Auftrag je Seite */
            int fertig = 0; r = 0;
            for (int s = 0; s < seiten && r == 0; s++) {
                uint8_t* buf; uint32_t n;
                int er = druck_jpeg_seite(s, w, h, fn, ctx, dpi > 200 ? 200 : dpi, farbe, &buf, &n);
                if (er == -2) break;
                if (er != 0) { ipp_optionen_setzen(0); dm(m, max, "Zu wenig Arbeitsspeicher fuer den Druckauftrag (JPEG)."); return -1; }
                r = ipp_drucken_daten(dev, d->ip, d->port, d->pfad, "image/jpeg", buf, n, fehler, sizeof fehler);
                kfree(buf);
                if (r == 0) fertig++;
            }
            if (r == 0 && fertig == 0) r = -1;
        }
        ipp_optionen_setzen(0);
        if (r == 0) {
            char t[120]; t[0] = 0; int k = 0; const char* a = "Druckauftrag an \"";
            while (*a) t[k++] = *a++;
            for (int i = 0; d->name[i] && k < 60; i++) t[k++] = d->name[i];
            a = "\" gesendet ("; while (*a) t[k++] = *a++;
            a = fmt_name(fm); while (*a) t[k++] = *a++;
            t[k++] = ')'; t[k] = 0;
            dm(m, max, t); return 0;
        }
        if (ipp_letzter_status() == 0x040A && ver + 1 < nk && d->format == DV_FORMAT_AUTO) continue;
        dm(m, max, fehler); return -1;
    }
    return -1;
}

static int ziel_auswaehlen(int* usb, struct dv_drucker* d, char* m, int max) {
    *usb = 0;
    int z = g_ziel;
    if (z == DV_ZIEL_USB) { if (!usb_drucker_verfuegbar()) { dm(m, max, "Der USB-Drucker ist nicht mehr angeschlossen."); return -1; } *usb = 1; return 0; }
    if (z == DV_ZIEL_STANDARD) z = dv_standard();
    if (z < 0 || !dv_get(z)) {
        if (usb_drucker_verfuegbar()) { *usb = 1; return 0; }
        dm(m, max, "Kein Drucker eingerichtet (Systemsteuerung -> Drucker, oder einen USB-Drucker anschliessen).");
        return -1;
    }
    *d = *dv_get(z);
    return 0;
}

int druck_drucken(int seiten, int w, int h, druck_seite_fn fn, void* ctx, char* m, int max) {
    struct druck_opt o; opt_holen(&o);
    int ab = o.von > 1 ? o.von - 1 : 0, bis = (o.bis > 0 && o.bis < seiten) ? o.bis : seiten;
    if (ab >= bis) { dm(m, max, "Der gewaehlte Seitenbereich enthaelt keine Seite."); return -1; }
    struct wrap wr = { fn, ctx, ab, !o.farbe };
    seiten = bis - ab;
    int usb; struct dv_drucker d;
    if (ziel_auswaehlen(&usb, &d, m, max) != 0) return -1;
    if (usb) return senden_usb(seiten, w, h, wrap_seite, &wr, o.kopien, m, max);
    if (d.format == DV_FORMAT_PCL9100) return senden_9100(&d, seiten, w, h, wrap_seite, &wr, o.kopien, m, max);
    struct netdev* dev = netdev_default();
    if (!dev) { dm(m, max, "Kein Netzwerkgeraet gefunden. Drucken per IPP braucht eine Netzwerkkarte."); return -1; }
    if (d.tls) { dv_pin_anwenden(&d); ipp_tls_setzen(1); }
    int r = ipp_bilder_senden(dev, &d, &o, seiten, w, h, wrap_seite, &wr, m, max);
    ipp_tls_setzen(0);
    return r;
}

/* ═══ Druckauftrag als Ganzes (fuer den Druckdialog) ═══ */
int druck_job_senden(const struct druck_job* j, const struct druck_opt* o, int ziel, char* m, int max) {
    if (j->gueltig && !j->gueltig(j->ctx)) { dm(m, max, "Das Dokument hat sich inzwischen geaendert - bitte noch einmal drucken."); return -1; }
    druck_optionen_setzen(o);
    druck_ziel_waehlen(ziel);
    g_roh = j->roh; g_roh_n = j->roh_n;
    int r = druck_drucken(j->seiten, j->w, j->h, j->fn, j->ctx, m, max);
    g_roh = 0; g_roh_n = 0;
    druck_optionen_setzen(0);
    druck_ziel_waehlen(DV_ZIEL_STANDARD);
    return r;
}
/* Seite nr des Auftrags als Blatt Papier (bw x bh Pixel, 0x00RRGGBB) mit Rand, Graustufen wenn !o->farbe. 0 = ok */
int druck_job_vorschau(const struct druck_job* j, int nr, const struct druck_opt* o, uint32_t* out, int bw, int bh) {
    for (int i = 0; i < bw * bh; i++) out[i] = 0x00FFFFFF;
    if (nr < 0 || nr >= j->seiten || bw < 16 || bh < 16 || j->w < 1 || j->h < 1) return -1;
    if (j->gueltig && !j->gueltig(j->ctx)) return -1;
    uint32_t* px = (uint32_t*)kmalloc((size_t)j->w * (size_t)j->h * 4);
    if (!px) return -1;
    int sh = j->fn(j->ctx, nr, px, j->w, j->h);
    if (sh <= 0) { kfree(px); return -1; }
    int pb, ph100; druck_papier_mass(o->papier, &pb, &ph100, 0);
    if (o->quer) { int t = pb; pb = ph100; ph100 = t; }
    /* doppelt so fein rechnen und je 2x2 Punkte mitteln: Schrift und duenne Linien bleiben in der Vorschau erkennbar */
    int dpi = (int)((int64_t)bw * 2 * 2540 / pb); if (dpi < 40) dpi = 40;
    struct fit f; int farbe = o->farbe ? 1 : 0;
    uint8_t* row = (uint8_t*)kmalloc((size_t)bw * 2 * 3 * 2);
    if (!row || fit_init(&f, px, j->w, sh, dpi, bw * 2, bh * 2) != 0) { if (row) kfree(row); kfree(px); return -1; }
    for (int y = 0; y < bh; y++) {
        uint8_t* z0 = row; uint8_t* z1 = row + (size_t)bw * 2 * 3;
        fit_zeile(&f, 2 * y, z0, 1); fit_zeile(&f, 2 * y + 1, z1, 1);
        for (int x = 0; x < bw; x++) {
            uint32_t c3[3];
            for (int k = 0; k < 3; k++) c3[k] = ((uint32_t)z0[x * 6 + k] + z0[x * 6 + 3 + k] + z1[x * 6 + k] + z1[x * 6 + 3 + k]) / 4;
            uint32_t r = c3[0], g = c3[1], b = c3[2];
            if (!farbe) { uint32_t l = (r * 77 + g * 150 + b * 29) >> 8; r = g = b = l; }
            out[y * bw + x] = (r << 16) | (g << 8) | b;
        }
    }
    fit_frei(&f); kfree(row); kfree(px);
    return 0;
}

/* ═══ Text (Editor, WordPad, Testseite): Seitenlayout mit TrueType-Schrift ═══
 * Der Text wird mit Zeilenumbruch auf Seiten verteilt und in Druckerauflosung gezeichnet (Liberation Mono beim Editor, Liberation Sans
 * bei WordPad). WordPads Formatierung kommt mit: Fett, Kursiv, Unterstrichen, Schriftgroesse je Zeichen und Links/Zentriert/Rechts je Absatz.
 * Faellt die Schrift aus, bleibt die 8x16-Bitmap-Schrift. */
#define TA_FETT 1
#define TA_KURSIV 2
#define TA_UNTER 4
struct dz { int s, l, ab, hz, seite, y, b16; };           /* eine Zeile: Start, Laenge, Absatz, Hoehe, Seite, y auf der Seite, Breite in 1/16 px */
struct druck_txt {
    char* t; int n;
    uint8_t* at;                    /* Zeichen-Attribute je Byte (0 = keine) */
    uint8_t* pt;                    /* Schriftgroesse in Punkt je Byte (0 = keine) */
    uint8_t* ausr;                  /* Ausrichtung je Absatz: 0 links, 1 zentriert, 2 rechts */
    int nabs;
    struct dz* z; int zn;
    int dpi, px, mono, proportional, seiten;
};
static int ta(const struct druck_txt* d, int i) { return d->at ? d->at[i] : 0; }
/* Groesse in Pixeln fuer das Zeichen ab Byte i (d->px = 11 Punkt) */
static int ta_px(const struct druck_txt* d, int i) { return d->pt && i < d->n && d->pt[i] ? d->dpi * d->pt[i] / 72 : d->px; }
static int ta_adv(const struct druck_txt* d, int idx, int* l) {
    int a = ta(d, idx);
    uint32_t cp = txt_zeichen_l(d->t, idx, 0, l);
    return txt_adv16_fett(cp, ta_px(d, idx), d->mono, (a & TA_FETT) ? 1 : 0);
}
/* Breite (1/16 px) und groesste Schrifthoehe einer Zeile */
static void ta_zeile(const struct druck_txt* d, int s, int l, int* b16, int* maxpx) {
    int w = 0, mp = l > 0 ? 0 : ta_px(d, s);
    for (int k = s; k < s + l; ) { int cl = 1; w += ta_adv(d, k, &cl); if (cl < 1) cl = 1; int p = ta_px(d, k); if (p > mp) mp = p; k += cl; }
    *b16 = w; *maxpx = mp;
}
static int txt_umbrechen(struct druck_txt* d, int breite_px, int hseite) {
    int cap = 256, zn = 0;
    struct dz* z = (struct dz*)kmalloc((size_t)cap * sizeof *z);
    if (!z) return -1;
    int i = 0, absatz = 0;
    while (i <= d->n) {
        int e = i; while (e < d->n && d->t[e] != '\n') e++;
        int a = i, ende = e;
        if (ende > a && d->t[ende - 1] == '\r') ende--;
        int k = a, letzte_ws = -1, w16 = 0;
        for (;;) {
            while (k < ende) {
                int l = 1; unsigned char c = (unsigned char)d->t[k];
                int adv = ta_adv(d, k, &l);
                if (l < 1) l = 1;
                if (k + l > ende) l = ende - k;
                if (k > a && w16 + adv > breite_px * 16) break;
                w16 += adv;
                if (c == ' ') letzte_ws = k + 1;
                k += l;
            }
            int brk = ende, weiter = 0;
            if (k < ende) { brk = letzte_ws > a ? letzte_ws : k; weiter = 1; }
            if (zn >= cap) {
                cap *= 2; struct dz* nz = (struct dz*)kmalloc((size_t)cap * sizeof *nz);
                if (!nz) { kfree(z); return -1; }
                memcpy(nz, z, (size_t)zn * sizeof *z); kfree(z); z = nz;
            }
            int b16, mp; ta_zeile(d, a, brk - a, &b16, &mp);
            z[zn].s = a; z[zn].l = brk - a; z[zn].ab = absatz; z[zn].hz = mp * 5 / 4; z[zn].b16 = b16; zn++;
            if (!weiter) break;
            a = brk; k = a; letzte_ws = -1; w16 = 0;
        }
        if (e >= d->n) break;
        i = e + 1; absatz++;
    }
    /* Seiten verteilen */
    int seite = 0, y = 0;
    for (int q = 0; q < zn; q++) {
        if (y > 0 && y + z[q].hz > hseite) { seite++; y = 0; }
        z[q].seite = seite; z[q].y = y; y += z[q].hz;
    }
    if (d->z) kfree(d->z);
    d->z = z; d->zn = zn; d->seiten = seite + 1;
    return 0;
}
static int druck_txt_seite(void* c, int nr, uint32_t* px, int w, int h) {
    struct druck_txt* d = (struct druck_txt*)c;
    if (nr >= d->seiten) return 0;
    for (int k = 0; k < w * h; k++) px[k] = 0x00FFFFFF;
    struct canvas cv = { px, w, h, 0, 0, w, h };
    int benutzt = 0;
    for (int q = 0; q < d->zn; q++) {
        struct dz* L = &d->z[q];
        if (L->seite != nr) continue;
        if (L->y + L->hz > benutzt) benutzt = L->y + L->hz;
        if (L->l <= 0) continue;
        int ausr = (d->ausr && L->ab < d->nabs) ? d->ausr[L->ab] : 0;
        int x16 = 0;
        if (ausr == 1) x16 = (w * 16 - L->b16) / 2; else if (ausr == 2) x16 = w * 16 - L->b16;
        if (x16 < 0) x16 = 0;
        /* Laeufe gleicher Attribute */
        for (int k = L->s; k < L->s + L->l; ) {
            int at = ta(d, k), e = k, w16 = 0;
            int pxe = ta_px(d, k);
            while (e < L->s + L->l && ta(d, e) == at && ta_px(d, e) == pxe) { int cl = 1; w16 += ta_adv(d, e, &cl); if (cl < 1) cl = 1; e += cl; }
            int ytop = L->y + L->hz - pxe * 5 / 4;
            txt_zeichnen(&cv, x16 / 16, ytop, d->t, k, e - k, pxe, d->mono, (at & TA_FETT) ? 1 : 0, (at & TA_KURSIV) ? 1 : 0, 0, 0, 1, 0x00000000);
            if (at & TA_UNTER)
                for (int uy = ytop + pxe, ux = x16 / 16; uy < ytop + pxe + 1 + pxe / 16; uy++)
                    for (ux = x16 / 16; ux < (x16 + w16) / 16; ux++) cv_misch(&cv, ux, uy, 0, 255);
            x16 += w16; k = e;
        }
    }
    if (benutzt == 0) benutzt = d->px * 5 / 4;
    return benutzt < h ? benutzt : h;
}
static int txt_layout(struct druck_job* j, const struct druck_opt* o) {
    struct druck_txt* d = (struct druck_txt*)j->ctx;
    int pw, ph, ptw, pth; const char* pn;
    /* Aufloesung: 300 dpi, wenn der Speicher fuer die Seite reicht, sonst 200 und 150 */
    static const int dpis[3] = { 300, 200, 150 };
    int dpi = 150, w = 0, h = 0, mx = 0;
    for (int i = 0; i < 3; i++) {
        seitenmass(o, dpis[i], &pw, &ph, &ptw, &pth, &pn);
        mx = dpis[i] * 100 / 254; w = pw - 2 * mx; h = ph - 2 * mx;
        dpi = dpis[i];
        void* probe = kmalloc((size_t)w * (size_t)h * 4);
        if (probe) { kfree(probe); break; }
    }
    seitenmass(o, dpi, &pw, &ph, &ptw, &pth, &pn);
    mx = dpi * 100 / 254; w = pw - 2 * mx; h = ph - 2 * mx;
    d->dpi = dpi; d->px = dpi * 11 / 72;
    if (h < d->px * 3) return -1;
    if (txt_umbrechen(d, w, h) != 0) return -1;
    int seiten = d->seiten; if (seiten < 1) seiten = 1; if (seiten > 200) seiten = 200;
    d->seiten = seiten;
    j->seiten = seiten; j->w = w; j->h = h;
    return 0;
}
static void txt_frei(void* c) {
    struct druck_txt* d = (struct druck_txt*)c;
    if (!d) return;
    if (d->z) kfree(d->z);
    if (d->at) kfree(d->at);
    if (d->pt) kfree(d->pt);
    if (d->ausr) kfree(d->ausr);
    if (d->t) kfree(d->t);
    kfree(d);
}
/* attrib, groesse (je Byte) und ausricht (je Absatz, nabs Eintraege) duerfen 0 sein */
int druck_job_text_fmt(struct druck_job* j, const char* titel, const char* text, int len, const uint8_t* attrib, const uint8_t* groesse, const uint8_t* ausricht, int nabs, int proportional) {
    memset(j, 0, sizeof *j);
    txt_systemschriften_laden();
    struct druck_txt* d = (struct druck_txt*)kmalloc(sizeof *d);
    if (!d) return -1;
    memset(d, 0, sizeof *d);
    d->t = (char*)kmalloc((size_t)len + 1);
    if (!d->t) { kfree(d); return -1; }
    memcpy(d->t, text, (size_t)len); d->t[len] = 0; d->n = len; d->proportional = proportional;
    if (attrib && len > 0) { d->at = (uint8_t*)kmalloc((size_t)len); if (!d->at) { txt_frei(d); return -1; } memcpy(d->at, attrib, (size_t)len); }
    if (groesse && len > 0) { d->pt = (uint8_t*)kmalloc((size_t)len); if (!d->pt) { txt_frei(d); return -1; } memcpy(d->pt, groesse, (size_t)len); }
    if (ausricht && nabs > 0) { d->ausr = (uint8_t*)kmalloc((size_t)nabs); if (!d->ausr) { txt_frei(d); return -1; } memcpy(d->ausr, ausricht, (size_t)nabs); d->nabs = nabs; }
    d->mono = 1;
    if (proportional) { int id = txt_system_familie("arial", 5); if (id >= WF_ID_BASIS) d->mono = id; }
    int k = 0; while (titel && titel[k] && k < (int)sizeof j->titel - 1) { j->titel[k] = titel[k]; k++; }
    j->titel[k] = 0;
    j->ctx = d; j->fn = druck_txt_seite; j->relayout = txt_layout; j->frei = txt_frei;
    struct druck_opt o; druck_opt_vorgabe(&o);
    if (txt_layout(j, &o) != 0) { txt_frei(d); memset(j, 0, sizeof *j); return -1; }
    return 0;
}
int druck_job_text(struct druck_job* j, const char* titel, const char* text, int len, int proportional) {
    return druck_job_text_fmt(j, titel, text, len, 0, 0, 0, 0, proportional);
}
void druck_job_frei(struct druck_job* j) { if (j->frei) j->frei(j->ctx); memset(j, 0, sizeof *j); }
int druck_text(const char* text, int len, int proportional, char* m, int max) {
    struct druck_job j;
    if (druck_job_text(&j, "Text", text, len, proportional) != 0) { dm(m, max, "Zu wenig Arbeitsspeicher fuer den Druckauftrag."); return -1; }
    struct druck_opt o; opt_holen(&o);
    if (j.relayout && j.relayout(&j, &o) != 0) { druck_job_frei(&j); dm(m, max, "Das Papierformat ist zu klein."); return -1; }
    int r = druck_drucken(j.seiten, j.w, j.h, j.fn, j.ctx, m, max);
    druck_job_frei(&j);
    return r;
}
int druck_text_ipp(const char* text, int len, char* m, int max) { return druck_text(text, len, 0, m, max); }
