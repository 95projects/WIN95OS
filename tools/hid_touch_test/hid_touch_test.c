/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test: Zwei-Finger-Scrollen und Drehungsabbildung des HID-Touchscreen-Parsers (kernel/hid_report_parser.c).
 * Bauen: gcc -I../../kernel -o hid_touch_test hid_touch_test.c ../../kernel/hid_report_parser.c && ./hid_touch_test */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "hid_report_parser.h"

static int wheel_summe, wheel_aufrufe, pos_x, pos_y, taste, maus_aufrufe;
static uint64_t ticks;
void mouse_inject(int dx, int dy, uint8_t b) { (void)dx; (void)dy; taste = b; maus_aufrufe++; }
void mouse_position_inject(int32_t x, int32_t y, uint8_t b) { pos_x = x; pos_y = y; taste = b; maus_aufrufe++; }
void mouse_wheel_inject(int r) { wheel_summe += r; wheel_aufrufe++; }
void mouse_touch_unten_setzen(int u) { (void)u; }
uint64_t timer_get_ticks(void) { return ticks; }
uint32_t fb_get_width(void) { return 1024; }
uint32_t fb_get_height(void) { return 768; }
static int g_rot = 0;
void fb_beruehrung_abbilden(int64_t xv, int64_t xr, int64_t yv, int64_t yr, int* lx, int* ly) {
    int64_t un, ud, vn, vd; int W = 1024, H = 768;
    switch (g_rot) {
    case 1:  un = yv; ud = yr; vn = xr - xv; vd = xr; break;
    case 2:  un = xr - xv; ud = xr; vn = yr - yv; vd = yr; break;
    case 3:  un = yr - yv; ud = yr; vn = xv; vd = xr; break;
    default: un = xv; ud = xr; vn = yv; vd = yr; break;
    }
    *lx = (int)(un * (W - 1) / ud); *ly = (int)(vn * (H - 1) / vd);
}

#define FINGER 0x09,0x22,0xA1,0x02, 0x09,0x42,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x01,0x81,0x02, \
               0x75,0x07,0x95,0x01,0x81,0x03, 0x05,0x01,0x09,0x30,0x26,0xFF,0x0F,0x75,0x10,0x95,0x01,0x81,0x02, \
               0x09,0x31,0x81,0x02, 0xC0
static const uint8_t desk[] = { 0x05,0x0D,0x09,0x04,0xA1,0x01,0x85,0x01, FINGER, 0x05,0x0D, FINGER, 0xC0 };

static void bericht(struct hid_touch_felder* f, struct hid_touch_zustand* z, int t1, int x1, int y1, int t2, int x2, int y2) {
    uint8_t b[11] = { 1, (uint8_t)t1, (uint8_t)x1, (uint8_t)(x1 >> 8), (uint8_t)y1, (uint8_t)(y1 >> 8),
                         (uint8_t)t2, (uint8_t)x2, (uint8_t)(x2 >> 8), (uint8_t)y2, (uint8_t)(y2 >> 8) };
    hid_touch_bericht_verarbeiten(f, z, b, sizeof b);
}

