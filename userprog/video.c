/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * video.c — Video (eigenstaendiges Programm, VIDEO.ELF) fuer Win95OS.
 *
 * Spielt MP4-Dateien (.MP4 .M4V .MOV): H.264 (CAVLC und CABAC, Baseline bis High, B-Bilder) mit AAC-LC-Ton, auch
 * fragmentiertes MP4. Decoder, Container und Tonausgabe sind dieselben wie im Kernel-Videoplayer (kernel/h264.c,
 * aac.c, mp4.c), hier aber als normales Programm: Fenster, Datei- und Tonzugriff laufen ueber die Systemaufrufe.
 *
 * Alle Tasten gibt es auch als Knoepfe (userlib/leiste.h):
 *   Strg+O   Oeffnen               Leertaste / P   Abspielen bzw. Pause
 *   S        Stopp                 Links / Rechts  5 Sekunden zurueck / vor
 *   Klick auf die Zeitleiste       Springen
 *   D        Details (technische Zahlen)
 *
 * Aufbau: ein einziger Ablauf (kein zweiter Task). Die Tonuhr bestimmt die Zeit: geschriebene Tonzeit minus Ringpuffer,
 * neu verankert, sobald ein Schreibaufruf wartet (dann ist der Ring voll). Bilder, die zu spaet sind, werden verworfen.
 * Frei von echter Messung auf Hardware: die Ringpuffer-Verzoegerung ist geschaetzt (ton_aus_latenz_ms()).
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"
#include "mp4.h"
#include "vp9.h"
#include "av1yuv.h"
#include "opusdec.h"
#include "h264.h"
#include "aac.h"

#define VW 640
#define VH 360
#define LH LK_H(1)
#define BAR_H 16
#define STAT_H 58
#define KB VW
#define KH (LH + VH + STAT_H + BAR_H + 10)

/* ───────── Speicher fuer die Decoder (kmalloc/kfree) ───────── */
struct blk { uint64_t groesse; struct blk* next; };
static struct blk* frei_liste;
static uint8_t* arena; static uint64_t arena_rest;

void* kmalloc(size_t n) {
    n = (n + 15) & ~(size_t)15;
    for (struct blk **pp = &frei_liste; *pp; pp = &(*pp)->next) {
        struct blk* b = *pp;
        if (b->groesse >= n && b->groesse <= 2 * n + 64) { *pp = b->next; return (uint8_t*)b + 16; }
    }
    uint64_t need = n + 16;
    if (need > arena_rest) {
        uint64_t pages = (need + 4095) / 4096;
        if (pages < 1024) pages = 1024;                       /* in 4-MB-Stuecken holen */
        uint8_t* p = (uint8_t*)sys_alloc(pages);
        if (!p) { pages = (need + 4095) / 4096; p = (uint8_t*)sys_alloc(pages); if (!p) return 0; }
        arena = p; arena_rest = pages * 4096;
    }
    struct blk* b = (struct blk*)arena;
    arena += need; arena_rest -= need;
    b->groesse = n; b->next = 0;
    return (uint8_t*)b + 16;
}
void kfree(void* p) {
    if (!p) return;
    struct blk* b = (struct blk*)((uint8_t*)p - 16);
    b->next = frei_liste; frei_liste = b;
}
void* memset(void* d, int v, size_t n) { uint8_t* p = (uint8_t*)d; while (n--) *p++ = (uint8_t)v; return d; }
void* memcpy(void* d, const void* s, size_t n) {
    uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)s;
    while (n >= 8) { *(uint64_t*)a = *(const uint64_t*)b; a += 8; b += 8; n -= 8; }
    while (n--) *a++ = *b++;
    return d;
}
void* memmove(void* d, const void* s, size_t n) {
    uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)s;
    if (a < b) { while (n--) *a++ = *b++; } else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
int memcmp(const void* x, const void* y, size_t n) { const uint8_t* a = (const uint8_t*)x; const uint8_t* b = (const uint8_t*)y; for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1; return 0; }
size_t strlen(const char* s) { size_t n = 0; while (s[n]) n++; return n; }

/* ───────── Zustand ───────── */
enum { Z_LEER, Z_BEREIT, Z_SPIELT, Z_PAUSE, Z_FERTIG, Z_FEHLER };

static int win;
static int dirty = 1, details;
static int zustand = Z_LEER;
static char pfad[264] = "C:\\";
static char name[64];
static char meldung[120] = "";
static int fd = -1;
static struct mp4 mp; static int mp_offen;
static struct h264_ctx* hc;
static struct vp9_ctx* vc;                 /* WebM/VP9 statt H.264 */
static struct av1_ctx* a1c; static uint8_t* a1buf; static uint32_t a1cap;   /* AV1 (MP4 av01 / WebM V_AV1); a1buf = Bild als 8-Bit-4:2:0 */
static struct opusdec* od; static int op_skip;   /* Opus statt AAC; op_skip = noch zu verwerfende Vorlauf-Samples */
static struct aac* ac;
static int ton_offen, ton_an, ton_rate, ton_kan, ton_lat;
static char ton_text[64];

