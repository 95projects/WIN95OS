/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "text.h"
#include "font.h"
#include "wfont.h"
#include "utf8.h"
#include "vfs.h"
#include "heap.h"
#include "string.h"
#include "bidi.h"

/*
 * Nov 2026: Text ist UTF-8 (vorher Latin-1). Gezeichnet wird mit TrueType-Systemschriften aus C:\WIN95OS\SCHRIFTEN
 * (Liberation Serif/Sans/Mono -- massgleich zu Times New Roman/Arial/Courier New --, DejaVu Sans als Ersatz fuer
 * Griechisch, Kyrillisch, Arabisch, Hebraeisch, Symbole; dazu, wenn vorhanden, eine CJK- und eine Emoji-Schrift).
 * Fehlt ein Zeichen in der gewaehlten Schrift, sucht die Ersatzkette weiter; fehlt es ueberall, steht ein Kaestchen da
 * (wie Chromium). Ohne die Schriftdateien bleibt es bei der eingebauten 8x16-Bitmap-Schrift (nur Latin-1).
 *
 * Werte von mono (style.mono): 0 = Standardschrift (Serif, wie Chromium), 1 = Monospace, ab WF_ID_BASIS = Familie
 * aus wfont (Webschrift oder Systemschrift, z. B. sans-serif -> Liberation Sans).
 */

static uint8_t g_inl[256], g_inw[256], g_units[256];
static int g_asc_rows = 13;          /* Zeilen der 16 ueber der Grundlinie (aus dem 'x' bestimmt) */
static int g_inited;
static int g_alpha = 255;
void txt_alpha_setzen(int a) { g_alpha = a < 0 ? 0 : a > 255 ? 255 : a; }

/* ─── Systemschriften ─── */
enum { SYS_SANS, SYS_SERIF, SYS_MONO, SYS_DEJAVU, SYS_CJK, SYS_EMOJI, SYS_SYMBOL, SYS_KOREANISCH, SYS_FARBE, SYS_N };
static int g_ohne_farbe;            /* 1 = Oberflaechenzeichen (8x16-Raster): keine Farb-Emoji */
static int g_sys[SYS_N];
static int g_sys_geladen;
static int g_bitmap_erzwungen;       /* Ansicht > "Bitmap-Schrift": 1 = nur die eingebaute Schrift */

static int datei_laden(const char* pfad, const char* fam, int stil) {
    struct vfs_dirent info;
    if (vfs_stat(pfad, &info) != 0 || info.size < 1024 || info.size > (64u << 20)) return 0;
    uint8_t* d = (uint8_t*)kmalloc(info.size);
    if (!d) return 0;
    int fd = vfs_open(pfad);
    if (fd < 0) { kfree(d); return 0; }
    int n = vfs_read(fd, d, info.size); vfs_close(fd);
    if (n != (int)info.size) { kfree(d); return 0; }
    return wf_registrieren(fam, (int)strlen(fam), stil, d, (uint32_t)n);     /* uebernimmt d */
}

void txt_systemschriften_laden(void) {
    if (g_sys_geladen) return;
    g_sys_geladen = 1;
    static const struct { const char* datei; const char* fam; int stil; int art; } L[] = {
        { "LiberationSerif-Regular.ttf", "liberation serif", 0, SYS_SERIF }, { "LiberationSerif-Bold.ttf", "liberation serif", 1, -1 },
        { "LiberationSerif-Italic.ttf", "liberation serif", 2, -1 }, { "LiberationSerif-BoldItalic.ttf", "liberation serif", 3, -1 },
        { "LiberationSans-Regular.ttf", "liberation sans", 0, SYS_SANS }, { "LiberationSans-Bold.ttf", "liberation sans", 1, -1 },
        { "LiberationSans-Italic.ttf", "liberation sans", 2, -1 }, { "LiberationSans-BoldItalic.ttf", "liberation sans", 3, -1 },
        { "LiberationMono-Regular.ttf", "liberation mono", 0, SYS_MONO }, { "LiberationMono-Bold.ttf", "liberation mono", 1, -1 },
        { "DejaVuSans.ttf", "dejavu sans", 0, SYS_DEJAVU }, { "DejaVuSans-Bold.ttf", "dejavu sans", 1, -1 },
        { "DroidSansFallbackFull.ttf", "droid sans fallback", 0, SYS_CJK },
        { "NanumGothic-Regular.ttf", "nanumgothic", 0, SYS_KOREANISCH },
        { "NotoEmoji-Regular.ttf", "noto emoji", 0, SYS_EMOJI },
        { "NotoColorEmoji.ttf", "noto color emoji", 0, SYS_FARBE },
        { "DejaVuSansMono.ttf", "dejavu sans mono", 0, -1 },
        { 0, 0, 0, 0 } };
    for (int i = 0; L[i].datei; i++) {
        char p[96]; const char* v = "C:\\WIN95OS\\SCHRIFTEN\\"; int k = 0;
        while (*v) p[k++] = *v++;
        for (const char* q = L[i].datei; *q && k < 94; q++) p[k++] = *q;
        p[k] = 0;
        if (datei_laden(p, L[i].fam, L[i].stil) && L[i].art >= 0) g_sys[L[i].art] = wf_familie_suchen(L[i].fam, (int)strlen(L[i].fam));
    }
    wf_systemschriften_fertig();
}
int txt_systemschriften_da(void) { return g_sys[SYS_SERIF] || g_sys[SYS_SANS]; }
void txt_bitmap_erzwingen(int an) { g_bitmap_erzwungen = an; }
int txt_bitmap_erzwungen(void) { return g_bitmap_erzwungen; }

