/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * vm.c — Virtuelle Maschine fuer Win95OS (VM.ELF, installierbares Paket VM.PKG).
 *
 * Ein Software-PC (x86-Interpreter, kein Hardware-Virtualisierung): 80386-Befehlssatz im Real Mode, VGA (Text, 256 Farben,
 * 16 Farben), PS/2-Tastatur und -Maus, Diskette A:, Festplatte C: aus Abbild-Dateien, eingebautes BIOS.
 *
 * Kann:   DOS (MS-DOS, FreeDOS), Boot-Sektoren, DOS-Programme und -Spiele im Real Mode, Diskettenabbilder (.IMA/.IMG/.FLP/.VFD,
 *         360 KB bis 2,88 MB) und rohe Festplattenabbilder (.HDD; FAT32: bis 4 GB je Datei, exFAT: beliebig), Platten aus Stuecken (.HDS, bis ca. 249 GB, wachsen beim Beschreiben), neue leere Festplatte anlegen (16 MB bis 80 GB), Boot-Reihenfolge
 *         A:->C: oder C:->A:, Pause, Neustart, Strg+Alt+Entf, PS/2-Maus (INT 33h eingebaut, Zeiger wird vom Programm gezeichnet),
 *         Bild passend zum Fenster oder 1:1. Die Einstellungen (Abbilder, RAM) werden gemerkt.
 * Kann nicht (ehrlich):
 *         Geschuetzter Modus, Paging, V86: Windows 3.1 (Standard-/386-Erweitert), Windows 95/98/2000 und neuer, Linux laufen NICHT.
 *         Windows 10/11 sind mit einem Interpreter grundsaetzlich nicht brauchbar (braucht Hardware-Virtualisierung).
 *         Kein Ton, kein Netzwerk, keine CD, keine CGA-/Hercules-Modi, kein VESA, keine FPU.
 *         Tastatur: US-Belegung im Gast; deutsche Umlaute gehen an das BIOS (CP437), Tasten werden als kurzer Druck gesendet
 *         (Halten wiederholt nicht). Strg/Alt/Umsch gibt es als Knoepfe (gelten fuer die naechste Taste).
 * Siehe VM_STATUS.md.
 */
