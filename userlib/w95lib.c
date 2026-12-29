/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "w95lib.h"

/*
 * w95lib.c — Win95OS User-Space Bibliothek
 *
 * Alle Funktionen sind dünne Wrapper um INT 0x80 Syscalls.
 */

/* ═══════════════════════════════════════════
 * Roher Syscall
 * ═══════════════════════════════════════════ */

static inline uint64_t syscall(uint64_t num, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    register uint64_t r_rax __asm__("rax") = num;
    register uint64_t r_rdi __asm__("rdi") = a1;
    register uint64_t r_rsi __asm__("rsi") = a2;
    register uint64_t r_rdx __asm__("rdx") = a3;
    register uint64_t r_r10 __asm__("r10") = a4;
    register uint64_t r_r8  __asm__("r8")  = a5;
    /* Kernel clobbert r9, rcx, r11 ebenfalls */
    __asm__ volatile("int $0x80"
        : "+r"(r_rax), "+r"(r_rdi), "+r"(r_rsi), "+r"(r_rdx), "+r"(r_r10), "+r"(r_r8)
        :
        : "r9", "rcx", "r11", "memory");
    uint64_t ret = r_rax;
    return ret;
}

/* Vereinfachte Versionen */
static inline uint64_t syscall0(uint64_t num) {
    return syscall(num, 0, 0, 0, 0, 0);
}
static inline uint64_t syscall1(uint64_t num, uint64_t a1) {
    return syscall(num, a1, 0, 0, 0, 0);
}
static inline uint64_t syscall2(uint64_t num, uint64_t a1, uint64_t a2) {
    return syscall(num, a1, a2, 0, 0, 0);
}
static inline uint64_t syscall3(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3) {
    return syscall(num, a1, a2, a3, 0, 0);
}

/* Syscall-Nummern */
#define SYS_EXIT       0
#define SYS_WRITE      1
#define SYS_READ       2
#define SYS_OPEN       3
#define SYS_CLOSE      4
#define SYS_YIELD      5
#define SYS_GETPID     6
#define SYS_SLEEP      7
#define SYS_MKDIR      8
#define SYS_SEEK       13
#define SYS_CREATE     14
#define SYS_UNLINK     15
#define SYS_READDIR     9
#define SYS_STAT       10
#define SYS_OPENDIR    11
#define SYS_CLOSEDIR   12
#define SYS_MODIFIERS  141
#define SYS_GET_ARG    142
#define SYS_DATUM      143
#define SYS_EIGENER_PFAD 144
#define SYS_TEMP_PFAD    201
#define SYS_DATEI_OEFFNEN 202
#define SYS_DESKTOP_VERKN 226

#define SYS_WIN_CREATE    100
#define SYS_WIN_DESTROY   101
#define SYS_WIN_SET_TITLE 102
#define SYS_WIN_CAPTURE_RKLICK 103
#define SYS_WIN_NATIV     104
#define SYS_WIN_ZEIGER    106
#define SYS_WIN_GROESSE   105
#define SYS_GFX_FILL_RECT 110
#define SYS_GFX_ALPHA_RECT 118
#define SYS_GFX_DRAW_TEXT 111
#define SYS_GFX_DRAW_RECT 112
#define SYS_GFX_PUT_PIXEL 113
#define SYS_GFX_DRAW_LINE 114
#define SYS_GFX_DRAW_BEVEL 115
#define SYS_GFX_BATCH     116
#define SYS_GFX_BLIT      117
#define SYS_AUF_INFO      160
#define SYS_AUF_OEFFNEN   161
#define SYS_AUF_LESEN     162
#define SYS_AUF_SCHLIESSEN 163
#define SYS_TR 169
#define SYS_KAM_INFO 164
#define SYS_KAM_MODUS 165
#define SYS_KAM_OEFFNEN 166
#define SYS_KAM_BILD 167
#define SYS_KAM_SCHLIESSEN 168
#define SYS_KAM_TON_INFO 170
#define SYS_KAMERA 251
#define SYS_WIN_MENU 252
#define SYS_KAM_TON_OEFFNEN 171
#define SYS_KAM_TON_LESEN 172
#define SYS_KAM_TON_SCHLIESSEN 173
#define SYS_NETZ_VERBINDEN 174
#define SYS_NETZ_SENDEN 175
#define SYS_NETZ_LESEN 176
#define SYS_NETZ_SCHLIESSEN 177
#define SYS_NETZ_AUFLOESEN 178
#define SYS_TON_AUS_OEFFNEN 179
#define SYS_TON_KANAL_OEFFNEN    227   /* Nummern wie kernel/syscall_gui.h */
#define SYS_TON_KANAL_SCHREIBEN  228
#define SYS_TON_KANAL_FREI       229
#define SYS_TON_KANAL_LAUT       230
#define SYS_TON_KANAL_SCHLIESSEN 231
#define SYS_TON_KANAL_LAEUFT     232
#define SYS_TON_DATEI            233
#define SYS_TON_PUFFER           234
#define SYS_TON_KANAL_PAUSE      235
#define SYS_TON_FEHLERTEXT       236
#define SYS_UHR_STATUS     246
#define SYS_UHR_AKTION     247
#define SYS_UHR_SENDEN     248
#define SYS_UHR_DETAILS    249
#define SYS_ANRUFTON       250
#define SYS_MOBIL_STATUS   237
#define SYS_MOBIL_PIN      238
#define SYS_MOBIL_SMS_SEND 239
#define SYS_MOBIL_SMS_ERG  240
#define SYS_MOBIL_SMS_HOL  241
#define SYS_MOBIL_SMS_LOE  242
#define SYS_MOBIL_ANRUF    243
#define SYS_MOBIL_EINST    244
#define SYS_MOBIL_PROFIL   245
#define SYS_WIN_ZUSTAND    253
#define SYS_SPIEL_EINGABE 255
#define SYS_SPIELNETZ     256
#define SYS_ZEIT_UTC       254
#define SYS_TON_AUS_SCHREIBEN 180
#define SYS_TON_AUS_SCHLIESSEN 181
#define SYS_TON_AUS_INFO 182
#define SYS_NETZ_STATUS 183
#define SYS_NETZ_VERBINDEN_PRUEF 190
#define SYS_NETZ_FEHLER 191
#define SYS_OAUTH_START 195
#define SYS_OAUTH_ERGEBNIS 196
#define SYS_OAUTH_ENDE 197
#define SYS_VIRT_INFO 198
#define SYS_VIRT_TEST 199
#define SYS_HV 200
#define SYS_KONTEN 211
#define SYS_REG 210
#define SYS_NETZ_KLARTEXT 192
#define SYS_TON_AUS_LATENZ 194
#define SYS_NETZ_HOCHSTUFEN 193
#define SYS_ALLOC         150
#define SYS_EVT_POLL      120
#define SYS_EVT_WAIT      121
#define SYS_GET_TICKS     130
#define SYS_MOUSE_LEFT_HELD 140

/* ═══════════════════════════════════════════
 * System
 * ═══════════════════════════════════════════ */

void gfx_flush(void);

void sys_exit(void) {
    gfx_flush();
    syscall0(SYS_EXIT);
    while (1);  /* Sollte nie hierher kommen */
}

int sys_getpid(void) {
    return (int)syscall0(SYS_GETPID);
}

void sys_yield(void) {
    gfx_flush();
    syscall0(SYS_YIELD);
}

void sys_sleep(uint64_t ms) {
    gfx_flush();
    syscall1(SYS_SLEEP, ms);
}

/* ═══════════════════════════════════════════
 * Konsole
 * ═══════════════════════════════════════════ */

void print(const char* text) {
    size_t len = w95_strlen(text);
    syscall3(SYS_WRITE, 1, (uint64_t)text, len);
}

