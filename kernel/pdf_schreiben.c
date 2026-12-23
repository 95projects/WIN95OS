/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "pdf_schreiben.h"
#include "string.h"

/* Siehe pdf_schreiben.h fuer den Gesamtplan. Alle Hilfsfunktionen
 * hier sind bewusst eigenstaendig (nicht aus programme.c
 * wiederverwendet) — dieses Modul kennt keinen Fensterzustand und
 * soll unabhaengig von der GUI bleiben, genau wie tcp.c/http.c. */

static int pdf_an(uint8_t* buf, int pos, uint32_t max, const char* s) {
    if (pos < 0) return -1;
    while (*s) {
        if ((uint32_t)pos >= max) return -1;
        buf[pos++] = (uint8_t)*s++;
    }
    return pos;
}

static int pdf_bytes_an(uint8_t* buf, int pos, uint32_t max, const uint8_t* src, int len) {
    if (pos < 0) return -1;
    for (int i = 0; i < len; i++) {
        if ((uint32_t)pos >= max) return -1;
        buf[pos++] = src[i];
    }
    return pos;
}

static int pdf_zahl_an(uint8_t* buf, int pos, uint32_t max, uint32_t wert) {
    char rev[12]; int ri = 0;
    if (wert == 0) rev[ri++] = '0';
    while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
    while (ri > 0) {
        if (pos < 0 || (uint32_t)pos >= max) return -1;
        buf[pos++] = (uint8_t)rev[--ri];
    }
    return pos;
}

/* 10-stellig mit fuehrenden Nullen — von der PDF-xref-Tabelle
 * verlangt (jede Zeile muss genau 20 Byte lang sein). */
static int pdf_zahl10_an(uint8_t* buf, int pos, uint32_t max, uint32_t wert) {
    char ziffern[10];
    for (int i = 9; i >= 0; i--) { ziffern[i] = (char)('0' + wert % 10); wert /= 10; }
    for (int i = 0; i < 10; i++) {
        if (pos < 0 || (uint32_t)pos >= max) return -1;
        buf[pos++] = (uint8_t)ziffern[i];
    }
    return pos;
}

/* Eine Textzeile als PDF-Literalstring in den Content-Stream
 * schreiben — '(', ')' und '\' muessen escaped werden. */
static int pdf_zeile_escaped_an(uint8_t* buf, int pos, uint32_t max,
                                const char* zeile, int zeile_len) {
    if (pos < 0) return -1;
    if ((uint32_t)pos >= max) return -1;
    buf[pos++] = '(';
    for (int i = 0; i < zeile_len; i++) {
        char c = zeile[i];
        if (c == '(' || c == ')' || c == '\\') {
            if ((uint32_t)pos >= max) return -1;
            buf[pos++] = '\\';
        }
        if ((uint32_t)pos >= max) return -1;
        buf[pos++] = c;
    }
    if ((uint32_t)pos >= max) return -1;
    buf[pos++] = ')';
    pos = pdf_an(buf, pos, max, " Tj T*\n");
    return pos;
}