/* mono (Stil) -> tatsaechliche Schrift: 0/1 = Bitmap, ab WF_ID_BASIS = wfont-Familie */
int txt_schrift(int mono) {
    if (g_bitmap_erzwungen) return mono >= WF_ID_BASIS ? mono : (mono ? 1 : 0);
    if (mono == 0) return g_sys[SYS_SERIF] ? g_sys[SYS_SERIF] : g_sys[SYS_SANS] ? g_sys[SYS_SANS] : 0;
    if (mono == 1) return g_sys[SYS_MONO] ? g_sys[SYS_MONO] : 1;
    return mono;
}
int txt_ist_mono(int mono) { return mono == 1 || (mono >= WF_ID_BASIS && mono == g_sys[SYS_MONO]); }

static char kl(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int name_gleich(const char* a, int n, const char* b) {
    while (n > 0 && (*a == ' ' || *a == '"' || *a == '\'')) { a++; n--; }
    while (n > 0 && (a[n - 1] == ' ' || a[n - 1] == '"' || a[n - 1] == '\'')) n--;
    int i = 0; for (; i < n && b[i]; i++) if (kl(a[i]) != b[i]) return 0;
    return i == n && !b[i];
}
/* CSS-Familienname -> Systemschrift (Ersatz fuer verbreitete Windows/Mac-Schriften und generische Namen). 0 = nichts,
 * 1 = Monospace, sonst wfont-ID. */
int txt_system_familie(const char* name, int n) {
    static const struct { const char* n; int art; } A[] = {
        { "serif", SYS_SERIF }, { "times", SYS_SERIF }, { "times new roman", SYS_SERIF }, { "georgia", SYS_SERIF }, { "garamond", SYS_SERIF },
        { "cambria", SYS_SERIF }, { "palatino", SYS_SERIF }, { "palatino linotype", SYS_SERIF }, { "book antiqua", SYS_SERIF }, { "ui-serif", SYS_SERIF },
        { "liberation serif", SYS_SERIF }, { "noto serif", SYS_SERIF }, { "dejavu serif", SYS_SERIF },
        { "sans-serif", SYS_SANS }, { "arial", SYS_SANS }, { "helvetica", SYS_SANS }, { "helvetica neue", SYS_SANS }, { "system-ui", SYS_SANS },
        { "-apple-system", SYS_SANS }, { "blinkmacsystemfont", SYS_SANS }, { "segoe ui", SYS_SANS }, { "roboto", SYS_SANS }, { "ui-sans-serif", SYS_SANS },
        { "noto sans", SYS_SANS }, { "open sans", SYS_SANS }, { "liberation sans", SYS_SANS }, { "calibri", SYS_SANS }, { "arimo", SYS_SANS },
        { "inter", SYS_SANS }, { "lato", SYS_SANS }, { "ubuntu", SYS_SANS }, { "cantarell", SYS_SANS }, { "fira sans", SYS_SANS }, { "source sans pro", SYS_SANS },
        { "verdana", SYS_DEJAVU }, { "tahoma", SYS_DEJAVU }, { "dejavu sans", SYS_DEJAVU }, { "bitstream vera sans", SYS_DEJAVU }, { "trebuchet ms", SYS_DEJAVU },
        { "monospace", SYS_MONO }, { "courier", SYS_MONO }, { "courier new", SYS_MONO }, { "consolas", SYS_MONO }, { "menlo", SYS_MONO }, { "monaco", SYS_MONO },
        { "lucida console", SYS_MONO }, { "liberation mono", SYS_MONO }, { "ui-monospace", SYS_MONO }, { "sfmono-regular", SYS_MONO }, { "dejavu sans mono", SYS_MONO },
        { "source code pro", SYS_MONO }, { "fira code", SYS_MONO }, { "jetbrains mono", SYS_MONO }, { "cousine", SYS_MONO },
        { "malgun gothic", SYS_KOREANISCH }, { "nanumgothic", SYS_KOREANISCH }, { "nanum gothic", SYS_KOREANISCH }, { "apple sd gothic neo", SYS_KOREANISCH },
        { "noto sans kr", SYS_KOREANISCH }, { "noto sans cjk kr", SYS_KOREANISCH },
        { "microsoft yahei", SYS_CJK }, { "simsun", SYS_CJK }, { "simhei", SYS_CJK }, { "pingfang sc", SYS_CJK }, { "hiragino sans", SYS_CJK },
        { "meiryo", SYS_CJK }, { "ms gothic", SYS_CJK }, { "yu gothic", SYS_CJK }, { "noto sans jp", SYS_CJK }, { "noto sans sc", SYS_CJK },
        { "noto sans tc", SYS_CJK }, { "noto sans cjk jp", SYS_CJK }, { "noto sans cjk sc", SYS_CJK }, { "droid sans fallback", SYS_CJK },
        { "emoji", SYS_EMOJI }, { "apple color emoji", SYS_EMOJI }, { "segoe ui emoji", SYS_EMOJI }, { "noto color emoji", SYS_EMOJI },
        { 0, 0 } };
    for (int i = 0; A[i].n; i++) if (name_gleich(name, n, A[i].n)) {
        if (A[i].art == SYS_MONO) return g_sys[SYS_MONO] ? g_sys[SYS_MONO] : 1;
        int id = g_sys[A[i].art];
        if (!id && A[i].art == SYS_DEJAVU) id = g_sys[SYS_SANS];
        if (!id && A[i].art == SYS_SERIF) return 0;
        return id ? id : (A[i].art == SYS_EMOJI ? 0 : -1);
    }
    return 0;
}

void txt_init(void) {
    if (g_inited) return;
    g_inited = 1;
    for (int c = 0; c < 256; c++) {
        const uint8_t* g = font_get_glyph((char)c);
        uint8_t m = 0;
        if (g && c >= 32) for (int r = 0; r < 16; r++) m |= g[r];
        if (!m || c == 0xA0 || c == 32) { g_inl[c] = 0; g_inw[c] = 0; g_units[c] = 4; continue; }
        int l = 0; while (!(m & (0x80 >> l))) l++;
        int r2 = 7; while (!(m & (0x80 >> r2))) r2--;
        g_inl[c] = (uint8_t)l; g_inw[c] = (uint8_t)(r2 - l + 1);
        int u = g_inw[c] + 1; if (u > 8) u = 8; if (u < 3) u = 3;
        g_units[c] = (uint8_t)u;
    }
    /* Grundlinie: unterste gesetzte Zeile von 'x' */
    const uint8_t* x = font_get_glyph('x');
    int last = 11;
    if (x) for (int r = 15; r >= 0; r--) if (x[r]) { last = r; break; }
    g_asc_rows = last + 1;
}

int txt_aufstieg(int px) { txt_init(); int a = (px * g_asc_rows + 8) / 16; if (a < 1) a = 1; return a; }
int txt_abstieg(int px) { return px - txt_aufstieg(px); }
int txt_aufstieg_f(int px, int mono, int stil) { int a, d, g; mono = txt_schrift(mono); if (mono >= WF_ID_BASIS && wf_metrik(mono, stil, px, &a, &d, &g)) return a; return txt_aufstieg(px); }
int txt_abstieg_f(int px, int mono, int stil) { int a, d, g; mono = txt_schrift(mono); if (mono >= WF_ID_BASIS && wf_metrik(mono, stil, px, &a, &d, &g)) return d; return txt_abstieg(px); }

/* ─── Zeichen ─── */

/* Unsichtbare Formatzeichen (Default_Ignorable_Code_Point): keine Breite, nicht gezeichnet */
static inline int ignorierbar(uint32_t c) {
    if (c < 0xAD) return 0;
    return c == 0xAD || c == 0x34F || c == 0x61C || (c >= 0x115F && c <= 0x1160) || (c >= 0x17B4 && c <= 0x17B5) || (c >= 0x180B && c <= 0x180F) ||
           (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0x3164 ||
           (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF || c == 0xFFA0 || (c >= 0xFFF0 && c <= 0xFFF8) || (c >= 0xE0000 && c <= 0xE0FFF);
}
static inline int ist_ws_cp(uint32_t c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == '\f'; }

/* Gross/Klein: Latin-1, Lateinisch Erweitert A (Paare), Griechisch, Kyrillisch */
static uint32_t gross(uint32_t c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c < 0x80) return c;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;
    if (c == 0xFF) return 0x178;
    if (c >= 0x100 && c <= 0x17F) { if (c >= 0x139 && c <= 0x148) return (c & 1) ? c : c - 1; if (c >= 0x179 && c <= 0x17E) return (c & 1) ? c : c - 1; if (c == 0x131 || c == 0x138 || c == 0x149 || c == 0x17F) return c; return (c & 1) ? c - 1 : c; }
    if (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) return c - 32;
    if (c == 0x3C2) return 0x3A3;
    if (c == 0x3AC) return 0x386; if (c >= 0x3AD && c <= 0x3AF) return c - 37; if (c == 0x3CC) return 0x38C; if (c == 0x3CD || c == 0x3CE) return c - 63;
    if (c >= 0x430 && c <= 0x44F) return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    return c;
}
static uint32_t klein(uint32_t c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c < 0x80) return c;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if (c == 0x178) return 0xFF;
    if (c >= 0x100 && c <= 0x17F) { if (c >= 0x139 && c <= 0x148) return (c & 1) ? c + 1 : c; if (c >= 0x179 && c <= 0x17E) return (c & 1) ? c + 1 : c; if (c == 0x130 || c == 0x138 || c == 0x149 || c == 0x17F) return c; return (c & 1) ? c : c + 1; }
    if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) return c + 32;
    if (c == 0x386) return 0x3AC; if (c >= 0x388 && c <= 0x38A) return c + 37; if (c == 0x38C) return 0x3CC; if (c == 0x38E || c == 0x38F) return c + 63;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    return c;
}
uint32_t txt_gross(uint32_t c) { return gross(c); }
uint32_t txt_klein(uint32_t c) { return klein(c); }