void putchar(char c) {
    syscall3(SYS_WRITE, 1, (uint64_t)&c, 1);
}

void print_int(int value) {
    if (value < 0) {
        putchar('-');
        value = -value;
    }
    if (value == 0) {
        putchar('0');
        return;
    }

    char buf[12];
    int pos = 0;
    while (value > 0) {
        buf[pos++] = '0' + value % 10;
        value /= 10;
    }
    for (int i = pos - 1; i >= 0; i--) {
        putchar(buf[i]);
    }
}

/* ═══════════════════════════════════════════
 * Dateien
 * ═══════════════════════════════════════════ */

int file_open(const char* path) {
    return (int)syscall1(SYS_OPEN, (uint64_t)path);
}

void file_close(int fd) {
    syscall1(SYS_CLOSE, (uint64_t)fd);
}

int file_read(int fd, void* buf, size_t count) {
    return (int)syscall3(SYS_READ, (uint64_t)fd, (uint64_t)buf, (uint64_t)count);
}

int file_write(int fd, const void* buf, size_t count) {
    return (int)syscall3(SYS_WRITE, (uint64_t)fd, (uint64_t)buf, (uint64_t)count);
}

int file_seek(int fd, int32_t offset, int whence) {
    return (int)syscall3(SYS_SEEK, (uint64_t)fd, (uint64_t)offset, (uint64_t)whence);
}
int64_t file_seek64(int fd, int64_t offset, int whence) {   /* Bit 8 in whence: 64-Bit-Position, Rueckgabe = neue Position */
    return (int64_t)syscall3(SYS_SEEK, (uint64_t)fd, (uint64_t)offset, (uint64_t)(whence | 0x100));
}
int64_t file_groesse64(int fd) {
    int64_t alt = file_seek64(fd, 0, 1); if (alt < 0) return -1;
    int64_t g = file_seek64(fd, 0, 2);
    file_seek64(fd, alt, 0);
    return g;
}

int dir_create(const char* path) {
    return (int)syscall1(SYS_MKDIR, (uint64_t)path);
}

int file_delete(const char* path) {
    return (int)syscall1(SYS_UNLINK, (uint64_t)path);
}

int file_create(const char* path) {
    return (int)syscall1(SYS_CREATE, (uint64_t)path);
}

/* ═══════════════════════════════════════════
 * Fenster
 * ═══════════════════════════════════════════ */

int win_create(const char* title, int x, int y, int w, int h) {
    return (int)syscall(SYS_WIN_CREATE, (uint64_t)title,
                        (uint64_t)x, (uint64_t)y, (uint64_t)w, (uint64_t)h);
}

void win_destroy(int win_id) {
    gfx_flush();
    syscall1(SYS_WIN_DESTROY, (uint64_t)win_id);
}

void win_set_title(int win_id, const char* title) {
    syscall2(SYS_WIN_SET_TITLE, (uint64_t)win_id, (uint64_t)title);
}

void win_capture_rightclick(int win_id) {
    syscall1(SYS_WIN_CAPTURE_RKLICK, (uint64_t)win_id);
}

void win_menue(int win_id, const struct menue_eintrag* e, int n) {
    syscall3(SYS_WIN_MENU, (uint64_t)win_id, (uint64_t)e, (uint64_t)n);
}

void win_nativ(int win_id) {
    syscall1(SYS_WIN_NATIV, (uint64_t)win_id);
}

int win_groesse(int win_id, int* w, int* h) {
    uint64_t r = syscall1(SYS_WIN_GROESSE, (uint64_t)win_id);
    if (w) *w = (int)(r >> 32);
    if (h) *h = (int)(r & 0xFFFFFFFFu);
    return r != 0;
}

/* ═══════════════════════════════════════════
 * Zeichenbefehle sammeln (Batch)
 *
 * gfx_* haengen ihren Befehl an einen Puffer an; abgeschickt wird er in
 * EINEM Syscall bei gfx_flush() — das passiert automatisch vor
 * evt_poll/evt_wait/sys_sleep/sys_yield/win_destroy/sys_exit und wenn
 * der Puffer voll ist. Grund: siehe SYS_GFX_BATCH im Kernel.
 * ═══════════════════════════════════════════ */

struct gfx_rec { uint32_t op; int32_t a, b, c, d; uint32_t farbe; uint32_t textlen; uint32_t reserviert; };
#define BATCH_MAX 65536
static uint8_t batch_buf[BATCH_MAX] __attribute__((aligned(8)));
static uint32_t batch_len = 0;
static int batch_win = -1;

void gfx_flush(void) {
    if (batch_len > 0 && batch_win >= 0)
        syscall3(SYS_GFX_BATCH, (uint64_t)batch_win, (uint64_t)batch_buf, (uint64_t)batch_len);
    batch_len = 0;
}

/* Zeigerbereiche eines Programms ohne Widgets (eigene Textflaechen, Zeichenflaechen): zeiger_bereich() beim Zeichnen aufrufen */
static int zg_gezeichnet;
#define ZG_MAX 32
static struct { int x, y, w, h, form; } zg_l[ZG_MAX];
static int zg_n, zg_im_bild, zg_neu;
void zeiger_bereich(int x, int y, int w, int h, int form) {
    if (w <= 0 || h <= 0) return;
    if (zg_neu) { zg_n = 0; zg_neu = 0; }
    zg_im_bild = 1;
    for (int i = 0; i < zg_n; i++)
        if (zg_l[i].x == x && zg_l[i].y == y && zg_l[i].w == w && zg_l[i].h == h) { zg_l[i].form = form; return; }
    if (zg_n >= ZG_MAX) { for (int i = 1; i < zg_n; i++) zg_l[i - 1] = zg_l[i]; zg_n--; }
    zg_l[zg_n].x = x; zg_l[zg_n].y = y; zg_l[zg_n].w = w; zg_l[zg_n].h = h; zg_l[zg_n].form = form; zg_n++;
}

void gfx_blit(int win_id, int x, int y, int w, int h, const uint32_t* pixel) {
    zg_gezeichnet = 1;
    gfx_flush();   /* Reihenfolge: erst gesammelte Befehle, dann das Bild */
    syscall(SYS_GFX_BLIT, (uint64_t)win_id,
             ((uint64_t)(uint32_t)x << 32) | (uint32_t)y,
             ((uint64_t)(uint32_t)w << 32) | (uint32_t)h, (uint64_t)pixel, 0);
}

void* sys_alloc(uint64_t seiten) {
    return (void*)syscall1(SYS_ALLOC, seiten);
}

static void batch_add(int win, uint32_t op, int a, int b, int c, int d, uint32_t farbe, const char* text) {
    zg_gezeichnet = 1;
    uint32_t tl = 0;
    if (text) { tl = (uint32_t)w95_strlen(text); if (tl > 255) tl = 255; }
    uint32_t gesamt = (uint32_t)sizeof(struct gfx_rec) + ((tl + 3) & ~3u);
    if (win != batch_win || batch_len + gesamt > BATCH_MAX) { gfx_flush(); batch_win = win; }
    struct gfx_rec* r = (struct gfx_rec*)(batch_buf + batch_len);
    r->op = op; r->a = a; r->b = b; r->c = c; r->d = d; r->farbe = farbe;
    r->textlen = tl; r->reserviert = 0;
    uint8_t* tp = batch_buf + batch_len + sizeof(struct gfx_rec);
    for (uint32_t i = 0; i < ((tl + 3) & ~3u); i++) tp[i] = (i < tl) ? (uint8_t)text[i] : 0;
    batch_len += gesamt;
}

/* ═══════════════════════════════════════════
 * Grafik
 * ═══════════════════════════════════════════ */

