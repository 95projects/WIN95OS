/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * kamera.c — Kamera (USB-Webcam, UVC) fuer Win95OS.
 *
 * Zeigt das Live-Bild einer USB-Kamera (UVC; MJPEG oder YUY2) und speichert Fotos. Aufloesung und Bildrate
 * werden aus dem gewaehlt, was die Kamera meldet. Fotos aus MJPEG-Modi werden unveraendert als JPG gespeichert
 * (volle Kameraqualitaet, ohne Neukodierung), sonst - oder mit "BMP" - als unkomprimierte BMP-Datei.
 * Hinweis: Die Vorschau wird im Programm dekodiert; sehr hohe Aufloesungen (Full-HD und mehr) ergeben deshalb
 * weniger Bilder pro Sekunde. Fuer eine fluessige Vorschau eine kleinere Aufloesung waehlen.
 *
 * Alle Tasten gibt es auch als Knoepfe (userlib/leiste.h):
 *   Leertaste / S   Start/Stopp     F  Foto (JPG bzw. BMP)     B  Foto als BMP
 *   M  Aufloesung weiter            R  Bildrate weiter         V  Spiegeln
 *   A  Videoaufnahme (AVI, MJPEG-Modi; mit Ton, wenn es eine Tonquelle gibt)
 *   U  Umschalten hinten/vorne      T  Zuordnung vertauschen (gespeichert)
 *   Q  Tonquelle weiter: Mikrofon dieser Kamera, der anderen Kamera, Audio-Eingang des Systems
 * Spiegeln wird je Kamera gemerkt.
 * Die Videoaufnahme schreibt die Kamerabilder unveraendert (ohne Neukodierung) in eine AVI-Datei; nur MJPEG-Modi.
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"
#include "bilddec.h"

#define VW 640
#define VH 480
#define STAT_H 24
#define KB VW
#define LH LK_H(2)
#define KH (LH + VH + STAT_H)
#define RAW_MAX (4u * 1024u * 1024u)

static int win;
static int dirty = 1, laeuft_strom, spiegel;
static char name[48];
static struct kam_modus modi[48]; static int n_modi;
static int modus_i, fps_i;
static int rolle;                 /* 0 = hinten, 1 = vorne */
static int kam_zahl;              /* wie viele Kameras da sind */
static struct kam_info ki, ki_andere; static int andere_da;
static int ton_wahl;              /* 0 Mikrofon dieser Kamera, 1 der anderen, 2 Audio-Eingang */
static uint8_t* raw; static uint32_t raw_n;
static uint8_t* arb; static uint64_t arb_cap;
static uint32_t* img; static uint64_t img_cap;
static uint32_t* vp;
static uint8_t* foto; static uint32_t foto_n, foto_fmt, foto_w, foto_h;
static uint32_t meta[5]; static int iw, ih, hat_bild;
static char meldung[120] = "";
static char pfad[264] = "C:\\";
static uint32_t bilder, fps_ist, t_fps_bilder; static uint64_t t_fps;

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void anh(char* d, const char* s, int max) { int n = slen(d); kopie(d + n, s, max - n); }
static void zahl_an(char* d, uint32_t v, int max) { char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } char o[12]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; anh(d, o, max); }
static uint64_t t_meldung;
static void melde(const char* t) { kopie(meldung, t, sizeof meldung); t_meldung = sys_get_ticks(); dirty = 1; }

static int modus_nutzbar(const struct kam_modus* m) { return (uint64_t)m->w * m->h <= img_cap && m->w * m->h * 3u + 65536u <= arb_cap && m->w * m->h * 2u <= RAW_MAX; }

static void modi_laden(void) {
    n_modi = 0;
    for (int i = 0; i < 48; i++) {
        struct kam_modus m;
        if (kamera_modus(i, &m) != 0) break;
        modi[n_modi++] = m;
    }
}

static int bevorzugter_modus(void) {
    /* Vorschau: kleinster Modus mit mindestens 640 Pixel Breite, MJPEG bevorzugt; sonst der groesste nutzbare */
    int best = -1; uint32_t bw = 0xFFFFFFFFu;
    for (int i = 0; i < n_modi; i++) {
        if (!modus_nutzbar(&modi[i]) || modi[i].w < 640) continue;
        uint32_t px = modi[i].w * modi[i].h * (modi[i].format == 1 ? 1u : 2u);
        if (px < bw) { bw = px; best = i; }
    }
    if (best >= 0) return best;
    uint32_t gr = 0;
    for (int i = 0; i < n_modi; i++) if (modus_nutzbar(&modi[i]) && modi[i].w * modi[i].h >= gr) { gr = modi[i].w * modi[i].h; best = i; }
    return best;
}

static void bilder_auffuellen(int reserve);
extern const char* tr_schwach(const char*);
static void aufnahme_ende(const char* grund);
static int aufnahme_laeuft(void);
static void stoppen(void) {
    if (aufnahme_laeuft()) aufnahme_ende("Video gespeichert");
    if (!laeuft_strom) return;
    kamera_schliessen(); laeuft_strom = 0; dirty = 1;
}

static void starten(void) {
    if (laeuft_strom) return;
    if (!name[0]) { melde("Keine Kamera gefunden (USB-Kamera an einem xHCI-Anschluss)."); return; }
    if (modus_i < 0) { melde("Kein nutzbarer Modus."); return; }
    int fps = (int)modi[modus_i].fps[fps_i];
    int r = kamera_oeffnen(modus_i, fps);
    if (r != 0) {
        melde("Kamera konnte nicht gestartet werden."); return;
    }
    laeuft_strom = 1; meta[0] = 0; hat_bild = 0; bilder = 0; t_fps = sys_get_ticks(); t_fps_bilder = 0; fps_ist = 0;
    melde("Kamera laeuft."); 
}