/* Zeichen ab Byte i (nach Texttransformation); *l = Bytelaenge (Folgebyte mitten in einer Folge: 1, Zeichen 0) */
uint32_t txt_zeichen_l(const char* t, int i, int tr, int* l) {
    uint32_t c;
    if (utf8_folge((unsigned char)t[i])) { *l = 1; return 0; }
    *l = utf8_lesen(t, i, -1, &c);
    if (!tr) return c;
    if (tr == 1) return gross(c);
    if (tr == 2) return klein(c);
    /* 3: Wortanfang gross */
    unsigned char p = i > 0 ? (unsigned char)t[i - 1] : ' ';
    if (p == ' ' || p == '\n' || p == '\t' || p == '\r' || p == '-' || p == '(' || p == '"') return gross(c);
    return c;
}
uint32_t txt_zeichen(const char* t, int i, int tr) { int l; return txt_zeichen_l(t, i, tr, &l); }

/* Arabische Kontextform (bidi.c) fuer das Zeichen ab Byte p; *l wird bei einer Lam-Alef-Ligatur auf die ganze Laenge
 * gesetzt, wenn sie in den Bereich (rest Byte ab p) passt */
static inline uint32_t formen(const char* t, int p, uint32_t c, int* l, int rest) {
    if (c < 0x600 || c > 0x6FF) return c;
    int ll; uint32_t f = arab_form(t, p, c, &ll);
    if (ll) { if (ll <= rest) *l = ll; else return c; }
    return f;
}