#define PRUEFE(c) do { if (!(c)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main(void) {
    struct hid_touch_felder f; struct hid_touch_zustand z;
    memset(&f, 0, sizeof f); memset(&z, 0, sizeof z);
    hid_deskriptor_parsen(desk, sizeof desk, &f);
    PRUEFE(f.touchscreen && f.x.gefunden && f.y.gefunden && f.tip.gefunden);
    PRUEFE(f.x2.gefunden && f.y2.gefunden && f.tip2.gefunden);
    PRUEFE(f.x2.bit_offset > f.x.bit_offset);

    /* 1) Ein Finger bleibt Tippen/Ziehen: aufsetzen, kein Rad */
    bericht(&f, &z, 1, 2000, 2000, 0, 0, 0);
    PRUEFE(z.abs_phase == 1 && wheel_aufrufe == 0 && !z.scroll_modus);
    bericht(&f, &z, 0, 0, 0, 0, 0, 0);
    PRUEFE(z.klick_status == 1);                         /* Tippen -> Klick */

    /* 2) Zwei Finger, nach oben wischen (Y kleiner) -> Rad nach unten (positiv) */
    memset(&z, 0, sizeof z); wheel_summe = 0; wheel_aufrufe = 0;
    bericht(&f, &z, 1, 1000, 2000, 1, 1400, 2000);
    PRUEFE(z.scroll_modus);
    PRUEFE(pos_x == 1200 * 1023 / 4095);                 /* Zeiger zwischen die Finger */
    bericht(&f, &z, 1, 1000, 1700, 1, 1400, 1700);       /* 300 -> 56 px -> 2 Rasten */
    PRUEFE(wheel_summe == 2);
    bericht(&f, &z, 1, 1000, 1900, 1, 1400, 1900);       /* nach unten: 200 -> 37 px -> -1 Raste */
    PRUEFE(wheel_summe == 1);                            /* 2 - 1 */
    /* 3) Finger heben: nach dem Scrollen kein Klick */
    int k = maus_aufrufe;
    bericht(&f, &z, 0, 0, 0, 1, 1400, 1900);            /* einer oben, einer noch unten: weiter im Scrollmodus */
    PRUEFE(z.scroll_modus && z.klick_status == 0);
    bericht(&f, &z, 0, 0, 0, 0, 0, 0);
    PRUEFE(!z.scroll_modus && z.klick_status == 0 && z.abs_phase == 0);
    (void)k;

    /* 4) Drehung: Panelmitte-links (x=0,y=halb) bei 90 Grad im Uhrzeigersinn -> logisch oben mitte */
    int lx, ly;
    g_rot = 1; fb_beruehrung_abbilden(0, 4095, 2047, 4095, &lx, &ly);
    PRUEFE(ly == (768 - 1) * 4095 / 4095 && lx == 2047 * 1023 / 4095);
    g_rot = 2; fb_beruehrung_abbilden(0, 4095, 0, 4095, &lx, &ly);
    PRUEFE(lx == 1023 && ly == 767);
    g_rot = 3; fb_beruehrung_abbilden(4095, 4095, 0, 4095, &lx, &ly);
    PRUEFE(lx == 1023 && ly == 767);

    /* 5) Windows-uebliches Touchscreen-Layout (Dez 2026): Report-ID 3, je Finger Tip + In-Range + 6 Fuellbit + Kontakt-ID (8 Bit)
     *    + X/Y (16 Bit) + Breite/Hoehe, danach Zeitstempel und Kontaktanzahl. Der Parser muss X/Y/Tip des ersten Fingers finden
     *    und die Position auf das Display abbilden; ein Tipp gibt einen Klick. */
    static const uint8_t win[] = {
        0x05,0x0D,0x09,0x04,0xA1,0x01,0x85,0x03,
        0x09,0x22,0xA1,0x02, 0x09,0x42,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x01,0x81,0x02,
        0x09,0x32,0x81,0x02, 0x75,0x06,0x81,0x03, 0x09,0x51,0x75,0x08,0x25,0x7F,0x81,0x02,
        0x05,0x01,0x09,0x30,0x75,0x10,0x26,0x00,0x10,0x81,0x02, 0x09,0x31,0x81,0x02, 0xC0,
        0x05,0x0D,0x09,0x54,0x75,0x08,0x95,0x01,0x25,0x0A,0x81,0x02, 0xC0 };
    struct hid_touch_felder w; struct hid_touch_zustand wz;
    memset(&w, 0, sizeof w); memset(&wz, 0, sizeof wz);
    hid_deskriptor_parsen(win, sizeof win, &w);
    PRUEFE(w.touchscreen && w.x.gefunden && w.y.gefunden && w.tip.gefunden);
    PRUEFE(w.x.bit_groesse == 16 && w.x.bit_offset == 16 && w.y.bit_offset == 32);
    PRUEFE(w.x.logical_max == 4096);
    g_rot = 0; maus_aufrufe = 0;
    uint8_t b1[8] = { 3, 0x03, 5, 0x00, 0x08, 0x00, 0x04, 1 };     /* Finger unten (Tip+InRange), x=2048, y=1024 */
    hid_touch_bericht_verarbeiten(&w, &wz, b1, sizeof b1);
    PRUEFE(wz.abs_phase == 1 && wz.abs_start_x == 2048 * 1023 / 4096 && wz.abs_start_y == 1024 * 767 / 4096);
    uint8_t b2[8] = { 3, 0x00, 5, 0x00, 0x08, 0x00, 0x04, 1 };     /* losgelassen: Tippen = Klick */
    hid_touch_bericht_verarbeiten(&w, &wz, b2, sizeof b2);
    PRUEFE(wz.klick_status == 1 && wz.abs_phase == 0);
    /* Anderer Bericht (andere Report-ID) darf nichts bewirken */
    uint8_t b3[8] = { 9, 0x03, 5, 0x00, 0x08, 0x00, 0x04, 1 };
    wz.klick_status = 0;
    hid_touch_bericht_verarbeiten(&w, &wz, b3, sizeof b3);
    PRUEFE(wz.abs_phase == 0);

    printf("OK\n");
    return 0;
}
