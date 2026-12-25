/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * konferenz.c — Konferenz (Video-/Tonraum) fuer Win95OS.
 *
 * Verbindet sich ueber eine verschluesselte WebSocket-Verbindung (WSS) mit einem Konferenz-Server
 * (konferenz/konferenz_server.py; laeuft auf einem eigenen Rechner, kein fremder Dienst). Wer im selben Raum
 * ist - Win95OS-Rechner oder Browser, die die Seite des Servers oeffnen - sieht und hoert einander.
 *
 * Zertifikat: Der Server benutzt ein selbst erzeugtes Zertifikat. Beim ersten Verbinden zeigt das Programm dessen
 * SHA-256-Fingerabdruck; der Nutzer entscheidet (Ja/Nein). Bei Ja wird der Fingerabdruck in KONFERENZ.DAT gemerkt
 * und danach bei jeder Verbindung verlangt; weicht er ab, wird nicht verbunden, sondern gefragt.
 *
 * Bild: Kamera-MJPEG-Bilder (ab 320 Pixel Breite, kleinster passender Modus) etwa 8 Mal pro Sekunde als JPEG.
 * Ton: Mono, 16 Bit, 16 kHz. Keine Echo-Unterdrueckung. Angezeigt werden die eigene Kachel und bis zu drei weitere;
 * der Ton aller (bis zu 15) wird gemischt.
 *
 * Tasten (alle auch als Knoepfe, userlib/leiste.h):
 *   Strg+R  Raum betreten/verlassen (in der Eingabe auch Eingabetaste)    Strg+K  Kamera an/aus
 *   Strg+M  Mikrofon senden an/aus                                        Strg+L  Wiedergabe stumm/laut
 *   Strg+U  Kamera umschalten (hinten/vorne)
 *   Tab     naechstes Eingabefeld                                         J / N   Fingerabdruck uebernehmen / ablehnen
 *   Im Raum gelten R, K, M, L auch ohne Strg.
 */
#include "w95lib.h"
#include "leiste.h"
#include "bilddec.h"

extern const char* tr_schwach(const char*);

#define TW 320
#define TH 240
#define GAP 4
#define KB (2 * TW + 3 * GAP)
#define LH LK_H(1)
#define BILD_H (2 * TH + 3 * GAP)
#define STAT_H 24
#define KH (LH + BILD_H + STAT_H)

#define RAW_GR (1024u * 1024u)
#define RX_GR (320u * 1024u)
#define TX_GR (256u * 1024u)
#define PEND_GR (128u * 1024u)
#define IMG_PX (640u * 480u)
#define ARB_GR (IMG_PX * 3u + 262144u)
#define MAXP 16
#define RING 32768u
#define RATE 16000u
#define BLK 2048u
#define MAXPIN 8
#define DATEI "C:\\KONFERENZ.DAT"

static void zeichnen(int voll);
enum { S_AUS, S_VERB, S_HS, S_RAUM };
enum { D_KEIN, D_NEU, D_ABWEICHUNG };

static int win;
static int dirty = 1;
static int zustand = S_AUS, dlg = D_KEIN;
static int hnd = -1;
static char meldung[140] = "";
static uint64_t t_meldung;

/* Eingabefelder */
static struct wg_textfeld feld[3];     /* Server, Raum, Name */
static int feld_i = 0;

/* gemerkte Fingerabdruecke */
struct pin { char server[64]; uint8_t fp[32]; int da; };
static struct pin pins[MAXPIN];
static uint8_t dlg_fp[32], dlg_alt[32];
static char aktuell_server[64];        /* normalisierte Adresse "host:port" der laufenden Verbindung */

/* Verbindung */
static uint8_t *rx, *tx; static uint32_t rxn, skip_n;
static uint64_t t_hs;
static int eigene_id;
static char raum_name[40];

/* Teilnehmer */
struct tn { int da, id, slot; char name[33]; uint32_t kopf, anz; int primed; };
static struct tn tl[MAXP];
static int16_t* ringmem;
static int slot_tn[4] = { -1, -1, -1, -1 };     /* Slot 1..3 -> Teilnehmerindex */

/* Kacheln */
static uint32_t* tile[4]; static int tile_neu[4], tile_hat[4];
static uint8_t* pend[4]; static uint32_t pend_n[4];
static uint8_t* raw; static uint8_t* arb; static uint32_t* img;

/* Kamera */
static char kam_name[48]; static struct kam_modus modi[48]; static int n_modi, kam_modus_i = -1, kam_fps;
static int kam_an, sende_kam = 1;
static uint32_t meta[5]; static uint64_t t_vid;

/* Mikrofon / Wiedergabe */
static int mik_an = 1, mik_quelle;       /* mik_an: Wunsch; mik_quelle: 0 zu, 1 Kameramikrofon, 2 System */
static uint8_t mikbuf[4096]; static uint32_t mikn;
static int aus_an, stumm;
static uint64_t aus_t0; static uint64_t aus_ges;
static int16_t blk[BLK];

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void anh(char* d, const char* s, int max) { int n = slen(d); kopie(d + n, s, max - n); }
static void zahl_an(char* d, uint32_t v, int max) { char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } char o[12]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; anh(d, o, max); }
static void melde(const char* t) { kopie(meldung, t, sizeof meldung); t_meldung = sys_get_ticks(); dirty = 1; }
static void melde2(const char* a, const char* b) { char m[140]; kopie(m, tr_schwach(a), 140); anh(m, b, 140); melde(m); }
static int gleich(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

static uint32_t prng_z = 2463534242u;
static uint32_t rnd32(void) { prng_z ^= prng_z << 13; prng_z ^= prng_z >> 17; prng_z ^= prng_z << 5; return prng_z; }

/* ───────── Einstellungen / gemerkte Fingerabdruecke ───────── */
static const char HEX[] = "0123456789ABCDEF";
static int hexw(char c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'A' && c <= 'F') return c - 'A' + 10; if (c >= 'a' && c <= 'f') return c - 'a' + 10; return -1; }