/* ─── Schriftwahl je Zeichen ─── */

/* Vorschub der eingebauten Proportionalschrift in 1/16 px: Tintenbreite plus eine Spalte Abstand, bei kleinen Groessen
 * (Spalte < 1 px) mindestens 1 px Abstand -- sonst beruehren sich Zeichen wie "][" oder ein fettes Wort und das Leerzeichen danach */
static inline long eigen_adv16(unsigned char c, int px) { return (long)(g_units[c] - 1) * px + (px < 16 ? 16 : px); }
#define TOFU -1

/* Schrift fuer Zeichen c: prim (bereits aufgeloest) oder ein Ersatz; 0/1 = Bitmap, TOFU = nirgends vorhanden */
static int schrift_fuer(uint32_t c, int prim, int stil) {
    if (prim >= WF_ID_BASIS && wf_hat_zeichen(prim, stil, c)) return prim;
    if (c < 0x100 && (prim < WF_ID_BASIS || g_bitmap_erzwungen)) return prim >= WF_ID_BASIS ? 0 : prim;
    if (c >= 0x1F000 && !g_ohne_farbe && g_sys[SYS_FARBE] && wf_hat_zeichen(g_sys[SYS_FARBE], 0, c)) return g_sys[SYS_FARBE];     /* Emoji: Farbbild */
    static const int reihe[] = { SYS_SANS, SYS_DEJAVU, SYS_CJK, SYS_KOREANISCH, SYS_SYMBOL, SYS_EMOJI };
    for (unsigned k = 0; k < sizeof reihe / sizeof reihe[0]; k++) {
        int f = g_sys[reihe[k]];
        if (f && f != prim && wf_hat_zeichen(f, stil, c)) return f;
    }
    if (c >= 0x20 && c < 0x100) return 0;
    return TOFU;
}

/* Vorschub in 1/16 px fuer ein Zeichen in der (aufgeloesten) Schrift f */
static inline long vorschub_in(uint32_t c, int px, int f, int stil) {
    if (c == '\t') return 32L * px;
    if (f >= WF_ID_BASIS) { int a = wf_adv16(f, stil, c, px); if (a > 0) return a; }
    if (f == TOFU) return (long)px * 10;                  /* Kaestchen: 0,625 em */
    if (c >= 0x100) c = '?';
    return f == 1 ? 8L * px : eigen_adv16((unsigned char)c, px);
}
static inline int fett_zuschlag(int px, int f, int fett) {
    if (!(fett & 1)) return 0;
    if (f >= WF_ID_BASIS && wf_schnitt_fett(f, fett)) return 0;
    return px < 16 ? 1 : px / 16;     /* nachgebildetes Fett wird um 1 Pixel verbreitert gezeichnet: mindestens 1 Pixel mehr Vorschub (wie Chromiums synthetic bold) */
}