int pdf_aus_text(const char* text, int text_len, uint8_t* ausgabe, uint32_t ausgabe_max) {
    if (!text || !ausgabe || ausgabe_max == 0) return -1;

    /* 1. Zeilen einsammeln (Start/Laenge im Originaltext), auf die
     * dokumentierten Obergrenzen begrenzt. */
    static int zeile_start[PDF_MAX_ZEILEN];
    static int zeile_len[PDF_MAX_ZEILEN];
    int zeilen_anzahl = 0;

    int i = 0;
    while (i <= text_len && zeilen_anzahl < PDF_MAX_ZEILEN) {
        int start = i;
        while (i < text_len && text[i] != '\n') i++;
        int len = i - start;
        if (len > PDF_MAX_SPALTEN) len = PDF_MAX_SPALTEN;   /* abschneiden statt umbrechen */
        zeile_start[zeilen_anzahl] = start;
        zeile_len[zeilen_anzahl] = len;
        zeilen_anzahl++;
        if (i < text_len && text[i] == '\n') { i++; }
        else break;
    }
    if (zeilen_anzahl == 0) { zeile_start[0] = 0; zeile_len[0] = 0; zeilen_anzahl = 1; }

    int seiten = (zeilen_anzahl + PDF_ZEILEN_PRO_SEITE - 1) / PDF_ZEILEN_PRO_SEITE;
    if (seiten < 1) seiten = 1;
    if (seiten > PDF_MAX_SEITEN) seiten = PDF_MAX_SEITEN;

    int max_obj = 3 + 2 * seiten;   /* letzte Objektnummer */
    static int offset[3 + 2 * PDF_MAX_SEITEN + 1];
    for (int k = 0; k <= max_obj; k++) offset[k] = 0;

    int pos = 0;
    pos = pdf_an(ausgabe, pos, ausgabe_max, "%PDF-1.4\n");

    /* Objekt 1: Catalog */
    offset[1] = pos;
    pos = pdf_an(ausgabe, pos, ausgabe_max, "1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n");

    /* Objekt 2: Pages (Kids-Liste erst nach Kenntnis der Seitenzahl moeglich) */
    offset[2] = pos;
    pos = pdf_an(ausgabe, pos, ausgabe_max, "2 0 obj << /Type /Pages /Count ");
    pos = pdf_zahl_an(ausgabe, pos, ausgabe_max, (uint32_t)seiten);
    pos = pdf_an(ausgabe, pos, ausgabe_max, " /Kids [");
    for (int p = 0; p < seiten; p++) {
        int page_obj = 4 + 2 * p;
        pos = pdf_zahl_an(ausgabe, pos, ausgabe_max, (uint32_t)page_obj);
        pos = pdf_an(ausgabe, pos, ausgabe_max, " 0 R ");
    }
    pos = pdf_an(ausgabe, pos, ausgabe_max, "] >> endobj\n");

    /* Objekt 3: Schriftart — Courier, Standard-14, keine Einbettung noetig */
    offset[3] = pos;
    pos = pdf_an(ausgabe, pos, ausgabe_max,
                "3 0 obj << /Type /Font /Subtype /Type1 /BaseFont /Courier >> endobj\n");

    /* Je Seite: Page-Objekt + Content-Stream-Objekt */
    for (int p = 0; p < seiten; p++) {
        int page_obj = 4 + 2 * p;
        int content_obj = 5 + 2 * p;

        offset[page_obj] = pos;
        pos = pdf_an(ausgabe, pos, ausgabe_max, "");
        pos = pdf_zahl_an(ausgabe, pos, ausgabe_max, (uint32_t)page_obj);
        pos = pdf_an(ausgabe, pos, ausgabe_max,
                    " 0 obj << /Type /Page /Parent 2 0 R "
                    "/MediaBox [0 0 595 842] "
                    "/Resources << /Font << /F1 3 0 R >> >> /Contents ");
        pos = pdf_zahl_an(ausgabe, pos, ausgabe_max, (uint32_t)content_obj);
        pos = pdf_an(ausgabe, pos, ausgabe_max, " 0 R >> endobj\n");

        /* Content-Stream erst in einen lokalen Puffer, weil die
         * PDF-Streamlaenge (/Length) VOR dem eigentlichen Inhalt
         * bekannt sein muss. */
        static uint8_t stream_puffer[PDF_ZEILEN_PRO_SEITE * (PDF_MAX_SPALTEN + 16) + 64];
        int spos = 0;
        spos = pdf_an(stream_puffer, spos, sizeof(stream_puffer), "BT /F1 10 Tf 50 792 Td 12 TL\n");
        int zeile_start_idx = p * PDF_ZEILEN_PRO_SEITE;
        int zeile_ende_idx = zeile_start_idx + PDF_ZEILEN_PRO_SEITE;
        if (zeile_ende_idx > zeilen_anzahl) zeile_ende_idx = zeilen_anzahl;
        for (int z = zeile_start_idx; z < zeile_ende_idx; z++) {
            spos = pdf_zeile_escaped_an(stream_puffer, spos, sizeof(stream_puffer),
                                        &text[zeile_start[z]], zeile_len[z]);
        }
        spos = pdf_an(stream_puffer, spos, sizeof(stream_puffer), "ET\n");
        if (spos < 0) return -1;

        offset[content_obj] = pos;
        pos = pdf_zahl_an(ausgabe, pos, ausgabe_max, (uint32_t)content_obj);
        pos = pdf_an(ausgabe, pos, ausgabe_max, " 0 obj << /Length ");
        pos = pdf_zahl_an(ausgabe, pos, ausgabe_max, (uint32_t)spos);
        pos = pdf_an(ausgabe, pos, ausgabe_max, " >> stream\n");
        pos = pdf_bytes_an(ausgabe, pos, ausgabe_max, stream_puffer, spos);
        pos = pdf_an(ausgabe, pos, ausgabe_max, "\nendstream endobj\n");
    }

    if (pos < 0) return -1;

    /* xref-Tabelle — jede Zeile muss exakt 20 Byte lang sein
     * ("nnnnnnnnnn ggggg n \n" bzw. "...f \n" fuer den freien
     * Objekt-0-Eintrag). */
    int xref_offset = pos;
    pos = pdf_an(ausgabe, pos, ausgabe_max, "xref\n0 ");
    pos = pdf_zahl_an(ausgabe, pos, ausgabe_max, (uint32_t)(max_obj + 1));
    pos = pdf_an(ausgabe, pos, ausgabe_max, "\n0000000000 65535 f \n");
    for (int o = 1; o <= max_obj; o++) {
        pos = pdf_zahl10_an(ausgabe, pos, ausgabe_max, (uint32_t)offset[o]);
        pos = pdf_an(ausgabe, pos, ausgabe_max, " 00000 n \n");
    }

    pos = pdf_an(ausgabe, pos, ausgabe_max, "trailer << /Size ");
    pos = pdf_zahl_an(ausgabe, pos, ausgabe_max, (uint32_t)(max_obj + 1));
    pos = pdf_an(ausgabe, pos, ausgabe_max, " /Root 1 0 R >>\nstartxref\n");
    pos = pdf_zahl_an(ausgabe, pos, ausgabe_max, (uint32_t)xref_offset);
    pos = pdf_an(ausgabe, pos, ausgabe_max, "\n%%EOF");

    return pos;
}