void gfx_fill_rect(int win_id, int x, int y, int w, int h, uint32_t color) {
    batch_add(win_id, SYS_GFX_FILL_RECT, x, y, w, h, color, 0);
}

void gfx_alpha_rect(int win_id, int x, int y, int w, int h, uint32_t argb) {
    batch_add(win_id, SYS_GFX_ALPHA_RECT, x, y, w, h, argb, 0);
}

void gfx_draw_text(int win_id, int x, int y, const char* text, uint32_t color) {
    batch_add(win_id, SYS_GFX_DRAW_TEXT, x, y, 0, 0, color, text);
}

void gfx_put_pixel(int win_id, int x, int y, uint32_t color) {
    batch_add(win_id, SYS_GFX_PUT_PIXEL, x, y, 0, 0, color, 0);
}

void gfx_draw_bevel(int win_id, int x, int y, int w, int h, int raised) {
    batch_add(win_id, SYS_GFX_DRAW_BEVEL, x, y, w, h, (uint32_t)(raised != 0), 0);
}

void gfx_draw_rect(int win_id, int x, int y, int w, int h, uint32_t color) {
    batch_add(win_id, SYS_GFX_DRAW_RECT, x, y, w, h, color, 0);
}

/* Waagerecht, senkrecht und diagonal (Bresenham, im Kernel). */
void gfx_draw_line(int win_id, int x1, int y1, int x2, int y2, uint32_t color) {
    batch_add(win_id, SYS_GFX_DRAW_LINE, x1, y1, x2, y2, color, 0);
}

/* ═══════════════════════════════════════════
 * Events
 * ═══════════════════════════════════════════ */

/* ─── Dreistufige Knopf-Rueckmeldung (Win95) auch in Programmen ───
 * Wie im Kernel (wm.c, wm_knopf_tick): 1 normal, 2 Zeiger darueber (grauer
 * Rahmen innen), 3 gedrueckt (versenkt, Beschriftung 1 Pixel versetzt).
 * Die Reaktion (EVT_CLICK) kommt erst beim Loslassen, nachdem der gedrueckte
 * Zustand gezeichnet wurde; wer den Zeiger gedrueckt vom Knopf wegzieht und
 * dort loslaesst, bricht den Klick ab.
 *
 * Alles steckt hier in evt_poll/evt_wait, damit jedes Programm es ohne
 * eigenen Code bekommt: wg_knopf() meldet seine Lage beim Zeichnen (Anmelde-
 * liste in widgets.c), diese Schicht haelt Hover-/Druckzustand und tauscht
 * den Klick gegen ein EVT_REDRAW (Zustand zeichnen) und liefert ihn beim
 * Loslassen nach. Programme ohne wg_knopf (Widgets nicht eingebunden) merken
 * nichts: die schwachen Verweise sind dann 0 und alles laeuft wie vorher.
 * Nur Knoepfe, die ueber wg_knopf() gezeichnet werden, sind betroffen. */
extern int  wg_reg_treffer(int32_t, int32_t, int, int32_t*, int32_t*, int32_t*, int32_t*) __attribute__((weak));
extern void wg_maus_zustand(int32_t, int32_t, int, int32_t, int32_t, int) __attribute__((weak));
extern int  wg_reg_gedrueckt_gezeichnet(void) __attribute__((weak));
extern void wg_reg_gezeichnet_zuruecksetzen(void) __attribute__((weak));

static int kn_ph;                       /* 0 frei, 1 gehalten, 2 losgelassen (wartet auf den gezeichneten Druckzustand) */
static int32_t kn_x, kn_y, kn_w, kn_h;  /* gedrueckter Knopf */
static int32_t kn_sx, kn_sy;            /* wo gedrueckt wurde (= Klickposition fuers Programm) */
static int32_t kn_mx = -1, kn_my = -1;  /* letzte bekannte Zeigerlage */
static int kn_drin;                     /* Zeiger gerade auf dem gedrueckten Knopf */
static uint64_t kn_t0;
static uint32_t kn_win;
static int kn_neu;                      /* ein EVT_REDRAW ist faellig */
static int kn_gesendet;                 /* waehrend des Drucks wurde schon ein EVT_REDRAW geliefert (Programme leeren ihre Ereignisse in einer Schleife und zeichnen erst danach: nicht wiederholen) */
static int kn_hov_ok;                   /* Knopf unter dem Zeiger (Stufe 2) */
static int32_t kn_hx, kn_hy, kn_hw, kn_hh;

/* Zeigerform: wg_textfeld_zeichnen & Co. melden Bereiche (widgets.c); bei jeder Mausbewegung geht die Form des Bereichs unter dem Zeiger an den Kernel */
extern int  wg_zeiger_form(int32_t, int32_t, int) __attribute__((weak));
extern void wg_zeiger_rahmen_ende(void) __attribute__((weak));
static int zg_letzte = -1;
static int zg_mx, zg_my, zg_fenster = -1;      /* letzte Mauslage, zum Neubestimmen nach dem Zeichnen */
static void zg_setzen(void) {
    int f = -1;
    for (int i = zg_n - 1; i >= 0 && f < 0; i--)
        if (zg_mx >= zg_l[i].x && zg_mx < zg_l[i].x + zg_l[i].w && zg_my >= zg_l[i].y && zg_my < zg_l[i].y + zg_l[i].h) f = zg_l[i].form;
    if (f < 0 && wg_zeiger_form) f = wg_zeiger_form(zg_mx, zg_my, -1);
    if (f < 0) f = 0;
    if (f != zg_letzte) { zg_letzte = f; syscall2(SYS_WIN_ZEIGER, (uint64_t)zg_fenster, (uint64_t)f); }
}
static void zg_rahmen(void) {
    if (!zg_gezeichnet) return;
    zg_gezeichnet = 0;
    if (wg_zeiger_rahmen_ende) wg_zeiger_rahmen_ende();
    if (!zg_im_bild) zg_n = 0;
    zg_im_bild = 0; zg_neu = 1;
    if (zg_fenster >= 0) zg_setzen();          /* die Bereiche koennen sich geaendert haben, ohne dass die Maus sich bewegt */
}
static void zg_melden(struct event* e) {
    if (e->type != EVT_MOVE) return;
    zg_mx = e->param1; zg_my = e->param2; zg_fenster = (int)e->window_id;
    zg_setzen();
}

static int kn_bereit(void) {
    return wg_reg_treffer && wg_maus_zustand && wg_reg_gedrueckt_gezeichnet && wg_reg_gezeichnet_zuruecksetzen;
}
static int kn_im_knopf(int32_t x, int32_t y) { return x >= kn_x && x < kn_x + kn_w && y >= kn_y && y < kn_y + kn_h; }
static void kn_ereignis(struct event* e, uint32_t type) { e->type = type; e->window_id = kn_win; e->param1 = 0; e->param2 = 0; }