/* ───────── Zwei Kameras und Tonquelle ───────── */
static int ton_da(int q) {
    if (q == 0) return kam_zahl > 0 && ki.hat_mikro;
    if (q == 1) return andere_da && ki_andere.hat_mikro;
    char n[24]; return aufnahme_info(n, sizeof n) > 0;
}
/* gewaehlte Quelle, sonst die naechste vorhandene; -1 = keine */
static int ton_quelle(void) { for (int k = 0; k < 3; k++) if (ton_da((ton_wahl + k) % 3)) return (ton_wahl + k) % 3; return -1; }
static const char* ton_text(int q) {
    return q == 0 ? "Mikrofon dieser Kamera" : q == 1 ? "Mikrofon der anderen Kamera" : q == 2 ? "Audio-Eingang" : "keine Tonquelle";
}

/* Stand der Kameras neu lesen und die gewaehlte uebernehmen (nach Umschalten, Anstecken, Abziehen) */
static void kameras_lesen(void) {
    if (kamera_rolle_info(rolle, &ki) != 0 && kamera_rolle_info(1 - rolle, &ki) == 0) rolle = 1 - rolle;
    kam_zahl = 0; name[0] = 0; andere_da = 0; n_modi = 0; modus_i = -1; fps_i = 0; hat_bild = 0;
    if (kamera_rolle_info(rolle, &ki) == 0) {
        kamera_waehlen(rolle);
        kam_zahl = ki.anzahl; spiegel = ki.spiegel;
        andere_da = kam_zahl > 1 && kamera_rolle_info(1 - rolle, &ki_andere) == 0;
        kamera_info(name, sizeof name);
        modi_laden();
        if (img_cap) modus_i = bevorzugter_modus();
    }
    dirty = 1;
}
static void kamera_wechseln(void) {
    if (!andere_da) { melde("Es ist nur eine Kamera angeschlossen."); return; }
    int was = laeuft_strom, nahm_auf = aufnahme_laeuft();
    if (nahm_auf) aufnahme_ende("Kamera gewechselt - Aufnahme beendet");
    char m[120]; kopie(m, meldung, sizeof m);
    stoppen();
    rolle = 1 - rolle;
    kameras_lesen();
    if (was) starten();
    if (nahm_auf) melde(m);
}
static void zuordnung_vertauschen(void) {
    if (!kam_zahl) return;
    int r = kamera_vertauschen();
    if (r < 0) return;
    rolle = 1 - rolle;                 /* dieselbe Kamera bleibt gewaehlt, sie heisst nur anders */
    kamera_waehlen(rolle);
    if (kamera_rolle_info(rolle, &ki) == 0) spiegel = ki.spiegel;
    andere_da = kam_zahl > 1 && kamera_rolle_info(1 - rolle, &ki_andere) == 0;
    melde(r == 0 ? "Zuordnung vertauscht und gespeichert." : "Vertauscht - liess sich nicht speichern.");
}
static void tonquelle_weiter(void) {
    if (aufnahme_laeuft()) { melde("Waehrend der Aufnahme bleibt die Tonquelle."); return; }
    int q = ton_quelle();
    if (q < 0) { melde("Keine Tonquelle: Aufnahmen werden ohne Ton."); return; }
    for (int k = 1; k <= 3; k++) if (ton_da((q + k) % 3)) { ton_wahl = (q + k) % 3; break; }
    char m[120]; kopie(m, tr_schwach("Ton: "), sizeof m); anh(m, tr_schwach(ton_text(ton_wahl)), sizeof m); melde(m);
}
/* einmal je Sekunde: wurde eine Kamera angesteckt oder abgezogen? */
static void kameras_pruefen(void) {
    static uint64_t t;
    uint64_t jetzt = sys_get_ticks();
    if (jetzt - t < 100) return;
    t = jetzt;
    struct kam_info a;
    int da = kamera_rolle_info(rolle, &a) == 0;
    if (!da && kamera_rolle_info(1 - rolle, &a) != 0) a.anzahl = 0;
    if (a.anzahl == kam_zahl) return;
    if (laeuft_strom) {                /* der laufende Strom ist nicht betroffen: nur den Stand nachfuehren */
        if (kamera_rolle_info(rolle, &ki) == 0) {
            rolle = ki.rolle; kam_zahl = ki.anzahl; spiegel = ki.spiegel; kamera_waehlen(rolle);
            andere_da = kam_zahl > 1 && kamera_rolle_info(1 - rolle, &ki_andere) == 0; dirty = 1;
        }
        return;
    }
    kameras_lesen();
}

static void modus_weiter(void) {
    if (n_modi == 0) return;
    int was = laeuft_strom;
    stoppen();
    for (int k = 1; k <= n_modi; k++) {
        int j = (modus_i + k) % n_modi;
        if (modus_nutzbar(&modi[j])) { modus_i = j; break; }
    }
    fps_i = 0; hat_bild = 0;
    if (was) starten(); else dirty = 1;
}

static void fps_weiter(void) {
    if (modus_i < 0) return;
    int was = laeuft_strom;
    stoppen();
    fps_i = (fps_i + 1) % (int)modi[modus_i].n_fps;
    if (was) starten(); else dirty = 1;
}