int txt_adv16_fett(uint32_t c, int px, int mono, int fett) {
    txt_init();
    if (c == '\t') return 32 * px;
    if (ignorierbar(c)) return 0;
    int prim = txt_schrift(mono);
    if (prim < WF_ID_BASIS) fett &= 1;
    int f = schrift_fuer(c, prim, fett);
    return (int)vorschub_in(c, px, f, fett);
}
int txt_adv16(uint32_t c, int px, int mono) { return txt_adv16_fett(c, px, mono, 0); }

int txt_breite(const char* t, int start, int len, int px, int mono, int bold, int ls, int tr) {
    long sum = txt_breite16(t, start, len, px, mono, bold, ls, tr);
    return (int)((sum + 15) / 16);
}

/* Breite in 1/16 Pixel (ungerundet, fuer das Subpixel-Layout). start/len in Byte; ein Zeichen, das ueber das Ende
 * hinausreicht, zaehlt nicht (Schleifen, die len byteweise erhoehen, sehen die Breite erst mit dem ganzen Zeichen). */
long txt_breite16(const char* t, int start, int len, int px, int mono, int bold, int ls, int tr) {
    txt_init();
    long sum = 0;
    int prim = txt_schrift(mono);
    if (prim < WF_ID_BASIS) bold &= 1;
    uint32_t vor = 0; int vor_f = -2;
    for (int i = 0; i < len; ) {
        int l;
        uint32_t c = txt_zeichen_l(t, start + i, tr, &l);
        if (i + l > len) break;
        c = formen(t, start + i, c, &l, len - i);
        i += l;
        if (!c || ignorierbar(c)) continue;
        int f = schrift_fuer(c, prim, bold);
        if (vor && f == vor_f && f >= WF_ID_BASIS) sum += wf_kern16(f, bold, vor, c, px);
        sum += vorschub_in(c, px, f, bold) + (long)(fett_zuschlag(px, f, bold) + ls) * 16;
        if (c == '\t') sum += 24L * px;
        vor = ist_ws_cp(c) ? 0 : c; vor_f = f;
    }
    if (sum < 0) sum = 0;
    return sum;
}

/* ─── Zeichenmasken der Bitmap-Schrift ─── */

#define MASK_MAX_PX 32
#define MASK_EINTRAEGE 512
#define MASK_BYTES (16 * MASK_MAX_PX)

struct gmask { uint32_t key; uint8_t w, h; uint8_t a[MASK_BYTES]; };
static struct gmask g_cache[MASK_EINTRAEGE];

static inline int quelle_bit(const uint8_t* g, int col, int row) {
    if (col < 0 || col > 7 || row < 0 || row > 15) return 0;
    return (g[row] >> (7 - col)) & 1;
}

/* Maske fuer Zeichen c in Groesse px berechnen: w x h Alpha-Werte (0..255). Ursprung links = Stiftposition. */
static void maske_rechnen(unsigned char c, int px, int mono, uint8_t* out, int* w_out, int* h_out, int cap) {
    const uint8_t* g = font_get_glyph((char)c);
    int col0 = mono ? 0 : g_inl[c];
    int cols = mono ? 8 : g_inw[c];
    int dw = (cols * px + 15) / 16, dh = px;
    if (!g || cols == 0 || dw < 1) { *w_out = 0; *h_out = dh; return; }
    if (dw * dh > cap) { *w_out = 0; *h_out = dh; return; }
    *w_out = dw; *h_out = dh;
    if (px >= 24) {
        /* Vergroessern: bilinear aus den Quellpunkten, danach Kontrastkurve -> weiche, aber klare Kanten */
        for (int dy = 0; dy < dh; dy++) {
            int sy256 = ((2 * dy + 1) * 16 * 256) / (2 * px) - 128;      /* Quellzeile in 1/256, Mitte */
            int iy = sy256 >> 8; int fy = sy256 & 255;
            for (int dx = 0; dx < dw; dx++) {
                int sx256 = ((2 * dx + 1) * 16 * 256) / (2 * px) - 128;
                int ix = sx256 >> 8; int fx = sx256 & 255;
                int b00 = quelle_bit(g, col0 + ix, iy), b10 = quelle_bit(g, col0 + ix + 1, iy);
                int b01 = quelle_bit(g, col0 + ix, iy + 1), b11 = quelle_bit(g, col0 + ix + 1, iy + 1);
                int top = b00 * (256 - fx) + b10 * fx, bot = b01 * (256 - fx) + b11 * fx;
                int v = (top * (256 - fy) + bot * fy) >> 8;       /* 0..256 */
                v = v * 255 / 256;
                int a = v < 80 ? 0 : v > 176 ? 255 : (v - 80) * 255 / 96;
                out[dy * dw + dx] = (uint8_t)a;
            }
        }
        return;
    }
    /* Verkleinern / gleich gross: Flaechenmittelung (Quellbereich je Zielpixel) */
    for (int dy = 0; dy < dh; dy++) {
        int y0 = (dy * 16 * 64) / px, y1 = ((dy + 1) * 16 * 64) / px;     /* 1/64 Quellzeile */
        for (int dx = 0; dx < dw; dx++) {
            int x0 = (dx * 16 * 64) / px, x1 = ((dx + 1) * 16 * 64) / px;
            if (x1 > cols * 64) x1 = cols * 64;
            long sum = 0, tot = 0;
            for (int sy = y0 >> 6; sy <= (y1 - 1) >> 6; sy++) {
                int oy0 = sy * 64 > y0 ? sy * 64 : y0, oy1 = (sy + 1) * 64 < y1 ? (sy + 1) * 64 : y1;
                int oy = oy1 - oy0; if (oy <= 0) continue;
                for (int sx = x0 >> 6; sx <= (x1 - 1) >> 6; sx++) {
                    int ox0 = sx * 64 > x0 ? sx * 64 : x0, ox1 = (sx + 1) * 64 < x1 ? (sx + 1) * 64 : x1;
                    int ox = ox1 - ox0; if (ox <= 0) continue;
                    long ar = (long)ox * oy;
                    tot += ar;
                    if (quelle_bit(g, col0 + sx, sy)) sum += ar;
                }
            }
            int a = tot ? (int)(sum * 255 / tot) : 0;
            /* leichte Verstaerkung, damit duenne Striche bei kleinen Groessen lesbar bleiben */
            a = a * 5 / 4; if (a > 255) a = 255;
            out[dy * dw + dx] = (uint8_t)a;
        }
    }
}