/* Vor dem Abholen: ausstehende eigene Ereignisse. 1 = *e ist gefuellt. */
static int kn_vor(struct event* e) {
    if (!kn_bereit()) return 0;
    if (kn_ph == 1 && !mouse_left_held()) kn_ph = 2;
    if (kn_ph == 2) {
        uint64_t dt = sys_get_ticks() - kn_t0;
        /* Erst muss der gedrueckte Zustand gezeichnet sein (hoechstens 0,3 s warten, falls ein Programm kein
         * EVT_REDRAW auswertet) und mindestens 30 ms zu sehen gewesen sein. Beim Abbruch entfaellt beides. */
        if (kn_drin) {
            if (!wg_reg_gedrueckt_gezeichnet() && dt <= 30) {
                if (kn_gesendet) return 0;               /* das Programm kommt gleich zum Zeichnen */
                kn_gesendet = 1; kn_neu = 0; kn_ereignis(e, EVT_REDRAW); return 1;
            }
            if (dt < 3) return 0;
        }
        int treffer = kn_drin;
        kn_ph = 0; kn_hov_ok = 0;
        wg_maus_zustand(kn_mx, kn_my, 0, -1, -1, 0);   /* Zeiger noch darueber: wieder Stufe 2 */
        kn_neu = 1;                                    /* danach flach bzw. mit Rahmen neu zeichnen */
        if (treffer) { e->type = EVT_CLICK; e->window_id = kn_win; e->param1 = kn_sx; e->param2 = kn_sy; return 1; }
        kn_neu = 0; kn_ereignis(e, EVT_REDRAW); return 1;   /* Abbruch: kein Klick */
    }
    if (kn_neu) { kn_neu = 0; if (kn_ph != 0) kn_gesendet = 1; kn_ereignis(e, EVT_REDRAW); return 1; }
    return 0;
}

/* Nach dem Abholen eines echten Ereignisses. 1 = ans Programm weitergeben, 0 = verschluckt. */
extern int wg_textfeld_maus(int fenster, int32_t mx, int32_t my, int art) __attribute__((weak));
static int kn_nach(struct event* e) {
    zg_melden(e);
    if (wg_textfeld_maus) {       /* Textfelder: Schreibmarke setzen, per Ziehen markieren */
        if (e->type == EVT_CLICK) wg_textfeld_maus(-1, (int32_t)e->param1, (int32_t)e->param2, 0);
        else if (e->type == EVT_MOVE) {
            if (mouse_left_held()) { if (wg_textfeld_maus(-1, (int32_t)e->param1, (int32_t)e->param2, 1)) e->type = EVT_REDRAW; }
            else wg_textfeld_maus(-1, (int32_t)e->param1, (int32_t)e->param2, 2);
        }
    }
    if (!kn_bereit()) return 1;
    if (e->type == EVT_MOVE) {
        int32_t x = e->param1, y = e->param2;
        kn_mx = x; kn_my = y; kn_win = e->window_id;
        if (kn_ph == 1) {
            int d = kn_im_knopf(x, y);
            if (d != kn_drin) { kn_drin = d; kn_neu = 1; }   /* weggezogen = wieder erhaben, zurueck = wieder versenkt */
            wg_maus_zustand(x, y, 1, kn_sx, kn_sy, 1);
        } else if (kn_ph == 0) {
            int32_t hx = 0, hy = 0, hw = 0, hh = 0;
            int ok = wg_reg_treffer(x, y, -1, &hx, &hy, &hw, &hh);
            wg_maus_zustand(x, y, 0, -1, -1, 0);
            if (ok != kn_hov_ok || (ok && (hx != kn_hx || hy != kn_hy || hw != kn_hw || hh != kn_hh))) {
                kn_hov_ok = ok; kn_hx = hx; kn_hy = hy; kn_hw = hw; kn_hh = hh;
                kn_neu = 1;
            }
        }
        return 1;
    }
    if (e->type == EVT_CLICK && kn_ph == 0) {
        int32_t hx = 0, hy = 0, hw = 0, hh = 0;
        if (wg_reg_treffer(e->param1, e->param2, -1, &hx, &hy, &hw, &hh)) {
            kn_ph = 1; kn_x = hx; kn_y = hy; kn_w = hw; kn_h = hh;
            kn_sx = e->param1; kn_sy = e->param2; kn_mx = kn_sx; kn_my = kn_sy;
            kn_drin = 1; kn_t0 = sys_get_ticks(); kn_win = e->window_id; kn_hov_ok = 0; kn_gesendet = 0;
            wg_reg_gezeichnet_zuruecksetzen();
            wg_maus_zustand(kn_sx, kn_sy, 1, kn_sx, kn_sy, 1);
            kn_neu = 1;                      /* gedrueckten Zustand zeichnen lassen; der Klick folgt beim Loslassen */
            return 0;
        }
    }
    if ((e->type == EVT_UNFOCUS || e->type == EVT_FOCUS) && kn_ph == 0 && kn_hov_ok) {
        wg_maus_zustand(-1, -1, 0, -1, -1, 0);   /* Fenster nicht mehr aktiv: kein Zeigerrahmen */
        kn_hov_ok = 0; kn_neu = 1;
    }
    return 1;
}

int evt_poll(struct event* evt) {
    zg_rahmen();
    gfx_flush();
    for (;;) {
        if (kn_vor(evt)) return 1;
        if (!(int)syscall1(SYS_EVT_POLL, (uint64_t)evt)) return 0;
        if (kn_nach(evt)) return 1;
        gfx_flush();
    }
}

int evt_wait(struct event* evt) {
    zg_rahmen();
    for (;;) {
        gfx_flush();
        if (kn_vor(evt)) return 1;
        if (kn_ph == 0) {
            int r = (int)syscall1(SYS_EVT_WAIT, (uint64_t)evt);
            if (!r) return 0;
            if (kn_nach(evt)) return r;
        } else {                              /* Knopf gehalten: nicht blockieren, Loslassen beobachten */
            if ((int)syscall1(SYS_EVT_POLL, (uint64_t)evt)) { if (kn_nach(evt)) return 1; }
            else sys_sleep(5);
        }
    }
}

uint64_t sys_get_ticks(void) {
    return syscall0(SYS_GET_TICKS);
}

int eigener_pfad(char* buf, int max) { return (int)syscall2(SYS_EIGENER_PFAD, (uint64_t)buf, (uint64_t)max); }
int desktop_verknuepfung(const char* pfad, const char* name) { return (int)syscall2(SYS_DESKTOP_VERKN, (uint64_t)pfad, (uint64_t)name); }
int datei_mit_programm_oeffnen(const char* pfad) { return (int)syscall1(SYS_DATEI_OEFFNEN, (uint64_t)pfad); }
int temp_ordner(char* buf, int max) { return (int)syscall2(SYS_TEMP_PFAD, (uint64_t)buf, (uint64_t)max); }
int temp_datei(char* buf, int max, const char* endung) {
    static const char hx[] = "0123456789ABCDEF";
    static uint32_t zaehler;
    int n = temp_ordner(buf, max);
    if (n <= 0 || n + 14 >= max) return -1;
    if (!endung || !endung[0]) endung = "TMP";
    for (int versuch = 0; versuch < 64; versuch++) {
        uint32_t z = (uint32_t)(sys_get_ticks() * 2654435761u) ^ (++zaehler * 40503u);
        int p = n;
        buf[p++] = '\\'; buf[p++] = '~'; buf[p++] = 'W'; buf[p++] = '9'; buf[p++] = '5';
        for (int s = 12; s >= 0; s -= 4) buf[p++] = hx[(z >> s) & 15];
        buf[p++] = '.';
        for (int i = 0; endung[i] && i < 3 && p < max - 1; i++) buf[p++] = endung[i];
        buf[p] = 0;
        int fd = file_open(buf);
        if (fd >= 0) { file_close(fd); continue; }   /* gibt es schon */
        if (file_create(buf) == 0) return p;
    }
    buf[n] = 0;
    return -1;
}
/* Paketordner und Name aus dem eigenen Pfad ziehen: ...\PROGRAMME(Ix64)\<Name>\... (alle Benutzer) oder ...\BENUTZER\<Benutzer>\I_Bx64\<Name>\...
 * (nur ein Benutzer). Rueckgabe 0 = kein Paketprogramm, 1 = alle Benutzer, 2 = Benutzerbereich (user gefuellt). Muss mit kernel/paket.h uebereinstimmen. */