/* ─── PDF aus Seitenbildern (Nov 2026: Browser "Drucken" / "Als PDF speichern") ───
 * Jede Seite ist ein RGB-Bild (/FlateDecode, mit deflate.c gepackt), auf A4 eingepasst (Rand 10 mm).
 * Text ist darin nicht als Text enthalten (nicht durchsuch- oder kopierbar) -- dokumentierte Grenze. */
#include "deflate.h"
#include "heap.h"

static int pb_platz(struct pdf_bau* b, uint32_t mehr) {
    if (b->fehler) return 0;
    if (b->len + mehr <= b->cap) return 1;
    uint32_t neu = b->cap ? b->cap : 65536;
    while (neu < b->len + mehr) { if (neu > 0x7FFFFFFFu / 2) { b->fehler = 1; return 0; } neu *= 2; }
    uint8_t* p = (uint8_t*)kmalloc(neu);
    if (!p) { b->fehler = 1; return 0; }
    if (b->buf) { memcpy(p, b->buf, b->len); kfree(b->buf); }
    b->buf = p; b->cap = neu; return 1;
}
static void pb_s(struct pdf_bau* b, const char* s) { uint32_t n = (uint32_t)strlen(s); if (!pb_platz(b, n)) return; memcpy(b->buf + b->len, s, n); b->len += n; }
static void pb_z(struct pdf_bau* b, uint32_t v) { char t[12]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); char r[12]; int i = 0; while (k) r[i++] = t[--k]; r[i] = 0; pb_s(b, r); }
static void pb_obj(struct pdf_bau* b, uint32_t nr) { if (nr < PDF_BILD_MAX_OBJ) b->off[nr] = b->len; pb_z(b, nr); pb_s(b, " 0 obj\n"); }

static int g_pdf_pw = 595, g_pdf_ph = 842;
void pdf_bild_seitenformat(int breite_pt, int hoehe_pt) { if (breite_pt < 200 || hoehe_pt < 200) { g_pdf_pw = 595; g_pdf_ph = 842; } else { g_pdf_pw = breite_pt; g_pdf_ph = hoehe_pt; } }