static uint8_t* sbuf; static uint32_t sbuf_cap;
static uint8_t* abuf; static uint32_t abuf_cap;
static int16_t pcm[5760 * 2];
static int16_t stille[256 * 2];

static uint32_t vidx, aidx;             /* naechstes Video-/Tonsample */
static uint32_t pts_tab[256];

/* fertig dekodierte Bilder (RGB), sortiert nach Anzeigezeit */
#define QN 4
static uint32_t* qrgb[QN]; static uint32_t qpts[QN]; static int qw[QN], qh[QN];
static int q_n;
static int q_cap_px;
static uint32_t* skal; static int skal_cap;
static int zeig_w, zeig_h;                             /* zuletzt angezeigtes Bild (fuer Neuzeichnen) */
static uint64_t gezeigt_t;                             /* Ticks beim letzten gezeigten Bild */
static int zeig_gueltig;

/* Uhr */
static uint64_t t_start;                 /* Ticks beim Start des Abspielens (ohne Ton) */
static uint32_t basis_ms;                /* Inhaltszeit bei t_start */
static uint32_t ton_ms;                  /* Inhaltszeit der geschriebenen Tonproben */
static uint32_t ton_anker_ms; static uint64_t ton_anker_t; static int ton_anker_da;
static int ziel_ms = -1;                 /* nach Sprung: Bilder davor nicht zeigen */
static uint32_t pos_ms, dauer_ms;
static uint32_t n_gezeigt, n_verworfen, dec_ms_summe, dec_n;
static int vw_, vh_;

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void anh(char* d, const char* s, int max) { int n = slen(d); kopie(d + n, s, max - n); }
static void zahl_an(char* d, uint32_t v, int max) { char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } char o[12]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; anh(d, o, max); }
static void melde(const char* t) { kopie(meldung, t, sizeof meldung); dirty = 1; }

static void zeit_text(uint32_t ms, char* o) {
    uint32_t s = ms / 1000, m = s / 60, h = m / 60; s %= 60; m %= 60; int p = 0;
    if (h) { o[p++] = (char)('0' + (h / 10) % 10); o[p++] = (char)('0' + h % 10); o[p++] = ':'; }
    o[p++] = (char)('0' + m / 10); o[p++] = (char)('0' + m % 10); o[p++] = ':'; o[p++] = (char)('0' + s / 10); o[p++] = (char)('0' + s % 10); o[p] = 0;
}

static int puffer(uint8_t** p, uint32_t* cap, uint32_t need) {
    if (need + 16 <= *cap) return 1;
    uint32_t nc = need + 16; if (nc < 65536) nc = 65536;
    uint8_t* n = (uint8_t*)kmalloc(nc);
    if (!n) return 0;
    if (*p) kfree(*p);
    *p = n; *cap = nc;
    return 1;
}

/* ───────── Datei lesen ───────── */
static int lese(void* ctx, uint64_t pos, void* buf, uint32_t n) {
    (void)ctx;
    if (fd < 0) return 1;
    if (file_seek64(fd, (int64_t)pos, 0) < 0) return 1;   /* 64 Bit: Videos ueber 2 GB (exFAT) */
    return file_read(fd, buf, n) == (int)n ? 0 : 1;
}

/* ───────── Bild: YUV 4:2:0 -> 0x00RRGGBB ───────── */
struct yuv_in { const uint8_t *y, *u, *v; int breite, hoehe, stride_y, stride_c; };
/* Zielgroesse im 640x360-Feld bei erhaltenem Seitenverhaeltnis */
static void ziel_groesse(int w, int h, int* sw, int* sh) {
    int a = VW, b = w > 0 ? (int)((int64_t)h * VW / w) : VH;
    if (b > VH) { b = VH; a = h > 0 ? (int)((int64_t)w * VH / h) : VW; }
    *sw = a < 1 ? 1 : a; *sh = b < 1 ? 1 : b;
}
/* Gleich in Anzeigegroesse umrechnen: bei 1080P sind das 230 000 statt 2 Millionen Bildpunkte je Bild. */
static void yuv_rgb(const struct yuv_in* b, uint32_t* out, int sw, int sh) {
    int hd = b->hoehe >= 720;
    for (int oy = 0; oy < sh; oy++) {
        int y = (int)((int64_t)oy * b->hoehe / sh);
        const uint8_t* py = b->y + y * b->stride_y;
        const uint8_t* pu = b->u + (y >> 1) * b->stride_c;
        const uint8_t* pv = b->v + (y >> 1) * b->stride_c;
        uint32_t* o = out + (size_t)oy * sw;
        uint32_t fx = 0, schritt = ((uint32_t)b->breite << 16) / (uint32_t)sw;
        for (int ox = 0; ox < sw; ox++, fx += schritt) {
            int x = (int)(fx >> 16);
            int c = 298 * ((int)py[x] - 16), d = (int)pu[x >> 1] - 128, e = (int)pv[x >> 1] - 128, r, g, bl;
            if (hd) { r = (c + 459 * e + 128) >> 8; g = (c - 55 * d - 136 * e + 128) >> 8; bl = (c + 541 * d + 128) >> 8; }
            else    { r = (c + 409 * e + 128) >> 8; g = (c - 100 * d - 208 * e + 128) >> 8; bl = (c + 516 * d + 128) >> 8; }
            r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; bl = bl < 0 ? 0 : bl > 255 ? 255 : bl;
            o[ox] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
        }
    }
}