#include "w95lib.h"
#include "widgets.h"
#include "framebuffer_user.h"
#include "leiste.h"
#include "dateidialog.h"
#include "font.h"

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
int memcmp(const void* a, const void* b, size_t n) {
    const uint8_t* x = (const uint8_t*)a; const uint8_t* y = (const uint8_t*)b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

#define VMCPU_IMPL
#define VMPC_IMPL
#include "vmpc.h"
#include "vmhv.h"

/* ───────── Schrift: 8x16 CP437 aus der Latin-1-Schrift des Systems + selbst gezeichnete Rahmen ───────── */
static uint8_t gl_puf[16];

static const uint8_t cp_latin[] = {      /* CP437 0x80..0xAF -> Latin-1 (0 = kein Gegenstueck) */
    0xC7,0xFC,0xE9,0xE2,0xE4,0xE0,0xE5,0xE7,0xEA,0xEB,0xE8,0xEF,0xEE,0xEC,0xC4,0xC5,
    0xC9,0xE6,0xC6,0xF4,0xF6,0xF2,0xFB,0xF9,0xFF,0xD6,0xDC,0xA2,0xA3,0xA5,'P','f',
    0xE1,0xED,0xF3,0xFA,0xF1,0xD1,0xAA,0xBA,0xBF,0xAC,0xAC,0xBD,0xBC,0xA1,0xAB,0xBB };

/* Rahmenzeichen 0xB3..0xDA: Staerke der Arme oben, unten, links, rechts (0 keiner, 1 einfach, 2 doppelt) */
static const uint8_t arme[40][4] = {
    {1,1,0,0},{1,1,1,0},{1,1,2,0},{2,2,1,0},{0,2,1,0},{0,1,2,0},{2,2,2,0},{2,2,0,0},{0,2,2,0},{2,0,2,0},{2,0,1,0},{1,0,2,0},{0,1,1,0},
    {1,0,0,1},{1,0,1,1},{0,1,1,1},{1,1,0,1},{0,0,1,1},{1,1,1,1},{1,1,0,2},{2,2,0,1},{2,0,0,2},{0,2,0,2},{2,0,2,2},{0,2,2,2},{2,2,0,2},{0,0,2,2},{2,2,2,2},
    {1,0,2,2},{2,0,1,1},{0,1,2,2},{0,2,1,1},{2,0,0,1},{1,0,0,2},{0,1,0,2},{0,2,0,1},{2,2,1,1},{1,1,2,2},{1,0,1,0},{0,1,0,1} };

static void gl_pt(int x, int y) { if (x >= 0 && x < 8 && y >= 0 && y < 16) gl_puf[y] |= (uint8_t)(0x80 >> x); }
static void gl_rahmen(int c) {
    int u, d, l, r;
    if (c >= 0xB3 && c <= 0xDA) { const uint8_t* a = arme[c - 0xB3]; u = a[0]; d = a[1]; l = a[2]; r = a[3]; }
    else return;
    int hor = l || r, ver = u || d;
    int ht = (l == 2 || r == 2) ? 6 : 8, hb = (l == 2 || r == 2) ? 9 : 8;
    int vl = (u == 2 || d == 2) ? 2 : 3, vr = (u == 2 || d == 2) ? 4 : 3;
    for (int k = 0; k < 2; k++) {
        int sx = u == 2 ? (k ? 4 : 2) : 3; if (u && (k == 0 || u == 2)) { for (int y = 0; y <= (hor ? hb : 8); y++) gl_pt(sx, y); }
        int sx2 = d == 2 ? (k ? 4 : 2) : 3; if (d && (k == 0 || d == 2)) { for (int y = (hor ? ht : 7); y < 16; y++) gl_pt(sx2, y); }
        int sy = l == 2 ? (k ? 9 : 6) : 8; if (l && (k == 0 || l == 2)) { for (int x = 0; x <= (ver ? vr : 4); x++) gl_pt(x, sy); }
        int sy2 = r == 2 ? (k ? 9 : 6) : 8; if (r && (k == 0 || r == 2)) { for (int x = (ver ? vl : 3); x < 8; x++) gl_pt(x, sy2); }
    }
}

static void gl_sonder(int c) {
    static const uint8_t smile[16] = {0,0,0x7E,0x81,0xA5,0x81,0x81,0xBD,0x99,0x81,0x81,0x7E,0,0,0,0};
    static const uint8_t smile2[16] = {0,0,0x7E,0xFF,0xDB,0xFF,0xFF,0xC3,0xE7,0xFF,0xFF,0x7E,0,0,0,0};
    static const uint8_t herz[16] = {0,0,0,0,0x6C,0xFE,0xFE,0xFE,0xFE,0x7C,0x38,0x10,0,0,0,0};
    static const uint8_t karo[16] = {0,0,0,0,0x10,0x38,0x7C,0xFE,0x7C,0x38,0x10,0,0,0,0,0};
    static const uint8_t kreuz[16] = {0,0,0,0x18,0x3C,0x3C,0xE7,0xE7,0xE7,0x18,0x18,0x3C,0,0,0,0};
    static const uint8_t pik[16] = {0,0,0,0x18,0x3C,0x7E,0xFF,0xFF,0x7E,0x18,0x18,0x3C,0,0,0,0};
    static const uint8_t punkt[16] = {0,0,0,0,0,0,0x18,0x3C,0x3C,0x18,0,0,0,0,0,0};
    static const uint8_t rechts[16] = {0,0,0,0x80,0xE0,0xF8,0xFE,0xF8,0xE0,0x80,0,0,0,0,0,0};
    static const uint8_t links[16] = {0,0,0,0x02,0x0E,0x3E,0xFE,0x3E,0x0E,0x02,0,0,0,0,0,0};
    static const uint8_t auf[16] = {0,0,0x18,0x3C,0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0,0,0,0};
    static const uint8_t ab[16] = {0,0,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x7E,0x3C,0x18,0,0,0,0};
    static const uint8_t pr[16] = {0,0,0,0,0,0x18,0x0C,0xFE,0x0C,0x18,0,0,0,0,0,0};
    static const uint8_t pl[16] = {0,0,0,0,0,0x30,0x60,0xFE,0x60,0x30,0,0,0,0,0,0};
    static const uint8_t dau[16] = {0,0,0,0,0x10,0x38,0x38,0x7C,0x7C,0xFE,0xFE,0,0,0,0,0};
    static const uint8_t dab[16] = {0,0,0,0,0xFE,0xFE,0x7C,0x7C,0x38,0x38,0x10,0,0,0,0,0};
    const uint8_t* s = 0;
    switch (c) {
    case 1: s = smile; break; case 2: s = smile2; break; case 3: s = herz; break; case 4: s = karo; break;
    case 5: s = kreuz; break; case 6: s = pik; break; case 7: s = punkt; break;
    case 0x10: s = rechts; break; case 0x11: s = links; break; case 0x18: s = auf; break; case 0x19: s = ab; break;
    case 0x1A: s = pr; break; case 0x1B: s = pl; break; case 0x1E: s = dau; break; case 0x1F: s = dab; break;
    }
    if (s) for (int i = 0; i < 16; i++) gl_puf[i] = s[i];
}

static const uint8_t* vm_schrift(void* host, int c) {
    (void)host;
    for (int i = 0; i < 16; i++) gl_puf[i] = 0;
    c &= 255;
    if (c >= 0x20 && c < 0x7F) { const uint8_t* g = font_get_glyph((char)c); if (g) for (int i = 0; i < 16; i++) gl_puf[i] = g[i]; return gl_puf; }
    if (c < 0x20 || c == 0x7F) { gl_sonder(c); return gl_puf; }
    if (c >= 0x80 && c <= 0xAF) { int l = cp_latin[c - 0x80]; const uint8_t* g = l ? font_get_glyph((char)l) : 0; if (g) for (int i = 0; i < 16; i++) gl_puf[i] = g[i]; return gl_puf; }
    switch (c) {
    case 0xB0: for (int i = 0; i < 16; i++) gl_puf[i] = (i & 1) ? 0x88 : 0x22; return gl_puf;
    case 0xB1: for (int i = 0; i < 16; i++) gl_puf[i] = (i & 1) ? 0xAA : 0x55; return gl_puf;
    case 0xB2: for (int i = 0; i < 16; i++) gl_puf[i] = (i & 1) ? 0xDD : 0x77; return gl_puf;
    case 0xDB: for (int i = 0; i < 16; i++) gl_puf[i] = 0xFF; return gl_puf;
    case 0xDC: for (int i = 8; i < 16; i++) gl_puf[i] = 0xFF; return gl_puf;
    case 0xDD: for (int i = 0; i < 16; i++) gl_puf[i] = 0xF0; return gl_puf;
    case 0xDE: for (int i = 0; i < 16; i++) gl_puf[i] = 0x0F; return gl_puf;
    case 0xDF: for (int i = 0; i < 8; i++) gl_puf[i] = 0xFF; return gl_puf;
    case 0xE1: { const uint8_t* g = font_get_glyph((char)0xDF); if (g) for (int i = 0; i < 16; i++) gl_puf[i] = g[i]; return gl_puf; }
    case 0xE6: { const uint8_t* g = font_get_glyph((char)0xB5); if (g) for (int i = 0; i < 16; i++) gl_puf[i] = g[i]; return gl_puf; }
    case 0xF1: { const uint8_t* g = font_get_glyph((char)0xB1); if (g) for (int i = 0; i < 16; i++) gl_puf[i] = g[i]; return gl_puf; }
    case 0xF8: { const uint8_t* g = font_get_glyph((char)0xB0); if (g) for (int i = 0; i < 16; i++) gl_puf[i] = g[i]; return gl_puf; }
    case 0xFA: case 0xF9: { const uint8_t* g = font_get_glyph((char)0xB7); if (g) for (int i = 0; i < 16; i++) gl_puf[i] = g[i]; return gl_puf; }
    case 0xFD: { const uint8_t* g = font_get_glyph((char)0xB2); if (g) for (int i = 0; i < 16; i++) gl_puf[i] = g[i]; return gl_puf; }
    case 0xF6: { const uint8_t* g = font_get_glyph((char)0xF7); if (g) for (int i = 0; i < 16; i++) gl_puf[i] = g[i]; return gl_puf; }
    case 0xFE: for (int i = 5; i < 11; i++) gl_puf[i] = 0x7E; return gl_puf;
    }
    if (c >= 0xB3 && c <= 0xDA) gl_rahmen(c);
    return gl_puf;
}

/* ───────── Zustand ───────── */
#define GBUF_B 1920
#define GBUF_H 1080
#define SBUF_B 1920
#define SBUF_H 1200
#define STATUS_H 20

static int win = -1, cw = 840, ch = 640;
static vm_pc* pc;
static uint8_t* g_ram; static uint64_t g_ram_max; static uint32_t g_ram_mb = 16;   /* g_ram_max: Bytes des Blocks */
static uint32_t* gbuf; static uint32_t* sbuf;
static int laeuft_vm, pausiert, fit = 1, dirty;
/* Soundkarte der VM: erzeugte Rahmen (vmpc_snd.h) an den Kernel-Mischer geben. Geoeffnet wird erst, wenn der Gast die Karte anspricht. */
static int snd_offen, snd_fehler;
static void snd_ausgabe(void) {
    if (!vm_snd_benutzt()) return;
    int n = vm_snd_bereit();
    if (n < 1024) return;
    if (!snd_offen) {
        if (snd_fehler) { int16_t w[512]; while (vm_snd_holen(w, 256) > 0) {} return; }
        if (ton_aus_oeffnen(vm_snd_rate(), 2) < 0) { snd_fehler = 1; return; }
        snd_offen = 1;
    }
    static int16_t puf[2048 * 2];
    int m = vm_snd_holen(puf, 2048);
    if (m > 0 && ton_aus_schreiben(puf, m * 4) < 0) { ton_aus_schliessen(); snd_offen = 0; snd_fehler = 1; }
}
static void snd_zu(void) { if (snd_offen) { ton_aus_schliessen(); snd_offen = 0; } snd_fehler = 0; }
static int boot_cfirst;   /* 0 = A, C, CD   1 = C, A, CD   2 = CD, C, A */
static int g_hw, hw_aktiv;                           /* Hardware-Beschleunigung (AMD-V) gewaehlt / fuer die laufende Maschine aktiv; nicht gespeichert */
/* Tempo des Interpreters beim DOS/BIOS-Start: 0 = 6 MIPS, 1 = 12, 2 = 25, 3 = so schnell wie moeglich. Die Gast-Uhr (PIT) wird
 * aus der Befehlszahl abgeleitet, deshalb gehoert zu jedem Tempo die passende Umrechnung (tempo_setzen). */
static int g_tempo, g_tempo_an;
static uint32_t g_rate = 60000;                      /* Befehle je 10-ms-Tick, mit denen gerade gerechnet wird */
static uint32_t g_mips;                              /* zuletzt gemessen (nur in der Tempo-Anzeige) */
static uint64_t g_mess_t; static uint32_t g_mess_n; static int g_mess_warte;
static void tempo_setzen(int t);
static int g_ide, g_smp, g_tpm = 1;                  /* IDE-Steuerung statt AHCI; zwei Kerne */
static int platte_mb;
static int m_strg, m_alt, m_sh;
static char pfad_lw[6][260];
static char pfad_kern[260], pfad_initrd[260], pfad_sb[260];     /* pfad_sb: Secure-Boot-Schluesseldatei */
static char lx_cmd[300] = "console=tty0 console=ttyS0 nokaslr";
static uint32_t g_lx_mb = 256;
static int fd_kern = -1, fd_initrd = -1;
static int lx_modus, uefi_lauf;
static int fd_lw[6] = { -1, -1, -1, -1, -1, -1 };
static char meldung[120];
static uint16_t xmap[SBUF_B];
static int v_y, v_h, d_ox, d_oy, d_dw, d_dh, g_bw, g_bh;     /* Anzeigebereich und Gastbild */
static uint32_t video_gezeichnet; static uint64_t t_gezeichnet, t_vm;
static int ml_down, rk_bis, last_gx = 320, last_gy = 100, mausbew;

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void melde(const char* t) { kopie(meldung, t, sizeof meldung); dirty = 1; }
static int ende_gleich(const char* p, const char* e) {
    int n = slen(p), m = slen(e); if (n < m) return 0;
    for (int i = 0; i < m; i++) { char a = p[n - m + i], b = e[i]; if (a >= 'a' && a <= 'z') a = (char)(a - 32); if (b >= 'a' && b <= 'z') b = (char)(b - 32); if (a != b) return 0; }
    return 1;
}
static void zahl_an(char* d, int max, int v) { char t[12]; int n = 0; if (v == 0) t[n++] = '0'; while (v > 0 && n < 11) { t[n++] = (char)('0' + v % 10); v /= 10; } int l = slen(d); while (n > 0 && l < max - 1) d[l++] = t[--n]; d[l] = 0; }
static void text_an(char* d, int max, const char* s) { int l = slen(d); for (int i = 0; s[i] && l < max - 1; i++) d[l++] = s[i]; d[l] = 0; }

/* ───────── Laufwerke aus Dateien ───────── */
#define CD_TEILE_MAX 16
static int g_cd_fd[CD_TEILE_MAX], g_cd_n; static uint32_t g_cd_sek;     /* Teile des CD-Abbilds; g_cd_sek = Sektoren (512 Byte) je Teil */
/* ───────── Grosse Festplattenabbilder in Stuecken (.HDS) ─────────
 * Einzelne Abbild-Dateien (.HDD, .ISO) duerfen seit Nov 2026 beliebig gross sein (64-Bit-Positionen); die Grenze setzt das
 * Dateisystem (FAT32: 4 GB je Datei, exFAT: keine praktische). Platten aus Stuecken bleiben fuer FAT32-Laufwerke nuetzlich.
 * Eine Platte aus Stuecken besteht aus einer kleinen Beschreibung
 * (NAME.HDS: Magic und Sektorzahl) und den Stuecken NAME.HDS.001, .002 ... zu je 256 MB. Ein Stueck gibt es erst, wenn es beschrieben wird
 * (und waechst nur so weit, wie geschrieben wurde); fehlende Stuecke und Stellen hinter dem Dateiende lesen sich als Nullen. So braucht
 * eine neue 40-GB-Platte keine 40 GB Platz und keine Wartezeit; belegt wird, was das Gast-System benutzt. Bis 999 Stuecke (ca. 249 GB). */
#define HD_TEIL_SEK 524288u
#define HD_TEILE_MAX 999u
#define HD_CACHE 4
static struct hd_satz { int aktiv; char pfad[264]; uint32_t sek; int fd[HD_CACHE]; uint32_t teil[HD_CACHE]; uint32_t groesse[HD_CACHE]; uint32_t alter[HD_CACHE]; } g_hd[6];
static uint32_t g_hd_uhr;
static uint8_t g_nul[65536];
static void hd_schliessen(int lw) {
    struct hd_satz* h = &g_hd[lw];
    for (int i = 0; i < HD_CACHE; i++) if (h->aktiv && h->fd[i] >= 0) file_close(h->fd[i]);
    h->aktiv = 0;
}
static void hd_teilpfad(const struct hd_satz* h, uint32_t teil, char* out) {
    int l = 0; while (h->pfad[l] && l < 258) { out[l] = h->pfad[l]; l++; }
    out[l++] = '.'; out[l++] = (char)('0' + (teil + 1) / 100); out[l++] = (char)('0' + ((teil + 1) / 10) % 10); out[l++] = (char)('0' + (teil + 1) % 10); out[l] = 0;
}
/* Platz im Zwischenspeicher fuer das Stueck "teil": offene Datei oder -1 (gibt es nicht und anlegen == 0 / Fehler) */
static int hd_platz(int lw, uint32_t teil, int anlegen) {
    struct hd_satz* h = &g_hd[lw];
    for (int i = 0; i < HD_CACHE; i++) if (h->fd[i] >= 0 && h->teil[i] == teil) { h->alter[i] = ++g_hd_uhr; return i; }
    char pf[270]; hd_teilpfad(h, teil, pf);
    struct dir_eintrag e; uint32_t gr = 0;
    if (file_stat(pf, &e) != 0 || (e.attribute & 0x10)) {
        if (!anlegen) return -1;
        if (file_create(pf) != 0) return -1;
    } else gr = e.groesse;
    int fd = file_open(pf); if (fd < 0) return -1;
    int v = 0;                                              /* freier oder aeltester Platz */
    for (int i = 0; i < HD_CACHE; i++) { if (h->fd[i] < 0) { v = i; break; } if (h->alter[i] < h->alter[v]) v = i; }
    if (h->fd[v] >= 0) file_close(h->fd[v]);
    h->fd[v] = fd; h->teil[v] = teil; h->groesse[v] = gr; h->alter[v] = ++g_hd_uhr;
    return v;
}
static int hd_lesen(int lw, uint32_t lba, uint32_t n, void* p) {
    struct hd_satz* h = &g_hd[lw]; uint8_t* q = (uint8_t*)p;
    if ((uint64_t)lba + n > h->sek) return 0;
    while (n > 0) {
        uint32_t teil = lba / HD_TEIL_SEK, o = lba % HD_TEIL_SEK, c = HD_TEIL_SEK - o; if (c > n) c = n;
        int pl = hd_platz(lw, teil, 0);
        uint32_t bytes = c * 512u, ab = o * 512u, da = 0;
        if (pl >= 0 && ab < h->groesse[pl]) {
            da = h->groesse[pl] - ab; if (da > bytes) da = bytes;
            if (file_seek(h->fd[pl], (int32_t)ab, 0) != 0) return 0;
            if (file_read(h->fd[pl], q, da) != (int)da) return 0;
        }
        for (uint32_t i = da; i < bytes; i++) q[i] = 0;
        q += bytes; lba += c; n -= c;
    }
    return 1;
}
static int hd_schreiben(int lw, uint32_t lba, uint32_t n, const void* p) {
    struct hd_satz* h = &g_hd[lw]; const uint8_t* q = (const uint8_t*)p;
    if ((uint64_t)lba + n > h->sek) return 0;
    while (n > 0) {
        uint32_t teil = lba / HD_TEIL_SEK, o = lba % HD_TEIL_SEK, c = HD_TEIL_SEK - o; if (c > n) c = n;
        uint32_t bytes = c * 512u, ab = o * 512u;
        int pl = hd_platz(lw, teil, 0);
        uint32_t gr = pl >= 0 ? h->groesse[pl] : 0;
        int nullen = 1; for (uint32_t i = 0; i < bytes; i += 4) if (*(const uint32_t*)(q + i)) { nullen = 0; break; }
        if (!(nullen && ab >= gr)) {                       /* Nullen hinter dem Ende muessen nicht geschrieben werden: sie lesen sich ohnehin als Null */
            if (pl < 0) pl = hd_platz(lw, teil, 1);
            if (pl < 0) return 0;
            int fd = h->fd[pl];
            if (ab > h->groesse[pl]) {                     /* Luecke bis zur Schreibstelle mit Nullen fuellen (Dateien koennen nicht ueber ihr Ende hinaus gesucht werden) */
                if (file_seek(fd, 0, 2) != 0) return 0;
                uint32_t fehlt = ab - h->groesse[pl];
                while (fehlt) { uint32_t k = fehlt > sizeof g_nul ? (uint32_t)sizeof g_nul : fehlt; if (file_write(fd, g_nul, k) != (int)k) return 0; h->groesse[pl] += k; fehlt -= k; }
            }
            if (file_seek(fd, (int32_t)ab, 0) != 0) return 0;
            if (file_write(fd, q, bytes) != (int)bytes) return 0;
            if (ab + bytes > h->groesse[pl]) h->groesse[pl] = ab + bytes;
        }
        q += bytes; lba += c; n -= c;
    }
    return 1;
}

static int vm_disk_lesen(void* h, int lw, uint32_t lba, uint32_t n, void* p) {
    if (lw >= 2 && lw <= 4 && g_hd[lw].aktiv) return hd_lesen(lw, lba, n, p);
    (void)h; if (lw < 0 || lw >= 6 || fd_lw[lw] < 0) return 0;
    if (lw == 5 && g_cd_n > 1) {                            /* CD-Abbild in Stuecken (.001, .002, ...): fuer FAT32-Laufwerke, jedes Stueck kleiner als 4 GB */
        uint8_t* q = (uint8_t*)p;
        while (n > 0) {
            uint32_t t = lba / g_cd_sek, o = lba % g_cd_sek, c = g_cd_sek - o; if (c > n) c = n;
            if (t >= (uint32_t)g_cd_n || g_cd_fd[t] < 0) return 0;
            if (file_seek64(g_cd_fd[t], (int64_t)o * 512, 0) < 0) return 0;
            if (file_read(g_cd_fd[t], q, c * 512u) != (int)(c * 512u)) return 0;
            q += c * 512u; lba += c; n -= c;
        }
        return 1;
    }
    if (file_seek64(fd_lw[lw], (int64_t)lba * 512, 0) < 0) return 0;   /* 64 Bit: auch Abbilder ueber 2/4 GB (exFAT) */
    return file_read(fd_lw[lw], p, n * 512u) == (int)(n * 512u);
}
static int vm_disk_schreiben(void* h, int lw, uint32_t lba, uint32_t n, const void* p) {
    if (lw >= 2 && lw <= 4 && g_hd[lw].aktiv) return hd_schreiben(lw, lba, n, p);
    (void)h; if (lw < 0 || lw >= 6 || fd_lw[lw] < 0) return 0;
    if (file_seek64(fd_lw[lw], (int64_t)lba * 512, 0) < 0) return 0;
    return file_write(fd_lw[lw], p, n * 512u) == (int)(n * 512u);
}
static void vm_uhrzeit(void* h, int* J, int* M, int* T, int* s, int* m, int* x) { (void)h; datum_zeit(J, M, T, s, m, x); }

static void cd_teile_zu(void) {
    for (int i = 1; i < g_cd_n; i++) if (g_cd_fd[i] >= 0) file_close(g_cd_fd[i]);
    g_cd_n = 0; g_cd_sek = 0;
}
static void lw_aus(int lw) {
    if (lw == 5) cd_teile_zu();
    if (lw >= 2 && lw <= 4) hd_schliessen(lw);
    if (fd_lw[lw] >= 0) { file_close(fd_lw[lw]); fd_lw[lw] = -1; }
    pfad_lw[lw][0] = 0; vm_pc_laufwerk_entfernen(pc, lw);
}
/* Platte aus Stuecken (.HDS) einlegen: Beschreibung lesen, Stuecke werden erst beim Zugriff geoeffnet */
static int hds_ein(int lw, const char* pfad) {
    int fd = file_open(pfad);
    if (fd < 0) { melde("Beschreibung der Platte nicht gefunden."); return 0; }
    char b[160]; int n = file_read(fd, b, sizeof b - 1); file_close(fd);
    if (n < 8) { melde("Das ist keine Plattenbeschreibung (.HDS)."); return 0; }
    b[n] = 0;
    const char* mg = "W95HDS1"; for (int i = 0; i < 7; i++) if (b[i] != mg[i]) { melde("Das ist keine Plattenbeschreibung (.HDS)."); return 0; }
    uint64_t sek = 0; int gef = 0;
    for (int i = 0; i + 9 < n; i++) if (b[i] == 'S' && b[i + 1] == 'E' && b[i + 2] == 'K' && b[i + 3] == 'T' && b[i + 4] == 'O' && b[i + 5] == 'R' && b[i + 6] == 'E' && b[i + 7] == 'N' && b[i + 8] == '=') {
        for (const char* q = b + i + 9; *q >= '0' && *q <= '9' && sek < 0x100000000ull; q++) sek = sek * 10 + (uint64_t)(*q - '0');
        gef = 1; break;
    }
    if (!gef || sek < 2048 || sek > (uint64_t)HD_TEIL_SEK * HD_TEILE_MAX || sek > 0xFFFFFFFFull) { melde("Die Plattenbeschreibung hat eine unbrauchbare Groesse."); return 0; }
    if (fd_lw[lw] >= 0) { file_close(fd_lw[lw]); fd_lw[lw] = -1; }
    hd_schliessen(lw);
    struct hd_satz* h = &g_hd[lw];
    kopie(h->pfad, pfad, sizeof h->pfad); h->sek = (uint32_t)sek;
    for (int i = 0; i < HD_CACHE; i++) { h->fd[i] = -1; h->alter[i] = 0; h->teil[i] = 0; h->groesse[i] = 0; }
    h->aktiv = 1;
    kopie(pfad_lw[lw], pfad, sizeof pfad_lw[lw]);
    vm_pc_laufwerk_setzen(pc, lw, (uint32_t)sek, 0, 0);
    meldung[0] = 0; dirty = 1;
    return 1;
}
static int lw_ein(int lw, const char* pfad) {
    struct dir_eintrag e;
    if (lw >= 2 && lw <= 4 && ende_gleich(pfad, ".HDS")) return hds_ein(lw, pfad);
    if (file_stat(pfad, &e) != 0 || (e.attribute & 0x10)) { melde("Abbild nicht gefunden."); return 0; }
    uint64_t gr = e.groesse;
    if (e.groesse == 0xFFFFFFFFu) {   /* ueber 4 GB (exFAT): die volle Groesse ueber die 64-Bit-Position */
        int t = file_open(pfad); if (t >= 0) { int64_t g = file_groesse64(t); file_close(t); if (g > 0) gr = (uint64_t)g; }
    }
    if (gr / 512u > 0xFFFFFFFFull) { melde("Abbild hat eine unbrauchbare Groesse."); return 0; }
    uint32_t sek = (uint32_t)(gr / 512u);
    int teile = 0; uint32_t gesamt = 0; int tfd[CD_TEILE_MAX];
    if (lw == 5 && ende_gleich(pfad, ".001")) {                /* Abbild in Stuecken: Name.iso.001, Name.iso.002, ... */
        if (e.groesse % 2048u || sek == 0 || e.groesse == 0xFFFFFFFFu) { melde("Das erste Stueck muss ein Vielfaches von 2048 Byte und kleiner als 4 GB sein."); return 0; }
        char nm[264]; kopie(nm, pfad, sizeof nm); int l = slen(nm);
        uint64_t tot = 0;
        for (int i = 0; i < CD_TEILE_MAX; i++) {
            nm[l - 3] = (char)('0' + (i + 1) / 100); nm[l - 2] = (char)('0' + ((i + 1) / 10) % 10); nm[l - 1] = (char)('0' + (i + 1) % 10);
            struct dir_eintrag te;
            if (file_stat(nm, &te) != 0 || (te.attribute & 0x10)) break;
            if (te.groesse == 0 || te.groesse % 512u) { melde("Ein Stueck des Abbilds hat eine unbrauchbare Groesse."); for (int k = 0; k < teile; k++) file_close(tfd[k]); return 0; }
            if (te.groesse > e.groesse) { melde("Die Stuecke des Abbilds sind unterschiedlich gross (nur das letzte darf kleiner sein)."); for (int k = 0; k < teile; k++) file_close(tfd[k]); return 0; }
            int tf = file_open(nm);
            if (tf < 0) { melde("Ein Stueck des Abbilds kann nicht geoeffnet werden."); for (int k = 0; k < teile; k++) file_close(tfd[k]); return 0; }
            tfd[teile++] = tf; tot += te.groesse;
            if (te.groesse != e.groesse) break;                /* kleineres Stueck = letztes */
        }
        if (tot / 512u > 0xFFFFFFFFu) { melde("Abbild hat eine unbrauchbare Groesse."); for (int k = 0; k < teile; k++) file_close(tfd[k]); return 0; }
        gesamt = (uint32_t)(tot / 512u);
        if (teile < 2) { for (int k = 0; k < teile; k++) file_close(tfd[k]); melde("Es wurde nur ein Stueck gefunden (.001); weitere Stuecke .002, .003 ... muessen im selben Ordner liegen."); return 0; }
        sek = gesamt;
    } else if (sek < 320) { melde("Abbild hat eine unbrauchbare Groesse."); return 0; }
    int fd;
    if (teile) { fd = tfd[0]; if (fd_lw[lw] >= 0) { file_close(fd_lw[lw]); fd_lw[lw] = -1; } cd_teile_zu();
        for (int i = 0; i < teile; i++) g_cd_fd[i] = tfd[i];
        g_cd_n = teile; g_cd_sek = (uint32_t)(e.groesse / 512u); }
    else {
        fd = file_open(pfad);
        if (fd < 0) { melde("Abbild kann nicht geoeffnet werden."); return 0; }
        if (lw == 5) cd_teile_zu();
        if (fd_lw[lw] >= 0) file_close(fd_lw[lw]);
    }
    if (lw >= 2 && lw <= 4) hd_schliessen(lw);
    fd_lw[lw] = fd; kopie(pfad_lw[lw], pfad, sizeof pfad_lw[lw]);
    int diskette = lw < 2;
    if (diskette && sek != 320 && sek != 360 && sek != 640 && sek != 720 && sek != 1440 && sek != 2400 && sek != 2880 && sek != 5760) { melde("Das ist kein Diskettenabbild (360 KB bis 2,88 MB)."); lw_aus(lw); return 0; }
    vm_pc_laufwerk_setzen(pc, lw, sek, diskette, lw == 5);
    meldung[0] = 0; dirty = 1;
    return 1;
}

/* ───────── Einstellungen ───────── */
#define DATEI_NAME "VM.TXT"
static int datenpfad_n(char* out, int max, const char* name) {
    char d[200]; int n = programm_datenordner(d, sizeof d);
    if (n <= 0) return 0;
    int q = 0; for (int i = 0; d[i] && q < max - 20; i++) out[q++] = d[i];
    out[q++] = '\\'; for (const char* f = name; *f; f++) out[q++] = *f;
    out[q] = 0; return 1;
}
static int datenpfad(char* out, int max) { return datenpfad_n(out, max, DATEI_NAME); }
/* NVRAM der Firmware (dauerhafte UEFI-Variablen, darunter die Secure-Boot-Schluessel) und Schluesseldatei */
#define NV_MAX 65536u
static uint8_t g_nv[NV_MAX]; static uint32_t g_nv_n; static int g_nv_geladen;
static uint8_t g_sbk[65536]; static uint32_t g_sbk_n;
static void nvram_laden(void) {
    if (g_nv_geladen) return;
    g_nv_geladen = 1; g_nv_n = 0;
    char pf[260]; if (!datenpfad_n(pf, sizeof pf, "NVRAM.BIN")) return;
    int fd = file_open(pf); if (fd < 0) return;
    int n = file_read(fd, g_nv, NV_MAX); file_close(fd);
    if (n > 0) g_nv_n = (uint32_t)n;
}
static void nvram_speichern(void) {
    char pf[260]; if (!datenpfad_n(pf, sizeof pf, "NVRAM.BIN")) return;
    if (file_open(pf) >= 0) file_delete(pf);
    if (g_nv_n == 0) return;
    if (file_create(pf) != 0) return;
    int fd = file_open(pf); if (fd < 0) return;
    file_write(fd, g_nv, g_nv_n); file_close(fd);
}
static void sbk_laden(void) {
    g_sbk_n = 0; if (!pfad_sb[0]) return;
    int fd = file_open(pfad_sb); if (fd < 0) return;
    int n = file_read(fd, g_sbk, sizeof g_sbk); file_close(fd);
    if (n > 0) g_sbk_n = (uint32_t)n;
}
static void einstellungen_speichern(void) {
    char pf[260]; if (!datenpfad(pf, sizeof pf)) return;
    char b[2400]; b[0] = 0;
    text_an(b, sizeof b, "A="); text_an(b, sizeof b, pfad_lw[0]); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "C="); text_an(b, sizeof b, pfad_lw[2]); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "RAM="); zahl_an(b, sizeof b, (int)g_ram_mb); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "BOOT="); text_an(b, sizeof b, boot_cfirst == 2 ? "D" : boot_cfirst ? "C" : "A"); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "D="); text_an(b, sizeof b, pfad_lw[5]); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "K="); text_an(b, sizeof b, pfad_kern); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "I="); text_an(b, sizeof b, pfad_initrd); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "LXRAM="); zahl_an(b, sizeof b, (int)g_lx_mb); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "SB="); text_an(b, sizeof b, pfad_sb); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "IDE="); text_an(b, sizeof b, g_ide ? "1" : "0"); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "TEMPO="); zahl_an(b, sizeof b, g_tempo); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "SMP="); text_an(b, sizeof b, g_smp ? "1" : "0"); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "TPM="); text_an(b, sizeof b, g_tpm ? "1" : "0"); text_an(b, sizeof b, "\r\n");
    text_an(b, sizeof b, "CMD="); text_an(b, sizeof b, lx_cmd); text_an(b, sizeof b, "\r\n");
    if (file_open(pf) >= 0) file_delete(pf);
    if (file_create(pf) != 0) return;
    int fd = file_open(pf); if (fd < 0) return;
    file_write(fd, b, (size_t)slen(b)); file_close(fd);
}
static void einstellungen_laden(void) {
    char pf[260]; if (!datenpfad(pf, sizeof pf)) return;
    int fd = file_open(pf); if (fd < 0) return;
    static char b[2400]; int n = file_read(fd, b, sizeof b - 1); file_close(fd);
    if (n <= 0) return;
    b[n] = 0;
    for (int i = 0; i < n;) {
        int e = i; while (b[e] && b[e] != '\r' && b[e] != '\n') e++;
        char z = b[e]; b[e] = 0;
        const char* l = b + i;
        if (l[0] == 'A' && l[1] == '=' && l[2]) lw_ein(0, l + 2);
        else if (l[0] == 'C' && l[1] == '=' && l[2]) lw_ein(2, l + 2);
        else if (l[0] == 'R' && l[1] == 'A' && l[2] == 'M' && l[3] == '=') { int v = 0; for (const char* p = l + 4; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0'); if (v >= 1 && v <= 64) g_ram_mb = (uint32_t)v; }
        else if (l[0] == 'B' && l[1] == 'O' && l[2] == 'O' && l[3] == 'T' && l[4] == '=') boot_cfirst = l[5] == 'D' ? 2 : l[5] == 'C' ? 1 : 0;
        else if (l[0] == 'D' && l[1] == '=' && l[2]) lw_ein(5, l + 2);
        else if (l[0] == 'K' && l[1] == '=') kopie(pfad_kern, l + 2, sizeof pfad_kern);
        else if (l[0] == 'S' && l[1] == 'B' && l[2] == '=') kopie(pfad_sb, l + 3, sizeof pfad_sb);
        else if (l[0] == 'I' && l[1] == '=') kopie(pfad_initrd, l + 2, sizeof pfad_initrd);
        else if (l[0] == 'L' && l[1] == 'X' && l[2] == 'R' && l[3] == 'A' && l[4] == 'M' && l[5] == '=') { int v = 0; for (const char* p = l + 6; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0'); if (v == 128 || v == 256 || v == 512 || v == 1024 || v == 2048 || v == 4096 || v == 8192) g_lx_mb = (uint32_t)v; }
        else if (l[0] == 'I' && l[1] == 'D' && l[2] == 'E' && l[3] == '=') g_ide = l[4] == '1';
        else if (l[0] == 'T' && l[1] == 'E' && l[2] == 'M' && l[3] == 'P' && l[4] == 'O' && l[5] == '=') g_tempo = l[6] >= '0' && l[6] <= '3' ? l[6] - '0' : 0;
        else if (l[0] == 'S' && l[1] == 'M' && l[2] == 'P' && l[3] == '=') g_smp = l[4] == '1';
        else if (l[0] == 'T' && l[1] == 'P' && l[2] == 'M' && l[3] == '=') g_tpm = l[4] == '1';
        else if (l[0] == 'C' && l[1] == 'M' && l[2] == 'D' && l[3] == '=' && l[4]) kopie(lx_cmd, l + 4, sizeof lx_cmd);
        b[e] = z; i = e; while (b[i] == '\r' || b[i] == '\n') i++;
    }
    meldung[0] = 0;
}

/* ───────── Start / Stopp ───────── */
static void boot_setzen(void) {
    static const int ord[3][3] = { {0, 2, 5}, {2, 0, 5}, {5, 2, 0} };
    for (int i = 0; i < 3; i++) pc->boot_reihenfolge[i] = ord[boot_cfirst][i];
}
static uint8_t* g_ebenen;
static void geraete_zufall(void) {                                /* TPM 2.0 anbieten und Zufallsquelle fuellen */
    uint64_t a = (uint64_t)sys_get_ticks();
    for (int i = 0; i < 4; i++) { uint64_t t = __builtin_ia32_rdtsc(); a = a * 6364136223846793005ull + t + 1442695040888963407ull; __builtin_memcpy(pc->tpm_seed + 8 * i, &a, 8); }
    pc->tpm_an = g_tpm;
}
static void maschine_starten(void) {
    if (g_ram_mb > 64) g_ram_mb = 64;
    if ((uint64_t)g_ram_mb * 1048576u > g_ram_max) g_ram_mb = (uint32_t)(g_ram_max / 1048576u);
    int d[6]; vm_laufwerk l[6];
    for (int i = 0; i < 6; i++) { l[i] = pc->lw[i]; d[i] = fd_lw[i]; }
    pc->host = 0; pc->disk_lesen = vm_disk_lesen; pc->disk_schreiben = vm_disk_schreiben; pc->uhrzeit = vm_uhrzeit; pc->schrift = vm_schrift;
    vm_pc_init(pc, g_ram, (uint64_t)g_ram_mb << 20, g_ebenen);
    pc->ide_modus = g_ide; pc->smp = g_smp; geraete_zufall();
    for (int i = 0; i < 6; i++) { pc->lw[i] = l[i]; fd_lw[i] = d[i]; }
    boot_setzen();
    vm_pc_neustart(pc);
    lx_modus = 0; uefi_lauf = 0; tempo_setzen(g_tempo);
    hw_aktiv = 0;
    laeuft_vm = 1; pausiert = 0; meldung[0] = 0; video_gezeichnet = 0; t_vm = sys_get_ticks(); dirty = 1;
    if (g_hw) {
        int r = vm_hv_start(pc, 0);
        if (r == 0) hw_aktiv = 1;
        else melde(r == -10 ? "Hardware-Beschleunigung braucht einen Kern (\"2 Kerne\" ausschalten). Die Maschine rechnet mit dem Interpreter." : "Hardware-Beschleunigung nicht moeglich. Die Maschine rechnet mit dem Interpreter.");
    }
}
static void hw_starten_nach_laden(void) {                    /* UEFI/Linux: gleiche Hardware-Beschleunigung wie beim BIOS-Start */
    vm_hv_ende();
    if (!g_hw) return;
    int r = vm_hv_start(pc, 1);
    if (r == 0) hw_aktiv = 1;
    else melde(r == -10 ? "Hardware-Beschleunigung braucht einen Kern (\"2 Kerne\" ausschalten). Die Maschine rechnet mit dem Interpreter." : "Hardware-Beschleunigung nicht moeglich. Die Maschine rechnet mit dem Interpreter.");
}
/* Stilles Protokoll der Maus-Aufrufe des Gastes: VM33.LOG im Datenordner des Programms, geschrieben beim Anhalten und Ausschalten (nur Fehlersuche, nichts davon wird angezeigt) */
static int datenpfad_n(char* out, int max, const char* name);
static void m33_protokoll(void) {
    if (!pc) return;
    static char t[3000]; t[0] = 0;
    static const char hx[] = "0123456789ABCDEF";
    #define HX4(v) do { char h4[5] = { hx[((v) >> 12) & 15], hx[((v) >> 8) & 15], hx[((v) >> 4) & 15], hx[(v) & 15], 0 }; text_an(t, sizeof t, h4); } while (0)
    uint32_t iv = (uint32_t)pc->ram[0xCC] | ((uint32_t)pc->ram[0xCD] << 8) | ((uint32_t)pc->ram[0xCE] << 16) | ((uint32_t)pc->ram[0xCF] << 24);
    text_an(t, sizeof t, "Vektor33="); { uint32_t a = iv >> 16, b = iv & 0xFFFF; HX4(a); text_an(t, sizeof t, ":"); HX4(b); }
    text_an(t, sizeof t, " Maske="); { uint32_t m = pc->m33_mask; HX4(m); }
    text_an(t, sizeof t, " Handler="); { uint32_t a = pc->m33_seg, b = pc->m33_off; HX4(a); text_an(t, sizeof t, ":"); HX4(b); }
    text_an(t, sizeof t, " Aufrufe="); { uint32_t a = (uint32_t)pc->m33_log_n; HX4(a); }
    text_an(t, sizeof t, " WirtEreignisse="); { uint32_t a = (uint32_t)pc->m33_ev_n; HX4(a); }
    text_an(t, sizeof t, " IRQ12Zustellungen="); { uint32_t a = (uint32_t)pc->m33_irq_n; HX4(a); }
    text_an(t, sizeof t, " aux="); { uint32_t a = (uint32_t)pc->aux_modus_strom; HX4(a); }
    text_an(t, sizeof t, " Vektor33Umbiegungen="); { uint32_t a = (uint32_t)pc->m33_ivt_n; HX4(a); }
    text_an(t, sizeof t, " zuletzt="); { uint32_t a = pc->m33_ivt_alt >> 16, b = pc->m33_ivt_alt & 0xFFFF; HX4(a); text_an(t, sizeof t, ":"); HX4(b); }
    text_an(t, sizeof t, "\r\nAX,BX,CX,DX davor -> AX,BX danach (alle hex, aelteste zuerst)\r\n");
    int n = pc->m33_log_n, von = n > 48 ? n - 48 : 0;
    for (int i = von; i < n; i++) {
        const uint16_t* l = pc->m33_log[i % 48];
        for (int k = 0; k < 6; k++) { uint32_t v = l[k]; HX4(v); text_an(t, sizeof t, k == 3 ? " -> " : k == 5 ? "\r\n" : " "); }
    }
    #undef HX4
    char p[260]; if (!datenpfad_n(p, sizeof p, "VM33.LOG")) return;   /* im Datenordner des installierten Programms: C:\DATEN\Virtuelle Maschine\ */
    if (file_open(p) >= 0) file_delete(p);
    if (file_create(p) != 0) return;
    int fd = file_open(p); if (fd < 0) return;
    file_write(fd, t, (size_t)slen(t)); file_close(fd);

    /* VMBIOS.LOG: INT 13h (Laufwerkszugriffe des Gastes) -- Zaehler je Funktion und die ersten fehlgeschlagenen Aufrufe */
    static char u[3500]; u[0] = 0;
    #define HXU(v) do { char h4[5] = { hx[((v) >> 12) & 15], hx[((v) >> 8) & 15], hx[((v) >> 4) & 15], hx[(v) & 15], 0 }; text_an(u, sizeof u, h4); } while (0)
    text_an(u, sizeof u, "INT 13h Aufrufe je Funktion (AH:Anzahl, hex)\r\n");
    for (int f = 0; f < 256; f++) if (pc->b13_zahl[f]) { uint32_t a = (uint32_t)f, b = pc->b13_zahl[f] & 0xFFFF, c = pc->b13_zahl[f] >> 16; text_an(u, sizeof u, "AH="); HXU(a); text_an(u, sizeof u, ":"); if (c) { HXU(c); } HXU(b); text_an(u, sizeof u, "\r\n"); }
    text_an(u, sizeof u, "Startemulation="); { uint32_t a = (uint32_t)pc->emu_aktiv, b = (uint32_t)pc->emu_lw; HXU(a); text_an(u, sizeof u, " Laufwerk="); HXU(b); }
    text_an(u, sizeof u, "\r\nFehlgeschlagene Aufrufe (die ersten 64): AX CX DX Status Laufwerk Emulation\r\n");
    for (int i = 0; i < pc->b13_n; i++) { for (int k = 0; k < 6; k++) { uint32_t v = pc->b13_log[i][k]; HXU(v); text_an(u, sizeof u, k == 5 ? "\r\n" : " "); } }
    #undef HXU
    char p2[260]; if (!datenpfad_n(p2, sizeof p2, "VMBIOS.LOG")) return;
    if (file_open(p2) >= 0) file_delete(p2);
    if (file_create(p2) != 0) return;
    int fd2 = file_open(p2); if (fd2 < 0) return;
    file_write(fd2, u, (size_t)slen(u)); file_close(fd2);
}
static void maschine_aus(void) {
    if (laeuft_vm) m33_protokoll();
    laeuft_vm = 0; pausiert = 0; dirty = 1;
    snd_zu();
    vm_hv_ende(); hw_aktiv = 0;
    if (fd_kern >= 0) { file_close(fd_kern); fd_kern = -1; }
    if (fd_initrd >= 0) { file_close(fd_initrd); fd_initrd = -1; }
}
static int lx_lies(void* h, int was, uint32_t pos, void* ziel, uint32_t n) {
    (void)h; int fd = was ? fd_initrd : fd_kern;
    if (fd < 0) return 0;
    if (file_seek64(fd, (int64_t)pos, 0) < 0) return 0;
    uint8_t* z = (uint8_t*)ziel;
    while (n) { uint32_t m = n > 65536u ? 65536u : n; if (file_read(fd, z, m) != (int)m) return 0; z += m; n -= m; }
    return 1;
}
static uint8_t* ram_besorgen(uint32_t mb) {              /* grosser Speicherblock fuer 64-Bit-Gaeste; der alte Block bleibt bis zum Programmende belegt */
    uint64_t bytes = vm_pc_puffer_bytes((uint64_t)mb << 20);          /* ab 3 GB kommt das 1-GB-Loch dazu (Gast-Adresse = Offset) */
    if (g_ram_max >= bytes) return g_ram;
    /* in Stuecken zu 128 MB anfordern (jeder Aufruf haelt den Kernel nur kurz); der Heap waechst nur nach oben, die Stuecke
     * schliessen also lueckenlos aneinander -- das wird geprueft */
    const uint64_t stueck = 128u << 20;
    uint8_t* r = 0; uint64_t da = 0;
    while (da < bytes) {
        uint64_t n = bytes - da < stueck ? bytes - da : stueck;
        uint8_t* p = (uint8_t*)sys_alloc(n / 4096u);
        if (!p) return 0;
        if (!r) r = p;
        else if (p != r + da) return 0;
        da += n;
    }
    g_ram = r; g_ram_max = bytes; return r;
}
static void linux_starten(void) {
    if (!pfad_kern[0]) { melde("Zuerst einen Linux-Kern waehlen (Kern...)."); return; }
    struct dir_eintrag e; uint32_t kl = 0, il = 0;
    if (file_stat(pfad_kern, &e) != 0 || (e.attribute & 0x10)) { melde("Kern nicht gefunden."); return; }
    kl = e.groesse;
    if (pfad_initrd[0]) { if (file_stat(pfad_initrd, &e) != 0 || (e.attribute & 0x10)) { melde("Initrd nicht gefunden."); return; } il = e.groesse; }
    if (!ram_besorgen(g_lx_mb)) { melde("Zu wenig Speicher fuer den Gast."); return; }
    if (fd_kern >= 0) file_close(fd_kern);
    if (fd_initrd >= 0) { file_close(fd_initrd); fd_initrd = -1; }
    fd_kern = file_open(pfad_kern);
    if (il) fd_initrd = file_open(pfad_initrd);
    if (fd_kern < 0 || (il && fd_initrd < 0)) { melde("Datei kann nicht geoeffnet werden."); return; }
    int d[6]; vm_laufwerk l[6];
    for (int i = 0; i < 6; i++) { l[i] = pc->lw[i]; d[i] = fd_lw[i]; }
    pc->host = 0; pc->disk_lesen = vm_disk_lesen; pc->disk_schreiben = vm_disk_schreiben; pc->uhrzeit = vm_uhrzeit; pc->schrift = vm_schrift;
    vm_pc_init(pc, g_ram, (uint64_t)g_lx_mb << 20, g_ebenen);
    pc->ide_modus = g_ide; pc->smp = g_smp; geraete_zufall();
    for (int i = 0; i < 6; i++) { pc->lw[i] = l[i]; fd_lw[i] = d[i]; }
    melde("Linux wird geladen ...");
    if (!vm_pc_linux_start(pc, lx_lies, 0, kl, il, lx_cmd)) { melde("Das ist kein startfaehiger Linux-Kern (bzImage) oder der Speicher reicht nicht."); maschine_aus(); return; }
    lx_modus = 1; uefi_lauf = 0;
    hw_aktiv = 0;
    laeuft_vm = 1; pausiert = 0; meldung[0] = 0; video_gezeichnet = 0; t_vm = sys_get_ticks(); dirty = 1;
    hw_starten_nach_laden();
    if (fd_kern >= 0) { file_close(fd_kern); fd_kern = -1; }
    if (fd_initrd >= 0) { file_close(fd_initrd); fd_initrd = -1; }
}

static void uefi_starten(void) {
    if (!ram_besorgen(g_lx_mb)) { melde("Zu wenig Speicher fuer den Gast."); return; }
    int d[6]; vm_laufwerk l[6];
    for (int i = 0; i < 6; i++) { l[i] = pc->lw[i]; d[i] = fd_lw[i]; }
    pc->host = 0; pc->disk_lesen = vm_disk_lesen; pc->disk_schreiben = vm_disk_schreiben; pc->uhrzeit = vm_uhrzeit; pc->schrift = vm_schrift;
    vm_pc_init(pc, g_ram, (uint64_t)g_lx_mb << 20, g_ebenen);
    pc->ide_modus = g_ide; pc->smp = g_smp; geraete_zufall();
    for (int i = 0; i < 6; i++) { pc->lw[i] = l[i]; fd_lw[i] = d[i]; }
    pc->uefi_modus = 1;
    nvram_laden(); sbk_laden();
    pc->nv_buf = g_nv; pc->nv_n = g_nv_n; pc->nv_neu = 0; pc->sb_bund = g_sbk_n ? g_sbk : 0; pc->sb_bund_n = g_sbk_n;
    vm_pc_neustart(pc);
    lx_modus = 0; uefi_lauf = 1;
    hw_aktiv = 0;
    laeuft_vm = 1; pausiert = 0; meldung[0] = 0; video_gezeichnet = 0; t_vm = sys_get_ticks(); dirty = 1;
    hw_starten_nach_laden();
}

static void platte_anlegen(int mb) {
    char p[260]; kopie(p, "C:\\", sizeof p);
    int gross = mb > 128;                                    /* ab 256 MB: Platte aus Stuecken (.HDS), waechst beim Beschreiben */
    int r = datei_dialog(win, cw, ch, 1, gross ? "Neue Festplatte (Beschreibung .HDS) anlegen" : "Neue Festplatte (Abbild) anlegen", gross ? "HDS" : "HDD", p);
    dirty = 1;
    if (r <= 0) return;
    if (gross) {
        int l = slen(p);
        if (!ende_gleich(p, ".HDS")) {                       /* Endung erzwingen: .HDD -> .HDS, sonst anhaengen */
            if (ende_gleich(p, ".HDD") && l >= 4) p[l - 1] = 'S'; else if (l < 255) { p[l++] = '.'; p[l++] = 'H'; p[l++] = 'D'; p[l++] = 'S'; p[l] = 0; }
        }
        if (file_open(p) >= 0) file_delete(p);
        if (file_create(p) != 0) { melde("Datei kann nicht angelegt werden."); return; }
        int fd = file_open(p); if (fd < 0) { melde("Datei kann nicht geoeffnet werden."); return; }
        char b[80]; b[0] = 0; text_an(b, sizeof b, "W95HDS1\r\nSEKTOREN=");
        uint64_t sek = (uint64_t)mb * 2048u; char t[24]; int tn = 0; while (sek > 0 && tn < 23) { t[tn++] = (char)('0' + (int)(sek % 10)); sek /= 10; }
        int bl = slen(b); while (tn > 0) b[bl++] = t[--tn]; b[bl] = 0; text_an(b, sizeof b, "\r\n");
        int w = file_write(fd, b, (size_t)slen(b)); file_close(fd);
        if (w != slen(b)) { melde("Schreibfehler (Platte voll?)."); return; }
        if (lw_ein(2, p)) { einstellungen_speichern(); melde("Neue leere Festplatte als C: eingelegt (waechst beim Beschreiben). Mit einer Start-Diskette oder einer Installations-CD einrichten."); }
        return;
    }
    if (file_open(p) >= 0) { file_delete(p); }
    if (file_create(p) != 0) { melde("Datei kann nicht angelegt werden."); return; }
    int fd = file_open(p); if (fd < 0) { melde("Datei kann nicht geoeffnet werden."); return; }
    static uint8_t nul[65536];
    uint32_t teile = (uint32_t)mb * 16u;                     /* in 64-KB-Stuecken */
    for (uint32_t i = 0; i < teile; i++) {
        if (file_write(fd, nul, sizeof nul) != (int)sizeof nul) { file_close(fd); melde("Schreibfehler (Platte voll?)."); return; }
        if ((i & 63) == 0) { char t[60]; t[0] = 0; text_an(t, sizeof t, "Lege Abbild an ... "); zahl_an(t, sizeof t, (int)(i * 100 / teile)); text_an(t, sizeof t, " %"); wg_fenster_setzen(win); gfx_fill_rect(win, 0, ch - STATUS_H, cw, STATUS_H, COLOR_GREY); wg_text(8, ch - STATUS_H + 2, t, 0); gfx_flush(); }
    }
    file_close(fd);
    if (lw_ein(2, p)) { einstellungen_speichern(); melde("Neue leere Festplatte als C: eingelegt. Mit einer Start-Diskette (FDISK, FORMAT) einrichten."); }
}

/* ───────── Tastatur ───────── */
struct frei { uint8_t sc, ext; uint64_t t; };
static struct frei frei_q[48]; static int frei_n;
static void taste_gast(int sc, int ext, int down) { vm_pc_taste(pc, sc, down, ext); }
static void taste_tippen(int sc, int ext) {
    taste_gast(sc, ext, 1);
    if (frei_n < 48) { frei_q[frei_n].sc = (uint8_t)sc; frei_q[frei_n].ext = (uint8_t)ext; frei_q[frei_n].t = sys_get_ticks() + 4; frei_n++; }
}
static void freigaben(void) {
    uint64_t jetzt = sys_get_ticks();
    for (int i = 0; i < frei_n;) {
        if (frei_q[i].t <= jetzt) { taste_gast(frei_q[i].sc, frei_q[i].ext, 0); frei_q[i] = frei_q[--frei_n]; }
        else i++;
    }
}
static void umschalter_loesen(int mod_sh, int mod_ctl, int mod_alt) {
    /* Umschalttasten gedrueckt halten, Taste tippen, loslassen */
    (void)mod_sh; (void)mod_ctl; (void)mod_alt;
}
static int suche_sc(char c, int* shift) {
    for (int i = 1; i < 0x3A; i++) if (vm_scan_normal[i] == c) { *shift = 0; return i; }
    for (int i = 1; i < 0x3A; i++) if (vm_scan_shift[i] == c) { *shift = 1; return i; }
    return 0;
}
static int latin_cp437(int c) {
    switch (c) {
    case 0xE4: return 0x84; case 0xF6: return 0x94; case 0xFC: return 0x81; case 0xC4: return 0x8E; case 0xD6: return 0x99; case 0xDC: return 0x9A;
    case 0xDF: return 0xE1; case 0xE9: return 0x82; case 0xE8: return 0x8A; case 0xE0: return 0x85; case 0xE2: return 0x83; case 0xEA: return 0x88;
    case 0xF1: return 0xA4; case 0xE7: return 0x87; case 0xA3: return 0x9C; case 0xB0: return 0xF8; case 0xB1: return 0xF1; case 0xB5: return 0xE6;
    case 0xA1: return 0xAD; case 0xBF: return 0xA8; case 0xBD: return 0xAB; case 0xBC: return 0xAC; case 0xB2: return 0xFD; case 0xF7: return 0xF6;
    }
    return 0;
}

static void gast_taste(int c, int m) {
    if (!laeuft_vm || pausiert) return;
    int strg = (m & MOD_STRG) || m_strg, sh = (m & MOD_SHIFT) || m_sh, alt = m_alt;
    int sc = 0, ext = 0, shift = 0;
    switch (c) {
    case 8: sc = 0x0E; break; case 9: sc = 0x0F; break; case 10: case 13: sc = 0x1C; break; case 27: sc = 0x01; break;
    case KEY_HOCH: sc = 0x48; ext = 1; break; case KEY_RUNTER: sc = 0x50; ext = 1; break;
    case KEY_LINKS: sc = 0x4B; ext = 1; break; case KEY_RECHTS: sc = 0x4D; ext = 1; break;
    case KEY_POS1: sc = 0x47; ext = 1; break; case KEY_ENDE: sc = 0x4F; ext = 1; break;
    case KEY_EINFG: sc = 0x52; ext = 1; break; case KEY_ENTF: sc = 0x53; ext = 1; break;
    case 0x0B: sc = 0x49; ext = 1; break; case 0x0C: sc = 0x51; ext = 1; break;
    default: break;
    }
    if (!sc && c >= KEY_F1 && c <= KEY_F12) { int n = c - KEY_F1; sc = n < 10 ? 0x3B + n : 0x57 + (n - 10); }
    if (!sc && c >= 1 && c <= 26 && c != 8 && c != 9 && c != 10 && c != 13) { sc = suche_sc((char)('a' + c - 1), &shift); strg = 1; shift = 0; }
    if (!sc && c >= 0x20 && c < 0x7F) { sc = suche_sc((char)c, &shift); if (shift) sh = 1; if (strg && c >= 'A' && c <= 'Z') { sc = suche_sc((char)(c + 32), &shift); shift = 0; } }
    if (!sc) {
        int a = latin_cp437(c);
        if (a) vm_kbd_puffer_ein(pc, (uint8_t)a, 0);
        return;
    }
    if (strg) taste_gast(0x1D, 0, 1);
    if (alt) taste_gast(0x38, 0, 1);
    if (sh) taste_gast(0x2A, 0, 1);
    taste_tippen(sc, ext);
    /* Umschalttasten erst nach der Haltezeit loslassen (gleiche Warteschlange) */
    if (frei_n < 46) {
        uint64_t t = sys_get_ticks() + 6;
        if (sh) { frei_q[frei_n].sc = 0x2A; frei_q[frei_n].ext = 0; frei_q[frei_n].t = t; frei_n++; }
        if (alt) { frei_q[frei_n].sc = 0x38; frei_q[frei_n].ext = 0; frei_q[frei_n].t = t; frei_n++; }
        if (strg) { frei_q[frei_n].sc = 0x1D; frei_q[frei_n].ext = 0; frei_q[frei_n].t = t; frei_n++; }
    }
    m_strg = m_alt = m_sh = 0; dirty = 1;
    (void)umschalter_loesen;
}
static void strg_alt_entf(void) {
    if (!laeuft_vm) return;
    taste_gast(0x1D, 0, 1); taste_gast(0x38, 0, 1); taste_gast(0x53, 1, 1);
    taste_gast(0x53, 1, 0); taste_gast(0x38, 0, 0); taste_gast(0x1D, 0, 0);
}

/* ───────── Anzeige ───────── */
static int geometrie(void) {
    win_groesse(win, &cw, &ch);
    return 0;
}

static const uint8_t pfeil[12] = { 0x80, 0xC0, 0xE0, 0xF0, 0xF8, 0xFC, 0xFE, 0xF8, 0xD8, 0x0C, 0x0C, 0x00 };
static void zeiger_ueberlagern(void) {
    if (pc->maus_sichtbar <= 0 || pc->aux_modus_strom) return;
    int vx = pc->maus_x, vy = pc->maus_y;
    {   /* Lage im Bereich des Treibers (07h/08h) -> Bildpunkte des Wirts (640 x 200 bzw. Bildhoehe) */
        int bw = pc->maus_max_x - pc->maus_min_x, bh = pc->maus_max_y - pc->maus_min_y;
        int hw = pc->maus_host_w > 1 ? pc->maus_host_w : 640, hh = pc->maus_host_h > 1 ? pc->maus_host_h : 200;
        vx = bw > 0 ? (int)((int64_t)(pc->maus_x - pc->maus_min_x) * (hw - 1) / bw) : 0;
        vy = bh > 0 ? (int)((int64_t)(pc->maus_y - pc->maus_min_y) * (hh - 1) / bh) : 0;
        if (hw != 640) vx = vx * 640 / hw;            /* der Rest der Funktion rechnet im 640-Raum */
    }
    int text = (pc->ac[0x10] & 1) == 0;
    if (text) {
        int cols = g_bw / (pc->seq[1] & 1 ? 8 : 9), zh = (pc->crtc[9] & 0x1F) + 1;
        int zb = (pc->seq[1] & 1) ? 8 : 9;
        int px = vx * g_bw / 640, py = vy * g_bh / 200;
        int cx = px / zb, cy = py / zh;
        if (cx < 0 || cx >= cols) return;
        for (int y = 0; y < zh; y++) for (int x = 0; x < zb; x++) {
            int yy = cy * zh + y, xx = cx * zb + x;
            if (yy < g_bh && xx < g_bw) gbuf[yy * g_bw + xx] ^= 0x00FFFFFFu;
        }
    } else {
        int px = vx * g_bw / 640, py = g_bh <= 200 ? vy : (g_bh == 400 ? vy * 2 : vy);
        if (g_bw < 640) px = vx * g_bw / 640;
        for (int y = 0; y < 12; y++) for (int x = 0; x < 8; x++) {
            int xx = px + x, yy = py + y;
            if (xx < 0 || yy < 0 || xx >= g_bw || yy >= g_bh) continue;
            if ((pfeil[y] >> (7 - x)) & 1) gbuf[yy * g_bw + xx] = 0x00FFFFFFu;
            else if (x > 0 && ((pfeil[y] >> (8 - x)) & 1)) gbuf[yy * g_bw + xx] = 0;
        }
    }
}

/* ───────── Tempo ───────── */
static uint32_t tempo_grenze(void) { return g_tempo == 1 ? 120000u : g_tempo == 2 ? 250000u : g_tempo == 3 ? 4000000u : 60000u; }
static void tempo_setzen(int t) {
    g_tempo = t;
    g_rate = t == 3 ? 250000u : tempo_grenze();       /* "so schnell wie moeglich" misst sich von hier aus ein */
    g_mess_t = 0; g_mips = 0;
}
/* Ein Schub im Interpreter. dt = seit dem letzten Schub vergangene Ticks (1..6). */
static void tempo_laufen(uint32_t dt) {
    pc->pit_je_befehl_16 = 781943104u / g_rate;       /* (1193182 Hz / 100) * 65536 / Befehle je Tick */
    uint32_t vorher = (uint32_t)pc->befehle;
    if (g_tempo == 3) {                               /* bis zum naechsten Tick rechnen */
        uint64_t t0 = sys_get_ticks(); uint32_t lief = 0, soll = g_rate * dt;
        do { lief += (uint32_t)vm_pc_laufen(pc, 10000u); } while (!pc->warte && !pc->aus_angefordert && !pc->cpu.shutdown && sys_get_ticks() == t0);
        if (pc->warte && lief < soll) { vm_pc_laufen(pc, soll - lief); pc->warte = 1; }   /* Gast wartet: restliche Gastzeit verstreichen lassen */
    } else vm_pc_laufen(pc, g_rate * dt);
    /* Messen ueber 200 ms: was wirklich je Tick lief (inklusive Zeichnen), danach die Gast-Uhr ausrichten */
    uint64_t jetzt = sys_get_ticks();
    if (!g_mess_t) { g_mess_t = jetzt; g_mess_n = 0; g_mess_warte = 0; return; }
    g_mess_n += (uint32_t)pc->befehle - vorher;
    if (pc->warte) g_mess_warte = 1;
    uint32_t dauer = (uint32_t)(jetzt - g_mess_t);
    if (dauer < 20) return;
    uint32_t je_tick = g_mess_n / dauer;
    g_mips = je_tick / 10000u;
    if (g_tempo == 3 && !g_mess_warte) {             /* in Wartezeiten sagt die Messung nichts ueber das Tempo */
        uint32_t r = (g_rate + je_tick) / 2u;
        g_rate = r < 10000u ? 10000u : r > tempo_grenze() ? tempo_grenze() : r;
    }
    g_mess_t = jetzt; g_mess_n = 0; g_mess_warte = 0;
}
static const char* const TEMPO_TEXT[4] = { "6 MIPS (wie bisher)", "12 MIPS", "25 MIPS", "So schnell wie moeglich" };
#define TEMPO_X 16
#define TEMPO_Y(i) (v_y + 40 + (i) * 20)
static void tempo_zeichnen(void) {
    wg_text(TEMPO_X, v_y + 16, "Tempo des Interpreters (DOS/BIOS-Start)", 0);
    for (int i = 0; i < 4; i++) wg_punkt(TEMPO_X, TEMPO_Y(i), TEMPO_TEXT[i], g_tempo == i, 1);
    wg_text(TEMPO_X, TEMPO_Y(4) + 8, "Alte DOS-Spiele koennen bei hoeherem Tempo zu schnell laufen.", 1);
    wg_text(TEMPO_X, TEMPO_Y(4) + 24, "Mit Hardware-Beschleunigung hat die Auswahl keine Wirkung.", 1);
    if (laeuft_vm && !hw_aktiv && g_mips) {
        char z[12]; z[0] = 0; zahl_an(z, sizeof z, (int)g_mips);
        wg_text(TEMPO_X + 240, TEMPO_Y(0), "Zuletzt erreicht (MIPS):", 0); gfx_fill_rect(win, TEMPO_X + 240, TEMPO_Y(1), 80, 16, COLOR_GREY); wg_text(TEMPO_X + 240, TEMPO_Y(1), z, 0);
    }
    wg_knopf(TEMPO_X, TEMPO_Y(6) + 8, 96, WG_KNOPF_H, "Schliessen", 0, 1);
}
static void tempo_klick(int x, int y) {
    wg_fenster_setzen(win);
    for (int i = 0; i < 4; i++) if (wg_punkt_getroffen(TEMPO_X, TEMPO_Y(i), TEMPO_TEXT[i], x, y)) { tempo_setzen(i); einstellungen_speichern(); dirty = 1; }
    if (wg_knopf_getroffen(TEMPO_X, TEMPO_Y(6) + 8, 96, WG_KNOPF_H, x, y)) { g_tempo_an = 0; video_gezeichnet = 0; dirty = 1; }
}

/* Hardware-Virtualisierung: Abfrage und Bericht (schaltet nichts ein) */
static struct virt_info g_vi; static int g_vi_an;
static struct virt_test_bericht g_vt; static int g_vt_an;
static const char* ja_nein(int b) { return b ? "ja" : "nein"; }
static void virt_bericht_zeichnen(int y0) {
    char t[200]; int y = y0;
    wg_text(16, y, "Hardware-Virtualisierung (nur Abfrage, es wird nichts eingeschaltet)", 0); y += 24;
    t[0] = 0; text_an(t, sizeof t, "Prozessor: "); text_an(t, sizeof t, g_vi.name[0] ? g_vi.name : "unbekannt"); wg_text(16, y, t, 0); y += 16;
    t[0] = 0; text_an(t, sizeof t, "Hersteller: "); text_an(t, sizeof t, g_vi.hersteller == 1 ? "Intel (VT-x)" : g_vi.hersteller == 2 ? "AMD (AMD-V / SVM)" : "unbekannt"); wg_text(16, y, t, 0); y += 16;
    const char* st = g_vi.status == 0 ? "nicht unterstuetzt" : g_vi.status == 1 ? "vom BIOS abgeschaltet oder gesperrt" : g_vi.status == 2 ? "verfuegbar" : "schon von einem anderen Programm eingeschaltet";
    t[0] = 0; text_an(t, sizeof t, "Zustand: "); text_an(t, sizeof t, st); wg_text(16, y, t, 0); y += 16;
    if (g_vi.status != 0) {
        t[0] = 0; text_an(t, sizeof t, g_vi.hersteller == 2 ? "Verschachtelte Seitentabellen (NPT): " : "Verschachtelte Seitentabellen (EPT): "); text_an(t, sizeof t, ja_nein(g_vi.flags & VIRT_F_GESCHACHTELT_SEITEN)); wg_text(16, y, t, 0); y += 16;
        t[0] = 0; text_an(t, sizeof t, g_vi.hersteller == 2 ? "Gast im Real Mode ohne Zusatz: " : "Gast im Real Mode (Unrestricted Guest): "); text_an(t, sizeof t, ja_nein(g_vi.flags & VIRT_F_UNRESTRICTED)); wg_text(16, y, t, 0); y += 16;
        t[0] = 0; text_an(t, sizeof t, g_vi.hersteller == 2 ? "Mehrere Adressraum-Kennungen (ASID): " : "Adressraum-Kennungen (VPID): "); text_an(t, sizeof t, ja_nein(g_vi.flags & VIRT_F_VPID_ASID)); wg_text(16, y, t, 0); y += 16;
        if (g_vi.hersteller == 1) {
            t[0] = 0; text_an(t, sizeof t, "EPT mit 2-MB-Seiten: "); text_an(t, sizeof t, ja_nein(g_vi.flags & VIRT_F_EPT_2M)); text_an(t, sizeof t, ", 1-GB-Seiten: "); text_an(t, sizeof t, ja_nein(g_vi.flags & VIRT_F_EPT_1G)); wg_text(16, y, t, 0); y += 16;
            t[0] = 0; text_an(t, sizeof t, "Feature-Control im BIOS noch nicht gesperrt: "); text_an(t, sizeof t, ja_nein(g_vi.flags & VIRT_F_SPERRE_OFFEN)); wg_text(16, y, t, 0); y += 16;
        } else if (g_vi.hersteller == 2) {
            t[0] = 0; text_an(t, sizeof t, "SVM-Revision "); zahl_an(t, sizeof t, (int)g_vi.svm_rev); text_an(t, sizeof t, ", ASIDs "); zahl_an(t, sizeof t, (int)g_vi.svm_asids); text_an(t, sizeof t, ", NRIPS: "); text_an(t, sizeof t, ja_nein(g_vi.flags & VIRT_F_NRIPS)); wg_text(16, y, t, 0); y += 16;
        }
    }
    t[0] = 0; text_an(t, sizeof t, "Win95OS laeuft selbst in einer virtuellen Maschine: "); text_an(t, sizeof t, ja_nein(g_vi.unter_hypervisor)); wg_text(16, y, t, 0); y += 16;
    if (g_vi.unter_hypervisor) { wg_text(16, y, "Dann muss der Wirt verschachtelte Virtualisierung anbieten, damit die Werte oben stimmen.", 0); y += 16; }
    y += 8;
    wg_text(16, y, "Die VM nutzt die Hardware-Virtualisierung noch nicht: Sie rechnet weiter mit dem eingebauten Interpreter.", 0); y += 16;
    wg_text(16, y, "Zum Schliessen dieser Anzeige: ein anderer Knopf oder Start.", 0);
}
/* Gast-Test (Stufe 1): Bericht des Kernels, Zeile fuer Zeile */
static void virt_test_zeichnen(int y0) {
    int y = y0;
    wg_text(16, y, "Gast-Test mit AMD-V (Stufe 1): winziger 16-Bit-Gast, ein paar Anweisungen, danach wird alles wieder ausgeschaltet", 0); y += 24;
    char z[160]; int n = 0;
    for (int i = 0; g_vt.text[i] && y < ch - STATUS_H - 16; i++) {
        if (g_vt.text[i] == '\n' || n >= (int)sizeof z - 1) { z[n] = 0; wg_text(16, y, z, 0); y += 16; n = 0; if (g_vt.text[i] != '\n') z[n++] = g_vt.text[i]; }
        else z[n++] = g_vt.text[i];
    }
    if (n > 0) { z[n] = 0; wg_text(16, y, z, 0); y += 16; }
    y += 8;
    wg_text(16, y, "Die VM rechnet weiterhin mit dem eingebauten Interpreter; dieser Test ist nur der erste Schritt zur Hardware-Virtualisierung.", 0); y += 16;
    wg_text(16, y, "Auf echter Hardware noch nicht erprobt. Zum Schliessen dieser Anzeige: ein anderer Knopf oder Start.", 0);
}
static void bild_zeichnen(int voll) {
    int ah = ch - v_y - STATUS_H, aw = cw;
    if (ah < 16 || aw < 16) return;
    wg_fenster_setzen(win);
    if (g_tempo_an) { if (voll) { gfx_fill_rect(win, 0, v_y, aw, ah, COLOR_GREY); tempo_zeichnen(); } return; }
    if (voll) gfx_fill_rect(win, 0, v_y, aw, ah, COLOR_DARK_GREY);
    int bw = 0, bh = 0;
    if (!laeuft_vm || !vm_pc_bild(pc, gbuf, GBUF_B * GBUF_H, &bw, &bh) || bw <= 0) {
        if (voll || !laeuft_vm) {
            gfx_fill_rect(win, 0, v_y, aw, ah, COLOR_DARK_GREY);
            if (g_vi_an && !laeuft_vm) { virt_bericht_zeichnen(v_y + 16); return; }
            if (g_vt_an && !laeuft_vm) { virt_test_zeichnen(v_y + 16); return; }
            wg_text(16, v_y + 16, laeuft_vm ? "Bildschirm ist aus oder im nicht unterstuetzten Modus." : "Maschine ist aus. Start: Knopf \"Start\".", 0);
            if (!laeuft_vm) {
                wg_text(16, v_y + 40, "1. Diskettenabbild (A:) und/oder Festplattenabbild (C:) waehlen.", 0);
                wg_text(16, v_y + 56, "2. \"Start\" druecken. Taste und Maus gehen dann an den Gast.", 0);
                wg_text(16, v_y + 80, "Real Mode (DOS, FreeDOS, Boot-Sektoren). Windows ab 3.1 laeuft nicht.", 1);
            }
        }
        return;
    }
    g_bw = bw; g_bh = bh;
    zeiger_ueberlagern();
    int s256;
    if (fit) {
        int sx = aw * 256 / bw, sy = ah * 256 / bh;
        s256 = sx < sy ? sx : sy;
        if (s256 >= 512) s256 &= ~255;
        if (s256 < 64) s256 = 64;
    } else s256 = 256;
    int dw = bw * s256 / 256, dh = bh * s256 / 256;
    if (dw > aw) dw = aw;
    if (dh > ah) dh = ah;
    if (dw > SBUF_B) dw = SBUF_B;
    if (dh > SBUF_H) dh = SBUF_H;
    int ox = (aw - dw) / 2, oy = v_y + (ah - dh) / 2;
    if (voll || d_dw != dw || d_dh != dh || d_ox != ox || d_oy != oy) gfx_fill_rect(win, 0, v_y, aw, ah, COLOR_DARK_GREY);
    d_ox = ox; d_oy = oy; d_dw = dw; d_dh = dh;
    for (int x = 0; x < dw; x++) xmap[x] = (uint16_t)((uint32_t)x * 256u / (uint32_t)s256);
    for (int y = 0; y < dh; y++) {
        int sy = y * 256 / s256; if (sy >= bh) sy = bh - 1;
        const uint32_t* q = gbuf + sy * bw; uint32_t* z = sbuf + y * dw;
        for (int x = 0; x < dw; x++) { int sx = xmap[x]; z[x] = q[sx < bw ? sx : bw - 1]; }
    }
    gfx_blit(win, ox, oy, dw, dh, sbuf);
}

static void status_zeichnen(void) {
    wg_fenster_setzen(win);
    gfx_fill_rect(win, 0, ch - STATUS_H, cw, STATUS_H, COLOR_GREY);
    gfx_draw_line(win, 0, ch - STATUS_H, cw - 1, ch - STATUS_H, COLOR_DARK_GREY);
    char t[200]; t[0] = 0;
    if (meldung[0]) text_an(t, sizeof t, meldung);
    else {
        text_an(t, sizeof t, laeuft_vm ? (pausiert ? "Pause" : "Laeuft") : "Aus");
        text_an(t, sizeof t, "  |  RAM "); zahl_an(t, sizeof t, (int)g_ram_mb); text_an(t, sizeof t, " MB");
        text_an(t, sizeof t, "  |  A: "); { const char* p = pfad_lw[0]; int n = slen(p), s = n; while (s > 0 && p[s - 1] != '\\') s--; text_an(t, sizeof t, n ? p + s : "-"); }
        text_an(t, sizeof t, "  C: "); { const char* p = pfad_lw[2]; int n = slen(p), s = n; while (s > 0 && p[s - 1] != '\\') s--; text_an(t, sizeof t, n ? p + s : "-"); }
        text_an(t, sizeof t, boot_cfirst == 2 ? "  |  Start: CD, C, A" : boot_cfirst ? "  |  Start: C, A, CD" : "  |  Start: A, C, CD");
        if (hw_aktiv && laeuft_vm) { text_an(t, sizeof t, "  |  Hardware, Austritte "); zahl_an(t, sizeof t, (int)(g_hv_n_emul > 2000000000u ? 2000000000u : g_hv_n_emul)); }
        if (uefi_lauf && laeuft_vm) { text_an(t, sizeof t, "  |  UEFI ("); zahl_an(t, sizeof t, (int)g_lx_mb); text_an(t, sizeof t, " MB)"); if (pc->uefi.sb_an) text_an(t, sizeof t, ", Secure Boot an"); }
        if (pfad_kern[0]) { text_an(t, sizeof t, "  |  Kern: "); const char* p = pfad_kern; int n = slen(p), q = n; while (q > 0 && p[q - 1] != '\\') q--; text_an(t, sizeof t, p + q); text_an(t, sizeof t, " ("); zahl_an(t, sizeof t, (int)g_lx_mb); text_an(t, sizeof t, " MB)"); }
        if (m_strg || m_alt || m_sh) { text_an(t, sizeof t, "  |  "); if (m_strg) text_an(t, sizeof t, "Strg "); if (m_alt) text_an(t, sizeof t, "Alt "); if (m_sh) text_an(t, sizeof t, "Umsch"); }
    }
    wg_text(6, ch - STATUS_H + 2, t, 0);
}

/* ───────── Bedienleiste ───────── */
enum { A_TEMPO = 982, A_HW = 983, A_VIRTTEST2 = 984, A_VIRTTEST = 985, A_VIRT = 986, A_TPM = 987, A_SBK = 988, A_SBRESET, A_IDE = 990, A_SMP, A_START = 1001, A_PAUSE, A_AUS, A_ADISK, A_AEJECT, A_CDISK, A_CEJECT, A_NEU16, A_NEU128, A_NEU2G, A_NEU20G, A_NEU40G, A_NEU80G, A_RAM, A_BOOT, A_DCD, A_DEJECT, A_KERN, A_INITRD, A_INITRD0, A_LXRAM, A_LINUX, A_UEFI, A_SAE, A_STRG, A_ALT, A_SH, A_FIT };
static int a_lauf(void) { return laeuft_vm; }
static int a_an_pause(void) { return pausiert; }
static int an_strg(void) { return m_strg; }
static int an_alt(void) { return m_alt; }
static int an_sh(void) { return m_sh; }
static int an_fit(void) { return fit; }
static int an_boot(void) { return boot_cfirst; }
static int an_ide(void) { return g_ide; }
static int an_smp(void) { return g_smp; }
static int an_hw(void) { return g_hw; }
static int an_tempo(void) { return g_tempo_an; }
static int an_tpm(void) { return g_tpm; }
static const lk_t K[] = {
    { "Start", A_START, 0, 0, 0 },
    { "Tempo...", A_TEMPO, 0, an_tempo, 0 },
    { "Pause", A_PAUSE, 0, a_an_pause, a_lauf },
    { "Aus", A_AUS, 0, 0, a_lauf },
    LK_TRENNER,
    { "A: einlegen", A_ADISK, 0, 0, 0 },
    { "A: leer", A_AEJECT, 0, 0, 0 },
    { "C: einlegen", A_CDISK, 0, 0, 0 },
    { "C: leer", A_CEJECT, 0, 0, 0 },
    { "Neue Platte 16 MB", A_NEU16, 0, 0, 0 },
    { "128 MB", A_NEU128, 0, 0, 0 },
    { "2 GB", A_NEU2G, 0, 0, 0 },
    { "20 GB", A_NEU20G, 0, 0, 0 },
    { "40 GB", A_NEU40G, 0, 0, 0 },
    { "80 GB", A_NEU80G, 0, 0, 0 },
    LK_TRENNER,
    { "RAM", A_RAM, 0, 0, 0 },
    LK_TRENNER,
    { "CD einlegen", A_DCD, 0, 0, 0 },
    { "CD leer", A_DEJECT, 0, 0, 0 },
    { "Linux-Kern...", A_KERN, 0, 0, 0 },
    { "Initrd...", A_INITRD, 0, 0, 0 },
    { "Initrd leer", A_INITRD0, 0, 0, 0 },
    { "Gast-RAM (64 Bit)", A_LXRAM, 0, 0, 0 },
    { "Linux starten", A_LINUX, 0, 0, 0 },
    { "UEFI starten", A_UEFI, 0, 0, 0 },
    LK_TRENNER,
    { "Startreihenfolge", A_BOOT, 0, an_boot, 0 },
    { "Secure-Boot-Schluessel...", A_SBK, 0, 0, 0 },
    { "Secure Boot zuruecksetzen", A_SBRESET, 0, 0, 0 },
    { "IDE statt AHCI", A_IDE, 0, an_ide, 0 },
    { "2 Kerne", A_SMP, 0, an_smp, 0 },
    { "TPM 2.0", A_TPM, 0, an_tpm, 0 },
    { "Hardware-Virtualisierung pruefen", A_VIRT, 0, 0, 0 },
    { "Gast-Test (AMD-V)", A_VIRTTEST, 0, 0, 0 },
    { "Gast-Test 2 (Speicher, Austritte)", A_VIRTTEST2, 0, 0, 0 },
    { "Hardware-Beschleunigung (Test)", A_HW, 0, an_hw, 0 },
    LK_TRENNER,
    { "Strg+Alt+Entf", A_SAE, 0, 0, a_lauf },
    { "Strg", A_STRG, 0, an_strg, a_lauf }, { "Alt", A_ALT, 0, an_alt, a_lauf }, { "Umsch", A_SH, 0, an_sh, a_lauf },
    LK_TRENNER,
    { "Anpassen", A_FIT, 0, an_fit, 0 },
};

static void alles_zeichnen(int voll) {
    wg_fenster_setzen(win);
    if (voll) { geometrie(); v_y = leiste_hoehe(K, LK_N(K), cw); leiste_zeichnen(win, K, LK_N(K), cw); }
    bild_zeichnen(voll);
    status_zeichnen();
    gfx_flush();
}

static void abbild_waehlen(int lw) {
    char p[260]; kopie(p, pfad_lw[lw][0] ? pfad_lw[lw] : "C:\\", sizeof p);
    int r = datei_dialog(win, cw, ch, 0, lw < 2 ? "Diskettenabbild einlegen" : "Festplattenabbild einlegen", lw < 2 ? "IMA;IMG;FLP;VFD" : "HDD;HDS;IMG;IMA", p);
    dirty = 1;
    if (r > 0 && lw_ein(lw, p)) einstellungen_speichern();
}

static void aktion(int c) {
    if (c != A_VIRT && c != A_VIRTTEST && c != A_VIRTTEST2) { g_vi_an = 0; g_vt_an = 0; }
    if (c == A_TEMPO) { g_tempo_an = !g_tempo_an; video_gezeichnet = 0; dirty = 1; return; }
    g_tempo_an = 0;
    switch (c) {
    case A_START: maschine_starten(); break;
    case A_PAUSE: if (laeuft_vm) { if (!pausiert) m33_protokoll(); pausiert = !pausiert; t_vm = sys_get_ticks(); dirty = 1; } break;
    case A_AUS: maschine_aus(); break;
    case A_ADISK: abbild_waehlen(0); break;
    case A_AEJECT: lw_aus(0); einstellungen_speichern(); dirty = 1; break;
    case A_CDISK: abbild_waehlen(2); break;
    case A_CEJECT: lw_aus(2); einstellungen_speichern(); dirty = 1; break;
    case A_NEU16: platte_anlegen(16); break;
    case A_NEU128: platte_anlegen(128); break;
    case A_NEU2G: platte_anlegen(2048); break;
    case A_NEU20G: platte_anlegen(20480); break;
    case A_NEU40G: platte_anlegen(40960); break;
    case A_NEU80G: platte_anlegen(81920); break;
    case A_RAM: { uint32_t n = g_ram_mb * 2; if ((uint64_t)n * 1048576u > g_ram_max || n > 64) n = 1; g_ram_mb = n; einstellungen_speichern(); melde(laeuft_vm ? "RAM-Groesse gilt ab dem naechsten Start." : "RAM-Groesse eingestellt."); } break;
    case A_DCD: { char p[260]; kopie(p, pfad_lw[5][0] ? pfad_lw[5] : "C:\\", sizeof p); int r = datei_dialog(win, cw, ch, 0, "CD-Abbild einlegen", "ISO;IMG;001", p); dirty = 1; if (r > 0 && lw_ein(5, p)) { pc->cd_wechsel = 1; einstellungen_speichern(); } } break;
    case A_DEJECT: lw_aus(5); pc->cd_wechsel = 1; einstellungen_speichern(); dirty = 1; break;
    case A_KERN: { char p[260]; kopie(p, pfad_kern[0] ? pfad_kern : "C:\\", sizeof p); int r = datei_dialog(win, cw, ch, 0, "Linux-Kern (bzImage) waehlen", 0, p); dirty = 1; if (r > 0) { kopie(pfad_kern, p, sizeof pfad_kern); einstellungen_speichern(); } } break;
    case A_INITRD: { char p[260]; kopie(p, pfad_initrd[0] ? pfad_initrd : (pfad_kern[0] ? pfad_kern : "C:\\"), sizeof p); int r = datei_dialog(win, cw, ch, 0, "Initrd (Start-Dateisystem) waehlen", 0, p); dirty = 1; if (r > 0) { kopie(pfad_initrd, p, sizeof pfad_initrd); einstellungen_speichern(); } } break;
    case A_INITRD0: pfad_initrd[0] = 0; einstellungen_speichern(); dirty = 1; break;
    case A_LXRAM: g_lx_mb = g_lx_mb == 128 ? 256 : g_lx_mb == 256 ? 512 : g_lx_mb == 512 ? 1024 : g_lx_mb == 1024 ? 2048 : g_lx_mb == 2048 ? 4096 : g_lx_mb == 4096 ? 8192 : 128; einstellungen_speichern(); { char t[96]; t[0] = 0; text_an(t, sizeof t, "Gast-RAM: "); zahl_an(t, sizeof t, (int)g_lx_mb); text_an(t, sizeof t, " MB (gilt beim naechsten Linux-/UEFI-Start)."); melde(t); } break;
    case A_LINUX: linux_starten(); break;
    case A_UEFI: uefi_starten(); break;
    case A_SBK: { char p[260]; kopie(p, pfad_sb[0] ? pfad_sb : "C:\\", sizeof p); int r = datei_dialog(win, cw, ch, 0, "Secure-Boot-Schluesseldatei waehlen (sbkeys.py)", "SBK", p); dirty = 1;
        if (r > 0) { int fd = file_open(p); uint8_t k[8]; int n = fd >= 0 ? file_read(fd, k, 8) : -1; if (fd >= 0) file_close(fd);
            if (n == 8 && k[0] == 'W' && k[1] == '9' && k[2] == '5' && k[3] == 'S' && k[4] == 'B' && k[5] == 'K' && k[6] == '0' && k[7] == '1') { kopie(pfad_sb, p, sizeof pfad_sb); einstellungen_speichern(); melde("Schluesseldatei gewaehlt. Sie wird beim naechsten UEFI-Start eingetragen, wenn noch kein Plattformschluessel vorhanden ist."); }
            else melde("Das ist keine Secure-Boot-Schluesseldatei (Format W95SBK01)."); } } break;
    case A_SBRESET: g_nv_geladen = 1; g_nv_n = 0; pc->nv_n = 0; nvram_speichern(); melde("Firmware-Speicher geloescht: Schluessel und UEFI-Variablen sind beim naechsten UEFI-Start wieder leer bzw. aus der Schluesseldatei."); dirty = 1; break;
    case A_IDE: g_ide = !g_ide; einstellungen_speichern(); melde("Festplattentyp gilt ab dem naechsten Start."); dirty = 1; break;
    case A_VIRTTEST2: {
        if (laeuft_vm) { melde("Der Gast-Test laeuft nur bei ausgeschalteter Maschine."); break; }
        static char st[1200]; st[0] = 0;
        int r = hv_aufruf(HV_BEFEHL_SELBSTTEST, st, sizeof st);
        if (r == -2) { melde("Hardware-Virtualisierung steht nicht zur Verfuegung (AMD-V oder Intel VT-x mit EPT und Unrestricted Guest noetig; im BIOS abgeschaltet oder schon belegt)."); break; }
        if (r < 0) { melde("Der Gast-Test ist nicht moeglich (Gast-Test 2 laeuft schon oder Fehler im Systemaufruf)."); break; }
        { int i = 0; while (st[i] && i < (int)sizeof g_vt.text - 1) { g_vt.text[i] = st[i]; i++; } g_vt.text[i] = 0; }
        g_vt_an = 1; g_vi_an = 0; meldung[0] = 0; dirty = 1; break;
    }
    case A_HW: {
        if (laeuft_vm) { melde("Die Hardware-Beschleunigung gilt ab dem naechsten Start der Maschine."); }
        if (!g_hw && hv_aufruf(HV_BEFEHL_PRUEFEN, 0, 0) != 1) { melde("Hardware-Virtualisierung steht nicht zur Verfuegung (AMD-V oder Intel VT-x mit EPT und Unrestricted Guest noetig; im BIOS abgeschaltet oder schon belegt)."); break; }
        g_hw = !g_hw;
        if (!laeuft_vm) melde(g_hw ? "Hardware-Beschleunigung an (Test): gilt beim naechsten Start (DOS/BIOS, UEFI, Linux; ein Kern). Nicht auf echter Hardware erprobt." : "Hardware-Beschleunigung aus: die Maschine rechnet mit dem Interpreter.");
        dirty = 1; break;
    }
    case A_VIRTTEST: {
        if (laeuft_vm) { melde("Der Gast-Test laeuft nur bei ausgeschalteter Maschine."); break; }
        if (virt_test(&g_vt) != 0) { melde("Der Gast-Test ist fehlgeschlagen (Systemaufruf)."); break; }
        g_vt_an = 1; g_vi_an = 0; meldung[0] = 0; dirty = 1; break;
    }
    case A_VIRT: {
        if (virt_info(&g_vi) != 0) { melde("Die Abfrage der Hardware-Virtualisierung ist fehlgeschlagen."); break; }
        const char* st = g_vi.status == 0 ? "nicht unterstuetzt" : g_vi.status == 1 ? "vom BIOS abgeschaltet" : g_vi.status == 2 ? "verfuegbar" : "schon belegt";
        if (laeuft_vm) { char t[120]; t[0] = 0; text_an(t, sizeof t, "Hardware-Virtualisierung: "); text_an(t, sizeof t, st); text_an(t, sizeof t, g_vi.flags & VIRT_F_GESCHACHTELT_SEITEN ? ", mit verschachtelten Seitentabellen. Ausfuehrliche Anzeige bei ausgeschalteter Maschine." : ". Ausfuehrliche Anzeige bei ausgeschalteter Maschine."); melde(t); }
        else { g_vi_an = 1; meldung[0] = 0; }
        dirty = 1; break;
    }
    case A_TPM: g_tpm = !g_tpm; einstellungen_speichern(); melde("Die TPM-Einstellung gilt ab dem naechsten Start."); dirty = 1; break;
    case A_SMP: g_smp = !g_smp; einstellungen_speichern(); melde("Kernanzahl gilt ab dem naechsten Start."); dirty = 1; break;
    case A_BOOT: boot_cfirst = (boot_cfirst + 1) % 3; boot_setzen(); einstellungen_speichern(); dirty = 1; break;
    case A_SAE: strg_alt_entf(); break;
    case A_STRG: m_strg = !m_strg; dirty = 1; break;
    case A_ALT: m_alt = !m_alt; dirty = 1; break;
    case A_SH: m_sh = !m_sh; dirty = 1; break;
    case A_FIT: fit = !fit; dirty = 2; video_gezeichnet = 0; break;
    }
}

/* ───────── Maus ───────── */
static int maus_in_bild(int x, int y, int* gx, int* gy) {
    if (!laeuft_vm || d_dw <= 0 || g_bw <= 0) return 0;
    if (x < d_ox || y < d_oy || x >= d_ox + d_dw || y >= d_oy + d_dh) return 0;
    int px = (x - d_ox) * g_bw / d_dw, py = (y - d_oy) * g_bh / d_dh;
    int vx = g_bw > 640 ? px : px * 640 / g_bw;
    int vy = (g_bh == 400 || g_bh == 200) ? py * 200 / g_bh : py;
    *gx = vx; *gy = vy; return 1;
}
static void maus_senden(int gx, int gy) {
    pc->maus_host_w = g_bw > 640 ? g_bw : 640; pc->maus_host_h = (g_bh == 400 || g_bh == 200) ? 200 : g_bh;
    int t = (ml_down ? 1 : 0) | (sys_get_ticks() < (uint64_t)rk_bis ? 2 : 0);
    vm_pc_maus_abs(pc, gx, gy, t);
}

void _start(void) {
    win = win_create("Virtuelle Maschine", 20, 10, 840, 660);
    if (win < 0) sys_exit();
    win_nativ(win);
    win_capture_rightclick(win);
    static vm_pc pcmem; pc = &pcmem;
    /* Speicher: so viel Gast-RAM wie moeglich (bis 64 MB) */
    uint32_t mb = 64;
    while (mb >= 1) { g_ram = (uint8_t*)sys_alloc((uint64_t)mb * 256u); if (g_ram) break; mb /= 2; }
    g_ram_max = g_ram ? (uint64_t)mb * 1048576u : 0;
    g_ebenen = (uint8_t*)sys_alloc(64);
    gbuf = (uint32_t*)sys_alloc((uint64_t)GBUF_B * GBUF_H * 4 / 4096);
    sbuf = (uint32_t*)sys_alloc((uint64_t)SBUF_B * SBUF_H * 4 / 4096);
    if (!g_ram || !g_ebenen || !gbuf || !sbuf || g_ram_max < 1048576u) { gfx_draw_text(win, 8, 40, "Zu wenig Speicher.", COLOR_BLACK); sys_sleep(3000); sys_exit(); }
    if (g_ram_mb > mb) g_ram_mb = mb;
    pc->disk_lesen = vm_disk_lesen; pc->disk_schreiben = vm_disk_schreiben; pc->uhrzeit = vm_uhrzeit; pc->schrift = vm_schrift;
    vm_pc_init(pc, g_ram, (uint64_t)g_ram_mb << 20, g_ebenen);
    einstellungen_laden();
    boot_setzen();
    { char a[260]; int n = start_arg(a, sizeof a);
      if (n > 4) {
          if (ende_gleich(a, ".IMA") || ende_gleich(a, ".IMG") || ende_gleich(a, ".FLP") || ende_gleich(a, ".VFD")) { if (lw_ein(0, a)) { boot_cfirst = 0; einstellungen_speichern(); maschine_starten(); } }
          else if (ende_gleich(a, ".HDD") || ende_gleich(a, ".HDS")) { if (lw_ein(2, a)) { einstellungen_speichern(); } }
      } }
    win_groesse(win, &cw, &ch);
    alles_zeichnen(1); dirty = 0;
    struct event e;
    int laeuft = 1;
    uint64_t t_status = 0;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) { dirty = 1; video_gezeichnet = 0; }
            else if (e.type == EVT_KEY) gast_taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) {
                int c, m;
                wg_fenster_setzen(win);
                if (e.param2 < v_y && leiste_klick(K, LK_N(K), cw, e.param1, e.param2, &c, &m)) { aktion(c); dirty = dirty ? dirty : 1; }
                else if (g_tempo_an) tempo_klick(e.param1, e.param2);
                else { int gx, gy; if (maus_in_bild(e.param1, e.param2, &gx, &gy) && laeuft_vm && !pausiert) { ml_down = 1; last_gx = gx; last_gy = gy; maus_senden(gx, gy); } }
            }
            else if (e.type == EVT_RKLICK && laeuft_vm && !pausiert && !g_tempo_an) { int gx, gy; if (maus_in_bild(e.param1, e.param2, &gx, &gy)) { rk_bis = (int)(sys_get_ticks() + 8); last_gx = gx; last_gy = gy; maus_senden(gx, gy); } }
            else if (e.type == EVT_MOVE && laeuft_vm && !pausiert && !g_tempo_an) { int gx, gy; if (maus_in_bild(e.param1, e.param2, &gx, &gy)) { last_gx = gx; last_gy = gy; mausbew = 1; } }
        }
        uint64_t jetzt = sys_get_ticks();
        if (laeuft_vm && !pausiert) {
            freigaben();
            if (ml_down && !mouse_left_held()) { ml_down = 0; mausbew = 1; }
            if (rk_bis && (uint64_t)rk_bis <= jetzt) { rk_bis = 0; mausbew = 1; }
            if (mausbew) { maus_senden(last_gx, last_gy); mausbew = 0; }
            uint64_t dt = jetzt - t_vm; if (dt > 6) dt = 6;
            if (dt > 0) {
                t_vm = jetzt;
                if (hw_aktiv) {
                    vm_hv_laufen(pc, (uint32_t)dt);
                    if (g_hv_meld[0]) { maschine_aus(); melde(g_hv_meld); g_hv_meld[0] = 0; }
                } else if (lx_modus || uefi_lauf) vm_pc_laufen(pc, (uint32_t)dt * 250000u);
                else tempo_laufen((uint32_t)dt);
                snd_ausgabe();
                if (uefi_lauf && pc->uefi.nv_dirty) vm_uefi_nv_export(pc);
                if (pc->nv_neu) { pc->nv_neu = 0; g_nv_n = pc->nv_n; nvram_speichern(); }
                if (pc->aus_angefordert) { int neu = pc->aus_angefordert == 2; pc->aus_angefordert = 0; maschine_aus(); melde(neu ? "Der Gast hat einen Neustart angefordert. Mit \"Linux starten\" oder \"UEFI starten\" erneut starten." : "Der Gast hat sich ausgeschaltet."); }
                if (pc->cpu.shutdown) { laeuft_vm = 0; melde("Der virtuelle Prozessor ist abgestuerzt (Dreifachfehler). Neu starten mit \"Start\"."); }
            }
        } else t_vm = jetzt;
        if (laeuft_vm && !pausiert && !g_tempo_an && (pc->video_ver != video_gezeichnet || jetzt - t_gezeichnet >= 20) && jetzt - t_gezeichnet >= 3) {
            video_gezeichnet = pc->video_ver;
            wg_fenster_setzen(win);
            bild_zeichnen(0);
            gfx_flush();
            t_gezeichnet = jetzt;
        }
        if (dirty) { int d = dirty; dirty = 0; alles_zeichnen(1); (void)d; t_gezeichnet = jetzt; t_status = jetzt; }
        else if (jetzt - t_status >= 100) { t_status = jetzt; status_zeichnen(); if (g_tempo_an) { wg_fenster_setzen(win); tempo_zeichnen(); } gfx_flush(); }
        /* Schlafen bis zum naechsten Tick. Ist der schon da (der Schub hat den ganzen Tick gebraucht), wuerde Schlafen einen
         * weiteren Tick verschenken: dann nur die CPU abgeben und weiterrechnen. */
        if (laeuft_vm && !pausiert && sys_get_ticks() != t_vm) sys_yield();
        else sys_sleep(laeuft_vm && !pausiert ? 1 : 15);
    }
    cd_teile_zu();
    for (int i = 0; i < 6; i++) if (fd_lw[i] >= 0) file_close(fd_lw[i]);
    for (int i = 2; i <= 4; i++) hd_schliessen(i);
    win_destroy(win);
    sys_exit();
}