/* ───────── Bild -> RGB ───────── */
static inline uint8_t kl(int v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }

static int bild_dekodiere(const uint8_t* d, uint32_t n, uint32_t fmt, uint32_t w, uint32_t h) {
    if (fmt == 1) {
        bd_t c = { 0 };
        c.d = d; c.n = n; c.arb = arb; c.arb_n = arb_cap; c.ziel = img; c.ziel_px = img_cap;
        if (bild_dekodieren(&c)) return -1;
        iw = c.w; ih = c.h;
        return 0;
    }
    if (n < w * h * 2u) return -1;
    iw = (int)w; ih = (int)h;
    for (uint32_t i = 0; i < w * h / 2; i++) {
        int y0 = d[i * 4], u = d[i * 4 + 1] - 128, y1 = d[i * 4 + 2], v = d[i * 4 + 3] - 128;
        int rv = (359 * v) >> 8, gu = (88 * u) >> 8, gv = (183 * v) >> 8, bu = (454 * u) >> 8;
        img[i * 2] = ((uint32_t)kl(y0 + rv) << 16) | ((uint32_t)kl(y0 - gu - gv) << 8) | kl(y0 + bu);
        img[i * 2 + 1] = ((uint32_t)kl(y1 + rv) << 16) | ((uint32_t)kl(y1 - gu - gv) << 8) | kl(y1 + bu);
    }
    return 0;
}

static void vorschau_bauen(void) {
    for (int i = 0; i < VW * VH; i++) vp[i] = 0x00202020;
    if (!hat_bild || iw <= 0 || ih <= 0) return;
    int dw = VW, dh = ih * VW / iw;
    if (dh > VH) { dh = VH; dw = iw * VH / ih; }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int ox = (VW - dw) / 2, oy = (VH - dh) / 2;
    for (int y = 0; y < dh; y++) {
        const uint32_t* zeile = img + (uint64_t)(y * ih / dh) * (uint64_t)iw;
        uint32_t* z = vp + (oy + y) * VW + ox;
        if (!spiegel) { for (int x = 0; x < dw; x++) z[x] = zeile[x * iw / dw]; }
        else { for (int x = 0; x < dw; x++) z[x] = zeile[(dw - 1 - x) * iw / dw]; }
    }
}

static void aufnahme_bild_ext(const uint8_t* d, uint32_t n);
static void poll_kamera(void) {
    if (!laeuft_strom) return;
    int n = kamera_bild(raw, (int)RAW_MAX, meta);
    if (n < 0) { stoppen(); melde("Kamera nicht mehr lesbar (abgezogen?)."); return; }
    if (n == 0) return;
    raw_n = (uint32_t)n;
    if (aufnahme_laeuft() && meta[1] == 1) aufnahme_bild_ext(raw, raw_n);
    /* Waehrend der Aufnahme die (langsame) Vorschau-Dekodierung drosseln: nach jedem Dekodieren so lange pausieren,
     * wie es gedauert hat (x2), damit genug Zeit fuer das Abholen und Schreiben der Kamerabilder bleibt. */
    static uint64_t t_naechste_vorschau;
    uint64_t t_vor = sys_get_ticks();
    if (aufnahme_laeuft() && t_vor < t_naechste_vorschau) return;
    if (bild_dekodiere(raw, raw_n, meta[1], meta[2], meta[3]) != 0) return;
    if (aufnahme_laeuft()) { uint64_t t_nach = sys_get_ticks(); t_naechste_vorschau = t_nach + 2 * (t_nach - t_vor); }
    hat_bild = 1; bilder++; t_fps_bilder++;
    uint64_t jetzt = sys_get_ticks();
    if (jetzt - t_fps >= 100) { fps_ist = (uint32_t)((uint64_t)t_fps_bilder * 100u / (jetzt - t_fps)); t_fps = jetzt; t_fps_bilder = 0; }
    /* Raw-Bild fuer ein Foto merken */
    for (uint32_t i = 0; i < raw_n; i++) foto[i] = raw[i];
    foto_n = raw_n; foto_fmt = meta[1]; foto_w = meta[2]; foto_h = meta[3];
    if (dirty != 1) dirty = 2;    /* ein neues Bild verdraengt kein anstehendes volles Neuzeichnen */
}

/* ───────── Speichern ───────── */
static void w16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void w32(uint8_t* p, uint32_t v) { w16(p, v); w16(p + 2, v >> 16); }

static int dht_vorhanden(const uint8_t* d, uint32_t n) {
    uint32_t pos = 2;
    while (pos + 4 <= n) {
        if (d[pos] != 0xFF) return 0;
        int m = d[pos + 1];
        if (m == 0xDA) return 0;
        if (m == 0xC4) return 1;
        pos += 2 + ((uint32_t)d[pos + 2] << 8 | d[pos + 3]);
    }
    return 0;
}

static int dht_bauen(uint8_t* o) {        /* Standard-Huffman-Tabellen als DHT-Segment, Rueckgabe Laenge */
    int p = 4;
    const uint8_t* bits[4] = { bd_std_dc_l_b, bd_std_ac_l_b, bd_std_dc_c_b, bd_std_ac_c_b };
    const uint8_t* val[4] = { bd_std_dc_v, bd_std_ac_l_v, bd_std_dc_v, bd_std_ac_c_v };
    int cls[4] = { 0x00, 0x10, 0x01, 0x11 };
    for (int t = 0; t < 4; t++) {
        o[p++] = (uint8_t)cls[t]; int tot = 0;
        for (int l = 1; l <= 16; l++) { o[p++] = bits[t][l]; tot += bits[t][l]; }
        for (int k = 0; k < tot; k++) o[p++] = val[t][k];
    }
    o[0] = 0xFF; o[1] = 0xC4; o[2] = (uint8_t)((p - 2) >> 8); o[3] = (uint8_t)(p - 2);
    return p;
}