/* ───────── Leiste ───────── */
static int an_spielt(void) { return zustand == Z_SPIELT; }
static int akt_abspielen(void) { return zustand == Z_BEREIT || zustand == Z_PAUSE || zustand == Z_FERTIG; }
static int akt_pause(void) { return zustand == Z_SPIELT; }
static int akt_stopp(void) { return zustand == Z_SPIELT || zustand == Z_PAUSE; }
static int akt_spring(void) { return zustand == Z_SPIELT || zustand == Z_PAUSE; }
static int an_details(void) { return details; }

static const lk_t K[] = {
    { "Oeffnen", 'o', MOD_STRG, 0, 0 },
    LK_TRENNER,
    { "Abspielen", 'p', 0, an_spielt, akt_abspielen },
    { "Pause", 'p', MOD_SHIFT, 0, akt_pause },
    { "Stopp", 's', 0, 0, akt_stopp },
    LK_TRENNER,
    { "<< 5 s", KEY_LINKS, 0, 0, akt_spring },
    { "5 s >>", KEY_RECHTS, 0, 0, akt_spring },
    LK_TRENNER,
    { "Details", 'd', 0, an_details, 0 },
};

/* ───────── Anzeige (px liegt schon in Anzeigegroesse vor) ───────── */
static void bild_zeigen(const uint32_t* px, int w, int h) {
    if (w <= 0 || h <= 0 || w > VW || h > VH) return;
    if (w * h > skal_cap) {
        if (skal) kfree(skal);
        skal = (uint32_t*)kmalloc((size_t)w * h * 4); skal_cap = skal ? w * h : 0;
        if (!skal) return;
    }
    memcpy(skal, px, (size_t)w * h * 4);
    int lh = leiste_hoehe(K, LK_N(K), KB);
    if (w < VW || h < VH) gfx_fill_rect(win, 0, lh, VW, VH, COLOR_BLACK);
    gfx_blit(win, (VW - w) / 2, lh + (VH - h) / 2, w, h, skal);
}

/* ───────── Abspielen: Aufbau / Abbau ───────── */
static void q_leeren(void) { q_n = 0; }

static void ton_zu(void) {
    if (ton_offen) { ton_aus_schliessen(); ton_offen = 0; }
    ton_an = 0;
}

static void alles_zu(void) {
    ton_zu();
    if (hc) { h264_frei(hc); hc = 0; }
    if (vc) { vp9_frei(vc); vc = 0; }
    if (a1c) { av1_frei(a1c); a1c = 0; }
    if (a1buf) { kfree(a1buf); a1buf = 0; a1cap = 0; }
    if (od) { opusdec_frei(od); od = 0; }
    if (ac) { aac_frei(ac); ac = 0; }
    if (mp_offen) { mp4_schliessen(&mp); mp_offen = 0; }
    if (fd >= 0) { file_close(fd); fd = -1; }
    q_leeren();
}

static int q_platz_sichern(int w, int h) {
    if (w * h <= q_cap_px) return 1;
    for (int i = 0; i < QN; i++) { if (qrgb[i]) kfree(qrgb[i]); qrgb[i] = (uint32_t*)kmalloc((size_t)w * h * 4); if (!qrgb[i]) { q_cap_px = 0; return 0; } }
    q_cap_px = w * h;
    q_n = 0;
    return 1;
}

static void fehler(const char* t) { alles_zu(); zustand = Z_FEHLER; melde(t); }