int pdf_bild_beginnen(struct pdf_bau* b) {
    memset(b, 0, sizeof *b);
    b->off = (uint32_t*)kmalloc(PDF_BILD_MAX_OBJ * sizeof(uint32_t));
    if (!b->off) return -1;
    pb_s(b, "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    return b->fehler ? -1 : 0;
}

int pdf_bild_seite(struct pdf_bau* b, const uint32_t* px, int w, int h) {
    if (b->fehler || w <= 0 || h <= 0) return -1;
    if (b->seiten >= PDF_BILD_MAX_SEITEN) return -1;
    uint32_t roh_n = (uint32_t)w * (uint32_t)h * 3;
    uint8_t* roh = (uint8_t*)kmalloc(roh_n);
    if (!roh) { b->fehler = 1; return -1; }
    for (uint32_t i = 0, j = 0; i < (uint32_t)w * (uint32_t)h; i++) { uint32_t c = px[i]; roh[j++] = (uint8_t)(c >> 16); roh[j++] = (uint8_t)(c >> 8); roh[j++] = (uint8_t)c; }
    uint32_t zcap = ZLIB_PACKEN_MAX(roh_n);
    uint8_t* z = (uint8_t*)kmalloc(zcap);
    if (!z) { kfree(roh); b->fehler = 1; return -1; }
    int zn = zlib_packen(roh, roh_n, z, zcap);
    kfree(roh);
    if (zn < 0) { kfree(z); b->fehler = 1; return -1; }
    uint32_t nr = 3 + 3 * (uint32_t)b->seiten;
    /* A4 = 595 x 842 pt, Rand 28 pt; Bild seitentreu eingepasst, oben angesetzt */
    int bw = g_pdf_pw - 56, bh = g_pdf_ph - 56;
    long sw = bw, sh = (long)h * bw / w;
    if (sh > bh) { sh = bh; sw = (long)w * bh / h; }
    long x0 = 28 + (bw - sw) / 2, y0 = 28 + bh - sh;
    char cm[96]; int k = 0;
    { const char* t = "q "; while (*t) cm[k++] = *t++; }
    long v[4] = { sw, sh, x0, y0 };
    for (int i = 0; i < 4; i++) {
        char d[12]; int dn = 0; long x = v[i]; do { d[dn++] = (char)('0' + x % 10); x /= 10; } while (x);
        while (dn) cm[k++] = d[--dn];
        cm[k++] = ' ';
        if (i == 0) { cm[k++] = '0'; cm[k++] = ' '; cm[k++] = '0'; cm[k++] = ' '; }
    }
    { const char* t = "cm /Im0 Do Q\n"; while (*t) cm[k++] = *t++; } cm[k] = 0;
    pb_obj(b, nr); pb_s(b, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 "); pb_z(b, (uint32_t)g_pdf_pw); pb_s(b, " "); pb_z(b, (uint32_t)g_pdf_ph); pb_s(b, "] /Resources << /XObject << /Im0 "); pb_z(b, nr + 2);
    pb_s(b, " 0 R >> >> /Contents "); pb_z(b, nr + 1); pb_s(b, " 0 R >>\nendobj\n");
    pb_obj(b, nr + 1); pb_s(b, "<< /Length "); pb_z(b, (uint32_t)k); pb_s(b, " >>\nstream\n"); pb_s(b, cm); pb_s(b, "endstream\nendobj\n");
    pb_obj(b, nr + 2); pb_s(b, "<< /Type /XObject /Subtype /Image /Width "); pb_z(b, (uint32_t)w); pb_s(b, " /Height "); pb_z(b, (uint32_t)h);
    pb_s(b, " /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /FlateDecode /Length "); pb_z(b, (uint32_t)zn); pb_s(b, " >>\nstream\n");
    if (pb_platz(b, (uint32_t)zn)) { memcpy(b->buf + b->len, z, (uint32_t)zn); b->len += (uint32_t)zn; }
    kfree(z);
    pb_s(b, "\nendstream\nendobj\n");
    if (b->fehler) return -1;
    b->seiten++;
    return 0;
}

int pdf_bild_ende(struct pdf_bau* b) {
    if (b->fehler || b->seiten == 0) { pdf_bild_verwerfen(b); return -1; }
    pb_obj(b, 1); pb_s(b, "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    pb_obj(b, 2); pb_s(b, "<< /Type /Pages /Count "); pb_z(b, (uint32_t)b->seiten); pb_s(b, " /Kids [");
    for (int i = 0; i < b->seiten; i++) { pb_z(b, 3 + 3 * (uint32_t)i); pb_s(b, " 0 R "); }
    pb_s(b, "] >>\nendobj\n");
    uint32_t anz = 3 + 3 * (uint32_t)b->seiten;
    uint32_t xref = b->len;
    pb_s(b, "xref\n0 "); pb_z(b, anz); pb_s(b, "\n0000000000 65535 f \n");
    for (uint32_t i = 1; i < anz; i++) {
        char t[24]; uint32_t o = b->off[i];
        for (int k = 9; k >= 0; k--) { t[k] = (char)('0' + o % 10); o /= 10; }
        t[10] = 0; pb_s(b, t); pb_s(b, " 00000 n \n");
    }
    pb_s(b, "trailer\n<< /Size "); pb_z(b, anz); pb_s(b, " /Root 1 0 R >>\nstartxref\n"); pb_z(b, xref); pb_s(b, "\n%%EOF\n");
    kfree(b->off); b->off = 0;
    if (b->fehler) { pdf_bild_verwerfen(b); return -1; }
    return (int)b->len;
}

void pdf_bild_verwerfen(struct pdf_bau* b) {
    if (b->buf) kfree(b->buf);
    if (b->off) kfree(b->off);
    b->buf = 0; b->off = 0; b->len = b->cap = 0;
}