static void daten_laden(void) {
    int fd = file_open(DATEI);
    if (fd < 0) return;
    static char b[4096];
    int n = file_read(fd, b, sizeof b - 1);
    file_close(fd);
    if (n <= 0) return;
    b[n] = 0;
    int pi = 0;
    for (char* z = b; *z;) {
        char* e = z; while (*e && *e != '\n') e++;
        char nx = *e; *e = 0;
        if (e > z && e[-1] == '\r') e[-1] = 0;
        if (z[0] && z[1] == '=') {
            if (z[0] == 'S') { kopie(feld[0].text, z + 2, 128); }
            else if (z[0] == 'R') { kopie(feld[1].text, z + 2, 128); }
            else if (z[0] == 'N') { kopie(feld[2].text, z + 2, 128); }
            else if (z[0] == 'P' && pi < MAXPIN) {
                /* P=<64 Hexzeichen> <Adresse> */
                const char* h = z + 2; int ok = 1;
                for (int i = 0; i < 32 && ok; i++) { int a = hexw(h[2 * i]), c = hexw(h[2 * i + 1]); if (a < 0 || c < 0) ok = 0; else pins[pi].fp[i] = (uint8_t)(a * 16 + c); }
                if (ok && h[64] == ' ') { kopie(pins[pi].server, h + 65, 64); pins[pi].da = 1; pi++; }
            }
        }
        if (!nx) break;
        z = e + 1;
    }
    for (int i = 0; i < 3; i++) { feld[i].laenge = (uint32_t)slen(feld[i].text); feld[i].cursor = feld[i].laenge; }
}

static void daten_speichern(void) {
    static char b[4096]; b[0] = 0;
    anh(b, "S=", 4096); anh(b, feld[0].text, 4096); anh(b, "\n", 4096);
    anh(b, "R=", 4096); anh(b, feld[1].text, 4096); anh(b, "\n", 4096);
    anh(b, "N=", 4096); anh(b, feld[2].text, 4096); anh(b, "\n", 4096);
    for (int i = 0; i < MAXPIN; i++) {
        if (!pins[i].da) continue;
        char h[3]; h[2] = 0;
        anh(b, "P=", 4096);
        for (int k = 0; k < 32; k++) { h[0] = HEX[pins[i].fp[k] >> 4]; h[1] = HEX[pins[i].fp[k] & 15]; anh(b, h, 4096); }
        anh(b, " ", 4096); anh(b, pins[i].server, 4096); anh(b, "\n", 4096);
    }
    if (file_open(DATEI) >= 0) file_delete(DATEI);
    if (file_create(DATEI) != 0) return;
    int fd = file_open(DATEI);
    if (fd < 0) return;
    file_write(fd, b, (size_t)slen(b));
    file_close(fd);
}

static struct pin* pin_finden(const char* server) {
    for (int i = 0; i < MAXPIN; i++) if (pins[i].da && gleich(pins[i].server, server)) return &pins[i];
    return 0;
}
static void pin_setzen(const char* server, const uint8_t* fp) {
    struct pin* p = pin_finden(server);
    if (!p) for (int i = 0; i < MAXPIN; i++) if (!pins[i].da) { p = &pins[i]; break; }
    if (!p) p = &pins[0];     /* voll: den ersten Eintrag ersetzen */
    kopie(p->server, server, 64);
    for (int i = 0; i < 32; i++) p->fp[i] = fp[i];
    p->da = 1;
}