static const uint8_t* maske_holen(unsigned char c, int px, int mono, int* w, int* h, uint8_t* tmp, int tmpcap) {
    if (px <= MASK_MAX_PX) {
        uint32_t key = (uint32_t)c | ((uint32_t)px << 8) | ((uint32_t)(mono ? 1 : 0) << 16) | 0x80000000u;
        uint32_t hsh = (key * 2654435761u) >> 23;      /* 9 Bit */
        struct gmask* m = &g_cache[hsh & (MASK_EINTRAEGE - 1)];
        if (m->key != key) {
            int ww, hh;
            maske_rechnen(c, px, mono, m->a, &ww, &hh, MASK_BYTES);
            m->w = (uint8_t)ww; m->h = (uint8_t)hh; m->key = key;
        }
        *w = m->w; *h = m->h;
        return m->a;
    }
    maske_rechnen(c, px, mono, tmp, w, h, tmpcap);
    return tmp;
}

static uint8_t g_gross[160 * 160];

/* TrueType-Zeichen der Familie f, Grundlinie bei base */
static void glyphe_web(struct canvas* cv, int x, int base, uint32_t c, int px, int f, int bold, int italic, uint32_t farbe) {
    int stil = (bold & 3) | (italic ? 2 : 0);
    if (wf_hat_farbe(f, stil)) {
        const struct wf_bild* fb = wf_farbbild(f, stil, c, px);
        if (!fb) return;
        int bx0 = x + fb->links, by0 = base - fb->oben;
        for (int dy = 0; dy < fb->h; dy++) {
            int yy = by0 + dy; if (yy < cv->cy0 || yy >= cv->cy1) continue;
            for (int dx = 0; dx < fb->w; dx++) {
                uint32_t p = fb->a[dy * fb->w + dx]; int a = (int)(p >> 24);
                if (a) { if (g_alpha < 255) a = a * g_alpha / 255; cv_misch(cv, bx0 + dx, yy, p & 0xFFFFFF, a); }
            }
        }
        return;
    }
    const struct wf_maske* m = wf_maske(f, stil, c, px);
    if (!m) return;                                     /* leeres Zeichen (Leerraum o.ae.) */
    int synth = (bold & 1) && !wf_schnitt_fett(f, stil);
    if (italic && wf_schnitt_kursiv(f, stil)) italic = 0;       /* echter Kursivschnitt: keine Schraegstellung nachbauen */
    int x0 = x + m->links, y0 = base - m->oben;
    if (x0 + m->w + 2 + px / 4 < cv->cx0 || x0 > cv->cx1 || y0 + m->h < cv->cy0 || y0 >= cv->cy1) return;
    for (int dy = 0; dy < m->h; dy++) {
        int yy = y0 + dy;
        if (yy < cv->cy0 || yy >= cv->cy1) continue;
        int sh = italic ? (base - yy) / 5 : 0;
        const uint8_t* row = m->a + dy * m->w;
        for (int dx = 0; dx < m->w; dx++) {
            int a = row[dx];
            if (synth) { int a2 = dx > 0 ? row[dx - 1] : 0; if (a2 > a) a = a2; }
            if (a) { if (g_alpha < 255) a = a * g_alpha / 255; cv_misch(cv, x0 + dx + sh, yy, farbe, a); }
        }
        if (synth && row[m->w - 1]) cv_misch(cv, x0 + m->w + sh, yy, farbe, g_alpha < 255 ? row[m->w - 1] * g_alpha / 255 : row[m->w - 1]);
    }
}

