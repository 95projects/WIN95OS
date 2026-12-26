/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "drucker_ui.h"
#include "drucker_liste.h"
#include "drucker_usb.h"
#include "programme.h"
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "string.h"
#include "heap.h"
#include "ip.h"
#include "sprache.h"
static void dd_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void ed_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void su_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void ws_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void ap_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);

/* ─── kleine Textwerkzeuge ─── */
static void kp(char* d, int m, const char* s) { int i = 0; while (s && s[i] && i < m - 1) { d[i] = s[i]; i++; } if (m > 0) d[i] = 0; }
static void ap(char* d, int m, const char* s) { int p = (int)strlen(d); while (s && *s && p < m - 1) d[p++] = *s++; d[p] = 0; }
static void az(char* d, int m, int v) { char t[12]; int k = 0; if (v < 0) { ap(d, m, "-"); v = -v; } if (v == 0) t[k++] = '0'; while (v > 0) { t[k++] = (char)('0' + v % 10); v /= 10; } char r[12]; int i = 0; while (k) r[i++] = t[--k]; r[i] = 0; ap(d, m, r); }
static int zl(const char* s, int vorgabe) { if (!s || !s[0]) return vorgabe; int v = 0; for (int i = 0; s[i] >= '0' && s[i] <= '9'; i++) v = v * 10 + (s[i] - '0'); return v; }
static int kn(int x, int y, int w, int h, int mx, int my) { return wg_knopf_getroffen(x, y, (uint32_t)w, (uint32_t)h, mx, my); }

static const char* const FORMAT_NAME[6] = { "Automatisch", "PDF", "PWG-Raster", "Apple-URF", "JPEG", "PCL ueber Port 9100" };
static const char* const PAPIER_NAME[4] = { "A4", "A5", "Letter", "Legal" };
static const char* const DUPLEX_NAME[3] = { "Aus (einseitig)", "Lange Kante", "Kurze Kante" };
static const char* const QUAL_NAME[4] = { "Standard", "Entwurf", "Normal", "Hoch" };

/* ═══════════════════════════════════════════
 * Druckdialog
 * ═══════════════════════════════════════════ */
/* Der Dialog richtet sich nach dem Bildschirm; die Vorschau nimmt den Platz, den das Fenster hergibt (auch beim Maximieren) */
#define DD_LINKS 316          /* linke Spalte mit den Einstellungen */
#define DD_W_MAX 800
#define DD_H_MAX 700
#define DD_W_MIN 540
#define DD_H_MIN 430
/* Mehrere Druckdialoge gleichzeitig: jeder hat seinen eigenen Auftrag, seine Auswahl und seine Vorschau. Die dd_*-Namen
 * zeigen auf die Instanz "dd", die jede Rueckruffunktion zuerst anhand der Fensternummer waehlt. */
#define DD_MAX 4
struct ddi {
    int win;
    struct druck_job job;
    int aktiv;
    struct druck_opt o;
    int ziele[DV_MAX + 1], nz, zpos;
    int bereich;
    struct wg_textfeld von, bis;
    int vseite;
    uint32_t* vor;            /* Vorschaubild (kmalloc, vb x vh) */
    int vb, vh, vor_ok;
    int gw, gh;               /* Groesse der Vorschau-Gruppe, fuer die das Bild gerechnet wurde */
    char meldung[160];
    int fokus;
};
static struct ddi dds[DD_MAX] = { { .win = -1 }, { .win = -1 }, { .win = -1 }, { .win = -1 } };
static int* const wmidreg_dds0 __attribute__((section(".wmidreg"), used)) = &dds[0].win;
static int* const wmidreg_dds1 __attribute__((section(".wmidreg"), used)) = &dds[1].win;
static int* const wmidreg_dds2 __attribute__((section(".wmidreg"), used)) = &dds[2].win;
static int* const wmidreg_dds3 __attribute__((section(".wmidreg"), used)) = &dds[3].win;
static struct ddi* dd = &dds[0];
#define dd_win (dd->win)
#define dd_job (dd->job)
#define dd_aktiv (dd->aktiv)
#define dd_o (dd->o)
#define dd_ziele (dd->ziele)
#define dd_nz (dd->nz)
#define dd_zpos (dd->zpos)
#define dd_bereich (dd->bereich)
#define dd_von (dd->von)
#define dd_bis (dd->bis)
#define dd_vseite (dd->vseite)
#define dd_vor (dd->vor)
#define dd_vb (dd->vb)
#define dd_vh (dd->vh)
#define dd_vor_ok (dd->vor_ok)
#define dd_gw (dd->gw)
#define dd_gh (dd->gh)
#define dd_meldung (dd->meldung)
#define dd_fokus (dd->fokus)
static struct druck_opt dd_merk;            /* zuletzt benutzte Auswahl (Papier, Farbe, Duplex) */
static int dd_merk_da;
static char dd_hinweis[200];
/* Instanz zu einer Fensternummer waehlen; 0, wenn das Fenster keinem Druckdialog gehoert */
static int dd_waehlen(int id) {
    for (int i = 0; i < DD_MAX; i++) if (dds[i].aktiv && dds[i].win == id && id >= 0) { dd = &dds[i]; return 1; }
    return 0;
}