/* ───────── JPEG-Hilfen ───────── */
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
static int dht_bauen(uint8_t* o) {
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

/* Bild in eine Kachel (320x240, eingepasst, ohne Vergroesserung) */
static void bild_in_kachel(int slot, const uint8_t* d, uint32_t n) {
    bd_t c = { 0 };
    c.d = d; c.n = n; c.arb = arb; c.arb_n = ARB_GR; c.ziel = img; c.ziel_px = IMG_PX;
    if (bild_dekodieren(&c) != 0) return;
    int iw = c.w, ih = c.h;
    uint32_t* t = tile[slot];
    uint32_t sk = (uint32_t)((uint64_t)TW * 65536 / (uint32_t)iw), sh = (uint32_t)((uint64_t)TH * 65536 / (uint32_t)ih);
    uint32_t s = sk < sh ? sk : sh; if (s > 65536) s = 65536;
    int dw = (int)((uint64_t)iw * s >> 16), dh = (int)((uint64_t)ih * s >> 16);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int ox = (TW - dw) / 2, oy = (TH - dh) / 2;
    for (int i = 0; i < TW * TH; i++) t[i] = 0;
    int mitteln = iw * 2 >= dw * 3;
    for (int y = 0; y < dh; y++) {
        int sy = (int)((uint64_t)y * (uint32_t)ih / (uint32_t)dh);
        for (int x = 0; x < dw; x++) {
            int sx = (int)((uint64_t)x * (uint32_t)iw / (uint32_t)dw);
            uint32_t p;
            if (mitteln && sx + 1 < iw && sy + 1 < ih) {
                uint32_t a = img[sy * iw + sx], b = img[sy * iw + sx + 1], cc = img[(sy + 1) * iw + sx], dd = img[(sy + 1) * iw + sx + 1];
                uint32_t r = (((a >> 16) & 255) + ((b >> 16) & 255) + ((cc >> 16) & 255) + ((dd >> 16) & 255)) >> 2;
                uint32_t g = (((a >> 8) & 255) + ((b >> 8) & 255) + ((cc >> 8) & 255) + ((dd >> 8) & 255)) >> 2;
                uint32_t bl = ((a & 255) + (b & 255) + (cc & 255) + (dd & 255)) >> 2;
                p = (r << 16) | (g << 8) | bl;
            } else p = img[sy * iw + sx];
            t[(oy + y) * TW + ox + x] = p & 0x00FFFFFF;
        }
    }
    tile_hat[slot] = 1; tile_neu[slot] = 1;
}

/* ───────── Teilnehmer ───────── */
static struct tn* tn_finden(int id) { for (int i = 0; i < MAXP; i++) if (tl[i].da && tl[i].id == id) return &tl[i]; return 0; }
static int tn_zahl(void) { int n = 0; for (int i = 0; i < MAXP; i++) if (tl[i].da) n++; return n; }

static void tn_neu(int id, const char* name, int namelen) {
    if (tn_finden(id)) return;
    for (int i = 0; i < MAXP; i++) if (!tl[i].da) {
        tl[i].da = 1; tl[i].id = id; tl[i].kopf = 0; tl[i].anz = 0; tl[i].primed = 0; tl[i].slot = 0;
        int k = 0; while (k < namelen && k < 32) { tl[i].name[k] = name[k]; k++; } tl[i].name[k] = 0;
        for (int s = 1; s < 4; s++) if (slot_tn[s] < 0) { slot_tn[s] = i; tl[i].slot = s; tile_hat[s] = 0; tile_neu[s] = 1; pend_n[s] = 0; break; }
        dirty = 1;
        return;
    }
}
static void tn_weg(int id) {
    struct tn* t = tn_finden(id);
    if (!t) return;
    if (t->slot) { slot_tn[t->slot] = -1; tile_hat[t->slot] = 0; tile_neu[t->slot] = 1; pend_n[t->slot] = 0; }
    t->da = 0; dirty = 1;
}

/* ───────── WebSocket ───────── */
static void trennen(const char* grund);

static int ws_senden(int op, uint32_t n) {       /* Nutzdaten stehen bei tx + 14 */
    if (hnd < 0) return -1;
    uint8_t* p = tx + 14; uint32_t mw = rnd32(); uint8_t mk[4] = { (uint8_t)mw, (uint8_t)(mw >> 8), (uint8_t)(mw >> 16), (uint8_t)(mw >> 24) };
    for (uint32_t i = 0; i < n; i++) p[i] ^= mk[i & 3];
    uint8_t* h; int hl;
    if (n < 126) { hl = 6; h = p - 6; h[1] = (uint8_t)(0x80 | n); for (int i = 0; i < 4; i++) h[2 + i] = mk[i]; }
    else if (n < 65536) { hl = 8; h = p - 8; h[1] = 0x80 | 126; h[2] = (uint8_t)(n >> 8); h[3] = (uint8_t)n; for (int i = 0; i < 4; i++) h[4 + i] = mk[i]; }
    else { hl = 14; h = p - 14; h[1] = 0x80 | 127; h[2] = h[3] = h[4] = h[5] = 0; h[6] = (uint8_t)(n >> 24); h[7] = (uint8_t)(n >> 16); h[8] = (uint8_t)(n >> 8); h[9] = (uint8_t)n; for (int i = 0; i < 4; i++) h[10 + i] = mk[i]; }
    h[0] = (uint8_t)(0x80 | op);
    int r = netz_senden(hnd, h, (int)(hl + n));
    if (r < (int)(hl + n)) return -1;
    return 0;
}

static void video_senden(const uint8_t* d, uint32_t n) {
    if (n < 4 || n + 600 > TX_GR - 64) return;
    uint8_t* p = tx + 14; uint32_t o = 0;
    p[o++] = 0x20;
    if (dht_vorhanden(d, n)) { for (uint32_t i = 0; i < n; i++) p[o + i] = d[i]; o += n; }
    else {
        uint8_t dh[512]; int dl = dht_bauen(dh);
        p[o++] = d[0]; p[o++] = d[1];
        for (int i = 0; i < dl; i++) p[o++] = dh[i];
        for (uint32_t i = 2; i < n; i++) p[o++] = d[i];
    }
    if (ws_senden(2, o) != 0) trennen("Senden fehlgeschlagen - Verbindung beendet.");
}

static void ton_senden(const uint8_t* d, uint32_t n) {
    uint8_t* p = tx + 14;
    p[0] = 0x21;
    for (uint32_t i = 0; i < n; i++) p[1 + i] = d[i];
    if (ws_senden(2, n + 1) != 0) trennen("Senden fehlgeschlagen - Verbindung beendet.");
}

static void nachricht(const uint8_t* d, uint32_t n) {
    if (n < 2) return;
    int t = d[0];
    if (t == 0x12) { eigene_id = d[1]; }
    else if (t == 0x10) { tn_neu(d[1], (const char*)d + 2, (int)n - 2); }
    else if (t == 0x11) { tn_weg(d[1]); }
    else if (t == 0x20) {
        struct tn* p = tn_finden(d[1]);
        if (p && p->slot && n - 2 <= PEND_GR) {
            uint8_t* z = pend[p->slot];
            for (uint32_t i = 0; i < n - 2; i++) z[i] = d[2 + i];
            pend_n[p->slot] = n - 2;
        }
    } else if (t == 0x21) {
        struct tn* p = tn_finden(d[1]);
        if (!p) return;
        uint32_t ns = (n - 2) / 2;
        int16_t* r = ringmem + (uint32_t)(p - tl) * RING;
        for (uint32_t i = 0; i < ns; i++) {
            if (p->anz >= RING) { p->kopf = (p->kopf + 1) % RING; p->anz--; }
            r[(p->kopf + p->anz) % RING] = (int16_t)((uint16_t)d[2 + 2 * i] | ((uint16_t)d[3 + 2 * i] << 8));
            p->anz++;
        }
    }
}

static void rahmen_verarbeiten(int op, uint8_t* d, uint32_t n) {
    if (op == 2) nachricht(d, n);
    else if (op == 8) trennen("Der Server hat die Verbindung beendet.");
    else if (op == 9 && n <= 125) { for (uint32_t i = 0; i < n; i++) tx[14 + i] = d[i]; ws_senden(10, n); }
}

static void rx_auswerten(void) {
    for (;;) {
        if (skip_n) { uint32_t k = skip_n < rxn ? skip_n : rxn; skip_n -= k; for (uint32_t i = 0; i + k < rxn; i++) rx[i] = rx[i + k]; rxn -= k; if (skip_n) return; }
        if (rxn < 2) return;
        uint64_t n = rx[1] & 0x7F; uint32_t hl = 2;
        if (rx[1] & 0x80) { trennen("Unerwartete Daten vom Server."); return; }
        if (n == 126) { if (rxn < 4) return; n = ((uint32_t)rx[2] << 8) | rx[3]; hl = 4; }
        else if (n == 127) {
            if (rxn < 10) return;
            n = ((uint64_t)rx[6] << 24) | ((uint64_t)rx[7] << 16) | ((uint64_t)rx[8] << 8) | rx[9]; hl = 10;
            if (rx[2] | rx[3] | rx[4] | rx[5]) n = 0xFFFFFFFFu;
        }
        int op = rx[0] & 0x0F;
        if (n > RX_GR - 32) {      /* zu gross: ueberspringen */
            for (uint32_t i = 0; i + hl < rxn; i++) rx[i] = rx[i + hl];
            rxn -= hl; skip_n = (uint32_t)n; continue;
        }
        if (rxn < hl + n) return;
        uint8_t* kopie_d = rx + hl;
        rahmen_verarbeiten(op, kopie_d, (uint32_t)n);
        if (hnd < 0) return;
        uint32_t rest = rxn - hl - (uint32_t)n;
        for (uint32_t i = 0; i < rest; i++) rx[i] = rx[hl + (uint32_t)n + i];
        rxn = rest;
    }
}

static void lesen_alle(void) {
    for (int runde = 0; runde < 12 && hnd >= 0; runde++) {
        uint32_t frei = RX_GR - rxn; if (frei > 16384) frei = 16384;
        if (frei == 0) { rx_auswerten(); if (RX_GR - rxn == 0) { trennen("Empfangspuffer voll."); return; } continue; }
        int r = netz_lesen(hnd, rx + rxn, (int)frei);
        if (r == 0) break;
        if (r < 0) { trennen(r == -2 ? "Verbindung vom Server beendet." : "Lesefehler - Verbindung beendet."); return; }
        rxn += (uint32_t)r;
        if (zustand == S_HS) {
            int ende = -1;
            for (uint32_t i = 0; i + 3 < rxn; i++) if (rx[i] == '\r' && rx[i + 1] == '\n' && rx[i + 2] == '\r' && rx[i + 3] == '\n') { ende = (int)i + 4; break; }
            if (ende < 0) { if (rxn > 4096) { trennen("Unerwartete Antwort des Servers."); return; } continue; }
            if (!(rx[9] == '1' && rx[10] == '0' && rx[11] == '1')) { trennen("Der Server hat den Raum nicht geoeffnet."); return; }
            for (uint32_t i = 0; i + (uint32_t)ende < rxn; i++) rx[i] = rx[i + (uint32_t)ende];
            rxn -= (uint32_t)ende;
            zustand = S_RAUM; dirty = 1; melde2("Verbunden mit Raum ", raum_name);
        }
        if (zustand == S_RAUM) rx_auswerten();
    }
}

/* ───────── Ton ───────── */
static void mik_zu(void) {
    if (mik_quelle == 1) kamera_ton_schliessen();
    else if (mik_quelle == 2) aufnahme_schliessen();
    mik_quelle = 0; mikn = 0;
}
static void mik_auf(void) {
    if (mik_quelle) return;
    if (kam_name[0] && kamera_ton_info() && kamera_ton_oeffnen((int)RATE, 1) == 0) { mik_quelle = 1; return; }
    char q[24];
    if (aufnahme_info(q, sizeof q) > 0 && aufnahme_oeffnen(RATE, 1) == 0) { mik_quelle = 2; return; }
    mik_an = 0; melde("Kein Mikrofon verfuegbar.");
}
static void mik_poll(void) {
    if (!mik_quelle) return;
    int r = mik_quelle == 1 ? kamera_ton_lesen(mikbuf + mikn, (int)(sizeof mikbuf - mikn)) : aufnahme_lesen(mikbuf + mikn, (int)(sizeof mikbuf - mikn));
    if (r > 0) mikn += (uint32_t)r;
    mikn &= ~1u;
    if (mikn >= 640) {
        if (zustand == S_RAUM && mik_an) ton_senden(mikbuf, mikn);
        mikn = 0;
    }
}

static void aus_auf(void) {
    if (aus_an || !ton_aus_info()) return;
    if (ton_aus_oeffnen((int)RATE, 1) == 0) { aus_an = 1; aus_t0 = sys_get_ticks(); aus_ges = 0; }
    else melde("Tonausgabe nicht moeglich.");
}
static void aus_zu(void) { if (aus_an) { ton_aus_schliessen(); aus_an = 0; } }

static void aus_pump(void) {
    if (!aus_an) return;
    for (int runde = 0; runde < 2; runde++) {
        uint64_t jetzt = sys_get_ticks();
        if (aus_ges * 100 / RATE > (jetzt - aus_t0) + 25) return;
        int32_t mix[BLK];
        for (uint32_t i = 0; i < BLK; i++) mix[i] = 0;
        for (int k = 0; k < MAXP; k++) {
            struct tn* p = &tl[k];
            if (!p->da) continue;
            if (!p->primed) { if (p->anz < 1600) continue; p->primed = 1; }
            if (p->anz > 9600) { uint32_t ab = p->anz - 4800; p->kopf = (p->kopf + ab) % RING; p->anz -= ab; }
            int16_t* r = ringmem + (uint32_t)k * RING;
            uint32_t m = p->anz < BLK ? p->anz : BLK;
            for (uint32_t i = 0; i < m; i++) mix[i] += r[(p->kopf + i) % RING];
            p->kopf = (p->kopf + m) % RING; p->anz -= m;
            if (p->anz == 0) p->primed = 0;
        }
        for (uint32_t i = 0; i < BLK; i++) { int32_t v = stumm ? 0 : mix[i]; if (v > 32767) v = 32767; if (v < -32768) v = -32768; blk[i] = (int16_t)v; }
        uint64_t t = sys_get_ticks();
        ton_aus_schreiben(blk, (int)(BLK * 2));
        if (sys_get_ticks() - t >= 3) aus_t0 += 13;        /* Wiedergabe-Puffer war voll: Takt nachziehen */
        aus_ges += BLK;
    }
}

/* ───────── Kamera ───────── */
static void modi_laden(void) {
    n_modi = 0;
    for (int i = 0; i < 48; i++) { struct kam_modus m; if (kamera_modus(i, &m) != 0) break; modi[n_modi++] = m; }
    kam_modus_i = -1; uint32_t best = 0xFFFFFFFFu;
    for (int i = 0; i < n_modi; i++) {
        if (modi[i].format != 1 || modi[i].w < 320 || modi[i].w * modi[i].h > IMG_PX) continue;
        uint32_t px = modi[i].w * modi[i].h;
        if (px < best) { best = px; kam_modus_i = i; }
    }
    kam_fps = 0;
    if (kam_modus_i >= 0) {
        uint32_t bf = 0xFFFFFFFFu; int bi = 0;
        for (uint32_t k = 0; k < modi[kam_modus_i].n_fps; k++) { uint32_t f = modi[kam_modus_i].fps[k]; if (f >= 8 && f < bf) { bf = f; bi = (int)k; } }
        if (bf == 0xFFFFFFFFu) { uint32_t mx = 0; for (uint32_t k = 0; k < modi[kam_modus_i].n_fps; k++) if (modi[kam_modus_i].fps[k] > mx) { mx = modi[kam_modus_i].fps[k]; bi = (int)k; } }
        kam_fps = bi;
    }
}
static void kam_start(void) {
    if (kam_an) return;
    if (!kam_name[0]) { melde("Keine USB-Kamera gefunden."); return; }
    if (kam_modus_i < 0) { melde("Die Kamera bietet keinen MJPEG-Modus ab 320 Pixel Breite - Bild kann nicht gesendet werden."); return; }
    if (kamera_oeffnen(kam_modus_i, (int)modi[kam_modus_i].fps[kam_fps]) != 0) { melde("Kamera konnte nicht gestartet werden."); return; }
    kam_an = 1; meta[0] = 0; t_vid = 0; dirty = 1;
}
static void kam_stop(void) {
    if (!kam_an) return;
    kamera_schliessen(); kam_an = 0;
    tile_hat[0] = 0; tile_neu[0] = 1; dirty = 1;
}
/* ───────── Zwei Kameras ───────── */
static int kam_rolle, kam_zwei;
static void kam_lesen(void) {
    struct kam_info a;
    if (kamera_rolle_info(kam_rolle, &a) != 0 && kamera_rolle_info(1 - kam_rolle, &a) == 0) kam_rolle = 1 - kam_rolle;
    kam_name[0] = 0; kam_zwei = 0;
    if (kamera_rolle_info(kam_rolle, &a) == 0) { kamera_waehlen(kam_rolle); kam_zwei = a.anzahl > 1; kamera_info(kam_name, sizeof kam_name); }
    modi_laden();
}
static void kam_wechseln(void) {
    struct kam_info a;
    if (kamera_rolle_info(1 - kam_rolle, &a) != 0) { melde("Es ist nur eine Kamera angeschlossen."); return; }
    int lief = kam_an;
    if (mik_quelle == 1) mik_zu();             /* das Mikrofon gehoert zur alten Kamera */
    kam_stop();
    kam_rolle = 1 - kam_rolle;
    kam_lesen();
    if (lief) kam_start();
    if (zustand != S_AUS && mik_an) mik_auf();
    melde(kam_rolle ? "Kamera vorne." : "Kamera hinten.");
}

static void kam_poll(void) {
    if (!kam_an) return;
    int r = kamera_bild(raw, (int)RAW_GR, meta);
    if (r <= 0) return;
    uint64_t jetzt = sys_get_ticks();
    if (jetzt - t_vid < 12) return;
    t_vid = jetzt;
    if (meta[1] != 1) return;
    bild_in_kachel(0, raw, (uint32_t)r);
    if (zustand == S_RAUM && sende_kam) video_senden(raw, (uint32_t)r);
}

/* ───────── Verbinden / Trennen ───────── */
static void trennen(const char* grund) {
    if (hnd >= 0) {
        if (zustand == S_RAUM) { tx[14] = 0x03; tx[15] = 0xE8; ws_senden(8, 2); }     /* Close 1000 */
        netz_schliessen(hnd); hnd = -1;
    }
    zustand = S_AUS; rxn = 0; skip_n = 0;
    for (int i = 0; i < MAXP; i++) tl[i].da = 0;
    for (int s = 1; s < 4; s++) { slot_tn[s] = -1; tile_hat[s] = 0; tile_neu[s] = 1; pend_n[s] = 0; }
    aus_zu();
    if (!(mik_quelle && !mik_an)) { /* Mikrofon bleibt nur im Raum offen */ }
    mik_zu();
    if (grund) melde(grund);
    dirty = 1;
}

static void b64(char* o, const uint8_t* d, int n) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int k = 0;
    for (int i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        o[k++] = T[(v >> 18) & 63]; o[k++] = T[(v >> 12) & 63];
        o[k++] = i + 1 < n ? T[(v >> 6) & 63] : '='; o[k++] = i + 2 < n ? T[v & 63] : '=';
    }
    o[k] = 0;
}
static void urlkodiert_an(char* d, const char* s, int max) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s; char t[4];
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.') { t[0] = (char)c; t[1] = 0; }
        else { t[0] = '%'; t[1] = HEX[c >> 4]; t[2] = HEX[c & 15]; t[3] = 0; }
        anh(d, t, max);
    }
}