/* Bitmap-Zeichen (Latin-1), obere Kante y */
static void glyphe_bitmap(struct canvas* cv, int x, int y, unsigned char c, int px, int mono, int bold, int italic, uint32_t farbe) {
    bold &= 1;
    int w, h;
    const uint8_t* m = maske_holen(c, px, mono, &w, &h, g_gross, (int)sizeof g_gross);
    if (w <= 0) return;
    if (x + w + 2 + px / 4 < cv->cx0 || x > cv->cx1 || y + h < cv->cy0 || y >= cv->cy1) return;
    for (int dy = 0; dy < h; dy++) {
        int yy = y + dy;
        if (yy < cv->cy0 || yy >= cv->cy1) continue;
        int sh = italic ? (h - 1 - dy) / 5 : 0;
        const uint8_t* row = m + dy * w;
        for (int dx = 0; dx < w; dx++) {
            int a = row[dx];
            if (bold) { int a2 = dx > 0 ? row[dx - 1] : 0; if (a2 > a) a = a2; }
            if (a) { if (g_alpha < 255) a = a * g_alpha / 255; cv_misch(cv, x + dx + sh, yy, farbe, a); }
        }
        if (bold && row[w - 1]) cv_misch(cv, x + w + sh, yy, farbe, g_alpha < 255 ? row[w - 1] * g_alpha / 255 : row[w - 1]);
    }
}

/* Kaestchen fuer ein Zeichen, das keine Schrift hat */
static void glyphe_tofu(struct canvas* cv, int x, int base, int px, uint32_t farbe) {
    int w = px * 10 / 16 - 2, h = px * 7 / 10; if (w < 3) w = 3; if (h < 4) h = 4;
    int x0 = x + 1, y0 = base - h;
    int a = g_alpha < 255 ? 180 * g_alpha / 255 : 180;
    for (int i = 0; i < w; i++) { cv_misch(cv, x0 + i, y0, farbe, a); cv_misch(cv, x0 + i, y0 + h - 1, farbe, a); }
    for (int j = 1; j < h - 1; j++) { cv_misch(cv, x0, y0 + j, farbe, a); cv_misch(cv, x0 + w - 1, y0 + j, farbe, a); }
}

/* Ein Zeichen: (x, y) = Stift und obere Kante der Schriftbox, prim = aufgeloeste Schrift der Box */
static void glyphe(struct canvas* cv, int x, int y, uint32_t c, int px, int prim, int f, int bold, int italic, uint32_t farbe) {
    int stil = (bold & 1) | (italic ? 2 : 0);
    int base = y + (prim >= WF_ID_BASIS ? txt_aufstieg_f(px, prim, stil) : txt_aufstieg(px));
    if (f >= WF_ID_BASIS) { glyphe_web(cv, x, base, c, px, f, bold, italic, farbe); return; }
    if (f == TOFU) { glyphe_tofu(cv, x, base, px, farbe); return; }
    glyphe_bitmap(cv, x, base - txt_aufstieg(px), (unsigned char)(c < 0x100 ? c : '?'), px, f == 1, bold, italic, farbe);
}

void txt_zeichen_roh(struct canvas* cv, int x, int y, uint32_t c, int px, int mono, int bold, uint32_t farbe) {
    txt_init();
    int prim = txt_schrift(mono);
    if (prim < WF_ID_BASIS) bold &= 1;
    int f = schrift_fuer(c, prim, bold);
    glyphe(cv, x, y, c, px, prim, f, bold, 0, farbe);
}

void txt_zeichnen(struct canvas* cv, int x, int y, const char* text, int start, int len, int px, int mono,
                  int bold, int italic, int ls, int tr, int pre, uint32_t farbe) {
    txt_init();
    long pen = (long)x * 16;
    int prim = txt_schrift(mono);
    int stil = prim >= WF_ID_BASIS ? ((bold & 3) | (italic ? 2 : 0)) : (bold & 1);
    int vor_ws = 0; uint32_t vor = 0; int vor_f = -2;
    for (int i = 0; i < len; ) {
        int l;
        uint32_t c = txt_zeichen_l(text, start + i, tr, &l);
        if (i + l > len) break;
        unsigned char roh = (unsigned char)text[start + i];
        c = formen(text, start + i, c, &l, len - i);
        i += l;
        if (!c || ignorierbar(c)) continue;
        if (!pre && ist_ws_cp(roh)) {
            if (vor_ws) continue;
            vor_ws = 1; c = ' ';
        } else vor_ws = 0;
        int f = schrift_fuer(c, prim, stil);
        if (vor && f == vor_f && f >= WF_ID_BASIS) pen += wf_kern16(f, stil, vor, c, px);
        vor = ist_ws_cp(c) ? 0 : c; vor_f = f;
        int px_x = (int)(pen >> 4);
        if (c != ' ' && c != 0xA0 && c != '\t' && c != 0x3000 && !(c >= 0x2000 && c <= 0x200A)) glyphe(cv, px_x, y, c, px, prim, f, stil, italic, farbe);
        pen += vorschub_in(c, px, f, stil) + (long)(fett_zuschlag(px, f, stil) + ls) * 16;
        if (c == '\t') pen += 24L * px;
    }
}