static void ton_starten(void) {
    ton_an = 0; ton_text[0] = 0;
    if (!mp.audio.vorhanden || !mp.audio.n) { kopie(ton_text, "Ton: keine Tonspur", sizeof ton_text); return; }
    if (mp.audio.codec == MP4_C_OPUS) {
        od = opusdec_neu(mp.audio.kanaele > 1 ? 2 : 1);
        if (!od) { kopie(ton_text, "Ton: zu wenig Arbeitsspeicher", sizeof ton_text); return; }
        if (!ton_aus_info()) { kopie(ton_text, "Ton: kein Ausgabegeraet gefunden", sizeof ton_text); opusdec_frei(od); od = 0; return; }
        ton_rate = 48000; ton_kan = mp.audio.kanaele > 1 ? 2 : 1;
        int r = ton_aus_oeffnen(ton_rate, ton_kan);
        if (r == -2) { kopie(ton_text, "Ton: Ausgabe ist belegt", sizeof ton_text); opusdec_frei(od); od = 0; return; }
        if (r != 0) { kopie(ton_text, "Ton: Ausgabe nicht moeglich", sizeof ton_text); opusdec_frei(od); od = 0; return; }
        ton_offen = 1; ton_lat = ton_aus_latenz_ms(); if (ton_lat <= 0) ton_lat = 150;
        /* OpusHead (CodecPrivate): Byte 10..11 = Vorlauf in Samples */
        op_skip = (mp.audio.konfig && mp.audio.konfig_len >= 12) ? (mp.audio.konfig[10] | (mp.audio.konfig[11] << 8)) : 312;
        kopie(ton_text, "Ton: Opus, ", sizeof ton_text); anh(ton_text, ton_kan == 1 ? "Mono" : "Stereo", sizeof ton_text);
        ton_an = 1;
        return;
    }
    int ot = mp.audio.objekttyp;
    if (ot != 0x40 && ot != 0x66 && ot != 0x67 && ot != 0x68) { kopie(ton_text, "Ton: Format wird nicht unterstuetzt (kein AAC)", sizeof ton_text); return; }
    ac = aac_neu();
    if (!ac) { kopie(ton_text, "Ton: zu wenig Arbeitsspeicher", sizeof ton_text); return; }
    if (aac_konfig(ac, mp.audio.konfig, mp.audio.konfig_len)) { kopie(ton_text, "Ton: ", sizeof ton_text); anh(ton_text, aac_fehlertext(ac), sizeof ton_text); aac_frei(ac); ac = 0; return; }
    if (!ton_aus_info()) { kopie(ton_text, "Ton: kein Ausgabegeraet gefunden", sizeof ton_text); aac_frei(ac); ac = 0; return; }
    ton_rate = (int)aac_abtastrate(ac); ton_kan = aac_kanaele(ac);
    int r = ton_aus_oeffnen(ton_rate, ton_kan);
    if (r == -2) { kopie(ton_text, "Ton: Ausgabe ist belegt", sizeof ton_text); aac_frei(ac); ac = 0; return; }
    if (r != 0) { kopie(ton_text, "Ton: Ausgabe nicht moeglich", sizeof ton_text); aac_frei(ac); ac = 0; return; }
    ton_offen = 1; ton_lat = ton_aus_latenz_ms(); if (ton_lat <= 0) ton_lat = 150;
    kopie(ton_text, "Ton: AAC, ", sizeof ton_text); zahl_an(ton_text, (uint32_t)ton_rate, sizeof ton_text);
    anh(ton_text, ton_kan == 1 ? " Hz, Mono" : " Hz, Stereo", sizeof ton_text);
    ton_an = 1;
}

static void uhr_setzen(uint32_t ms) {
    basis_ms = ms; t_start = sys_get_ticks();
    ton_ms = ms; ton_anker_da = 0;
}

static void decoder_zuruecksetzen(void) { if (vc) vp9_zuruecksetzen(vc); else if (a1c) av1_zuruecksetzen(a1c); else h264_zuruecksetzen(hc); }

static void start_position(uint32_t ms) {
    vidx = mp4_suche_sync(&mp.video, ms);
    decoder_zuruecksetzen();
    q_leeren();
    ziel_ms = (int)ms;
    if (ton_an) {
        aidx = mp4_suche_zeit(&mp.audio, ms);
        if (od) { opusdec_zuruecksetzen(od); op_skip = 0; } else aac_zuruecksetzen(ac);
    }
    uhr_setzen(ms);
    pos_ms = ms;
}