static char cv_host[64];
static int adresse_lesen(uint32_t* ip, int* port, char* norm) {
    const char* s = feld[0].text; char host[64]; int hn = 0; int p = 8443;
    while (*s == ' ') s++;
    while (*s && *s != ':' && *s != ' ' && hn < 63) host[hn++] = *s++;
    host[hn] = 0;
    if (*s == ':') { s++; p = 0; while (*s >= '0' && *s <= '9') { p = p * 10 + (*s - '0'); s++; } }
    if (!hn || p < 1 || p > 65535) return -1;
    uint32_t a[4]; int ok = 1, gi = 0, cur = 0, ziff = 0;
    for (int i = 0; i <= hn; i++) {
        char c = host[i];
        if (c >= '0' && c <= '9') { cur = cur * 10 + (c - '0'); ziff++; if (cur > 255) ok = 0; }
        else if ((c == '.' || c == 0) && ziff && gi < 4) { a[gi++] = (uint32_t)cur; cur = 0; ziff = 0; }
        else ok = 0;
    }
    if (ok && gi == 4) *ip = a[0] | (a[1] << 8) | (a[2] << 16) | (a[3] << 24);
    else *ip = 0;      /* Name: wird im Hintergrund aufgeloest */
    kopie(cv_host, host, 64);
    *port = p;
    norm[0] = 0; anh(norm, host, 64); anh(norm, ":", 64); zahl_an(norm, (uint32_t)p, 64);
    return 0;
}