static int schreibe_datei(const char* p, const uint8_t* a, uint32_t an, const uint8_t* b, uint32_t bn, const uint8_t* c, uint32_t cn) {
    if (file_open(p) >= 0) file_delete(p);
    if (file_create(p) != 0) return -1;
    int fd = file_open(p);
    if (fd < 0) return -1;
    int ok = 1;
    const uint8_t* teile[3] = { a, b, c }; uint32_t laengen[3] = { an, bn, cn };
    for (int t = 0; t < 3 && ok; t++) {
        uint32_t off = 0;
        while (ok && off < laengen[t]) { uint32_t k = laengen[t] - off > 16384 ? 16384 : laengen[t] - off; ok = file_write(fd, teile[t] + off, k) == (int)k; off += k; }
    }
    file_close(fd);
    return ok ? 0 : -2;
}

static void foto_speichern(int als_bmp) {
    if (!hat_bild || foto_n == 0) { melde("Noch kein Bild - zuerst die Kamera starten."); return; }
    int jpg = (foto_fmt == 1) && !als_bmp;
    static uint8_t kopfrest[2048];
    char p[264]; kopie(p, pfad, 264);
    int r = datei_dialog(win, KB, KH, 1, "Foto speichern", jpg ? "JPG" : "BMP", p);
    dirty = 1;
    if (r < 0) return;
    if (r == 0) { melde("Speichern abgebrochen."); return; }
    kopie(pfad, p, 264);
    int fehler;
    if (jpg) {
        if (dht_vorhanden(foto, foto_n)) fehler = schreibe_datei(p, foto, foto_n, 0, 0, 0, 0);
        else { int dl = dht_bauen(kopfrest); fehler = schreibe_datei(p, foto, 2, kopfrest, (uint32_t)dl, foto + 2, foto_n - 2); }
    } else {
        /* Das gespeicherte Rohbild neu dekodieren, damit das Foto zum Zeitpunkt des Tastendrucks gehoert. */
        if (bild_dekodiere(foto, foto_n, foto_fmt, foto_w, foto_h) != 0) { melde("Foto konnte nicht dekodiert werden."); return; }
        uint32_t w = (uint32_t)iw, h = (uint32_t)ih, zb = (w * 3 + 3) & ~3u, gr = 54 + zb * h;
        uint8_t* bmp = arb; if ((uint64_t)gr > arb_cap) { melde("Foto zu gross fuer BMP."); return; }
        for (uint32_t i = 0; i < 54; i++) bmp[i] = 0;
        bmp[0] = 'B'; bmp[1] = 'M'; w32(bmp + 2, gr); w32(bmp + 10, 54); w32(bmp + 14, 40); w32(bmp + 18, w); w32(bmp + 22, h);
        w16(bmp + 26, 1); w16(bmp + 28, 24); w32(bmp + 34, zb * h);
        for (uint32_t y = 0; y < h; y++) {
            uint8_t* z = bmp + 54 + (uint64_t)(h - 1 - y) * zb;
            for (uint32_t x = 0; x < w; x++) {
                uint32_t px = img[(uint64_t)y * w + (spiegel ? w - 1 - x : x)];
                z[x * 3] = (uint8_t)px; z[x * 3 + 1] = (uint8_t)(px >> 8); z[x * 3 + 2] = (uint8_t)(px >> 16);
            }
            for (uint32_t k = w * 3; k < zb; k++) z[k] = 0;
        }
        fehler = schreibe_datei(p, bmp, gr, 0, 0, 0, 0);
        /* Vorschaubild wieder auf das aktuelle Livebild setzen */
        if (laeuft_strom) hat_bild = 0;
    }
    if (fehler == 0) melde("Foto gespeichert."); else if (fehler == -1) melde("Datei konnte nicht angelegt werden."); else melde("Schreibfehler - Datei unvollstaendig!");
}


/* ───────── Videoaufnahme (AVI, MJPEG + PCM) ───────── */
#define WB_GR (256u * 1024u)
#define IDX_MAX 240000u
#define AVI_MAX_BYTES 1900000000u
#define TON_RATE 48000
#define AP_GR 65536u
struct idx_e { uint32_t art; uint32_t off; uint32_t gr; };   /* art 0 = Video, 1 = Ton */
static int rec_fd = -1, rec_ton, rec_fehler;
static int rec_quelle;            /* 0/1 Kamera-Mikrofon, 2 Audio-Eingang */
static uint32_t rec_soll_fps;
static uint8_t* wb; static uint32_t wb_n;
static struct idx_e* idx; static uint32_t idx_n;
static uint8_t* ap; static uint32_t ap_n;
static uint8_t* ab;                      /* Lesepuffer Ton */
static uint32_t rec_pos;                 /* Dateiposition (geschrieben + gepuffert) */
static uint32_t rec_movi_pos;            /* Position des Tags "movi" */
static uint32_t rec_vframes, rec_tonbytes, rec_maxv, rec_w, rec_h;
static uint64_t rec_t0;
static char rec_pfad[264];