static void oeffnen(const char* p) {
    alles_zu();
    zeig_gueltig = 0; n_gezeigt = n_verworfen = dec_ms_summe = dec_n = 0; pos_ms = dauer_ms = 0; meldung[0] = 0;
    kopie(pfad, p, sizeof pfad);
    const char* l = pfad; for (const char* q = pfad; *q; q++) if (*q == '\\' || *q == '/') l = q + 1;
    kopie(name, l, sizeof name);
    fd = file_open(pfad);
    if (fd < 0) { zustand = Z_FEHLER; melde("Datei nicht lesbar."); return; }
    struct dir_eintrag info; uint64_t groesse = 0;
    if (file_stat(pfad, &info) == 0) groesse = info.groesse;
    if (groesse == 0xFFFFFFFFu) { int64_t g = file_groesse64(fd); if (g > 0) groesse = (uint64_t)g; }   /* ueber 4 GB (exFAT) */
    int rc = mp4_oeffnen(&mp, lese, 0, groesse);
    if (rc) { alles_zu(); zustand = Z_FEHLER; melde(mp4_fehlertext(rc)); return; }
    mp_offen = 1;
    if (mp.webm) { int r; while (!mp.wb_ende) { r = webm_weitere(&mp, groesse, 0xFFFFFFFFu); if (r <= 0) break; } }   /* ganze Tabelle lesen (Dauer, Springen) */
    if (mp.video.codec == MP4_C_VP9) {
        vc = vp9_neu();
        if (!vc) { fehler("Zu wenig Arbeitsspeicher."); return; }
    } else if (mp.video.codec == MP4_C_AV1) {
        a1c = av1_neu();
        if (!a1c) { fehler("Zu wenig Arbeitsspeicher."); return; }
        if (mp.video.konfig && mp.video.konfig_len > 4) av1_konfig(a1c, mp.video.konfig + 4, mp.video.konfig_len - 4);   /* av1C: 4 Kopfbytes, danach Konfigurations-OBUs */
    } else {
        hc = h264_neu();
        if (!hc || !h264_avcc(hc, mp.video.konfig, mp.video.konfig_len)) { fehler("Video-Konfiguration (avcC) unlesbar."); return; }
    }
    if (!puffer(&sbuf, &sbuf_cap, 65536) || !puffer(&abuf, &abuf_cap, 4096)) { fehler("Zu wenig Arbeitsspeicher."); return; }
    vw_ = mp.video.breite; vh_ = mp.video.hoehe; dauer_ms = mp.dauer_ms;
    if (!q_platz_sichern(VW, VH)) { fehler("Zu wenig Arbeitsspeicher."); return; }
    ton_starten();
    vidx = 0; aidx = 0; ziel_ms = -1;
    uhr_setzen(0);
    zustand = Z_BEREIT; dirty = 1;
}

static void abspielen(void) {
    if (zustand == Z_PAUSE) { zustand = Z_SPIELT; uhr_setzen(pos_ms); dirty = 1; return; }
    if (zustand == Z_FERTIG) { oeffnen(pfad); if (zustand != Z_BEREIT) return; }
    if (zustand == Z_BEREIT) { zustand = Z_SPIELT; uhr_setzen(vidx == 0 && aidx == 0 ? 0 : pos_ms); dirty = 1; }
}
static void pause_(void) { if (zustand == Z_SPIELT) { zustand = Z_PAUSE; dirty = 1; } }
static void stopp(void) {
    if (zustand == Z_SPIELT || zustand == Z_PAUSE) { oeffnen(pfad); dirty = 1; }
}
static void springen(int32_t delta_ms) {
    if (zustand != Z_SPIELT && zustand != Z_PAUSE) return;
    int64_t z = (int64_t)pos_ms + delta_ms; if (z < 0) z = 0; if (z > (int64_t)dauer_ms) z = dauer_ms;
    start_position((uint32_t)z);
    dirty = 1;
}
static void springen_abs(uint32_t ms) {
    if (zustand != Z_SPIELT && zustand != Z_PAUSE) return;
    start_position(ms > dauer_ms ? dauer_ms : ms); dirty = 1;
}

/* Uhrzeit des Inhalts jetzt */
static uint32_t uhr(void) {
    if (ton_an && ton_anker_da) return ton_anker_ms + (uint32_t)((sys_get_ticks() - ton_anker_t) * 10u);
    return basis_ms + (uint32_t)((sys_get_ticks() - t_start) * 10u);
}

/* Ton nachfuellen: ein Block, und nur wenn er ohne Warten in den Ring des Mischers passt. So haengt nichts davon ab, wie lange ein
 * Schreibaufruf gedauert hat (frueher: eine lange Dauer galt als "Ring voll" - beim Lesen von der Platte stimmte das nicht, dann
 * kam je Bild nur ein Block Ton und der Ton stockte). Rueckgabe 1: ein Block geschrieben. */
#define MISCHER_RING 8192                /* Bilder, wie AMX_RING im Kern */
static int ton_frei(void) { int f = ton_kanal_frei(0); return f < 0 ? 0 : f / (ton_kan * 2); }
static int ton_pumpen(int stumm) {
    if (!ton_an) return 0;
    if (stumm) {
        if (ton_frei() < 256) return 0;
        ton_aus_schreiben(stille, 256 * ton_kan * 2);
        return 1;
    }
    if (ton_frei() < 2048) return 0;
    if (aidx >= mp.audio.n) return 0;
    if (!puffer(&abuf, &abuf_cap, mp.audio.groesse[aidx])) return 0;
    if (mp4_sample(&mp, &mp.audio, aidx, abuf)) { aidx = mp.audio.n; return 0; }
    int n;
    if (od) {
        n = opusdec_paket(od, abuf, (int)mp.audio.groesse[aidx], pcm, 5760);
        aidx++;
        if (n > 0 && op_skip > 0) {
            int w = op_skip < n ? op_skip : n;
            op_skip -= w; n -= w;
            if (n > 0) memmove(pcm, pcm + w * ton_kan, (size_t)n * ton_kan * 2);
            else return 0;
        }
        if (n <= 0) { for (int i = 0; i < 960 * 2; i++) pcm[i] = 0; n = 960; }
    } else {
        n = aac_dekodieren(ac, abuf, (int)mp.audio.groesse[aidx], pcm);
        aidx++;
        if (n <= 0) { for (int i = 0; i < 1024 * 2; i++) pcm[i] = 0; n = 1024; }
    }   /* defekter Block: Stille, Zeit laeuft weiter */
    if (ton_aus_schreiben(pcm, n * ton_kan * 2) < 0) { ton_zu(); kopie(ton_text, "Ton: Ausgabe abgebrochen", sizeof ton_text); return 0; }
    ton_ms += (uint32_t)(((uint64_t)n * 1000u) / (uint64_t)ton_rate);
    return 1;
}
/* Tonuhr: geschriebene Zeit minus das, was noch im Mischer und im Treiber steckt */
static void ton_uhr_stellen(void) {
    if (!ton_an || aidx >= mp.audio.n) return;   /* Ton zu Ende: die Uhr laeuft mit den Ticks weiter */
    int wartend = MISCHER_RING - ton_frei();
    int64_t treiber = (int64_t)ton_lat - (int64_t)MISCHER_RING * 1000 / ton_rate; if (treiber < 0) treiber = 0;
    int64_t c = (int64_t)ton_ms - (int64_t)wartend * 1000 / ton_rate - treiber;
    if (c <= (int64_t)basis_ms) return;           /* Ring wird gerade erst gefuellt */
    ton_anker_ms = (uint32_t)c; ton_anker_t = sys_get_ticks(); ton_anker_da = 1;
}