static int paket_name_aus_pfad(char* name, int max, char* user, int umax) {
    char pf[300];
    int n = eigener_pfad(pf, sizeof pf);
    if (n <= 0) return 0;
    for (int art = 1; art <= 2; art++) {
        static const char M1[] = "\\PROGRAMME(IX64)\\";
        static const char M2[] = "\\BENUTZER\\";
        const char* M = art == 1 ? M1 : M2;
        int ml = art == 1 ? (int)sizeof(M1) - 1 : (int)sizeof(M2) - 1;
        for (int i = 0; i + ml < n; i++) {
            int ok = 1;
            for (int k = 0; k < ml && ok; k++) {
                char c = pf[i + k]; if (c >= 'a' && c <= 'z') c = (char)(c - 32);
                if (c != M[k]) ok = 0;
            }
            if (!ok) continue;
            int p = i + ml;
            if (art == 2) {
                int q = 0;
                while (p < n && pf[p] != '\\' && q < umax - 1) user[q++] = pf[p++];
                user[q] = 0;
                if (q == 0 || pf[p] != '\\') continue;
                p++;
                static const char M3[] = "PROGRAMME(I_BX64)\\";
                int ok3 = 1;
                for (int k = 0; k < (int)sizeof(M3) - 1 && ok3; k++) {
                    char c = p + k < n ? pf[p + k] : 0; if (c >= 'a' && c <= 'z') c = (char)(c - 32);
                    if (c != M3[k]) ok3 = 0;
                }
                if (!ok3) continue;
                p += (int)sizeof(M3) - 1;
            }
            int q = 0;
            while (p < n && pf[p] != '\\' && q < max - 1) name[q++] = pf[p++];
            name[q] = 0;
            return (p < n && pf[p] == '\\') ? art : 0;       /* Name muss von einem weiteren Ordnerteil gefolgt sein (Datei im Paketordner) */
        }
    }
    return 0;
}
static int pk_anhaengen(char* buf, int p, int max, const char* t) { while (*t && p < max - 1) buf[p++] = *t++; buf[p] = 0; return p; }
int programm_ordner(char* buf, int max) {
    char name[40], user[40];
    int art = paket_name_aus_pfad(name, sizeof name, user, sizeof user);
    if (!art) return 0;
    int p = 0;
    if (art == 1) p = pk_anhaengen(buf, p, max, "C:\\PROGRAMME(Ix64)\\");
    else { p = pk_anhaengen(buf, p, max, "C:\\BENUTZER\\"); p = pk_anhaengen(buf, p, max, user); p = pk_anhaengen(buf, p, max, "\\Programme(I_Bx64)\\"); }
    p = pk_anhaengen(buf, p, max, name);
    return p;
}
int programm_datenordner(char* buf, int max) {
    char name[40], user[40];
    int art = paket_name_aus_pfad(name, sizeof name, user, sizeof user);
    if (!art) return 0;
    int p = 0;
    if (art == 1) { dir_create("C:\\DATEN"); p = pk_anhaengen(buf, p, max, "C:\\DATEN\\"); }
    else {
        p = pk_anhaengen(buf, p, max, "C:\\BENUTZER\\"); p = pk_anhaengen(buf, p, max, user);
        dir_create(buf);
        p = pk_anhaengen(buf, p, max, "\\Daten(Be)"); dir_create(buf); p = pk_anhaengen(buf, p, max, "\\");
    }
    p = pk_anhaengen(buf, p, max, name);
    dir_create(buf);
    return p;
}

int start_arg(char* buf, int max) { return (int)syscall2(SYS_GET_ARG, (uint64_t)buf, (uint64_t)max); }

void datum_zeit(int* jahr, int* monat, int* tag, int* std, int* min, int* sek) {
    uint64_t v = syscall0(SYS_DATUM);
    if (jahr)  { *jahr  = (int)(v >> 40); }
    if (monat) { *monat = (int)((v >> 32) & 255); }
    if (tag)   { *tag   = (int)((v >> 24) & 255); }
    if (std)   { *std   = (int)((v >> 16) & 255); }
    if (min)   { *min   = (int)((v >> 8) & 255); }
    if (sek)   { *sek   = (int)(v & 255); }
}

int modifiers(void) { return (int)syscall0(SYS_MODIFIERS); }

int dir_open(const char* p)  { return (int)syscall1(SYS_OPENDIR, (uint64_t)p); }
int dir_read(int h, struct dir_eintrag* e) { return (int)syscall2(SYS_READDIR, (uint64_t)h, (uint64_t)e); }
void dir_close(int h) { syscall1(SYS_CLOSEDIR, (uint64_t)h); }
int file_stat(const char* p, struct dir_eintrag* e) { return (int)syscall2(SYS_STAT, (uint64_t)p, (uint64_t)e); }

int mouse_left_held(void) {
    return (int)syscall0(SYS_MOUSE_LEFT_HELD);
}

/* ═══════════════════════════════════════════
 * String-Hilfsfunktionen
 * ═══════════════════════════════════════════ */

size_t w95_strlen(const char* str) {
    size_t len = 0;
    while (str[len]) len++;
    return len;
}

void w95_strcpy(char* dest, const char* src) {
    while ((*dest++ = *src++));
}

int w95_strcmp(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return *(unsigned char*)a - *(unsigned char*)b;
}

/* libc-Namen fuer eingebundenen Kernel-/Fremdcode (webm.c, libopus) */
int strcmp(const char* a, const char* b) { return w95_strcmp(a, b); }
int abs(int a) { return a < 0 ? -a : a; }

void* w95_memset(void* dest, int val, size_t count) {
    uint8_t* d = (uint8_t*)dest;
    for (size_t i = 0; i < count; i++) d[i] = (uint8_t)val;
    return dest;
}

void* w95_memcpy(void* dest, const void* src, size_t count) {
    uint8_t* d = (uint8_t*)dest;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < count; i++) d[i] = s[i];
    return dest;
}


/* ── Aufnahme (Mikrofon / Line-In) ── */
int aufnahme_info(char* name, int max) { return (int)(int64_t)syscall2(SYS_AUF_INFO, (uint64_t)name, (uint64_t)max); }
int aufnahme_oeffnen(uint32_t rate, int kanaele) { return (int)(int64_t)syscall2(SYS_AUF_OEFFNEN, rate, (uint64_t)kanaele); }
int aufnahme_lesen(void* buf, int max) { return (int)(int64_t)syscall2(SYS_AUF_LESEN, (uint64_t)buf, (uint64_t)max); }
void aufnahme_schliessen(void) { syscall(SYS_AUF_SCHLIESSEN, 0, 0, 0, 0, 0); }
/* Uebersetzung (Systemsprache) fuer die Widgets in Benutzerprogrammen: widgets.c ruft tr_schwach() auf, wenn es
 * vorhanden ist. Der Kernel uebersetzt auch bei gfx_draw_text selbst; die Widgets zeichnen aber Pixel fuer Pixel. */