static int cv_port, cv_hat_pin, cv_abbruch;
static uint32_t cv_ip;
static char cv_norm[64];

static void verbinden(void) {
    if (zustand != S_AUS) return;
    if (!feld[1].text[0]) { melde("Raumname fehlt."); return; }
    uint32_t ip; int port; char norm[64];
    int ar = adresse_lesen(&ip, &port, norm);
    if (ar == -1) { melde("Adresse ungueltig (Form: Adresse oder Adresse:Port)."); return; }
    kopie(aktuell_server, norm, 64);
    kopie(cv_norm, norm, 64); cv_ip = ip; cv_port = port;
    struct pin* pn = pin_finden(norm);
    cv_hat_pin = pn != 0;
    int r = netz_verbinden_start(ip, port, pn ? pn->fp : 0, ip ? 0 : cv_host);
    if (r == -4) { melde("Das Netz ist gerade mit einer anderen Verbindung beschaeftigt."); return; }
    if (r < 0) { melde("Verbindung konnte nicht gestartet werden."); return; }
    cv_abbruch = 0; zustand = S_VERB; meldung[0] = 0; dirty = 1;
}

/* Ergebnis des Hintergrund-Verbindungsaufbaus */
static void verbinden_fertig(int h, const uint8_t* fp) {
    zustand = S_AUS; dirty = 1;
    if (cv_abbruch) { if (h >= 0) netz_schliessen(h); melde("Verbinden abgebrochen."); return; }
    struct pin* pn = pin_finden(cv_norm);
    if (h == -2) { for (int i = 0; i < 32; i++) { dlg_fp[i] = fp[i]; dlg_alt[i] = pn ? pn->fp[i] : 0; } dlg = D_ABWEICHUNG; meldung[0] = 0; return; }
    if (h == -3) { melde("Keine Netzwerk-Adresse gesetzt (Systemsteuerung Netzwerk oder DHCP)."); return; }
    if (h == -5) { melde("Der Name des Servers konnte nicht aufgeloest werden."); return; }
    if (h < 0) { melde("Verbindung fehlgeschlagen (Server nicht erreichbar oder kein TLS)."); return; }
    if (!cv_hat_pin) {
        netz_schliessen(h);
        for (int i = 0; i < 32; i++) dlg_fp[i] = fp[i];
        dlg = D_NEU; meldung[0] = 0; return;
    }
    hnd = h;
    daten_speichern();
    /* WebSocket-Aufbau */
    uint8_t key[16]; for (int i = 0; i < 16; i += 4) { uint32_t r = rnd32(); key[i] = (uint8_t)r; key[i + 1] = (uint8_t)(r >> 8); key[i + 2] = (uint8_t)(r >> 16); key[i + 3] = (uint8_t)(r >> 24); }
    char k64[32]; b64(k64, key, 16);
    char* q = (char*)tx; q[0] = 0;
    anh(q, "GET /ws?raum=", 1500); urlkodiert_an(q, feld[1].text, 1500);
    anh(q, "&name=", 1500); urlkodiert_an(q, feld[2].text[0] ? feld[2].text : "Win95OS", 1500);
    anh(q, " HTTP/1.1\r\nHost: ", 1500); anh(q, cv_norm, 1500);
    anh(q, "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: ", 1500);
    anh(q, k64, 1500); anh(q, "\r\n\r\n", 1500);
    if (netz_senden(hnd, q, slen(q)) <= 0) { netz_schliessen(hnd); hnd = -1; melde("Senden fehlgeschlagen."); return; }
    kopie(raum_name, feld[1].text, sizeof raum_name);
    rxn = 0; skip_n = 0; zustand = S_HS; t_hs = sys_get_ticks(); eigene_id = 0;
    meldung[0] = 0;
    if (mik_an) mik_auf();
    aus_auf();
}