static void fcc(uint8_t* p, const char* t) { p[0] = (uint8_t)t[0]; p[1] = (uint8_t)t[1]; p[2] = (uint8_t)t[2]; p[3] = (uint8_t)t[3]; }
static void wb_flush(void) {
    uint32_t off = 0;
    while (off < wb_n) {
        uint32_t k = wb_n - off > 16384 ? 16384 : wb_n - off;
        if (file_write(rec_fd, wb + off, k) != (int)k) { rec_fehler = 1; break; }
        off += k;
    }
    wb_n = 0;
}
static void wr(const void* d, uint32_t n) {
    const uint8_t* q = (const uint8_t*)d;
    if (rec_fehler) return;
    while (n) {
        uint32_t k = WB_GR - wb_n; if (k > n) k = n;
        for (uint32_t i = 0; i < k; i++) wb[wb_n + i] = q[i];
        wb_n += k; q += k; n -= k; rec_pos += k;
        if (wb_n == WB_GR) wb_flush();
    }
}

/* Kopf (Laenge haengt nur von rec_ton ab). Gibt die Laenge zurueck. */
static uint32_t avi_kopf(uint8_t* b, uint32_t movi_gr, uint32_t riff_gr, uint32_t fps1000) {
    uint32_t o = 0;
    #define F4(t) do { fcc(b + o, t); o += 4; } while (0)
    #define U32(v) do { w32(b + o, (v)); o += 4; } while (0)
    #define U16(v) do { w16(b + o, (v)); o += 2; } while (0)
    uint32_t strl_v = 4 + 8 + 56 + 8 + 40;
    uint32_t strl_a = 4 + 8 + 56 + 8 + 16;
    uint32_t hdrl = 4 + 8 + 56 + 8 + strl_v + (rec_ton ? 8 + strl_a : 0);
    F4("RIFF"); U32(riff_gr); F4("AVI ");
    F4("LIST"); U32(hdrl); F4("hdrl");
    F4("avih"); U32(56);
    U32(fps1000 ? (uint32_t)(1000000000ull / fps1000) : 33333);
    U32(rec_maxv * 30u + (rec_ton ? TON_RATE * 2u : 0)); U32(0); U32(0x10);
    U32(rec_vframes); U32(0); U32(rec_ton ? 2 : 1); U32(rec_maxv + 65536); U32(rec_w); U32(rec_h);
    U32(0); U32(0); U32(0); U32(0);
    F4("LIST"); U32(strl_v); F4("strl");
    F4("strh"); U32(56); F4("vids"); F4("MJPG"); U32(0); U16(0); U16(0); U32(0);
    U32(1000); U32(fps1000 ? fps1000 : 30000); U32(0); U32(rec_vframes); U32(rec_maxv + 65536); U32(0xFFFFFFFFu); U32(0);
    U16(0); U16(0); U16((uint16_t)rec_w); U16((uint16_t)rec_h);
    F4("strf"); U32(40); U32(40); U32(rec_w); U32(rec_h); U16(1); U16(24); F4("MJPG"); U32(rec_w * rec_h * 3); U32(0); U32(0); U32(0); U32(0);
    if (rec_ton) {
        F4("LIST"); U32(strl_a); F4("strl");
        F4("strh"); U32(56); F4("auds"); U32(0); U32(0); U16(0); U16(0); U32(0);
        U32(2); U32(TON_RATE * 2u); U32(0); U32(rec_tonbytes / 2); U32(TON_RATE * 2u / 10u); U32(0xFFFFFFFFu); U32(2);
        U16(0); U16(0); U16(0); U16(0);
        F4("strf"); U32(16); U16(1); U16(1); U32(TON_RATE); U32(TON_RATE * 2u); U16(2); U16(16);
    }
    F4("LIST"); U32(movi_gr); F4("movi");
    #undef F4
    #undef U32
    #undef U16
    return o;
}

static void chunk_schreiben(int art, const uint8_t* d1, uint32_t n1, const uint8_t* d2, uint32_t n2) {
    uint32_t gr = n1 + n2;
    uint8_t h[8]; fcc(h, art ? "01wb" : "00dc"); w32(h + 4, gr);
    if (idx_n < IDX_MAX) { idx[idx_n].art = (uint32_t)art; idx[idx_n].off = rec_pos - (rec_movi_pos); idx[idx_n].gr = gr; idx_n++; }
    wr(h, 8); wr(d1, n1); if (n2) wr(d2, n2);
    if (gr & 1) { uint8_t z = 0; wr(&z, 1); }
}

static void ton_ausgeben(void) {
    if (ap_n) { chunk_schreiben(1, ap, ap_n, 0, 0); rec_tonbytes += ap_n; ap_n = 0; }
}
/* Die AVI hat eine feste Bildrate. Liefert die Kamera langsamer oder ungleichmaessig, steht fuer jedes fehlende
 * Bild ein leerer Block ("letztes Bild bleibt stehen") - so laufen Bild und Ton nicht auseinander. */
static void bilder_auffuellen(int reserve) {
    uint64_t soll = (sys_get_ticks() - rec_t0) * rec_soll_fps / 100u;
    for (uint32_t k = 0; k < 600 && (uint64_t)rec_vframes + (uint32_t)reserve < soll && idx_n < IDX_MAX && !rec_fehler; k++) {
        chunk_schreiben(0, (const uint8_t*)"", 0, 0, 0);
        rec_vframes++;
    }
}