/* Wie txt_zeichnen, aber von rechts nach links (Wort mit RTL-Text, bidi.c): das erste Zeichen steht rechts aussen,
 * gespiegelte Zeichen (Klammern ...) werden getauscht. Breite wie txt_breite16 -> der Text fuellt dieselbe Box. */
void txt_zeichnen_rtl(struct canvas* cv, int x, int y, const char* text, int start, int len, int px, int mono,
                      int bold, int italic, int ls, int tr, int pre, uint32_t farbe) {
    txt_init();
    int prim = txt_schrift(mono);
    int stil = prim >= WF_ID_BASIS ? ((bold & 3) | (italic ? 2 : 0)) : (bold & 1);
    long pen = (long)x * 16 + txt_breite16(text, start, len, px, mono, stil, ls, tr);
    int vor_ws = 0;
    for (int i = 0; i < len; ) {
        int l;
        uint32_t c = txt_zeichen_l(text, start + i, tr, &l);
        if (i + l > len) break;
        unsigned char roh = (unsigned char)text[start + i];
        c = formen(text, start + i, c, &l, len - i);
        i += l;
        if (!c || ignorierbar(c)) continue;
        if (!pre && ist_ws_cp(roh)) {
            if (vor_ws) continue;
            vor_ws = 1; c = ' ';
        } else vor_ws = 0;
        c = bidi_spiegel(c);
        int f = schrift_fuer(c, prim, stil);
        pen -= vorschub_in(c, px, f, stil) + (long)(fett_zuschlag(px, f, stil) + ls) * 16;
        if (c == '\t') pen -= 24L * px;
        if (c != ' ' && c != 0xA0 && c != '\t' && c != 0x3000 && !(c >= 0x2000 && c <= 0x200A)) glyphe(cv, (int)(pen >> 4), y, c, px, prim, f, stil, italic, farbe);
    }
}


/* ─── Zellenglyphen fuer die Oberflaeche (8x16-Raster): Zeichen ausserhalb Latin-1 aus den Systemschriften ─── */
static int zelle_breit(uint32_t c) {
    return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1FAFF) ||
           (c >= 0x20000 && c <= 0x3FFFD);
}
static int zelle_null(uint32_t c) {
    return (c >= 0x0300 && c <= 0x036F) || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x2064) ||
           c == 0xFEFF || (c >= 0xFE00 && c <= 0xFE0F);
}
/* out = 16 Byte je Zelle (1 oder 2 Zellen); Rueckgabe Zellenzahl. Ohne Systemschriften: Kaestchen. */
int txt_zelle_glyph(uint32_t cp, uint8_t* out) {
    txt_systemschriften_laden();            /* einmal, bei der ersten Nicht-Latin-1-Zeichen */
    int breit = zelle_breit(cp), zellen = breit ? 2 : 1, cw = zellen * 8;
    for (int i = 0; i < 32; i++) out[i] = 0;
    if (zelle_null(cp)) return 1;
    g_ohne_farbe = 1;
    int f = txt_systemschriften_da() ? schrift_fuer(cp, g_sys[SYS_SANS], 0) : TOFU;
    g_ohne_farbe = 0;
    int ok = 0;
    if (f >= WF_ID_BASIS) {
        int px = breit ? 16 : 14;
        if (!breit) while (px > 8 && wf_adv16(f, 0, cp, px) > 8 * 16 + 8) px--;
        const struct wf_maske* m = wf_maske(f, 0, cp, px);
        if (m && m->w > 0 && m->h > 0) {
            int adv = wf_adv16(f, 0, cp, px) / 16; if (adv > cw) adv = cw;
            int x0 = m->links + (breit ? (cw - m->w) / 2 - m->links : (adv < cw ? 0 : 0));
            int y0 = 12 - m->oben;
            for (int y = 0; y < m->h; y++) {
                int yy = y0 + y; if (yy < 0 || yy > 15) continue;
                for (int x = 0; x < m->w; x++) {
                    int xx = x0 + x; if (xx < 0 || xx >= cw) continue;
                    if (m->a[y * m->w + x] >= 96) {
                        int cell = xx >> 3;
                        out[cell * 16 + yy] |= (uint8_t)(0x80 >> (xx & 7));
                        ok = 1;
                    }
                }
            }
        } else ok = 1;                      /* leere Maske (Leerzeichen): nichts zeichnen */
    }
    if (!ok) {                              /* Kaestchen */
        for (int y = 2; y < 14; y++) for (int x = 1; x < cw - 1; x++)
            if (y == 2 || y == 13 || x == 1 || x == cw - 2) out[(x >> 3) * 16 + y] |= (uint8_t)(0x80 >> (x & 7));
    }
    return zellen;
}