static void verbinden_pruefen(void) {
    uint8_t fp[32];
    int r = netz_verbinden_status(fp, cv_abbruch);
    if (r == -9) return;
    verbinden_fertig(r, fp);
}

/* ───────── Zeichnen ───────── */
static void fp_zeilen(const uint8_t* fp, int y, uint32_t farbe) {
    for (int z = 0; z < 2; z++) {
        char t[64]; int n = 0;
        for (int i = 0; i < 16; i++) { uint8_t b = fp[z * 16 + i]; t[n++] = HEX[b >> 4]; t[n++] = HEX[b & 15]; if (i < 15) t[n++] = ':'; }
        t[n] = 0;
        gfx_draw_text(win, 12, y + z * 14, t, farbe);
    }
}

static int an_raum(void) { return zustand != S_AUS; }
static int an_kam(void) { return kam_an; }
static int an_mik(void) { return mik_an; }
static int an_stumm(void) { return stumm; }
static int aktiv_wechsel(void) { return kam_zwei; }
static lk_t K[] = {
    { "Raum betreten", 'r', MOD_STRG, an_raum, 0 },
    LK_TRENNER,
    { "Kamera", 'k', MOD_STRG, an_kam, 0 },
    { "Mikrofon", 'm', MOD_STRG, an_mik, 0 },
    { "Stumm", 'l', MOD_STRG, an_stumm, 0 },
    { "Umschalten", 'u', MOD_STRG, 0, aktiv_wechsel },
};

static int kachel_x(int s) { return GAP + (s & 1) * (TW + GAP); }
static int kachel_y(int s) { return LH + GAP + (s >> 1) * (TH + GAP); }

#define FELD_Y(i) ((i) == 0 ? 16 : (i) == 1 ? 124 : 168)