static void ton_sammeln(void) {
    if (!rec_ton || rec_fd < 0) return;
    for (int runde = 0; runde < 8; runde++) {
        int n = rec_quelle == 2 ? aufnahme_lesen(ab, 16384) : kamera_ton_lesen(ab, 16384);
        if (n <= 0) break;
        if (rec_tonbytes == 0 && ap_n == 0) {
            /* Die Tonquelle liefert erst kurz nach dem Start. Die fehlende Zeit wird als Stille
             * vorangestellt, damit Ton und Bild am selben Punkt beginnen. */
            uint64_t soll = (sys_get_ticks() - rec_t0) * (TON_RATE * 2u) / 100u;
            uint64_t fehlt = soll > (uint64_t)n ? (soll - (uint64_t)n) & ~1ull : 0;
            while (fehlt) {
                if (ap_n == AP_GR) ton_ausgeben();
                uint32_t k = AP_GR - ap_n; if ((uint64_t)k > fehlt) k = (uint32_t)fehlt;
                for (uint32_t i = 0; i < k; i++) ap[ap_n + i] = 0;
                ap_n += k; fehlt -= k;
            }
        }
        if (ap_n + (uint32_t)n > AP_GR) ton_ausgeben();
        for (int i = 0; i < n; i++) ap[ap_n + (uint32_t)i] = ab[i];
        ap_n += (uint32_t)n;
    }
}

static int aufnahme_laeuft(void) { return rec_fd >= 0; }

static void aufnahme_ende(const char* grund) {
    if (rec_fd < 0) return;
    ton_sammeln(); ton_ausgeben();
    if (rec_ton) { if (rec_quelle == 2) aufnahme_schliessen(); else kamera_ton_schliessen(); }
    bilder_auffuellen(0);
    uint32_t movi_ende = rec_pos;
    /* Index */
    uint8_t h[8]; fcc(h, "idx1"); w32(h + 4, idx_n * 16u);
    wr(h, 8);
    for (uint32_t i = 0; i < idx_n; i++) {
        uint8_t e[16]; fcc(e, idx[i].art ? "01wb" : "00dc"); w32(e + 4, 0x10); w32(e + 8, idx[i].off); w32(e + 12, idx[i].gr);
        wr(e, 16);
    }
    if (!rec_fehler) wb_flush();
    uint32_t datei = rec_pos;
    uint64_t dauer = sys_get_ticks() - rec_t0; if (dauer == 0) dauer = 1;
    uint32_t fps1000 = (uint32_t)((uint64_t)rec_vframes * 100000u / dauer);
    if (fps1000 < 1000) fps1000 = 1000;
    uint8_t kopf[512];
    uint32_t kl = avi_kopf(kopf, movi_ende - rec_movi_pos, datei - 8, fps1000);
    if (!rec_fehler) {
        if (file_seek(rec_fd, 0, 0) != 0 || file_write(rec_fd, kopf, kl) != (int)kl) rec_fehler = 1;
    }
    file_close(rec_fd); rec_fd = -1;
    uint32_t sek = (uint32_t)(dauer / 100);
    char m[120]; m[0] = 0;
    if (rec_fehler) kopie(m, "Schreibfehler - Videodatei unvollstaendig!", sizeof m);
    else {
        kopie(m, tr_schwach(grund ? grund : "Video gespeichert"), sizeof m);
        anh(m, " (", sizeof m); zahl_an(m, sek / 60, sizeof m); anh(m, ":", sizeof m);
        if (sek % 60 < 10) anh(m, "0", sizeof m);
        zahl_an(m, sek % 60, sizeof m); anh(m, ", ", sizeof m); anh(m, tr_schwach(rec_ton ? "mit Ton" : "ohne Ton"), sizeof m); anh(m, ")", sizeof m);
    }
    melde(m);
    dirty = 1;
}

static void aufnahme_start(void) {
    if (!laeuft_strom || !hat_bild) { melde("Zuerst die Kamera starten und auf ein Bild warten."); return; }
    if (meta[1] != 1) { melde("Videoaufnahme nur in MJPEG-Modi (Aufloesung weiter wechseln)."); return; }
    if (!wb || !idx || !ap || !ab) { melde("Zu wenig Speicher fuer die Videoaufnahme."); return; }
    char p[264]; kopie(p, pfad, 264);
    int r = datei_dialog(win, KB, KH, 1, "Video speichern", "AVI", p);
    dirty = 1;
    if (r < 0) return;
    if (r == 0) { melde("Aufnahme abgebrochen."); return; }
    kopie(pfad, p, 264);
    if (file_open(p) >= 0) file_delete(p);
    if (file_create(p) != 0) { melde("Datei konnte nicht angelegt werden."); return; }
    rec_fd = file_open(p);
    if (rec_fd < 0) { melde("Datei konnte nicht geoeffnet werden."); return; }
    kopie(rec_pfad, p, 264);
    /* gewaehlte Tonquelle; laesst sie sich nicht oeffnen, die naechste */
    rec_ton = 0;
    for (int k = 0; k < 3 && !rec_ton; k++) {
        int q = (ton_wahl + k) % 3;
        if (!ton_da(q)) continue;
        if (q == 2 ? aufnahme_oeffnen(TON_RATE, 1) == 0 : kamera_ton_oeffnen_von(q, TON_RATE) == 0) { rec_ton = 1; rec_quelle = q; }
    }
    rec_soll_fps = modi[modus_i].fps[fps_i]; if (!rec_soll_fps) rec_soll_fps = 30;
    wb_n = 0; idx_n = 0; ap_n = 0; rec_fehler = 0; rec_pos = 0; rec_vframes = 0; rec_tonbytes = 0; rec_maxv = 0;
    rec_w = meta[2]; rec_h = meta[3];
    uint8_t kopf[512];
    uint32_t kl = avi_kopf(kopf, 4, 4, rec_soll_fps * 1000u);   /* bricht die Aufnahme ab, stimmt wenigstens die Bildrate */
    rec_movi_pos = kl - 4;
    wr(kopf, kl);
    rec_t0 = sys_get_ticks();
    if (!rec_ton) melde("Aufnahme laeuft ohne Ton: keine Tonquelle.");
    else { char m[120]; kopie(m, tr_schwach("Aufnahme laeuft. Ton: "), sizeof m); anh(m, tr_schwach(ton_text(rec_quelle)), sizeof m); melde(m); }
}