const char* tr_schwach(const char* de) {
    static char puf[8][260]; static int n;
    if (!de || !de[0]) return de;
    char* o = puf[n++ & 7];
    return (int)(int64_t)syscall3(SYS_TR, (uint64_t)de, (uint64_t)o, 260) > 0 ? o : de;
}
int kamera_info(char* name, int max) { return (int)(int64_t)syscall2(SYS_KAM_INFO, (uint64_t)name, (uint64_t)max); }
int kamera_modus(int index, struct kam_modus* m) { return (int)(int64_t)syscall2(SYS_KAM_MODUS, (uint64_t)index, (uint64_t)m); }
int kamera_oeffnen(int modus, int fps) { return (int)(int64_t)syscall2(SYS_KAM_OEFFNEN, (uint64_t)modus, (uint64_t)fps); }
int kamera_bild(void* buf, int max, uint32_t* meta) { return (int)(int64_t)syscall3(SYS_KAM_BILD, (uint64_t)buf, (uint64_t)max, (uint64_t)meta); }
void kamera_schliessen(void) { syscall(SYS_KAM_SCHLIESSEN, 0, 0, 0, 0, 0); }
int kamera_ton_info(void) { return (int)(int64_t)syscall(SYS_KAM_TON_INFO, 0, 0, 0, 0, 0); }
int kamera_ton_oeffnen(int rate, int kanaele) { return (int)(int64_t)syscall2(SYS_KAM_TON_OEFFNEN, (uint64_t)rate, (uint64_t)kanaele); }
int kamera_ton_lesen(void* buf, int max) { return (int)(int64_t)syscall2(SYS_KAM_TON_LESEN, (uint64_t)buf, (uint64_t)max); }
void kamera_ton_schliessen(void) { syscall(SYS_KAM_TON_SCHLIESSEN, 0, 0, 0, 0, 0); }
static int kamera_op(int op, uint64_t a, uint64_t b) { return (int)(int64_t)syscall3(SYS_KAMERA, (uint64_t)op, a, b); }
int kamera_rolle_info(int rolle, struct kam_info* i) { return kamera_op(0, (uint64_t)rolle, (uint64_t)i); }
int kamera_waehlen(int rolle) { return kamera_op(1, (uint64_t)rolle, 0); }
int kamera_vertauschen(void) { return kamera_op(2, 0, 0); }
int kamera_spiegeln_merken(int rolle, int an) { return kamera_op(3, (uint64_t)rolle, (uint64_t)an); }
int kamera_standard_setzen(int rolle) { return kamera_op(4, (uint64_t)rolle, 0); }
int kamera_ton_oeffnen_von(int andere, int rate) { return kamera_op(5, (uint64_t)andere, (uint64_t)rate); }
/* Systemweite Zwischenablage (Text) + Anbindung der Textfelder (widgets.c) */
#define SYS_ZW_SETZEN 220
#define SYS_ZW_LESEN  221
void zwischenablage_text_setzen(const char* t) { int n = 0; while (t && t[n]) n++; syscall2(SYS_ZW_SETZEN, (uint64_t)t, (uint64_t)n); }
int zwischenablage_text_lesen(char* buf, int max) { return (int)(int64_t)syscall2(SYS_ZW_LESEN, (uint64_t)buf, (uint64_t)max); }
/* Drucken: Seiten an den Druckdialog des Systems abgeben (w Pixel breit, zeilen <= h) */
#define SYS_DRUCK_BEGINNEN 222
#define SYS_DRUCK_SEITE    223
#define SYS_DRUCK_OEFFNEN  224
#define SYS_DRUCK_ORIGINAL 225
int druck_beginnen(const char* titel, int w, int h, int seiten_max) { return (int)(int64_t)syscall(SYS_DRUCK_BEGINNEN, (uint64_t)titel, (uint64_t)w, (uint64_t)h, (uint64_t)seiten_max, 0); }
int druck_seite(const uint32_t* px, int zeilen) { return (int)(int64_t)syscall2(SYS_DRUCK_SEITE, (uint64_t)px, (uint64_t)zeilen); }
int druck_original(const void* daten, uint32_t n) { return (int)(int64_t)syscall2(SYS_DRUCK_ORIGINAL, (uint64_t)daten, (uint64_t)n); }
int druck_oeffnen(void) { return (int)(int64_t)syscall(SYS_DRUCK_OEFFNEN, 0, 0, 0, 0, 0); }
int druck_bild(const char* titel, const uint32_t* px, int w, int h) {
    if (druck_beginnen(titel, w, h, 1) != 0) return -1;
    if (druck_seite(px, h) != 0) return -1;
    return druck_oeffnen();
}
int wg_hook_mods(void) { return modifiers(); }
uint64_t wg_hook_ticks(void) { return sys_get_ticks(); }
void wg_hook_zw_setzen(const char* t) { zwischenablage_text_setzen(t); }
const char* wg_hook_zw_lesen(void) { static char puf[16384]; int n = zwischenablage_text_lesen(puf, (int)sizeof puf); return n > 0 ? puf : 0; }
int netz_verbinden_start(uint32_t ip, int port, const uint8_t* pin, const char* name) { return (int)(int64_t)syscall(SYS_NETZ_VERBINDEN, ip, (uint64_t)port, (uint64_t)pin, (uint64_t)name, 0); }
int netz_verbinden_status(uint8_t* fp_aus, int abbrechen) { return (int)(int64_t)syscall2(SYS_NETZ_STATUS, (uint64_t)fp_aus, (uint64_t)abbrechen); }
int netz_senden(int h, const void* buf, int len) { return (int)(int64_t)syscall3(SYS_NETZ_SENDEN, (uint64_t)h, (uint64_t)buf, (uint64_t)len); }
int netz_lesen(int h, void* buf, int max) { return (int)(int64_t)syscall3(SYS_NETZ_LESEN, (uint64_t)h, (uint64_t)buf, (uint64_t)max); }
int netz_verbinden_pruef_start(int port, const char* host) { return (int)(int64_t)syscall2(SYS_NETZ_VERBINDEN_PRUEF, (uint64_t)port, (uint64_t)host); }
int netz_klartext_start(uint32_t ip, int port, const char* name) { return (int)(int64_t)syscall(SYS_NETZ_KLARTEXT, ip, (uint64_t)port, (uint64_t)name, 0, 0); }
int netz_hochstufen_start(int h, int pruef, const uint8_t* pin, const char* name) { return (int)(int64_t)syscall(SYS_NETZ_HOCHSTUFEN, (uint64_t)h, (uint64_t)pruef, (uint64_t)pin, (uint64_t)name, 0); }
int oauth_start(const char* url, const char* anfang) { return (int)(int64_t)syscall2(SYS_OAUTH_START, (uint64_t)url, (uint64_t)anfang); }
int oauth_ergebnis(char* buf, int max) { return (int)(int64_t)syscall2(SYS_OAUTH_ERGEBNIS, (uint64_t)buf, (uint64_t)max); }
int hv_aufruf(int befehl, void* arg2, uint64_t arg3) { return (int)(int64_t)syscall(SYS_HV, (uint64_t)befehl, (uint64_t)arg2, arg3, 0, 0); }
int virt_test(struct virt_test_bericht* b) { return (int)syscall(SYS_VIRT_TEST, (uint64_t)b, 0, 0, 0, 0); }
int virt_info(struct virt_info* v) { return (int)syscall(SYS_VIRT_INFO, (uint64_t)v, 0, 0, 0, 0); }
void oauth_ende(void) { syscall(SYS_OAUTH_ENDE, 0, 0, 0, 0, 0); }
int netz_fehler(void) { return (int)(int64_t)syscall(SYS_NETZ_FEHLER, 0, 0, 0, 0, 0); }
int spielnetz(int op, int a, void* b, int c) { return (int)(int64_t)syscall(SYS_SPIELNETZ, (uint64_t)op, (uint64_t)a, (uint64_t)b, (uint64_t)c, 0); }
void netz_schliessen(int h) { syscall(SYS_NETZ_SCHLIESSEN, (uint64_t)h, 0, 0, 0, 0); }
uint32_t netz_aufloesen(const char* name) { return (uint32_t)syscall(SYS_NETZ_AUFLOESEN, (uint64_t)name, 0, 0, 0, 0); }
int ton_aus_info(void) { return (int)(int64_t)syscall(SYS_TON_AUS_INFO, 0, 0, 0, 0, 0); }
int ton_aus_oeffnen(int rate, int kanaele) { return (int)(int64_t)syscall2(SYS_TON_AUS_OEFFNEN, (uint64_t)rate, (uint64_t)kanaele); }
int ton_aus_schreiben(const void* buf, int bytes) { return (int)(int64_t)syscall2(SYS_TON_AUS_SCHREIBEN, (uint64_t)buf, (uint64_t)bytes); }
int ton_aus_latenz_ms(void) { return (int)(int64_t)syscall(SYS_TON_AUS_LATENZ, 0, 0, 0, 0, 0); }
void ton_aus_schliessen(void) { syscall(SYS_TON_AUS_SCHLIESSEN, 0, 0, 0, 0, 0); }
int ton_kanal_oeffnen(int rate, int kanaele) { return (int)(int64_t)syscall2(SYS_TON_KANAL_OEFFNEN, (uint64_t)rate, (uint64_t)kanaele); }
int ton_kanal_schreiben(int h, const void* buf, int bytes) { return (int)(int64_t)syscall(SYS_TON_KANAL_SCHREIBEN, (uint64_t)(int64_t)h, (uint64_t)buf, (uint64_t)(int64_t)bytes, 0, 0); }
int ton_kanal_frei(int h) { return (int)(int64_t)syscall(SYS_TON_KANAL_FREI, (uint64_t)(int64_t)h, 0, 0, 0, 0); }
int ton_datei_abspielen(const char* pfad, int lautstaerke, int flags) { return (int)(int64_t)syscall(SYS_TON_DATEI, (uint64_t)pfad, (uint64_t)(int64_t)lautstaerke, (uint64_t)(int64_t)flags, 0, 0); }
int ton_puffer_abspielen(const void* pcm, int bytes, int rate, int kanaele, int lautstaerke, int flags) {
    if (bytes <= 0 || rate <= 0 || rate > 0xFFFFFF) return TON_E_KEINE_HW;
    return (int)(int64_t)syscall(SYS_TON_PUFFER, (uint64_t)pcm, (uint64_t)bytes, (uint64_t)rate | ((uint64_t)(kanaele & 0xFF) << 24), (uint64_t)(int64_t)lautstaerke, (uint64_t)(int64_t)flags);
}
int ton_kanal_lautstaerke(int h, int lautstaerke) { return (int)(int64_t)syscall2(SYS_TON_KANAL_LAUT, (uint64_t)(int64_t)h, (uint64_t)(int64_t)lautstaerke); }
int ton_kanal_pause(int h, int an) { return (int)(int64_t)syscall2(SYS_TON_KANAL_PAUSE, (uint64_t)(int64_t)h, (uint64_t)(int64_t)an); }
int ton_kanal_laeuft(int h) { return (int)(int64_t)syscall(SYS_TON_KANAL_LAEUFT, (uint64_t)(int64_t)h, 0, 0, 0, 0); }
int ton_kanal_schliessen(int h, int sofort) { return (int)(int64_t)syscall2(SYS_TON_KANAL_SCHLIESSEN, (uint64_t)(int64_t)h, (uint64_t)(int64_t)sofort); }
int ton_fehlertext(char* buf, int max) { if (max <= 0) return 0; buf[0] = 0; return (int)(int64_t)syscall2(SYS_TON_FEHLERTEXT, (uint64_t)buf, (uint64_t)(int64_t)max); }