/* Naechstes Videosample dekodieren; fertige Bilder in die Warteschlange. 1 = etwas getan */
static uint32_t uhr(void);
static int video_schritt(void) {
    if (q_n >= QN - 1) return 0;
    if (vidx >= mp.video.n) return 0;
    if (!puffer(&sbuf, &sbuf_cap, mp.video.groesse[vidx])) { fehler("Zu wenig Arbeitsspeicher."); return 0; }
    if (mp4_sample(&mp, &mp.video, vidx, sbuf)) { fehler("Lesefehler in der Videodatei."); return 0; }
    uint64_t d0 = sys_get_ticks();
    uint32_t sample_pts = mp4_pts_ms(&mp.video, vidx);
    if (vc) vp9_sample(vc, sbuf, (int)mp.video.groesse[vidx]);
    else if (a1c) av1_sample(a1c, sbuf, (int)mp.video.groesse[vidx]);
    else { h264_sample(hc, sbuf, (int)mp.video.groesse[vidx]); pts_tab[h264_serial(hc) & 255] = sample_pts; }
    vidx++;
    struct yuv_in b;
    for (;;) {
        uint32_t pts;
        if (vc) { struct vp9_bild vb; if (!vp9_ausgabe(vc, &vb)) break; b.y = vb.y; b.u = vb.u; b.v = vb.v; b.breite = vb.breite; b.hoehe = vb.hoehe; b.stride_y = vb.stride_y; b.stride_c = vb.stride_c; pts = sample_pts; }
        else if (a1c) {
            struct av1_bild ab; if (!av1_ausgabe(a1c, &ab)) break;
            if (!puffer(&a1buf, &a1cap, av1yuv_groesse(ab.breite, ab.hoehe))) { fehler("Zu wenig Arbeitsspeicher."); return 0; }
            av1yuv_wandeln(&ab, a1buf);
            int cw8 = (ab.breite + 1) >> 1;
            b.y = a1buf; b.u = a1buf + (size_t)ab.breite * ab.hoehe; b.v = b.u + (size_t)cw8 * ((ab.hoehe + 1) >> 1);
            b.breite = ab.breite; b.hoehe = ab.hoehe; b.stride_y = ab.breite; b.stride_c = cw8; pts = sample_pts;
        }
        else { struct h264_bild hb; if (!h264_ausgabe(hc, &hb)) break; b.y = hb.y; b.u = hb.u; b.v = hb.v; b.breite = hb.breite; b.hoehe = hb.hoehe; b.stride_y = hb.stride_y; b.stride_c = hb.stride_c; pts = pts_tab[hb.serial & 255]; }
        if (ziel_ms >= 0 && (int)pts < ziel_ms) continue;
        ziel_ms = -1;
        if (q_n >= QN) { n_verworfen++; continue; }
        /* Zu spaet? Dann nur dekodiert lassen (spaetere Bilder bauen darauf auf), nicht umrechnen und zeichnen -
         * mindestens alle 250 ms wird trotzdem ein Bild gezeigt. */
        if (pts + 120 < uhr() && sys_get_ticks() - gezeigt_t < 25) { n_verworfen++; continue; }
        int sw, sh; ziel_groesse(b.breite, b.hoehe, &sw, &sh);
        /* sortiert einfuegen (kleinste Anzeigezeit zuerst) */
        int pos = q_n; while (pos > 0 && qpts[pos - 1] > pts) pos--;
        uint32_t* tmp = qrgb[q_n];
        for (int k = q_n; k > pos; k--) { qrgb[k] = qrgb[k - 1]; qpts[k] = qpts[k - 1]; qw[k] = qw[k - 1]; qh[k] = qh[k - 1]; }
        qrgb[pos] = tmp; qpts[pos] = pts; qw[pos] = sw; qh[pos] = sh;
        yuv_rgb(&b, qrgb[pos], sw, sh);
        q_n++;
    }
    dec_ms_summe += (uint32_t)((sys_get_ticks() - d0) * 10u); dec_n++;
    if (vc) { if (vp9_letzter_fehler(vc) && n_gezeigt == 0 && q_n == 0 && vidx > 8) { fehler(vp9_fehlertext(vc)); return 0; } }
    else if (a1c) { if (av1_letzter_fehler(a1c) && n_gezeigt == 0 && q_n == 0 && vidx > 8) { fehler(av1_fehlertext(a1c)); return 0; } }
    else if (h264_letzter_fehler(hc) && n_gezeigt == 0 && q_n == 0 && vidx > 8) { fehler(h264_fehlertext(hc)); return 0; }
    return 1;
}