static void zeichnen(int voll) {
    wg_fenster_setzen(win);
    if (voll) {
        K[0].text = zustand == S_AUS ? "Raum betreten" : (zustand == S_VERB ? "Abbrechen" : "Raum verlassen");
        gfx_fill_rect(win, 0, 0, KB, LH, COLOR_GREY);
        leiste_zeichnen(win, K, LK_N(K), KB);
        gfx_fill_rect(win, 0, LH, KB, BILD_H, COLOR_GREY);
        for (int s = 0; s < 4; s++) tile_neu[s] = 1;
    }
    int formmodus = (zustand == S_AUS || zustand == S_VERB);
    for (int s = 0; s < 4; s++) {
        if (!tile_neu[s]) continue;
        if (formmodus && s != 0) continue;
        tile_neu[s] = 0;
        int x = kachel_x(s), y = kachel_y(s);
        if (tile_hat[s]) gfx_blit(win, x, y, TW, TH, tile[s]);
        else {
            gfx_fill_rect(win, x, y, TW, TH, 0x00202020);
            const char* t = 0;
            if (s == 0) t = !kam_name[0] ? "Keine USB-Kamera" : (kam_an ? "Warte auf Bild ..." : "Kamera aus");
            else if (slot_tn[s] >= 0) t = "Kein Bild";
            if (t) gfx_draw_text(win, x + (TW - slen(tr_schwach(t)) * 8) / 2, y + TH / 2 - 8, tr_schwach(t), 0x00A0A0A0);
        }
        if (s == 0) gfx_draw_text(win, x + 6, y + TH - 18, tr_schwach("Du"), COLOR_WHITE);
        else if (slot_tn[s] >= 0) gfx_draw_text(win, x + 6, y + TH - 18, tl[slot_tn[s]].name, COLOR_WHITE);
    }
    if (formmodus) {
        int fx = kachel_x(1), y0 = LH + GAP;
        gfx_fill_rect(win, fx, y0, TW, TH, COLOR_GREY);
        static const char* titel[3] = { "Server (Adresse oder Adresse:Port)", "Raumname", "Dein Name" };
        for (int i = 0; i < 3; i++) {
            wg_text(fx, y0 + FELD_Y(i) - 16, titel[i], 0);
            feld[i].aktiv = (i == feld_i) && dlg == D_KEIN;
            wg_textfeld_zeichnen(&feld[i], fx, y0 + FELD_Y(i), TW - 8);
        }
        /* Unter dem Feld "Server": dass es einen eigenen Server braucht und wo er liegt */
        wg_text(fx, y0 + 40, "Der Server ist ein eigenes Programm fuer", 1);
        wg_text(fx, y0 + 53, "einen Rechner mit Python 3. Einen", 1);
        wg_text(fx, y0 + 66, "oeffentlichen Server gibt es nicht.", 1);
        wg_text(fx, y0 + 79, "Anleitung: github.com/95projects/WIN95OS", 1);
        wg_text(fx, y0 + 92, "Ordner konferenz", 1);
        wg_text(fx, y0 + 196, "Eingabetaste oder Strg+R: Raum betreten", 1);
        int uy = LH + 2 * GAP + TH;
        gfx_fill_rect(win, 0, uy, KB, TH + GAP, COLOR_GREY);
        if (dlg == D_KEIN) {
            static const char* z[] = {
                "Was passiert beim Betreten:",
                "- Das Programm baut eine verschluesselte Verbindung zum",
                "  angegebenen Server auf.",
                "- Kamerabild und Ton gehen nur an diesen Server, der sie an",
                "  die anderen im Raum weiterreicht. Er speichert nichts.",
                "- Ob der Server der gemeinte ist, entscheidet der gemerkte",
                "  Fingerabdruck seines Zertifikats (beim ersten Mal fragt das",
                "  Programm).",
                "- Es gibt keine Echo-Unterdrueckung.",
            };
            for (unsigned i = 0; i < sizeof z / sizeof z[0]; i++) wg_text(8, uy + 6 + (int)i * 16, z[i], i == 0 ? 0 : 1);
        } else {
            wg_text(8, uy + 4, dlg == D_NEU ? "Dieser Server ist noch nicht gemerkt." : "Das Zertifikat dieses Servers weicht vom gemerkten ab.", 0);
            char a[100]; a[0] = 0; anh(a, tr_schwach("Adresse: "), 100); anh(a, aktuell_server, 100);
            gfx_draw_text(win, 12, uy + 22, a, COLOR_BLACK);
            gfx_draw_text(win, 12, uy + 40, tr_schwach(dlg == D_NEU ? "SHA-256 des vorgelegten Zertifikats:" : "Vorgelegt jetzt (SHA-256):"), COLOR_BLACK);
            fp_zeilen(dlg_fp, uy + 56, COLOR_NAVY);
            int y2 = uy + 88;
            if (dlg == D_ABWEICHUNG) {
                gfx_draw_text(win, 12, y2, tr_schwach("Gemerkt war (SHA-256):"), COLOR_BLACK);
                fp_zeilen(dlg_alt, y2 + 16, COLOR_NAVY);
                y2 += 48;
            }
            wg_text(8, y2, "Die Verbindung waere verschluesselt; ob dieser Server", 1);
            wg_text(8, y2 + 14, "der gemeinte ist, kann das Programm nicht pruefen.", 1);
            wg_text(8, y2 + 32, "Ja: Fingerabdruck merken und verbinden.   Nein: nicht verbinden.", 1);
            wg_knopf(8, y2 + 52, 120, 24, "Ja (J)", 0, 1);
            wg_knopf(136, y2 + 52, 120, 24, "Nein (N)", 0, 1);
        }
    }
    gfx_fill_rect(win, 0, LH + BILD_H, KB, STAT_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, LH + BILD_H, KB, STAT_H, 0);
    if (meldung[0]) gfx_draw_text(win, 8, LH + BILD_H + 4, meldung, COLOR_NAVY);
    else {
        char s[140]; s[0] = 0;
        if (zustand == S_RAUM) {
            anh(s, tr_schwach("Raum "), 140); anh(s, raum_name, 140); anh(s, "  |  ", 140);
            zahl_an(s, (uint32_t)tn_zahl(), 140); anh(s, tr_schwach(" weitere"), 140);
            anh(s, "  |  ", 140);
            anh(s, tr_schwach(kam_an && sende_kam ? "Bild: sendet" : "Bild: aus"), 140); anh(s, ", ", 140);
            anh(s, tr_schwach(mik_quelle && mik_an ? "Ton: sendet" : "Ton: aus"), 140);
            if (stumm) { anh(s, ", ", 140); anh(s, tr_schwach("stumm"), 140); }
        } else if (zustand == S_HS || zustand == S_VERB) anh(s, tr_schwach("Verbindung wird aufgebaut ..."), 140);
        else anh(s, tr_schwach("Nicht verbunden."), 140);
        gfx_draw_text(win, 8, LH + BILD_H + 4, s, COLOR_BLACK);
    }
}