/* Kontoname Nr. index (0, 1, ...); Rueckgabe: Kontoart (0 Administrator, 1 Benutzer, 2 Gast) oder -1, wenn es keins mit dem Index gibt */
int konto_name(int index, char* name, int max) { return (int)(int64_t)syscall(SYS_KONTEN, (uint64_t)(int64_t)index, (uint64_t)name, (uint64_t)(int64_t)max, 0, 0); }

/* ── Mobilfunk (Modem, siehe kernel/mobilfunk.h) ── */
int uhr_status(struct uhr_status* s) { return (int)(int64_t)syscall2(SYS_UHR_STATUS, (uint64_t)s, (uint64_t)sizeof(struct uhr_status)); }
int anrufton_status(struct anrufton_status* s) { return (int)(int64_t)syscall2(SYS_ANRUFTON, (uint64_t)s, (uint64_t)sizeof(struct anrufton_status)); }
int uhr_aktion(int art) { return (int)(int64_t)syscall2(SYS_UHR_AKTION, (uint64_t)art, 0); }
int uhr_meldung(const char* text, int wichtig) { return (int)(int64_t)syscall3(SYS_UHR_SENDEN, 1, (uint64_t)text, (uint64_t)(wichtig ? 1 : 0)); }
int uhr_wecker_setzen(const struct uhr_wecker_st* w, int n) { return (int)(int64_t)syscall3(SYS_UHR_SENDEN, 2, (uint64_t)w, (uint64_t)n); }
int uhr_details(int zeile, char* buf, int max) { return (int)(int64_t)syscall3(SYS_UHR_DETAILS, (uint64_t)zeile, (uint64_t)buf, (uint64_t)max); }
int mobil_status(struct mobil_status* s) { return (int)(int64_t)syscall2(SYS_MOBIL_STATUS, (uint64_t)s, (uint64_t)sizeof(struct mobil_status)); }
int mobil_pin(const char* pin, int speichern) { return (int)(int64_t)syscall2(SYS_MOBIL_PIN, (uint64_t)pin, (uint64_t)(int64_t)speichern); }
int mobil_sms_senden(const char* pdu_hex, int tpdu_laenge) { return (int)(int64_t)syscall2(SYS_MOBIL_SMS_SEND, (uint64_t)pdu_hex, (uint64_t)(int64_t)tpdu_laenge); }
int mobil_sms_ergebnis(int kennung, int* code) { return (int)(int64_t)syscall2(SYS_MOBIL_SMS_ERG, (uint64_t)(int64_t)kennung, (uint64_t)code); }
int mobil_sms_holen(char* pdu_hex, int max, int* index) { return (int)(int64_t)syscall(SYS_MOBIL_SMS_HOL, (uint64_t)pdu_hex, (uint64_t)(int64_t)max, (uint64_t)index, 0, 0); }
int mobil_sms_loeschen(int index) { return (int)(int64_t)syscall2(SYS_MOBIL_SMS_LOE, (uint64_t)(int64_t)index, 0); }
int mobil_anruf(int aktion, const char* nummer) { return (int)(int64_t)syscall2(SYS_MOBIL_ANRUF, (uint64_t)(int64_t)aktion, (uint64_t)nummer); }
int mobil_profil(char* buf, int max) { return (int)(int64_t)syscall(SYS_MOBIL_PROFIL, (uint64_t)buf, (uint64_t)(int64_t)max, 0, 0, 0); }
const char* eigene_ordner(void) {
    static char o[320];
    int n = 0;
    if (mobil_profil(o, 300) == 0) while (n < 300 && o[n]) n++;
    if (n < 4 || o[n - 2] == '\\') { o[0] = 'C'; o[1] = ':'; o[2] = '\\'; o[3] = 0; return o; }   /* niemand angemeldet */
    const char* e = "EIGENE";
    while (*e) o[n++] = *e++;
    o[n] = 0;
    return o;
}
int mobil_einstellen(int art, const char* text, int zahl) { return (int)(int64_t)syscall(SYS_MOBIL_EINST, (uint64_t)(int64_t)art, (uint64_t)text, (uint64_t)(int64_t)zahl, 0, 0); }