/* Ein Kamerabild (MJPEG) in die Datei; vorher der bis jetzt gesammelte Ton. */
static void aufnahme_bild(const uint8_t* d, uint32_t n) {
    if (rec_fd < 0 || n < 4) return;
    if (meta[2] != rec_w || meta[3] != rec_h) return;   /* Modus gewechselt: Bild passt nicht zum Kopf */
    ton_sammeln(); ton_ausgeben();
    if (rec_vframes) bilder_auffuellen(1);
    static uint8_t dht[512];
    if (dht_vorhanden(d, n)) chunk_schreiben(0, d, n, 0, 0);
    else {
        int dl = dht_bauen(dht);
        /* SOI + DHT + Rest: drei Teile -> als ein Chunk */
        uint32_t gr = n + (uint32_t)dl;
        uint8_t h[8]; fcc(h, "00dc"); w32(h + 4, gr);
        if (idx_n < IDX_MAX) { idx[idx_n].art = 0; idx[idx_n].off = rec_pos - rec_movi_pos; idx[idx_n].gr = gr; idx_n++; }
        wr(h, 8); wr(d, 2); wr(dht, (uint32_t)dl); wr(d + 2, n - 2);
        if (gr & 1) { uint8_t z = 0; wr(&z, 1); }
        n = gr;
    }
    rec_vframes++; if (n > rec_maxv) rec_maxv = n;
    if (rec_vframes == 1) bilder_auffuellen(0);
    if (rec_fehler) aufnahme_ende("Schreibfehler");
    else if (rec_pos > AVI_MAX_BYTES || idx_n >= IDX_MAX) aufnahme_ende("Dateigrenze erreicht - Aufnahme beendet");
}

static void aufnahme_bild_ext(const uint8_t* d, uint32_t n) { aufnahme_bild(d, n); }

/* ───────── Bedienung ───────── */
static int an_strom(void) { return laeuft_strom; }
static int an_rec(void) { return rec_fd >= 0; }
static int an_spiegel(void) { return spiegel; }
static int aktiv_start(void) { return name[0] != 0; }
static int aktiv_foto(void) { return hat_bild; }
static int aktiv_modus(void) { return n_modi > 1; }
static int aktiv_fps(void) { return modus_i >= 0 && modi[modus_i].n_fps > 1; }
static int aktiv_wechsel(void) { return andere_da; }
static int aktiv_tausch(void) { return kam_zahl > 0; }

static const lk_t K[] = {
    { "Start/Stopp", 's', 0, an_strom, aktiv_start },
    LK_TRENNER,
    { "Video", 'a', 0, an_rec, aktiv_foto },
    { "Foto", 'f', 0, 0, aktiv_foto },
    { "BMP", 'b', 0, 0, aktiv_foto },
    LK_TRENNER,
    { "Aufloesung", 'm', 0, 0, aktiv_modus },
    { "Bildrate", 'r', 0, 0, aktiv_fps },
    { "Spiegeln", 'v', 0, an_spiegel, 0 },
    LK_TRENNER,
    { "Umschalten", 'u', 0, 0, aktiv_wechsel },
    { "Vertauschen", 't', 0, 0, aktiv_tausch },
    { "Tonquelle", 'q', 0, 0, 0 },
};

static void taste(int c, int mod) {
    if (c >= 'A' && c <= 'Z') c += 32;
    if (mod) return;
    if (c == ' ' || c == 's') { if (laeuft_strom) stoppen(); else starten(); }
    else if (c == 'a') { if (aufnahme_laeuft()) aufnahme_ende("Video gespeichert"); else aufnahme_start(); }
    else if (c == 'f') foto_speichern(0);
    else if (c == 'b') foto_speichern(1);
    else if (c == 'm') modus_weiter();
    else if (c == 'r') fps_weiter();
    else if (c == 'v') { spiegel = !spiegel; if (kam_zahl) kamera_spiegeln_merken(rolle, spiegel); dirty = 1; }
    else if (c == 'u') kamera_wechseln();
    else if (c == 't') zuordnung_vertauschen();
    else if (c == 'q') tonquelle_weiter();
    dirty = 1;
}