static void ablauf(void) {
    if (zustand == Z_PAUSE) { if (!ton_pumpen(1)) sys_sleep(10); return; }
    if (zustand != Z_SPIELT) return;
    uint32_t c;
    int fertig_v, fertig_a;

    /* Ring fuellen, dann ist Zeit fuer Bilder. */
    for (int i = 0; i < 24 && ton_an && aidx < mp.audio.n; i++) if (!ton_pumpen(0)) break;
    if (zustand != Z_SPIELT) return;
    ton_uhr_stellen();
    c = uhr();

    /* Kommt die Dekodierung gar nicht mit, liefe das Bild in Zeitlupe weit hinter dem Ton: dann beim letzten Schluesselbild
     * vor der Tonzeit weitermachen. */
    if (vidx < mp.video.n && mp4_pts_ms(&mp.video, vidx) + 1000 < c) {
        uint32_t s = mp4_suche_sync(&mp.video, c);
        if (s > vidx) { n_verworfen += s - vidx; vidx = s; decoder_zuruecksetzen(); q_leeren(); }
    }

    /* anzeigen, was dran ist */
    while (q_n > 0 && qpts[0] <= c + 5) {
        if (c > qpts[0] + 150 && q_n > 1) {            /* zu spaet und es folgt schon ein neueres: verwerfen */
            n_verworfen++;
            uint32_t* t = qrgb[0]; for (int k = 0; k + 1 < q_n; k++) { qrgb[k] = qrgb[k + 1]; qpts[k] = qpts[k + 1]; qw[k] = qw[k + 1]; qh[k] = qh[k + 1]; }
            qrgb[q_n - 1] = t; q_n--;
            continue;
        }
        bild_zeigen(qrgb[0], qw[0], qh[0]);
        gezeigt_t = sys_get_ticks();
        /* ganze Oberflaeche (Zeit, Balken) nur einmal je Sekunde neu zeichnen, nicht fuer jedes Bild */
        if (qpts[0] / 1000 != pos_ms / 1000 || !zeig_gueltig) dirty = 1;
        pos_ms = qpts[0]; n_gezeigt++; zeig_gueltig = 1; zeig_w = qw[0]; zeig_h = qh[0];
        uint32_t* t = qrgb[0]; for (int k = 0; k + 1 < q_n; k++) { qrgb[k] = qrgb[k + 1]; qpts[k] = qpts[k + 1]; qw[k] = qw[k + 1]; qh[k] = qh[k + 1]; }
        qrgb[q_n - 1] = t; q_n--;
    }
    /* naechstes Bild vorbereiten, solange noch Zeit ist */
    if (q_n == 0 || qpts[0] > c + 20) {
        int n = 0;
        while (n < 1 && video_schritt()) { n++; if (q_n > 0 && qpts[0] <= uhr() + 5) break; }
    }
    fertig_v = (vidx >= mp.video.n) && q_n == 0;
    fertig_a = !ton_an || aidx >= mp.audio.n;
    if (fertig_v && fertig_a) {
        ton_zu();
        zustand = Z_FERTIG; pos_ms = dauer_ms; dirty = 1;
        return;
    }
    if (fertig_v && !fertig_a) { /* Bild zu Ende, Ton laeuft noch */ }
    if (!ton_an) {
        /* ohne Ton: nicht im Dauerlauf, bis das naechste Bild dran ist */
        if (q_n > 0 && qpts[0] > uhr() + 15) sys_sleep(5);
    }
}

/* ───────── Oberflaeche ───────── */
static void dialog_oeffnen(void) {
    char p[264]; kopie(p, pfad, 264);
    int r = datei_dialog(win, KB, KH, 0, "Video oeffnen", "MP4;M4V;MOV", p);
    dirty = 1;
    if (r > 0) oeffnen(p);
}