/* ── Registrierung ── */
struct reg_aufruf_u {
    const char* pfad; const char* name; const char* name2; char* name_aus; uint32_t name_aus_max;
    void* daten; uint32_t daten_len, typ, index, len_aus, flags, anz1, anz2;
};
static int reg_rufen(int op, struct reg_aufruf_u* a) { return (int)(int64_t)syscall2(SYS_REG, (uint64_t)op, (uint64_t)a); }
static void reg_null(struct reg_aufruf_u* a, const char* pfad) { char* p = (char*)a; for (unsigned i = 0; i < sizeof *a; i++) p[i] = 0; a->pfad = pfad; }
int reg_key_erstellen(const char* pfad) { struct reg_aufruf_u a; reg_null(&a, pfad); return reg_rufen(1, &a); }
int reg_key_loeschen(const char* pfad, int rekursiv) { struct reg_aufruf_u a; reg_null(&a, pfad); a.flags = rekursiv ? 1 : 0; return reg_rufen(2, &a); }
int reg_key_umbenennen(const char* pfad, const char* neuer_name) { struct reg_aufruf_u a; reg_null(&a, pfad); a.name = neuer_name; return reg_rufen(3, &a); }
int reg_key_info(const char* pfad, uint32_t* anz_keys, uint32_t* anz_werte) {
    struct reg_aufruf_u a; reg_null(&a, pfad); int r = reg_rufen(4, &a);
    if (r == REG_OK) { if (anz_keys) *anz_keys = a.anz1; if (anz_werte) *anz_werte = a.anz2; }
    return r;
}
int reg_key_enum(const char* pfad, uint32_t index, char* name, uint32_t max) { struct reg_aufruf_u a; reg_null(&a, pfad); a.index = index; a.name_aus = name; a.name_aus_max = max; return reg_rufen(5, &a); }
int reg_wert_enum(const char* pfad, uint32_t index, char* name, uint32_t name_max, uint32_t* typ, void* daten, uint32_t daten_max, uint32_t* laenge) {
    struct reg_aufruf_u a; reg_null(&a, pfad); a.index = index; a.name_aus = name; a.name_aus_max = name_max; a.daten = daten; a.daten_len = daten_max;
    int r = reg_rufen(6, &a);
    if (r == REG_OK || r == REG_E_KLEIN) { if (typ) *typ = a.typ; if (laenge) *laenge = a.len_aus; }
    return r;
}
int reg_wert_lesen(const char* pfad, const char* name, uint32_t* typ, void* daten, uint32_t daten_max, uint32_t* laenge) {
    struct reg_aufruf_u a; reg_null(&a, pfad); a.name = name; a.daten = daten; a.daten_len = daten_max;
    int r = reg_rufen(7, &a);
    if (r == REG_OK || r == REG_E_KLEIN) { if (typ) *typ = a.typ; if (laenge) *laenge = a.len_aus; }
    return r;
}
int reg_wert_setzen(const char* pfad, const char* name, uint32_t typ, const void* daten, uint32_t laenge) { struct reg_aufruf_u a; reg_null(&a, pfad); a.name = name; a.typ = typ; a.daten = (void*)daten; a.daten_len = laenge; return reg_rufen(8, &a); }
int reg_wert_loeschen(const char* pfad, const char* name) { struct reg_aufruf_u a; reg_null(&a, pfad); a.name = name; return reg_rufen(9, &a); }
int reg_wert_umbenennen(const char* pfad, const char* alt, const char* neu) { struct reg_aufruf_u a; reg_null(&a, pfad); a.name = alt; a.name2 = neu; return reg_rufen(10, &a); }
int reg_stapel(int an) { struct reg_aufruf_u a; reg_null(&a, ""); a.flags = an ? 1 : 0; return reg_rufen(11, &a); }
int reg_key_virtuell(const char* pfad) { struct reg_aufruf_u a; reg_null(&a, pfad); if (reg_rufen(12, &a) != REG_OK) return 0; return (int)a.anz1; }
int reg_dword_lesen(const char* pfad, const char* name, uint32_t standard) {
    uint32_t typ = 0, len = 0; uint8_t b[8];
    if (reg_wert_lesen(pfad, name, &typ, b, sizeof b, &len) != REG_OK || typ != REG_DWORD || len != 4) return (int)standard;
    return (int)((uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24));
}
int reg_sz_lesen(const char* pfad, const char* name, char* out, int max) {
    uint32_t typ = 0, len = 0;
    if (max < 1) return -1;
    out[0] = 0;
    int r = reg_wert_lesen(pfad, name, &typ, out, (uint32_t)max - 1, &len);
    if (r != REG_OK || (typ != REG_SZ && typ != REG_EXPAND_SZ)) { out[0] = 0; return r != REG_OK ? r : -1; }
    out[len < (uint32_t)max ? len : (uint32_t)max - 1] = 0;
    return 0;
}

/* ── Auswahlrechteck (siehe w95lib.h) ── */
void gummi_druecken(struct auswahlrahmen* g, int x, int y) { ar_druecken(g, x, y, (modifiers() & MOD_STRG) != 0); }

int gummi_bewegen(struct auswahlrahmen* g, int x, int y) {
    if (!g->scharf && !g->aktiv) return 0;
    if (!mouse_left_held()) { ar_abbrechen(g); return -1; }
    return ar_bewegen(g, x, y) ? 1 : 0;
}

/* Auswahlrechteck wie in Windows 10/11: durchscheinendes Blau, 1 Pixel dicker Rand; auf den Bereich (cx, cy, cw, ch) beschnitten
 * (liegt eine Kante ausserhalb, fehlt sie). */
#define GUMMI_AKZENT 0x000078D7u
void gummi_zeichnen(int win_id, const struct auswahlrahmen* g, int cx, int cy, int cw, int ch) {
    if (!g->aktiv) return;
    int rx, ry, rw, rh;
    ar_rechteck(g, &rx, &ry, &rw, &rh);
    int x0 = rx < cx ? cx : rx, y0 = ry < cy ? cy : ry;
    int x1 = rx + rw > cx + cw ? cx + cw : rx + rw, y1 = ry + rh > cy + ch ? cy + ch : ry + rh;
    if (x1 <= x0 || y1 <= y0) return;
    gfx_alpha_rect(win_id, x0, y0, x1 - x0, y1 - y0, 0x40000000u | GUMMI_AKZENT);
    if (ry >= cy && ry < cy + ch)                     gfx_fill_rect(win_id, x0, ry, x1 - x0, 1, GUMMI_AKZENT);
    if (ry + rh - 1 >= cy && ry + rh - 1 < cy + ch)   gfx_fill_rect(win_id, x0, ry + rh - 1, x1 - x0, 1, GUMMI_AKZENT);
    if (rx >= cx && rx < cx + cw)                     gfx_fill_rect(win_id, rx, y0, 1, y1 - y0, GUMMI_AKZENT);
    if (rx + rw - 1 >= cx && rx + rw - 1 < cx + cw)   gfx_fill_rect(win_id, rx + rw - 1, y0, 1, y1 - y0, GUMMI_AKZENT);
}

int win_zustand(int win_id, int zeigen) { return (int)(int64_t)syscall(SYS_WIN_ZUSTAND, (uint64_t)win_id, (uint64_t)zeigen, 0, 0, 0); }
int spiel_eingabe(int win_id, int fangen, struct spiel_eingabe* e) {
    return syscall(SYS_SPIEL_EINGABE, (uint64_t)win_id, (uint64_t)fangen, (uint64_t)e, 0, 0) == (uint64_t)-1 ? -1 : 0;
}
int zeit_utc(uint32_t* unix_s, int* versatz_min) {
    uint64_t r = syscall(SYS_ZEIT_UTC, 0, 0, 0, 0, 0);
    if (r == (uint64_t)-1) return -1;          /* Kernel kennt den Aufruf nicht (vor v0.3.4) */
    *unix_s = (uint32_t)r; *versatz_min = (int)(r >> 32) - 1440;
    return 0;
}