static void zeichnen(int voll) {
    wg_fenster_setzen(win);
    if (voll) {
        gfx_fill_rect(win, 0, 0, KB, LH, COLOR_GREY);
        leiste_zeichnen(win, K, LK_N(K), KB);
    }
    vorschau_bauen();
    gfx_blit(win, 0, LH, VW, VH, vp);
    if (!hat_bild) {
        const char* t = !name[0] ? "Keine USB-Kamera gefunden." : (laeuft_strom ? "Warte auf das erste Bild ..." : "Start/Stopp (Leertaste) startet die Kamera.");
        gfx_draw_text(win, (VW - slen(t) * 8) / 2, LH + VH / 2 - 8, t, COLOR_GREY);
    }
    gfx_fill_rect(win, 0, LH + VH, VW, STAT_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, LH + VH, VW, STAT_H, 0);
    char s[200]; s[0] = 0;
    if (name[0]) {
        anh(s, tr_schwach(rolle ? "Vorne" : "Hinten"), 200);
        if (kam_zahl < 2) { anh(s, "  ", 200); anh(s, name, 200); }
        if (modus_i >= 0) {
            anh(s, "  |  ", 200); zahl_an(s, modi[modus_i].w, 200); anh(s, "x", 200); zahl_an(s, modi[modus_i].h, 200);
            anh(s, modi[modus_i].format == 1 ? " MJPEG" : " YUY2", 200);
            anh(s, " ", 200); zahl_an(s, modi[modus_i].fps[fps_i], 200); anh(s, " fps", 200);
        }
        if (rec_fd >= 0) { uint32_t sk = (uint32_t)((sys_get_ticks() - rec_t0) / 100); anh(s, "  |  REC ", 200); zahl_an(s, sk / 60, 200); anh(s, ":", 200); if (sk % 60 < 10) anh(s, "0", 200); zahl_an(s, sk % 60, 200); }
        else if (laeuft_strom) { anh(s, "  |  Live ", 200); zahl_an(s, fps_ist, 200); anh(s, " fps", 200); }
        { int q = rec_fd >= 0 ? (rec_ton ? rec_quelle : -1) : ton_quelle();
          anh(s, "  |  ", 200); anh(s, tr_schwach(q == 0 ? "Ton: Kamera" : q == 1 ? "Ton: andere Kamera" : q == 2 ? "Ton: Eingang" : "ohne Ton"), 200); }
    } else anh(s, "Keine Kamera", 200);
    if (meldung[0]) gfx_draw_text(win, 8, LH + VH + 4, meldung, COLOR_NAVY);
    else gfx_draw_text(win, 8, LH + VH + 4, s, COLOR_BLACK);
}

static void klick(int x, int y) {
    int c, m;
    if (leiste_klick(K, LK_N(K), KB, x, y, &c, &m)) taste(c, m);
}

void _start(void) {
    win = win_create("Kamera", 30, 20, KB + 6, KH + 24);
    if (win < 0) sys_exit();
    raw = (uint8_t*)sys_alloc(RAW_MAX / 4096);
    foto = (uint8_t*)sys_alloc(RAW_MAX / 4096);
    vp = (uint32_t*)sys_alloc((VW * VH * 4 + 4095) / 4096);
    wb = (uint8_t*)sys_alloc(WB_GR / 4096);
    idx = (struct idx_e*)sys_alloc((IDX_MAX * sizeof(struct idx_e) + 4095) / 4096);
    ap = (uint8_t*)sys_alloc(AP_GR / 4096);
    ab = (uint8_t*)sys_alloc(16384 / 4096);
    name[0] = 0;
    {   struct kam_info a;                       /* Standardkamera (Systemsteuerung) */
        if (kamera_rolle_info(0, &a) == 0 || kamera_rolle_info(1, &a) == 0) rolle = a.standard; }
    kamera_info(name, sizeof name);
    modi_laden();
    /* Dekodierspeicher: so gross wie der groesste nutzbare Modus, bei Speichermangel kleiner */
    uint64_t maxpx = 0;
    for (int i = 0; i < n_modi; i++) if ((uint64_t)modi[i].w * modi[i].h > maxpx) maxpx = (uint64_t)modi[i].w * modi[i].h;
    {   struct kam_info a;                       /* auch die Modi der anderen Kamera muessen hineinpassen */
        if (kamera_rolle_info(1 - rolle, &a) == 0 && kamera_waehlen(1 - rolle) == 0) {
            struct kam_modus m;
            for (int i = 0; i < 48 && kamera_modus(i, &m) == 0; i++) if ((uint64_t)m.w * m.h > maxpx) maxpx = (uint64_t)m.w * m.h;
            kamera_waehlen(rolle);
        } }
    if (maxpx < 1920 * 1080) maxpx = 1920 * 1080;   /* eine spaeter angesteckte Kamera */
    if (maxpx < 640 * 480) maxpx = 640 * 480;
    uint8_t* mem = 0;
    while (maxpx >= 320 * 240 && !mem) {
        uint64_t bytes = maxpx * 4 + maxpx * 3 + 262144;
        mem = (uint8_t*)sys_alloc((bytes + 4095) / 4096);
        if (!mem) maxpx = maxpx * 2 / 3;
    }
    if (mem && raw && foto && vp) {
        img = (uint32_t*)mem; img_cap = maxpx;
        arb = mem + maxpx * 4; arb_cap = maxpx * 3 + 262144;
    } else { img_cap = 0; arb_cap = 0; }
    kameras_lesen();                              /* waehlt die Kamera, liest Modi und Spiegeln */
    if (modus_i < 0 && name[0]) melde("Kein nutzbarer Modus (zu wenig Speicher oder nur nicht unterstuetzte Formate).");
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
        }
        kameras_pruefen();
        poll_kamera();
        if (rec_fd >= 0) { ton_sammeln(); if (ap_n >= AP_GR / 2) ton_ausgeben(); }
        if (meldung[0] && sys_get_ticks() - t_meldung > 400) { meldung[0] = 0; dirty = 1; }
        if (dirty && laeuft) { zeichnen(dirty == 1); dirty = 0; }
        sys_sleep(5);
    }
    if (aufnahme_laeuft()) aufnahme_ende("Video gespeichert");
    if (laeuft_strom) kamera_schliessen();
    win_destroy(win);
    sys_exit();
}