static void taste(int c, int mod) {
    if (c >= 'A' && c <= 'Z') c += 32;
    if (c == 'o' && (mod & MOD_STRG)) dialog_oeffnen();
    else if (c == 'p' && (mod & MOD_SHIFT)) pause_();
    else if (c == 'p' || (c == ' ' && !mod)) { if (zustand == Z_SPIELT) pause_(); else abspielen(); }
    else if (c == 's' && !mod) stopp();
    else if (c == KEY_LINKS) springen(-5000);
    else if (c == KEY_RECHTS) springen(5000);
    else if (c == 'd' && !mod) details = !details;
    dirty = 1;
}

static void status_text(char* o, int max) {
    o[0] = 0;
    switch (zustand) {
    case Z_LEER: kopie(o, "Keine Datei geoeffnet. Strg+O oder \"Oeffnen\".", max); break;
    case Z_BEREIT: kopie(o, "Bereit.", max); break;
    case Z_SPIELT: kopie(o, "Wird abgespielt...", max); break;
    case Z_PAUSE: kopie(o, "Angehalten.", max); break;
    case Z_FERTIG: kopie(o, "Fertig.", max); break;
    case Z_FEHLER: kopie(o, meldung, max); break;
    }
}

static void zeichnen(void) {
    wg_fenster_setzen(win);
    int lh = leiste_hoehe(K, LK_N(K), KB);
    gfx_fill_rect(win, 0, 0, KB, KH, COLOR_GREY);
    leiste_zeichnen(win, K, LK_N(K), KB);
    gfx_fill_rect(win, 0, lh, VW, VH, COLOR_BLACK);
    if (zeig_gueltig && skal) {
        gfx_blit(win, (VW - zeig_w) / 2, lh + (VH - zeig_h) / 2, zeig_w, zeig_h, skal);
    } else if (name[0]) wg_text(12, lh + 12, name, 0);
    int y = lh + VH + 4;
    char z[160];
    status_text(z, sizeof z);
    wg_text(8, y, z, zustand == Z_FEHLER ? 0 : 1);
    char a[24], b[24], t[64]; zeit_text(pos_ms, a); zeit_text(dauer_ms, b);
    kopie(t, a, 64); anh(t, " / ", 64); anh(t, b, 64);
    wg_text(KB - 8 - 8 * slen(t), y, t, 1);
    gfx_fill_rect(win, 8, y + 18, KB - 16, BAR_H, COLOR_WHITE);
    gfx_draw_rect(win, 8, y + 18, KB - 16, BAR_H, COLOR_DARK_GREY);
    if (dauer_ms > 0) {
        uint32_t f = (uint32_t)(((uint64_t)(KB - 20) * (pos_ms > dauer_ms ? dauer_ms : pos_ms)) / dauer_ms);
        if (f) gfx_fill_rect(win, 10, y + 20, (int)f, BAR_H - 4, COLOR_NAVY);
    }
    if (details) {
        char d[200];
        kopie(d, "Video: ", 200); zahl_an(d, (uint32_t)vw_, 200); anh(d, "x", 200); zahl_an(d, (uint32_t)vh_, 200);
        anh(d, "  Bilder: ", 200); zahl_an(d, n_gezeigt, 200); anh(d, "  Verworfen: ", 200); zahl_an(d, n_verworfen, 200);
        if (dec_n) { anh(d, "  Decodierung: ", 200); zahl_an(d, dec_ms_summe / dec_n, 200); anh(d, " ms/Bild", 200); }
        wg_text(8, y + 18 + BAR_H + 2, d, 0);
        kopie(d, ton_text[0] ? ton_text : "Ton: -", 200);
        if (ton_an) { anh(d, "  Verzoegerung (geschaetzt): ", 200); zahl_an(d, (uint32_t)ton_lat, 200); anh(d, " ms", 200); }
        wg_text(8, y + 18 + BAR_H + 16, d, 0);
    } else if (zustand != Z_FEHLER && meldung[0]) wg_text(8, y + 18 + BAR_H + 2, meldung, 1);
}

static void klick(int x, int yy) {
    int c, m;
    if (leiste_klick(K, LK_N(K), KB, x, yy, &c, &m)) { taste(c, m); return; }
    int lh = leiste_hoehe(K, LK_N(K), KB), y = lh + VH + 4 + 18;
    if (yy >= y && yy < y + BAR_H && x >= 8 && x < KB - 8 && dauer_ms > 0) springen_abs((uint32_t)(((uint64_t)(x - 8) * dauer_ms) / (KB - 16)));
}

void _start(void) {
    win = win_create("Video", 30, 10, KB + 6, KH + 24);
    if (win < 0) sys_exit();
    char arg[264];
    if (start_arg(arg, sizeof arg) > 0) { oeffnen(arg); }
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
        }
        ablauf();
        if (dirty && laeuft) { zeichnen(); dirty = 0; }
        if (zustand != Z_SPIELT && zustand != Z_PAUSE) sys_sleep(15);
        else sys_yield();
    }
    alles_zu();
    win_destroy(win);
    sys_exit();
}