static void dd_ziele_bauen(void) {
    dd_nz = 0;
    for (int i = 0; i < dv_anzahl() && dd_nz < DV_MAX; i++) dd_ziele[dd_nz++] = i;
    if (usb_drucker_verfuegbar()) dd_ziele[dd_nz++] = DV_ZIEL_USB;
}
static void dd_ziel_name(int pos, char* o, int m) {
    o[0] = 0;
    if (pos < 0 || pos >= dd_nz) { kp(o, m, "Kein Drucker eingerichtet"); return; }
    if (dd_ziele[pos] == DV_ZIEL_USB) { kp(o, m, "USB-Drucker"); return; }
    struct dv_drucker* d = dv_get(dd_ziele[pos]);
    kp(o, m, d ? d->name : "?");
    if (d && dd_ziele[pos] == dv_standard()) ap(o, m, " (Standard)");
}
/* Vorschau-Gruppe zu einer Fenster-Innenflaeche cw x ch */
static void dd_gruppe(int cw, int ch, int* gw, int* gh) {
    *gw = cw - DD_LINKS - 8; if (*gw < 216) *gw = 216;
    *gh = ch - 4 - 8; if (*gh < 332) *gh = 332;
}
static void dd_vorschau_neu(void) {
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(dd_win, &cx, &cy, &cw, &ch);
    dd_gruppe((int)cw, (int)ch, &dd_gw, &dd_gh);
    int mb = dd_gw - 24, mh = dd_gh - 68;                  /* Platz fuer das Blatt (unten: Seitenknoepfe) */
    if (mb > 900) mb = 900;
    if (mh > 900) mh = 900;
    int pb, ph; druck_papier_mass(dd_o.papier, &pb, &ph, 0);
    if (dd_o.quer) { int t = pb; pb = ph; ph = t; }
    int bw = mb, bh = (int)((int64_t)bw * ph / pb);
    if (bh > mh) { bh = mh; bw = (int)((int64_t)bh * pb / ph); }
    if (dd_vor) { kfree(dd_vor); dd_vor = 0; }
    dd_vor_ok = 0; dd_vb = bw; dd_vh = bh;
    dd_vor = (uint32_t*)kmalloc((size_t)bw * (size_t)bh * 4);
    if (!dd_vor) { dd_vb = dd_vh = 0; return; }
    dd_vor_ok = druck_job_vorschau(&dd_job, dd_vseite, &dd_o, dd_vor, bw, bh) == 0;
    if (!dd_vor_ok) for (int i = 0; i < bw * bh; i++) dd_vor[i] = 0x00FFFFFF;
}
/* Meldung in der linken Spalte umbrechen (erst uebersetzen, dann teilen) */
static void dd_text_umbrochen(int x, int y, const char* t, int breite) {
    const char* s = tr(t);
    for (int z = 0; z < 4 && s && *s; z++) {
        char zeile[120]; int n = 0, schnitt = 0;
        while (s[n] && n < (int)sizeof zeile - 1) {
            zeile[n] = s[n]; zeile[n + 1] = 0;
            if ((int)wg_text_breite(zeile) > breite) break;
            if (s[n] == ' ') schnitt = n;
            n++;
        }
        if (s[n] && schnitt) n = schnitt;
        if (n == 0) break;
        zeile[n] = 0;
        wg_text(x, y + z * 16, zeile, 0);
        s += n; while (*s == ' ') s++;
    }
}
static void dd_relayout(void) {
    if (dd_job.relayout) {
        int r = dd_job.relayout(&dd_job, &dd_o);
        if (r != 0) kp(dd_meldung, sizeof dd_meldung, "Das Papierformat ist zu klein.");
    }
    if (dd_vseite >= dd_job.seiten) dd_vseite = dd_job.seiten - 1;
    if (dd_vseite < 0) dd_vseite = 0;
    dd_vorschau_neu();
}
static void dd_schliessen(void) {
    if (dd_win >= 0) { int w = dd_win; dd_win = -1; wm_destroy_window(w); }
    if (dd_vor) { kfree(dd_vor); dd_vor = 0; }
    if (dd_aktiv) { dd_merk = dd_o; dd_merk_da = 1; druck_job_frei(&dd_job); dd_aktiv = 0; }
}
static void dd_paint_i(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    int X = (int)x, Y = (int)y;
    char t[100];
    wg_gruppe(X + 8, Y + 4, 300, 56, "Drucker");
    dd_ziel_name(dd_zpos, t, sizeof t);
    wg_knopf(X + 18, Y + 24, 280, 24, t, 0, dd_nz > 0);
    wg_gruppe(X + 8, Y + 64, 300, 82, "Seitenbereich");
    t[0] = 0; ap(t, sizeof t, "Alle Seiten ("); az(t, sizeof t, dd_job.seiten); ap(t, sizeof t, ")");
    wg_punkt(X + 18, Y + 82, t, dd_bereich == 0, 1);
    wg_punkt(X + 18, Y + 106, "Seiten", dd_bereich == 1, 1);
    wg_textfeld_zeichnen(&dd_von, X + 104, Y + 104, 50);
    wg_text(X + 162, Y + 109, "bis", 0);
    wg_textfeld_zeichnen(&dd_bis, X + 188, Y + 104, 50);
    wg_gruppe(X + 8, Y + 150, 300, 66, "Kopien und Farbe");
    wg_text(X + 18, Y + 172, "Kopien", 0);
    wg_knopf(X + 70, Y + 166, 24, 24, "-", 0, dd_o.kopien > 1);
    t[0] = 0; az(t, sizeof t, dd_o.kopien); wg_text(X + 102, Y + 172, t, 0);
    wg_knopf(X + 128, Y + 166, 24, 24, "+", 0, dd_o.kopien < 99);
    wg_punkt(X + 170, Y + 164, "Farbe", dd_o.farbe, 1);
    wg_punkt(X + 170, Y + 186, "Graustufen", !dd_o.farbe, 1);
    wg_gruppe(X + 8, Y + 220, 300, 112, "Papier");
    t[0] = 0; ap(t, sizeof t, "Format:  "); ap(t, sizeof t, PAPIER_NAME[dd_o.papier & 3]);
    wg_knopf(X + 18, Y + 238, 130, 24, t, 0, 1);
    wg_punkt(X + 164, Y + 232, "Hochformat", !dd_o.quer, 1);
    wg_punkt(X + 164, Y + 252, "Querformat", dd_o.quer, 1);
    t[0] = 0; ap(t, sizeof t, "Beidseitig: "); ap(t, sizeof t, DUPLEX_NAME[dd_o.duplex % 3]);
    wg_knopf(X + 18, Y + 270, 280, 24, t, 0, 1);
    t[0] = 0; ap(t, sizeof t, "Qualitaet: "); ap(t, sizeof t, QUAL_NAME[dd_o.qualitaet == 3 ? 1 : dd_o.qualitaet == 4 ? 2 : dd_o.qualitaet == 5 ? 3 : 0]);
    wg_knopf(X + 18, Y + 300, 280, 24, t, 0, 1);
    /* Vorschau: waechst mit dem Fenster */
    int gw, gh; dd_gruppe((int)w, (int)h, &gw, &gh);
    if (gw != dd_gw || gh != dd_gh) dd_vorschau_neu();     /* Fenstergroesse geaendert (Maximieren) */
    int gx = X + DD_LINKS, ny = Y + 4 + gh - 32;
    wg_gruppe(gx, Y + 4, gw, gh, "Vorschau");
    int px0 = gx + (gw - dd_vb) / 2, py0 = Y + 24 + (gh - 68 - dd_vh) / 2;
    if (dd_vor && dd_vb > 0) {
        fb_fill_rect((uint32_t)(px0 + 3), (uint32_t)(py0 + 3), (uint32_t)dd_vb, (uint32_t)dd_vh, 0x00808080);
        fb_blit_rgb(px0, py0, dd_vor, (uint32_t)dd_vb, (uint32_t)dd_vh);
        fb_draw_rect((uint32_t)px0, (uint32_t)py0, (uint32_t)dd_vb, (uint32_t)dd_vh, 0x00000000);
    }
    if (!dd_vor_ok) wg_text(gx + 16, Y + 4 + gh / 2 - 8, "keine Vorschau", 1);
    wg_knopf(gx + 14, ny, 30, 24, "<", 0, dd_vseite > 0);
    t[0] = 0; ap(t, sizeof t, "Seite "); az(t, sizeof t, dd_vseite + 1); ap(t, sizeof t, " von "); az(t, sizeof t, dd_job.seiten);
    wg_text(gx + 58, ny + 6, t, 0);
    wg_knopf(gx + gw - 42, ny, 30, 24, ">", 0, dd_vseite + 1 < dd_job.seiten);
    if (dd_meldung[0]) dd_text_umbrochen(X + 8, Y + 338, dd_meldung, DD_LINKS - 20);
    wg_knopf(X + 8, (int)y + (int)h - 34, 94, WG_KNOPF_H, "Drucken", 0, dd_nz > 0);
    wg_knopf(X + 108, (int)y + (int)h - 34, 94, WG_KNOPF_H, "Abbrechen", 0, 1);
    wg_knopf(X + 208, (int)y + (int)h - 34, 100, WG_KNOPF_H, "Drucker...", 0, 1);
}
static void dd_bereich_lesen(struct druck_opt* o) {
    o->von = o->bis = 0;
    if (dd_bereich == 1) {
        int v = zl(dd_von.text, 1), b = zl(dd_bis.text, dd_job.seiten);
        if (v < 1) v = 1;
        if (b > dd_job.seiten) b = dd_job.seiten;
        if (b < v) b = v;
        o->von = v; o->bis = b;
    }
}
static void dd_drucken(void) {
    struct druck_opt o = dd_o; dd_bereich_lesen(&o);
    if (dd_nz == 0) { kp(dd_meldung, sizeof dd_meldung, "Es ist kein Drucker eingerichtet."); return; }
    static char m[160]; m[0] = 0;
    druck_job_senden(&dd_job, &o, dd_ziele[dd_zpos], m, sizeof m);
    kp(dd_hinweis, sizeof dd_hinweis, m);
    dd_schliessen();
    programm_hinweis_open("Drucken", dd_hinweis, 0, 0);
}
static void dd_event(int id, int type, int p1, int p2) {
    if (!dd_waehlen(id)) return;
    if (type == WM_EVENT_CLOSE) { dd_schliessen(); return; }
    if (type == WM_EVENT_KEY) {
        struct wg_textfeld* f = dd_fokus == 1 ? &dd_von : dd_fokus == 2 ? &dd_bis : 0;
        if (!f) { if (p1 == 27) dd_schliessen(); return; }
        char c = (char)p1;
        if (c >= 32 && c < 127 && (c < '0' || c > '9')) return;
        if (c >= '0' && c <= '9' && f->laenge >= 4) return;
        wg_textfeld_taste(f, c);
        dd_bereich = 1; wm_mark_dirty();
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    dd_meldung[0] = 0; dd_fokus = 0; dd_von.aktiv = dd_bis.aktiv = 0;
    int by = (int)ch - 34;
    if (kn(8, by, 94, WG_KNOPF_H, rx, ry) && dd_nz > 0) { dd_drucken(); return; }
    if (kn(108, by, 94, WG_KNOPF_H, rx, ry)) { dd_schliessen(); return; }
    if (kn(208, by, 100, WG_KNOPF_H, rx, ry)) { programm_drucker_open(); wm_mark_dirty(); return; }
    if (kn(18, 24, 280, 24, rx, ry) && dd_nz > 0) { dd_zpos = (dd_zpos + 1) % dd_nz; wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(18, 82, "Alle Seiten", rx, ry)) { dd_bereich = 0; wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(18, 106, "Seiten", rx, ry)) { dd_bereich = 1; dd_fokus = 1; dd_von.aktiv = 1; wm_mark_dirty(); return; }
    if (wg_textfeld_getroffen(104, 104, 50, rx, ry)) { dd_bereich = 1; dd_fokus = 1; dd_von.aktiv = 1; wm_mark_dirty(); return; }
    if (wg_textfeld_getroffen(188, 104, 50, rx, ry)) { dd_bereich = 1; dd_fokus = 2; dd_bis.aktiv = 1; wm_mark_dirty(); return; }
    if (kn(70, 166, 24, 24, rx, ry)) { if (dd_o.kopien > 1) dd_o.kopien--; wm_mark_dirty(); return; }
    if (kn(128, 166, 24, 24, rx, ry)) { if (dd_o.kopien < 99) dd_o.kopien++; wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(170, 164, "Farbe", rx, ry)) { dd_o.farbe = 1; dd_vorschau_neu(); wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(170, 186, "Graustufen", rx, ry)) { dd_o.farbe = 0; dd_vorschau_neu(); wm_mark_dirty(); return; }
    if (kn(18, 238, 130, 24, rx, ry)) { dd_o.papier = (dd_o.papier + 1) & 3; dd_relayout(); wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(164, 232, "Hochformat", rx, ry)) { if (dd_o.quer) { dd_o.quer = 0; dd_relayout(); } wm_mark_dirty(); return; }
    if (wg_punkt_getroffen(164, 252, "Querformat", rx, ry)) { if (!dd_o.quer) { dd_o.quer = 1; dd_relayout(); } wm_mark_dirty(); return; }
    if (kn(18, 270, 280, 24, rx, ry)) { dd_o.duplex = (dd_o.duplex + 1) % 3; wm_mark_dirty(); return; }
    if (kn(18, 300, 280, 24, rx, ry)) {
        int q = dd_o.qualitaet == 3 ? 1 : dd_o.qualitaet == 4 ? 2 : dd_o.qualitaet == 5 ? 3 : 0;
        q = (q + 1) & 3; dd_o.qualitaet = q == 0 ? 0 : q + 2; wm_mark_dirty(); return;
    }
    int ny = 4 + dd_gh - 32;
    if (kn(DD_LINKS + 14, ny, 30, 24, rx, ry) && dd_vseite > 0) { dd_vseite--; dd_vorschau_neu(); wm_mark_dirty(); return; }
    if (kn(DD_LINKS + dd_gw - 42, ny, 30, 24, rx, ry) && dd_vseite + 1 < dd_job.seiten) { dd_vseite++; dd_vorschau_neu(); wm_mark_dirty(); return; }
}
void druckdialog_oeffnen(const struct druck_job* job) {
    dv_laden();
    struct ddi* frei = 0;
    for (int i = 0; i < DD_MAX; i++) {
        if (dds[i].aktiv && dds[i].win < 0) { dd = &dds[i]; druck_job_frei(&dd_job); dd_aktiv = 0; }   /* Fenster wurde vom System geschlossen */
        if (!dds[i].aktiv && !frei) frei = &dds[i];
    }
    if (!frei) { if (job->frei) job->frei(job->ctx); programm_hinweis_open("Drucken", "Es sind schon vier Druckdialoge offen.", 0, 0); return; }
    dd = frei;
    dd_job = *job; dd_aktiv = 1;
    if (dd_merk_da) dd_o = dd_merk; else druck_opt_vorgabe(&dd_o);
    dd_o.kopien = 1; dd_o.von = dd_o.bis = 0;
    dd_o.quer = job->auto_quer ? 1 : 0;
    dd_bereich = 0; dd_vseite = 0; dd_meldung[0] = 0; dd_fokus = 0;
    wg_textfeld_init(&dd_von, "1"); wg_textfeld_init(&dd_bis, "");
    { char t[8]; t[0] = 0; az(t, sizeof t, dd_job.seiten); wg_textfeld_init(&dd_bis, t); }
    dd_ziele_bauen();
    dd_zpos = 0;
    for (int i = 0; i < dd_nz; i++) if (dd_ziele[i] == dv_standard()) dd_zpos = i;
    if (dv_standard() < 0) for (int i = 0; i < dd_nz; i++) if (dd_ziele[i] == DV_ZIEL_USB) dd_zpos = i;
    char titel[80]; titel[0] = 0; ap(titel, sizeof titel, "Drucken"); if (dd_job.titel[0]) { ap(titel, sizeof titel, " - "); ap(titel, sizeof titel, dd_job.titel); }
    int sb = (int)fb_get_width(), sh = (int)fb_get_height();
    int fw = sb - 40; if (fw > DD_W_MAX) fw = DD_W_MAX; if (fw < DD_W_MIN) fw = DD_W_MIN;
    int fh = sh - 60; if (fh > DD_H_MAX) fh = DD_H_MAX; if (fh < DD_H_MIN) fh = DD_H_MIN;
    int fx = (sb - fw) / 2 + 24 * (int)(dd - dds), fy = (sh - 40 - fh) / 2 + 12 * (int)(dd - dds);
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    dd_gw = dd_gh = 0;
    dd_win = wm_create_window(titel, fx, fy, fw, fh, 0);
    if (dd_win < 0) { druck_job_frei(&dd_job); dd_aktiv = 0; return; }
    wm_set_paint_callback(dd_win, dd_paint);
    wm_set_event_callback(dd_win, dd_event);
    dd_relayout();
    if (dd_nz == 0) kp(dd_meldung, sizeof dd_meldung, "Es ist kein Drucker eingerichtet. Mit \"Drucker...\" einen suchen oder hinzufuegen.");
}
void druckdialog_text_fmt(const char* titel, const char* text, int len, const uint8_t* attrib, const uint8_t* groesse, const uint8_t* ausricht, int nabs) {
    struct druck_job j;
    if (druck_job_text_fmt(&j, titel, text, len, attrib, groesse, ausricht, nabs, 1) != 0) { programm_hinweis_open("Drucken", "Zu wenig Arbeitsspeicher fuer den Druckauftrag.", 0, 0); return; }
    druckdialog_oeffnen(&j);
}
void druckdialog_text(const char* titel, const char* text, int len, int proportional) {
    struct druck_job j;
    if (druck_job_text(&j, titel, text, len, proportional) != 0) { programm_hinweis_open("Drucken", "Zu wenig Arbeitsspeicher fuer den Druckauftrag.", 0, 0); return; }
    druckdialog_oeffnen(&j);
}

/* ═══════════════════════════════════════════
 * Druckereigenschaften (Hinzufuegen und Bearbeiten)
 * ═══════════════════════════════════════════ */
#define ED_W 430
#define ED_H 380
static int ed_win = -1;
WM_ID_REG(ed_win)
static int ed_idx = -1;
static struct dv_drucker ed_d;
static struct wg_textfeld ed_name, ed_ip, ed_port, ed_pfad;
static char ed_meldung[120];
static uint8_t ed_fp[32]; static int ed_fp_da;
static char ed_fp_hex[65];
static int ap_listen_neu_flag;
static void ap_listen_neu(void);

static void ed_paint_i(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w;
    int X = (int)x, Y = (int)y;
    wg_text(X + 10, Y + 12, "Name", 0);            wg_textfeld_zeichnen(&ed_name, X + 100, Y + 8, 316);
    wg_text(X + 10, Y + 40, "Adresse (IP)", 0);    wg_textfeld_zeichnen(&ed_ip, X + 100, Y + 36, 316);
    wg_text(X + 10, Y + 68, "Port", 0);            wg_textfeld_zeichnen(&ed_port, X + 100, Y + 64, 80);
    wg_text(X + 10, Y + 96, "Pfad", 0);            wg_textfeld_zeichnen(&ed_pfad, X + 100, Y + 92, 316);
    wg_haekchen(X + 100, Y + 124, "Verschluesselt (IPPS)", ed_d.tls, 1);
    char t[80]; t[0] = 0; ap(t, sizeof t, "Format:  "); ap(t, sizeof t, FORMAT_NAME[ed_d.format % 6]);
    wg_knopf(X + 100, Y + 148, 250, 24, t, 0, 1);
    wg_text(X + 10, Y + 154, "Senden als", 0);
    if (ed_d.tls) {
        wg_gruppe(X + 8, Y + 182, ED_W - 24, 100, "Zertifikat des Druckers");
        if (ed_fp_da) {
            wg_text(X + 18, Y + 202, "SHA-256-Fingerabdruck:", 0);
            char l1[70], l2[70]; l1[0] = l2[0] = 0;
            for (int i = 0; i < 16; i++) { char z[4] = { ed_fp_hex[2 * i], ed_fp_hex[2 * i + 1], i == 15 ? 0 : ':', 0 }; ap(l1, sizeof l1, z); }
            for (int i = 16; i < 32; i++) { char z[4] = { ed_fp_hex[2 * i], ed_fp_hex[2 * i + 1], i == 31 ? 0 : ':', 0 }; ap(l2, sizeof l2, z); }
            wg_text(X + 18, Y + 220, l1, 0); wg_text(X + 18, Y + 236, l2, 0);
            int gleich = ed_d.pin[0] && strcmp(ed_d.pin, ed_fp_hex) == 0;
            wg_text(X + 18, Y + 254, gleich ? "Stimmt mit dem bestaetigten Zertifikat ueberein." : (ed_d.pin[0] ? "Anders als das bestaetigte Zertifikat." : "Noch nicht bestaetigt."), 0);
        } else wg_text(X + 18, Y + 202, ed_d.pin[0] ? "Ein Zertifikat ist bestaetigt." : "Noch kein Zertifikat bestaetigt.", 0);
    }
    if (ed_meldung[0]) wg_text(X + 10, Y + 290, ed_meldung, 0);
    int by = (int)y + (int)h - 34;
    wg_knopf(X + 10, by, 90, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(X + 108, by, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
    if (ed_d.tls) { wg_knopf(X + 216, by, 100, WG_KNOPF_H, "Pruefen", 0, 1); wg_knopf(X + 324, by, 90, WG_KNOPF_H, "Vertrauen", 0, ed_fp_da); }
}
static void ed_schliessen(void) { if (ed_win >= 0) { int w = ed_win; ed_win = -1; wm_destroy_window(w); } }
static void ed_felder_lesen(void) {
    kp(ed_d.name, sizeof ed_d.name, ed_name.text); kp(ed_d.ip, sizeof ed_d.ip, ed_ip.text);
    ed_d.port = (uint16_t)zl(ed_port.text, ed_d.tls ? 443 : 631); if (ed_d.port == 0) ed_d.port = 631;
    kp(ed_d.pfad, sizeof ed_d.pfad, ed_pfad.text);
    if (ed_d.pfad[0] != '/') { char t[56]; t[0] = '/'; t[1] = 0; ap(t, sizeof t, ed_d.pfad); kp(ed_d.pfad, sizeof ed_d.pfad, ed_d.pfad[0] ? t : "/ipp/print"); }
}
static void ed_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { ed_schliessen(); return; }
    struct wg_textfeld* f[4] = { &ed_name, &ed_ip, &ed_port, &ed_pfad };
    if (type == WM_EVENT_KEY) {
        for (int i = 0; i < 4; i++) if (f[i]->aktiv) {
            char c = (char)p1;
            if (i == 2 && c >= 32 && c < 127 && (c < '0' || c > '9')) return;
            wg_textfeld_taste(f[i], c); wm_mark_dirty(); return;
        }
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    ed_meldung[0] = 0;
    for (int i = 0; i < 4; i++) f[i]->aktiv = 0;
    if (wg_textfeld_getroffen(100, 8, 316, rx, ry)) { ed_name.aktiv = 1; wm_mark_dirty(); return; }
    if (wg_textfeld_getroffen(100, 36, 316, rx, ry)) { ed_ip.aktiv = 1; wm_mark_dirty(); return; }
    if (wg_textfeld_getroffen(100, 64, 80, rx, ry)) { ed_port.aktiv = 1; wm_mark_dirty(); return; }
    if (wg_textfeld_getroffen(100, 92, 316, rx, ry)) { ed_pfad.aktiv = 1; wm_mark_dirty(); return; }
    if (wg_haekchen_getroffen(100, 124, "Verschluesselt (IPPS)", rx, ry)) {
        ed_d.tls = !ed_d.tls;
        if (ed_d.tls && zl(ed_port.text, 0) == 631) wg_textfeld_init(&ed_port, "443");
        if (!ed_d.tls && zl(ed_port.text, 0) == 443) wg_textfeld_init(&ed_port, "631");
        wm_mark_dirty(); return;
    }
    if (kn(100, 148, 250, 24, rx, ry)) { ed_d.format = (ed_d.format + 1) % 6; wm_mark_dirty(); return; }
    int by = (int)ch - 34;
    if (kn(10, by, 90, WG_KNOPF_H, rx, ry)) {
        ed_felder_lesen();
        if (!ed_d.ip[0]) { kp(ed_meldung, sizeof ed_meldung, "Bitte die Adresse des Druckers eintragen."); wm_mark_dirty(); return; }
        if (ed_d.format == DV_FORMAT_PCL9100) { uint8_t a[4]; if (!ip_aus_string(ed_d.ip, a)) { kp(ed_meldung, sizeof ed_meldung, "Fuer Port 9100 wird eine IP-Adresse gebraucht."); wm_mark_dirty(); return; } }
        if (!ed_d.name[0]) kp(ed_d.name, sizeof ed_d.name, ed_d.ip);
        if (ed_idx >= 0 && dv_get(ed_idx)) *dv_get(ed_idx) = ed_d; else dv_hinzufuegen(&ed_d);
        dv_speichern();
        ap_listen_neu(); ed_schliessen(); return;
    }
    if (kn(108, by, 100, WG_KNOPF_H, rx, ry)) { ed_schliessen(); return; }
    if (ed_d.tls && kn(216, by, 100, WG_KNOPF_H, rx, ry)) {
        ed_felder_lesen();
        char fe[100];
        if (dv_pin_holen(ed_d.ip, ed_d.port, ed_fp, fe, sizeof fe) == 0) { dv_pin_hex(ed_fp, ed_fp_hex); ed_fp_da = 1; }
        else { ed_fp_da = 0; kp(ed_meldung, sizeof ed_meldung, fe); }
        wm_mark_dirty(); return;
    }
    if (ed_d.tls && ed_fp_da && kn(324, by, 90, WG_KNOPF_H, rx, ry)) { kp(ed_d.pin, sizeof ed_d.pin, ed_fp_hex); kp(ed_meldung, sizeof ed_meldung, "Zertifikat bestaetigt (gilt nach OK)."); wm_mark_dirty(); return; }
}
static void ed_oeffnen(int idx) {
    if (ed_win >= 0) { wm_focus_window(ed_win); return; }
    ed_idx = idx;
    memset(&ed_d, 0, sizeof ed_d);
    if (idx >= 0 && dv_get(idx)) ed_d = *dv_get(idx); else { ed_d.port = 631; kp(ed_d.pfad, sizeof ed_d.pfad, "/ipp/print"); }
    wg_textfeld_init(&ed_name, ed_d.name); wg_textfeld_init(&ed_ip, ed_d.ip);
    { char t[8]; t[0] = 0; az(t, sizeof t, ed_d.port); wg_textfeld_init(&ed_port, t); }
    wg_textfeld_init(&ed_pfad, ed_d.pfad);
    ed_name.aktiv = idx < 0; ed_ip.aktiv = 0; ed_port.aktiv = ed_pfad.aktiv = 0;
    ed_meldung[0] = 0; ed_fp_da = 0;
    ed_win = wm_create_window(idx >= 0 ? "Druckereigenschaften" : "Drucker hinzufuegen", 200, 90, ED_W, ED_H, 0);
    if (ed_win >= 0) { wm_set_paint_callback(ed_win, ed_paint); wm_set_event_callback(ed_win, ed_event); }
}

/* ═══════════════════════════════════════════
 * Suche im Netzwerk
 * ═══════════════════════════════════════════ */
#define SU_W 460
#define SU_H 330
static int su_win = -1;
WM_ID_REG(su_win)
static struct wg_liste su_liste;
static const char* su_eint[16];
static char su_txt[16][110];
static char su_meldung[100];

static void su_listen_neu(void) {
    int n = dv_fund_anzahl(); if (n > 16) n = 16;
    for (int i = 0; i < n; i++) {
        const struct dv_fund* f = dv_fund(i);
        su_txt[i][0] = 0; ap(su_txt[i], sizeof su_txt[i], f->name); ap(su_txt[i], sizeof su_txt[i], "  -  "); ap(su_txt[i], sizeof su_txt[i], f->ip);
        if (f->tls) ap(su_txt[i], sizeof su_txt[i], "  (verschluesselt)");
        if (f->in_liste) ap(su_txt[i], sizeof su_txt[i], "  [eingerichtet]");
        su_eint[i] = su_txt[i];
    }
    int sel = su_liste.ausgewaehlt;
    wg_liste_init(&su_liste, su_eint, n);
    su_liste.ausgewaehlt = sel < n ? sel : -1;
}
static void su_paint_i(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    int X = (int)x, Y = (int)y;
    su_listen_neu();
    wg_text(X + 10, Y + 8, "Gefundene Netzwerkdrucker (Bonjour):", 0);
    wg_liste_zeichnen(&su_liste, X + 10, Y + 28, w - 20, 170);
    char t[100]; t[0] = 0;
    if (dv_suche_laeuft()) kp(t, sizeof t, "Suche laeuft...");
    else if (dv_fund_anzahl() == 0) kp(t, sizeof t, "Kein Drucker gefunden. Von Hand: Hinzufuegen.");
    else { az(t, sizeof t, dv_fund_anzahl()); ap(t, sizeof t, dv_fund_anzahl() == 1 ? " Drucker gefunden." : " Drucker gefunden."); }
    wg_text(X + 10, Y + 206, t, 0);
    if (su_meldung[0]) wg_text(X + 10, Y + 226, su_meldung, 0);
    int by = (int)y + (int)h - 34;
    wg_knopf(X + 10, by, 130, WG_KNOPF_H, "Hinzufuegen", 0, su_liste.ausgewaehlt >= 0);
    wg_knopf(X + 148, by, 130, WG_KNOPF_H, "Erneut suchen", 0, !dv_suche_laeuft());
    wg_knopf(X + 286, by, 100, WG_KNOPF_H, "Schliessen", 0, 1);
}
static void su_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { int w = su_win; su_win = -1; wm_destroy_window(w); return; }
    if (type == WM_EVENT_SCROLL) { wg_liste_rollen(&su_liste, p1); wm_mark_dirty(); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    su_meldung[0] = 0;
    int k = wg_liste_klick(&su_liste, 10, 28, cw - 20, 170, rx, ry);
    if (k >= 0) { su_liste.ausgewaehlt = k; wm_mark_dirty(); return; }
    int by = (int)ch - 34;
    if (kn(10, by, 130, WG_KNOPF_H, rx, ry) && su_liste.ausgewaehlt >= 0) {
        int r = dv_fund_uebernehmen(su_liste.ausgewaehlt);
        if (r < 0) kp(su_meldung, sizeof su_meldung, "Die Liste ist voll (hoechstens 8 Drucker).");
        else { dv_speichern(); kp(su_meldung, sizeof su_meldung, "Drucker eingerichtet."); ap_listen_neu(); }
        wm_mark_dirty(); return;
    }
    if (kn(148, by, 130, WG_KNOPF_H, rx, ry) && !dv_suche_laeuft()) { dv_suche_starten(); wm_mark_dirty(); return; }
    if (kn(286, by, 100, WG_KNOPF_H, rx, ry)) { int w = su_win; su_win = -1; wm_destroy_window(w); return; }
}
static void su_oeffnen(void) {
    if (su_win >= 0) { wm_focus_window(su_win); return; }
    su_meldung[0] = 0; su_liste.ausgewaehlt = -1;
    dv_suche_starten();
    su_win = wm_create_window("Drucker suchen", 180, 80, SU_W, SU_H, 0);
    if (su_win >= 0) { wm_set_paint_callback(su_win, su_paint); wm_set_event_callback(su_win, su_event); }
}

/* ═══════════════════════════════════════════
 * Warteschlange
 * ═══════════════════════════════════════════ */
#define WS_W 460
#define WS_H 320
static int ws_win = -1;
WM_ID_REG(ws_win)
static int ws_idx = -1;
static struct wg_liste ws_liste;
static const char* ws_eint[16];
static char ws_txt[16][100];
static int ws_ids[16];
static char ws_meldung[100];

static const char* job_zustand(int z) { return z == 3 ? "wartet" : z == 4 ? "angehalten" : z == 5 ? "wird gedruckt" : z == 6 ? "gestoppt" : z == 7 || z == 8 ? "abgebrochen" : z == 9 ? "fertig" : "?"; }
static void ws_neu(void) {
    int n, idx; const struct ipp_job* j = dv_jobs(&n, &idx);
    if (idx != ws_idx || n < 0) n = 0;
    if (n > 16) n = 16;
    for (int i = 0; i < n; i++) {
        ws_txt[i][0] = 0; az(ws_txt[i], sizeof ws_txt[i], j[i].id); ap(ws_txt[i], sizeof ws_txt[i], "   ");
        ap(ws_txt[i], sizeof ws_txt[i], j[i].name[0] ? j[i].name : "(ohne Namen)"); ap(ws_txt[i], sizeof ws_txt[i], "   -   "); ap(ws_txt[i], sizeof ws_txt[i], job_zustand(j[i].zustand));
        ws_eint[i] = ws_txt[i]; ws_ids[i] = j[i].id;
    }
    int sel = ws_liste.ausgewaehlt;
    wg_liste_init(&ws_liste, ws_eint, n);
    ws_liste.ausgewaehlt = sel < n ? sel : -1;
}
static void ws_paint_i(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    int X = (int)x, Y = (int)y;
    struct dv_drucker* d = dv_get(ws_idx);
    char t[120]; t[0] = 0; ap(t, sizeof t, "Auftraege auf: "); ap(t, sizeof t, d ? d->name : "-");
    wg_text(X + 10, Y + 8, t, 0);
    ws_neu();
    wg_liste_zeichnen(&ws_liste, X + 10, Y + 28, w - 20, 170);
    int n, idx; dv_jobs(&n, &idx);
    t[0] = 0;
    if (dv_aufgabe_laeuft()) kp(t, sizeof t, "Abfrage laeuft...");
    else if (idx == ws_idx && n < 0) kp(t, sizeof t, "Der Drucker hat keine Auftragsliste geliefert.");
    else if (ws_liste.anzahl == 0) kp(t, sizeof t, "Keine Auftraege in der Warteschlange.");
    wg_text(X + 10, Y + 206, t, 0);
    if (ws_meldung[0]) wg_text(X + 10, Y + 226, ws_meldung, 0);
    int by = (int)y + (int)h - 34;
    wg_knopf(X + 10, by, 120, WG_KNOPF_H, "Aktualisieren", 0, !dv_aufgabe_laeuft());
    wg_knopf(X + 138, by, 150, WG_KNOPF_H, "Auftrag abbrechen", 0, ws_liste.ausgewaehlt >= 0 && !dv_aufgabe_laeuft());
    wg_knopf(X + 296, by, 100, WG_KNOPF_H, "Schliessen", 0, 1);
}
static void ws_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { int w = ws_win; ws_win = -1; wm_destroy_window(w); return; }
    if (type == WM_EVENT_SCROLL) { wg_liste_rollen(&ws_liste, p1); wm_mark_dirty(); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    ws_meldung[0] = 0;
    int k = wg_liste_klick(&ws_liste, 10, 28, cw - 20, 170, rx, ry);
    if (k >= 0) { ws_liste.ausgewaehlt = k; wm_mark_dirty(); return; }
    int by = (int)ch - 34;
    if (kn(10, by, 120, WG_KNOPF_H, rx, ry)) { dv_aufgabe(DV_AUFG_JOBS, ws_idx, 0); wm_mark_dirty(); return; }
    if (kn(138, by, 150, WG_KNOPF_H, rx, ry) && ws_liste.ausgewaehlt >= 0) { dv_aufgabe(DV_AUFG_ABBRECHEN, ws_idx, ws_ids[ws_liste.ausgewaehlt]); wm_mark_dirty(); return; }
    if (kn(296, by, 100, WG_KNOPF_H, rx, ry)) { int w = ws_win; ws_win = -1; wm_destroy_window(w); return; }
}
static void ws_oeffnen(int idx) {
    if (idx < 0 || !dv_get(idx)) { programm_hinweis_open("Warteschlange", "Es ist kein Netzwerkdrucker eingerichtet.", 0, 0); return; }
    if (ws_win >= 0) { ws_idx = idx; dv_aufgabe(DV_AUFG_JOBS, idx, 0); wm_focus_window(ws_win); return; }
    ws_idx = idx; ws_meldung[0] = 0; ws_liste.ausgewaehlt = -1;
    dv_aufgabe(DV_AUFG_JOBS, idx, 0);
    ws_win = wm_create_window("Warteschlange", 190, 90, WS_W, WS_H, 0);
    if (ws_win >= 0) { wm_set_paint_callback(ws_win, ws_paint); wm_set_event_callback(ws_win, ws_event); }
}
void drucker_warteschlange_open(void) { dv_laden(); ws_oeffnen(dv_standard()); }

/* ═══════════════════════════════════════════
 * Drucker (Systemsteuerung)
 * ═══════════════════════════════════════════ */
#define AP_W 480
#define AP_H 420
static int ap_win = -1;
WM_ID_REG(ap_win)
static struct wg_liste ap_liste;
static const char* ap_eint[DV_MAX];
static char ap_txt[DV_MAX][90];
static char ap_meldung[130];
static char ap_hinweis[160];

static void ap_listen_neu(void) {
    int n = dv_anzahl();
    for (int i = 0; i < n; i++) {
        struct dv_drucker* d = dv_get(i);
        ap_txt[i][0] = 0;
        ap(ap_txt[i], sizeof ap_txt[i], d->name); ap(ap_txt[i], sizeof ap_txt[i], "   (");
        ap(ap_txt[i], sizeof ap_txt[i], d->ip); ap(ap_txt[i], sizeof ap_txt[i], d->tls ? ", IPPS)" : ")");
        if (i == dv_standard()) ap(ap_txt[i], sizeof ap_txt[i], "   [Standard]");
        ap_eint[i] = ap_txt[i];
    }
    int sel = ap_liste.ausgewaehlt;
    wg_liste_init(&ap_liste, ap_eint, n);
    ap_liste.ausgewaehlt = sel < n ? sel : (n > 0 ? 0 : -1);
    ap_listen_neu_flag = 1;
}
static const char* grund_text(const char* g, char* o, int m) {
    static const struct { const char* k; const char* t; } T[] = {
        { "media-empty", "Papier leer" }, { "media-needed", "Papier nachlegen" }, { "media-jam", "Papierstau" }, { "toner-low", "Toner fast leer" },
        { "toner-empty", "Toner leer" }, { "marker-supply-low", "Tinte oder Toner fast leer" }, { "marker-supply-empty", "Tinte oder Toner leer" },
        { "cover-open", "Abdeckung offen" }, { "door-open", "Klappe offen" }, { "offline", "Offline" }, { "paused", "Pausiert" }, { "shutdown", "Wird ausgeschaltet" },
        { "connecting-to-device", "Verbindet" }, { "input-tray-missing", "Papierfach fehlt" }, { "output-area-full", "Ausgabefach voll" }, { "other", "" }, { 0, 0 } };
    o[0] = 0;
    const char* p = g;
    while (*p) {
        char w[40]; int k = 0;
        while (*p && *p != ',' && k < 39) w[k++] = *p++;
        w[k] = 0; while (*p == ',' || *p == ' ') p++;
        int ok = 0;
        for (int i = 0; T[i].k; i++) {
            int l = (int)strlen(T[i].k);
            if ((int)strlen(w) >= l && memcmp(w, T[i].k, (size_t)l) == 0) { if (T[i].t[0]) { if (o[0]) ap(o, m, ", "); ap(o, m, T[i].t); } ok = 1; break; }
        }
        if (!ok) { if (o[0]) ap(o, m, ", "); ap(o, m, w); }
    }
    return o;
}
static void ap_paint_i(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    int X = (int)x, Y = (int)y;
    if (!ap_listen_neu_flag) ap_listen_neu();
    wg_text(X + 10, Y + 8, "Eingerichtete Drucker", 0);
    wg_liste_zeichnen(&ap_liste, X + 10, Y + 26, w - 142, 140);
    int bx = X + (int)w - 124;
    int sel = ap_liste.ausgewaehlt;
    wg_knopf(bx, Y + 26, 114, 24, "Suchen...", 0, !dv_suche_laeuft() || 1);
    wg_knopf(bx, Y + 54, 114, 24, "Hinzufuegen...", 0, dv_anzahl() < DV_MAX);
    wg_knopf(bx, Y + 82, 114, 24, "Eigenschaften", 0, sel >= 0);
    wg_knopf(bx, Y + 110, 114, 24, "Entfernen", 0, sel >= 0);
    wg_knopf(bx, Y + 138, 114, 24, "Als Standard", 0, sel >= 0 && sel != dv_standard());
    /* Status */
    wg_gruppe(X + 10, Y + 176, (uint32_t)w - 20, 150, "Status");
    char t[160]; t[0] = 0;
    int ii; const struct ipp_info* in = dv_info(&ii);
    int zeile = Y + 196;
    if (sel < 0) wg_text(X + 22, zeile, "Kein Drucker ausgewaehlt.", 1);
    else if (ii == sel && in->ok) {
        t[0] = 0; ap(t, sizeof t, "Modell:  "); ap(t, sizeof t, in->modell[0] ? in->modell : (in->name[0] ? in->name : "-")); wg_text(X + 22, zeile, t, 0); zeile += 18;
        t[0] = 0; ap(t, sizeof t, "Zustand:  "); ap(t, sizeof t, in->zustand == 3 ? "Bereit" : in->zustand == 4 ? "Druckt" : in->zustand == 5 ? "Angehalten" : "unbekannt");
        if (!in->nimmt_auf) ap(t, sizeof t, " (nimmt keine Auftraege an)");
        wg_text(X + 22, zeile, t, 0); zeile += 18;
        if (in->gruende[0]) { char g[100]; t[0] = 0; ap(t, sizeof t, "Meldung:  "); ap(t, sizeof t, grund_text(in->gruende, g, sizeof g)); wg_text(X + 22, zeile, t, 0); zeile += 18; }
        if (in->marker_n > 0) {
            t[0] = 0; ap(t, sizeof t, "Fuellstand:  ");
            for (int i = 0; i < in->marker_n && i < 4; i++) { if (i) ap(t, sizeof t, ", "); ap(t, sizeof t, in->marker_name[i]); ap(t, sizeof t, " "); if (in->marker_pct[i] >= 0) { az(t, sizeof t, in->marker_pct[i]); ap(t, sizeof t, "%"); } else ap(t, sizeof t, "?"); }
            if (strlen(t) > 52) { t[50] = '.'; t[51] = '.'; t[52] = 0; }
            wg_text(X + 22, zeile, t, 0); zeile += 18;
        }
        t[0] = 0; ap(t, sizeof t, "Formate:  ");
        { const char* l = in->f.liste[0] ? in->f.liste : "-"; char k[160]; int ki = 0;
          for (const char* q = l; *q && ki < 158; ) {
              if (!memcmp(q, "application/", 12)) { q += 12; continue; }
              if (!memcmp(q, "image/", 6)) { q += 6; continue; }
              k[ki++] = *q++; }
          k[ki] = 0; ap(t, sizeof t, k); }
        if (strlen(t) > 52) { t[50] = '.'; t[51] = '.'; t[52] = 0; } wg_text(X + 22, zeile, t, 0); zeile += 18;
        t[0] = 0; ap(t, sizeof t, in->duplex_ok ? "Beidseitig: ja" : "Beidseitig: nein"); ap(t, sizeof t, in->farbe_ok ? "   Farbe: ja" : (in->mono_ok ? "   Farbe: nein" : "")); wg_text(X + 22, zeile, t, 0);
    } else if (dv_aufgabe_laeuft()) wg_text(X + 22, zeile, "Abfrage laeuft...", 1);
    else if (ii == sel) wg_text(X + 22, zeile, "Keine Antwort vom Drucker (Adresse, Netzwerk, Drucker eingeschaltet?).", 1);
    else wg_text(X + 22, zeile, "Noch nicht abgefragt.", 1);
    wg_knopf(X + (int)w - 134, Y + 292, 114, 24, "Aktualisieren", 0, sel >= 0 && !dv_aufgabe_laeuft());
    t[0] = 0; ap(t, sizeof t, usb_drucker_verfuegbar() ? "USB-Drucker: angeschlossen" : "USB-Drucker: keiner angeschlossen");
    wg_text(X + 12, Y + 334, t, 0);
    if (ap_meldung[0]) wg_text(X + 12, Y + 352, ap_meldung, 0);
    int by = (int)y + (int)h - 34;
    wg_knopf(X + 10, by, 120, WG_KNOPF_H, "Warteschlange", 0, sel >= 0);
    wg_knopf(X + 138, by, 120, WG_KNOPF_H, "Testseite", 0, sel >= 0 || usb_drucker_verfuegbar());
    wg_knopf(X + (int)w - 110, by, 100, WG_KNOPF_H, "Schliessen", 0, 1);
}
static void ap_testseite(void) {
    int sel = ap_liste.ausgewaehlt;
    static const char tt[] =
        "Win95OS - Testseite\n\n"
        "Wenn Sie diese Seite lesen koennen, arbeitet die Druckeranbindung.\n\n"
        "Umlaute und Sonderzeichen: \xC3\x84\xC3\x96\xC3\x9C \xC3\xA4\xC3\xB6\xC3\xBC \xC3\x9F  \xE2\x82\xAC  \xC2\xA7  \xC2\xA9\n"
        "Zahlen: 0123456789\n\n"
        "The quick brown fox jumps over the lazy dog.\n"
        "Zwoelf Boxkaempfer jagen Viktor quer ueber den grossen Sylter Deich.\n";
    static char m[160]; m[0] = 0;
    druck_ziel_waehlen(sel >= 0 ? sel : DV_ZIEL_USB);
    druck_optionen_setzen(0);
    druck_text(tt, (int)sizeof tt - 1, 1, m, sizeof m);
    druck_ziel_waehlen(DV_ZIEL_STANDARD);
    kp(ap_hinweis, sizeof ap_hinweis, m);
    programm_hinweis_open("Testseite", ap_hinweis, 0, 0);
}
static void ap_status_anfordern(void) { int s = ap_liste.ausgewaehlt; if (s >= 0) dv_aufgabe(DV_AUFG_STATUS, s, 0); }
static void ap_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { int w = ap_win; ap_win = -1; wm_destroy_window(w); return; }
    if (type == WM_EVENT_SCROLL) { wg_liste_rollen(&ap_liste, p1); wm_mark_dirty(); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    ap_meldung[0] = 0;
    int k = wg_liste_klick(&ap_liste, 10, 26, cw - 142, 140, rx, ry);
    if (k >= 0) { int alt = ap_liste.ausgewaehlt; ap_liste.ausgewaehlt = k; if (k != alt) ap_status_anfordern(); wm_mark_dirty(); return; }
    int bx = (int)cw - 124; int sel = ap_liste.ausgewaehlt;
    if (kn(bx, 26, 114, 24, rx, ry)) { su_oeffnen(); return; }
    if (kn(bx, 54, 114, 24, rx, ry) && dv_anzahl() < DV_MAX) { ed_oeffnen(-1); return; }
    if (kn(bx, 82, 114, 24, rx, ry) && sel >= 0) { ed_oeffnen(sel); return; }
    if (kn(bx, 110, 114, 24, rx, ry) && sel >= 0) { dv_entfernen(sel); dv_speichern(); ap_listen_neu(); kp(ap_meldung, sizeof ap_meldung, "Drucker entfernt."); wm_mark_dirty(); return; }
    if (kn(bx, 138, 114, 24, rx, ry) && sel >= 0) { dv_standard_setzen(sel); dv_speichern(); ap_listen_neu(); kp(ap_meldung, sizeof ap_meldung, "Standarddrucker geaendert."); wm_mark_dirty(); return; }
    if (kn((int)cw - 134, 292, 114, 24, rx, ry)) { ap_status_anfordern(); wm_mark_dirty(); return; }
    int by = (int)ch - 34;
    if (kn(10, by, 120, WG_KNOPF_H, rx, ry) && sel >= 0) { ws_oeffnen(sel); return; }
    if (kn(138, by, 120, WG_KNOPF_H, rx, ry)) { ap_testseite(); wm_mark_dirty(); return; }
    if (kn((int)cw - 110, by, 100, WG_KNOPF_H, rx, ry)) { int w = ap_win; ap_win = -1; wm_destroy_window(w); return; }
}
void programm_drucker_open(void) {
    dv_laden();
    if (ap_win >= 0) { wm_focus_window(ap_win); return; }
    ap_meldung[0] = 0; ap_liste.ausgewaehlt = dv_standard();
    ap_listen_neu();
    ap_liste.ausgewaehlt = dv_standard();
    ap_win = wm_create_window("Drucker", 150, 60, AP_W, AP_H, 0);
    if (ap_win >= 0) { wm_set_paint_callback(ap_win, ap_paint); wm_set_event_callback(ap_win, ap_event); }
    ap_status_anfordern();
}

void drucker_ui_tick(void) {
    if (!dv_tick()) return;
    if (su_win >= 0) wm_mark_dirty_fenster(su_win);
    if (ws_win >= 0) wm_mark_dirty_fenster(ws_win);
    if (ap_win >= 0) wm_mark_dirty_fenster(ap_win);
}

/* Alle Fenster dieses Moduls: komplett grauer Hintergrund (auch Listen, Textfelder, Haekchen) */
static void dd_paint_i(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void dd_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) { if (!dd_waehlen(id)) return; fb_fill_rect((int32_t)x, (int32_t)y, w, h, WG_HINTERGRUND); wg_feld_farbe = WG_HINTERGRUND; dd_paint_i(id, x, y, w, h); wg_feld_farbe = WG_FELD; }
static void ed_paint_i(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void ed_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) { fb_fill_rect((int32_t)x, (int32_t)y, w, h, WG_HINTERGRUND); wg_feld_farbe = WG_HINTERGRUND; ed_paint_i(id, x, y, w, h); wg_feld_farbe = WG_FELD; }
static void su_paint_i(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void su_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) { fb_fill_rect((int32_t)x, (int32_t)y, w, h, WG_HINTERGRUND); wg_feld_farbe = WG_HINTERGRUND; su_paint_i(id, x, y, w, h); wg_feld_farbe = WG_FELD; }
static void ws_paint_i(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void ws_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) { fb_fill_rect((int32_t)x, (int32_t)y, w, h, WG_HINTERGRUND); wg_feld_farbe = WG_HINTERGRUND; ws_paint_i(id, x, y, w, h); wg_feld_farbe = WG_FELD; }
static void ap_paint_i(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void ap_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) { fb_fill_rect((int32_t)x, (int32_t)y, w, h, WG_HINTERGRUND); wg_feld_farbe = WG_HINTERGRUND; ap_paint_i(id, x, y, w, h); wg_feld_farbe = WG_FELD; }