/* ───────── Bedienung ───────── */
static void raum_umschalten(void) {
    if (dlg != D_KEIN) return;
    if (zustand == S_AUS) verbinden();
    else if (zustand == S_VERB) cv_abbruch = 1;
    else trennen("Raum verlassen.");
    dirty = 1;
}
static void kamera_umschalten(void) {
    if (kam_an) { sende_kam = !sende_kam; if (!sende_kam) kam_stop(); else kam_start(); }
    else { sende_kam = 1; kam_start(); }
    dirty = 1;
}
static void mik_umschalten(void) {
    mik_an = !mik_an;
    if (mik_an) { if (zustand != S_AUS) mik_auf(); } else mik_zu();
    dirty = 1;
}

static void dlg_ja(void) {
    pin_setzen(aktuell_server, dlg_fp);
    daten_speichern();
    dlg = D_KEIN; dirty = 1;
    verbinden();
}
static void dlg_nein(void) { dlg = D_KEIN; melde("Nicht verbunden - Fingerabdruck nicht uebernommen."); }

static void taste(int c, int mod) {
    if (c >= 'A' && c <= 'Z') c += 32;
    dirty = 1;
    if (dlg != D_KEIN) {
        if (!mod && (c == 'j' || c == 'y')) dlg_ja();
        else if (!mod && (c == 'n' || c == 27)) dlg_nein();
        return;
    }
    if (mod & MOD_STRG) {
        if (c == 'r') raum_umschalten();
        else if (c == 'k') kamera_umschalten();
        else if (c == 'm') mik_umschalten();
        else if (c == 'l') { stumm = !stumm; }
        else if (c == 'u') kam_wechseln();
        return;
    }
    if (zustand == S_AUS) {
        if (c == 9) { feld_i = (feld_i + 1) % 3; return; }
        int r = wg_textfeld_taste(&feld[feld_i], (char)c);
        if (r == 2) raum_umschalten();
        return;
    }
    if (c == 'r') raum_umschalten();
    else if (c == 'k') kamera_umschalten();
    else if (c == 'm') mik_umschalten();
    else if (c == 'l') stumm = !stumm;
    else if (c == 'u') kam_wechseln();
}

static void klick(int x, int y) {
    int c, m;
    if (leiste_klick(K, LK_N(K), KB, x, y, &c, &m)) { taste(c, m); return; }
    if (dlg != D_KEIN) {
        int uy = LH + 2 * GAP + TH, y2 = uy + 88 + (dlg == D_ABWEICHUNG ? 48 : 0) + 52;
        if (wg_knopf_getroffen(8, y2, 120, 24, x, y)) dlg_ja();
        else if (wg_knopf_getroffen(136, y2, 120, 24, x, y)) dlg_nein();
        return;
    }
    if (zustand == S_AUS) {
        int fx = kachel_x(1), y0 = LH + GAP;
        for (int i = 0; i < 3; i++) if (wg_textfeld_getroffen(fx, y0 + FELD_Y(i), TW - 8, x, y)) { feld_i = i; dirty = 1; }
    }
}

void _start(void) {
    win = win_create("Konferenz", 20, 10, KB + 6, KH + 24);
    if (win < 0) sys_exit();
    rx = (uint8_t*)sys_alloc(RX_GR / 4096);
    tx = (uint8_t*)sys_alloc(TX_GR / 4096);
    raw = (uint8_t*)sys_alloc(RAW_GR / 4096);
    arb = (uint8_t*)sys_alloc((ARB_GR + 4095) / 4096);
    img = (uint32_t*)sys_alloc((IMG_PX * 4 + 4095) / 4096);
    ringmem = (int16_t*)sys_alloc((MAXP * RING * 2 + 4095) / 4096);
    uint32_t* tm = (uint32_t*)sys_alloc((4 * TW * TH * 4) / 4096);
    uint8_t* pm = (uint8_t*)sys_alloc((3 * PEND_GR) / 4096);
    if (!rx || !tx || !raw || !arb || !img || !ringmem || !tm || !pm) { gfx_draw_text(win, 8, 40, "Zu wenig Speicher.", COLOR_BLACK); sys_sleep(3000); sys_exit(); }
    for (int s = 0; s < 4; s++) tile[s] = tm + s * TW * TH;
    for (int s = 1; s < 4; s++) pend[s] = pm + (s - 1) * PEND_GR;
    prng_z ^= (uint32_t)sys_get_ticks() * 2654435761u; if (!prng_z) prng_z = 1;
    for (int i = 0; i < 3; i++) wg_textfeld_init(&feld[i], "");
    kopie(feld[0].text, "", 128);
    daten_laden();
    if (!feld[2].text[0]) { kopie(feld[2].text, "Win95OS", 128); feld[2].laenge = (uint32_t)slen(feld[2].text); feld[2].cursor = feld[2].laenge; }
    {   struct kam_info a;                       /* Standardkamera (Systemsteuerung) */
        if (kamera_rolle_info(0, &a) == 0 || kamera_rolle_info(1, &a) == 0) kam_rolle = a.standard; }
    kam_lesen();
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
        }
        if (zustand == S_VERB) verbinden_pruefen();
        if (zustand == S_HS || zustand == S_RAUM) {
            lesen_alle();
            if (zustand == S_HS && sys_get_ticks() - t_hs > 800) trennen("Der Server antwortet nicht.");
        }
        kam_poll();
        if (zustand == S_RAUM) {
            mik_poll();
            aus_pump();
            for (int s = 1; s < 4; s++) if (pend_n[s]) { uint32_t n = pend_n[s]; pend_n[s] = 0; bild_in_kachel(s, pend[s], n); }
        }
        for (int s = 0; s < 4; s++) if (tile_neu[s] && !dirty) dirty = 2;
        if (meldung[0] && sys_get_ticks() - t_meldung > 500) { meldung[0] = 0; dirty = 1; }
        if (dirty && laeuft) { zeichnen(dirty == 1); dirty = 0; }
        sys_sleep(zustand == S_RAUM ? 2 : 10);
    }
    if (zustand == S_VERB) { cv_abbruch = 1; for (int i = 0; i < 700 && zustand == S_VERB; i++) { verbinden_pruefen(); sys_sleep(10); } }
    trennen(0);
    kam_stop();
    win_destroy(win);
    sys_exit();
}
