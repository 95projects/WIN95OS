/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* wwbild.h — 3D-Zeichner von "Wuerfelwerk": ein Strahl je Bildpunkt durch das Blockgitter, alles in Software.
 * Die Texturen (16x16) werden beim Start selbst erzeugt - eigene Muster, keine fremden Bilder. */
#ifndef WWBILD_H
#define WWBILD_H
#include "wwkern.h"

#define WW_SICHT 44.0f
/* Textur je Block: 0 oben, 1 Seite, 2 unten. 0xFF000000 = Loch */
static uint32_t ww_tex[I_ANZ][3][256];
#define WW_LOCH 0xFF000000u

static inline uint32_t ww_rgb(int r, int g, int b) {
    r = r < 0 ? 0 : r > 255 ? 255 : r;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    return (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}
static inline uint32_t ww_ton(uint32_t c, int d) { return ww_rgb((int)(c >> 16 & 255) + d, (int)(c >> 8 & 255) + d, (int)(c & 255) + d); }

/* 16x16-Zeichen: m = Farbe, d = dunkler, h = heller, s = Holz */
static inline void ww_texturen(void) {
    static const uint32_t grund[B_ANZ] = { 0, 0x4C9A2A, 0x86603A, 0x808084, 0xD9CB8A, 0x3060C0, 0x6B4C2A, 0x2F7A28, 0xB48A4E,
        0x808084, 0x808084, 0xC8E8F0, 0xA0723C, 0x74747A, 0xFFE070, 0x38383C, 0x8C8478,
        0x3060C0, 0x3060C0, 0x3060C0, 0x3060C0, 0x3060C0, 0x3060C0, 0x3060C0,
        [B_GOLDERZ] = 0x808084, [B_DIAERZ] = 0x808084, [B_TRUHE] = 0x9A6A30, [B_OFEN] = 0x6C6C72, [B_ACKER] = 0x6A4828,
        [B_WEIZEN1] = 0x58B030, [B_WEIZEN2] = 0x90B838, [B_WEIZEN3] = 0xE0C048, [B_TUER_X] = 0xA07840, [B_TUER_Z] = 0xA07840,
        [B_TUER_X_AUF] = 0xA07840, [B_TUER_Z_AUF] = 0xA07840, [B_ZAUN] = 0x9C7844, [B_GATTER_X] = 0x8C6838, [B_GATTER_Z] = 0x8C6838,
        [B_GATTER_AUF] = 0x8C6838, [B_BETT_FUSS] = 0xC03838, [B_BETT_KOPF] = 0xC03838 };
    for (int b = 1; b < B_ANZ; b++) for (int f = 0; f < 3; f++) for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
        uint32_t h = ww_hash(99u + (uint32_t)b * 7, x, f, y), h2 = ww_hash(5u + (uint32_t)b, x / 3, f, y / 3);
        uint32_t c = ww_ton(grund[b], (int)(h % 29) - 14);
        if (b == B_GRAS) {
            if (f == 2) c = ww_ton(grund[B_ERDE], (int)(h % 29) - 14);
            else if (f == 1 && y > 2 + (int)(ww_hash(3, x, 0, 0) % 3)) c = ww_ton(grund[B_ERDE], (int)(h % 29) - 14);
        } else if (b == B_KIES) c = ww_ton(c, (int)(ww_hash(23, x / 2, f, y / 2) % 49) - 24);
        else if (b == B_STEIN) c = ww_ton(c, (int)(h2 % 25) - 12);
        else if (b == B_STAMM) {
            if (f == 1) c = ww_ton(grund[b], (x % 4 == 0 ? -28 : 0) + (int)(h % 17) - 8);
            else { int dx = 2 * x - 15, dy = 2 * y - 15, r = (dx * dx + dy * dy) / 28; c = ww_ton(r < 6 ? (r & 1 ? 0x9C7A48 : 0xC09C60) : grund[b], (int)(h % 13) - 6); }
        } else if (b == B_LAUB) c = h % 7 == 0 ? WW_LOCH : ww_ton(grund[b], (int)(h % 61) - 30);
        else if (b == B_BRETTER || b == B_ZAUN || ww_gatter(b)) c = ww_ton(grund[b], (y % 4 == 3 || x == (int)(ww_hash(11, y / 4, 0, 0) % 16) ? -40 : 0) + (int)(h % 15) - 7);
        else if (b == B_KOHLEERZ || b == B_EISENERZ || b == B_GOLDERZ || b == B_DIAERZ) {
            if (h2 % 4 == 0 && h % 3) c = ww_ton(b == B_KOHLEERZ ? 0x202024 : b == B_EISENERZ ? 0xD0A078 : b == B_GOLDERZ ? 0xF0D030 : 0x50E8E0, (int)(h % 31) - 15);
        } else if (b == B_GLAS) c = (x == 0 || y == 0 || x == 15 || y == 15) ? 0xE8F8FF : ((x + y == 9 || x + y == 11) && x < 8) ? 0xF4FCFF : WW_LOCH;
        else if (b == B_WERKBANK) {
            if (f == 0) c = (x % 5 == 0 || y % 5 == 0) ? 0x503820 : ww_ton(0xC09058, (int)(h % 17) - 8);
            else c = ww_ton(grund[b], (y < 3 ? 30 : (x < 2 || x > 13) ? -35 : (y > 6 && y < 9 && x > 3 && x < 12) ? -50 : 0) + (int)(h % 15) - 7);
        } else if (b == B_BRUCH) {
            uint32_t a = ww_hash(17, (x + (y / 5) * 3) / 5, f, y / 5);
            c = ww_ton(grund[b], (y % 5 == 0 || (x + (y / 5) * 3) % 5 == 0 ? -34 : (int)(a % 31) - 15) + (int)(h % 11) - 5);
        } else if (b == B_LAMPE) c = (x < 2 || y < 2 || x > 13 || y > 13) ? 0x604820 : ww_ton(grund[b], (int)(h % 25) - 12);
        else if (ww_wasser(b)) c = ww_ton(grund[b], ((x + y * 3) % 8 == 0 ? 30 : 0) + (int)(h % 9) - 4);
        else if (b == B_TRUHE) {
            c = ww_ton(grund[b], (x < 2 || x > 13 || y < 3 || y > 14 || y == 6 ? -50 : 0) + (int)(h % 13) - 6);
            if (f == 1 && x >= 7 && x <= 8 && y >= 5 && y <= 8) c = 0xD8C060;
        } else if (b == B_OFEN) {
            c = ww_ton(grund[b], (x % 5 == 0 || y % 5 == 0 ? -25 : 0) + (int)(h % 17) - 8);
            if (f == 1 && x > 3 && x < 12 && y > 7 && y < 14) c = y > 11 && h % 3 == 0 ? 0xF08020 : 0x181418;
        } else if (b == B_ACKER) c = ww_ton(f == 0 ? grund[b] : grund[B_ERDE], (f == 0 && x % 4 < 2 ? -22 : 0) + (int)(h % 19) - 9);
        else if (ww_weizen(b)) c = (x % 4 == 1 || (b == B_WEIZEN3 && x % 4 == 2 && y < 7)) ? ww_ton(grund[b], (int)(h % 41) - 20) : WW_LOCH;
        else if (ww_tuer(b)) {
            c = ww_ton(grund[b], (x < 2 || x > 13 || x == 7 ? -40 : 0) + (int)(h % 13) - 6);
            if (f == 0 && x > 2 && x < 13 && x != 7 && x != 8 && y > 2 && y < 10 && y != 6) c = WW_LOCH;   /* obere Haelfte: Fenster */
            if (f == 1 && x >= 11 && x <= 12 && y >= 2 && y <= 3) c = 0x303038;
        } else if (b == B_BETT_FUSS || b == B_BETT_KOPF) {
            if (f == 0) c = ww_ton(b == B_BETT_KOPF && h2 % 2 == 0 ? 0xF0F0F0 : grund[b], (int)(h % 15) - 7);
            else c = y > 12 ? ww_ton(grund[B_BRETTER], (int)(h % 15) - 40) : y > 9 ? ww_ton(0xF0F0F0, (int)(h % 9) - 4) : c;
        }
        ww_tex[b][f][y * 16 + x] = c;
    }
    /* Gegenstaende (nur fuer Leiste und Listen): einfache Formen aus Buchstaben */
    enum { F_STAB, F_KLUMPEN, F_HACKE, F_SCHWERT, F_EI, F_FEDER, F_FLEISCH, F_KOERNER, F_AEHRE, F_BROT, F_FELDHACKE, F_BOGEN,
           F_PFEIL, F_EIMER, F_SCHERE, F_TUER, F_GATTER, F_BETT, F_HELM, F_BRUST, F_HOSE, F_STIEFEL, F_N };
    static const char* const form[F_N] = {
        [F_STAB] =    "................" "............mm.." "...........mm..." "..........mm...." ".........mm....." "........mm......" ".......mm......." "......mm........" ".....mm........." "....mm.........." "...mm..........." "..mm............" ".mm............." "................" "................" "................",
        [F_KLUMPEN] = "................" "................" "................" ".....mmmm......." "...mmhhmmm......" "..mmhhmmmmm....." "..mmmmmmmmmm...." "..mmmmmmmmmmm..." "...mmmmmmmmdd..." "....mmmmmmdd...." ".....mmmmdd....." "......mmdd......" "................" "................" "................" "................",
        [F_HACKE] =   "................" "....mmmmmm......" "..mmmmmmmmmm...." ".mmm.....mmmm..." ".m.......ssmmm.." "........ss..mm.." ".......ss...mm.." "......ss....mm.." ".....ss......m.." "....ss.........." "...ss..........." "..ss............" ".ss............." "................" "................" "................",
        [F_SCHWERT] = ".............mm." "............mmm." "...........mmm.." "..........mmm..." ".........mmm...." "........mmm....." ".......mmm......" "..ss..mmm......." "..sss.mm........" "...sssm........." "....sss........." "...ssssss......." "..ss...ss......." ".ss............." "ss.............." "................",
        [F_EI] =      "................" "................" "......mmmm......" ".....mhhmmm....." "....mhhmmmmm...." "....mhmmmmmm...." "...mmmmmmmmmm..." "...mmmmmmmmmm..." "...mmmmmmmmmm..." "...mmmmmmmmmd..." "....mmmmmmmd...." ".....mmmmdd....." "......dddd......" "................" "................" "................",
        [F_FEDER] =   "................" "...........mmm.." ".........mmmmm.." "........mmmmmm.." ".......mmmdmm..." "......mmmdmmm..." ".....mmmdmmm...." "....mmmdmmm....." "....mmdmmm......" "....mdmm........" "....dm.........." "...d............" "..d............." ".d.............." "................" "................",
        [F_FLEISCH] = "................" "................" "......mmmmm....." "....mmmmmmmmm..." "...mmmhhmmmmmm.." "..mmmhhmmmmmmm.." "..mmmmmmmmmmdm.." "..mmmmmmmmmddm.." "..mmmmmmmdddm..." "...mmmdddddm...." "..hh.mmmmm......" ".hhh............" ".hh............." "................" "................" "................",
        [F_KOERNER] = "................" "................" "................" "....mm.........." "....md.....mm..." "...........md..." "......mm........" "......md........" "..mm.......mm..." "..md....mm.md..." "........md......" "...mm.........mm" "...md.........md" "................" "................" "................",
        [F_AEHRE] =   "................" ".......m...m...." "......mhm.mhm..." "...m..mmm.mmm..." "..mhm..d...d...." "..mmm..d..d....." "...d..md.d......" "...d.mhmd......." "....ddmmd......." ".....ddd........" "......dd........" ".....ssdd......." "....dd.dd......." "...dd...d......." "................" "................",
        [F_BROT] =    "................" "................" "................" "................" "....mmmmmmm....." "..mmhhmhhmmmm..." ".mmhmmhmmhmmmm.." ".mmmmmmmmmmmmm.." ".mmmmmmmmmmmmd.." ".dmmmmmmmmmmdd.." "..dddddddddd...." "................" "................" "................" "................" "................",
        [F_FELDHACKE]="................" "......mmmmmm...." ".....mmmmmmm...." ".....mm..ss....." "........ss......" ".......ss......." "......ss........" ".....ss........." "....ss.........." "...ss..........." "..ss............" ".ss............." "................" "................" "................" "................",
        [F_BOGEN] =   "................" "..mmmmm........." "..dddmmmm......." "..h..dddmm......" "...h....dmm....." "....h....dmm...." ".....h....mm...." "......h...dm...." ".......h...mm..." "........h..mm..." ".........h.mm..." "..........hmm..." "...........mm..." "................" "................" "................",
        [F_PFEIL] =   "................" "...........ddd.." "............dd.." "...........ss.d." "..........ss...." ".........ss....." "........ss......" ".......ss......." "......ss........" "..hh.ss........." "...hss.........." "...sshh........." "..s..hh........." "................" "................" "................",
        [F_EIMER] =   "................" "....dddddddd...." "...d........d..." "..mmmmmmmmmmmm.." "..mhhhhhhhhhhm.." "..dmmmmmmmmmmd.." "...mhmmmmmmmm..." "...mhmmmmmmmm..." "...mhmmmmmmdm..." "....mmmmmmdm...." "....mmmmmmdm...." ".....dddddd....." "................" "................" "................" "................",
        [F_SCHERE] =  "................" "..hm........mh.." "...hm......mh..." "....hm....mh...." ".....hm..mh....." "......hmmh......" ".......dd......." "......mmmm......" ".....dm..md....." "..dddd....dddd.." ".d..d......d..d." ".d..d......d..d." "..dd........dd.." "................" "................" "................",
        [F_TUER] =    "....mmmmmmmm...." "....mhhmmhhm...." "....mhhmmhhm...." "....mhhmmhhm...." "....mmmmmmmm...." "....mddmmddm...." "....mddmmddm...." "....mmmmmmhm...." "....mmmmmmmm...." "....mddmmddm...." "....mddmmddm...." "....mddmmddm...." "....mmmmmmmm...." "....mmmmmmmm...." "................" "................",
        [F_GATTER] =  "................" "................" "................" "mm............mm" "mmddddddddddddmm" "mmmmmmmmmmmmmmmm" "mm....mm......mm" "mm....mm......mm" "mmddddmmddddddmm" "mmmmmmmmmmmmmmmm" "mm............mm" "mm............mm" "mm............mm" "................" "................" "................",
        [F_BETT] =    "................" "................" "................" "................" "................" "ss.............." "sshhhhmmmmmmmm.." "sshhhhmmmmmmmmss" "ssmmmmmmmmmmmmss" "ssddddddddddddss" "ssssssssssssssss" "ss............ss" "ss............ss" "................" "................" "................",
        [F_HELM] =    "................" "................" "................" ".....mmmmmm....." "...mmhhhmmmmm..." "..mmhmmmmmmmmm.." "..mmmmmmmmmmmm.." "..mmmd....dmmm.." "..mmm......mmm.." "..mmm......mmm.." "..ddd......ddd.." "................" "................" "................" "................" "................",
        [F_BRUST] =   "................" "..mmm......mmm.." ".mmmmm....mmmmm." ".mmmmmmmmmmmmmm." ".mmdmhhmmmmdmmm." "....mhmmmmmm...." "....mmmmmmmm...." "....mmmmmmmm...." "....mmmmmmmm...." "....mmmmmmmm...." "....mmmmmmmm...." "....dddddddd...." "................" "................" "................" "................",
        [F_HOSE] =    "................" "....mmmmmmmm...." "....mhmmmmmm...." "....dddddddd...." "....mmmmmmmm...." "....mmm..mmm...." "....mmm..mmm...." "....mhm..mmm...." "....mmm..mmm...." "....mmm..mmm...." "....mmm..mmm...." "....ddd..ddd...." "................" "................" "................" "................",
        [F_STIEFEL] = "................" "................" "................" "................" "................" "..mmm......mmm.." "..mhm......mhm.." "..mmm......mmm.." "..mmm......mmm.." "..mmmm....mmmm.." "mmmmmm....mmmmmm" "dddddd....dddddd" "................" "................" "................" "................" };
    static const struct { uint8_t g, f; uint32_t c; } gg[] = {
        { I_STOCK, F_STAB, 0x8A6030 }, { I_KOHLE, F_KLUMPEN, 0x2A2A30 }, { I_EISEN, F_KLUMPEN, 0xD8D8E0 }, { I_APFEL, F_KLUMPEN, 0xD03028 },
        { I_HOLZHACKE, F_HACKE, 0xB48A4E }, { I_STEINHACKE, F_HACKE, 0x808088 }, { I_EISENHACKE, F_HACKE, 0xE0E0E8 },
        { I_HOLZSCHWERT, F_SCHWERT, 0xB48A4E }, { I_STEINSCHWERT, F_SCHWERT, 0x808088 }, { I_EISENSCHWERT, F_SCHWERT, 0xE0E0E8 },
        { I_GOLD, F_KLUMPEN, 0xF0D030 }, { I_DIAMANT, F_KLUMPEN, 0x50E8E0 }, { I_DIAHACKE, F_HACKE, 0x50E8E0 }, { I_DIASCHWERT, F_SCHWERT, 0x50E8E0 },
        { I_GOLDAPFEL, F_KLUMPEN, 0xF8C820 }, { I_EI, F_EI, 0xF0E8D0 }, { I_FEDER, F_FEDER, 0xF0F0F4 }, { I_WOLLE, F_KLUMPEN, 0xF0F0F0 },
        { I_LEDER, F_FLEISCH, 0xA06830 }, { I_FLEISCH, F_FLEISCH, 0xE07070 }, { I_BRATEN, F_FLEISCH, 0x985028 }, { I_SAMEN, F_KOERNER, 0x90C040 },
        { I_WEIZEN, F_AEHRE, 0xE0C048 }, { I_BROT, F_BROT, 0xC08838 }, { I_FELDHACKE, F_FELDHACKE, 0xA8A8B0 }, { I_BOGEN, F_BOGEN, 0x8A6030 },
        { I_PFEIL, F_PFEIL, 0xE0E0E8 }, { I_EIMER, F_EIMER, 0xC0C0C8 }, { I_MILCH, F_EIMER, 0xE8E8F8 }, { I_SCHERE, F_SCHERE, 0xC8C8D0 },
        { I_TUER, F_TUER, 0xA07840 }, { I_GATTER, F_GATTER, 0x9C7844 }, { I_BETT, F_BETT, 0xC03838 },
        { I_LEDERHELM, F_HELM, 0xA06830 }, { I_LEDERBRUST, F_BRUST, 0xA06830 }, { I_LEDERHOSE, F_HOSE, 0xA06830 }, { I_LEDERSTIEFEL, F_STIEFEL, 0xA06830 },
        { I_EISENHELM, F_HELM, 0xD0D0D8 }, { I_EISENBRUST, F_BRUST, 0xD0D0D8 }, { I_EISENHOSE, F_HOSE, 0xD0D0D8 }, { I_EISENSTIEFEL, F_STIEFEL, 0xD0D0D8 },
        { I_DIAHELM, F_HELM, 0x50E8E0 }, { I_DIABRUST, F_BRUST, 0x50E8E0 }, { I_DIAHOSE, F_HOSE, 0x50E8E0 }, { I_DIASTIEFEL, F_STIEFEL, 0x50E8E0 } };
    for (unsigned i = 0; i < sizeof gg / sizeof gg[0]; i++) for (int p = 0; p < 256; p++) {
        char z = form[gg[i].f][p];
        uint32_t c = ww_ton(gg[i].c, (int)(ww_hash(1, p, 0, 0) % 21) - 10);
        ww_tex[gg[i].g][1][p] = z == 'm' ? c : z == 'd' ? ww_ton(c, -60) : z == 'h' ? ww_ton(c, 50) : z == 's' ? 0x6B4C2A : WW_LOCH;
    }
}

static inline uint32_t ww_mische(uint32_t a, uint32_t b, int anteil /* 0..256 von b */) {
    uint32_t rb = ((a & 0xFF00FF) * (256 - anteil) + (b & 0xFF00FF) * anteil) >> 8;
    uint32_t g  = ((a & 0x00FF00) * (256 - anteil) + (b & 0x00FF00) * anteil) >> 8;
    return (rb & 0xFF00FF) | (g & 0x00FF00);
}
static inline uint32_t ww_licht(uint32_t c, int l /* 0..256 */) {
    return (((c & 0xFF00FF) * l >> 8) & 0xFF00FF) | (((c & 0x00FF00) * l >> 8) & 0x00FF00);
}
static inline uint32_t ww_himmel(float dx, float dy, float dz, float hell, float zeit) {
    float h = (hell - 0.22f) / 0.78f;
    float t = dy < 0 ? 0 : dy;
    uint32_t tag = ww_mische(0xB8D8F8, 0x4C88E0, (int)(t * 256)), nacht = ww_mische(0x18203C, 0x04060E, (int)(t * 256));
    uint32_t c = ww_mische(nacht, tag, (int)(h * 256));
    float a = zeit * 6.2831853f, sx = ww_cos(a), sy = ww_sin(a);
    if (dx * sx + dy * sy > 0.996f && ww_abs(dz) < 0.09f) return 0xFFF0A0;           /* Sonne */
    if (-(dx * sx + dy * sy) > 0.998f && ww_abs(dz) < 0.06f) return 0xD8DCE8;        /* Mond */
    if (h < 0.4f && dy > 0.1f && ww_hash(77, (int)(dx * 90), (int)(dy * 90), (int)(dz * 90)) % 260 == 0) return 0xC0C8E0;
    return c;
}

/* Licht an einem Punkt: Tageslicht oder die naechste Lampe */
static inline float ww_licht_an(const struct ww_welt* w, const int* nah, int n, float x, float y, float z, float hell) {
    for (int i = 0; i < n; i++) {
        int p = w->lampen[nah[i]];
        float ex = p % WW_B + 0.5f - x, ez = (p / WW_B) % WW_T + 0.5f - z, ey = p / (WW_B * WW_T) + 0.5f - y;
        float q = ex * ex + ey * ey + ez * ez;
        if (q < 49) { float l = 1.0f - ww_wurzel(q) / 8.0f; if (l > hell) hell = l; }
    }
    return hell;
}

/* ─── Figuren aus Kaesten (eigene Entwuerfe). Masse in 1/100 Block: x nach rechts, y nach oben, z nach vorn ─── */
struct ww_teil { int16_t x0, y0, z0, x1, y1, z1; uint32_t farbe; uint8_t art; };   /* art: 0 fest, 1/2 Bein, 3 Kopf, 4 Funke */
#define WW_TEILE 10
static const struct ww_teil ww_figur[W_ARTEN][WW_TEILE] = {
    { {0} },
    /* Glibber */
    { { -40, 0, -40, 40, 70, 40, 0x50C048, 3 } },
    /* Zombie: braune Jacke, graue Hose, Arme nach vorn */
    { { -22, 0, -11, -2, 72, 11, 0x585860, 1 }, { 2, 0, -11, 22, 72, 11, 0x585860, 2 }, { -26, 72, -14, 26, 132, 14, 0x785030, 0 },
      { -40, 104, -10, -26, 128, 55, 0x7C9468, 0 }, { 26, 104, -10, 40, 128, 55, 0x7C9468, 0 }, { -23, 132, -22, 23, 175, 22, 0x86A070, 3 } },
    /* Skelett mit Bogen */
    { { -16, 0, -5, -7, 75, 5, 0xD8D4C4, 1 }, { 7, 0, -5, 16, 75, 5, 0xD8D4C4, 2 }, { -5, 72, -6, 5, 135, 6, 0xC8C4B4, 0 },
      { -22, 118, -9, 22, 130, 9, 0xD8D4C4, 0 }, { -18, 100, -8, 18, 108, 8, 0xD8D4C4, 0 }, { -18, 70, -8, 18, 80, 8, 0xC8C4B4, 0 },
      { -30, 92, -4, -22, 128, 4, 0xD8D4C4, 0 }, { 22, 114, -4, 30, 126, 42, 0xD8D4C4, 0 }, { 22, 80, 40, 28, 160, 46, 0x805830, 0 },
      { -21, 135, -20, 21, 175, 20, 0xE4E0D0, 3 } },
    /* Knaller: ein rundliches Pulverfass auf kurzen Beinen mit Lunte */
    { { -24, 0, -12, -8, 22, 12, 0x303038, 1 }, { 8, 0, -12, 24, 22, 12, 0x303038, 2 }, { -30, 20, -30, 30, 100, 30, 0xC04828, 3 },
      { -36, 34, -36, 36, 46, 36, 0x383028, 0 }, { -36, 74, -36, 36, 86, 36, 0x383028, 0 }, { -3, 100, -3, 3, 120, 3, 0xD0B880, 0 },
      { -6, 118, -6, 6, 130, 6, 0xFFD040, 4 } },
    /* Mitspieler */
    { { -22, 0, -11, -2, 72, 11, 0x304878, 1 }, { 2, 0, -11, 22, 72, 11, 0x304878, 2 }, { -26, 72, -14, 26, 132, 14, 0xE09020, 0 },
      { -38, 74, -9, -26, 130, 9, 0xC89070, 0 }, { 26, 74, -9, 38, 130, 9, 0xC89070, 0 }, { -23, 132, -22, 23, 175, 22, 0xD8A080, 3 } },
    /* Huhn */
    { { -12, 0, -4, -6, 20, 2, 0xE09820, 1 }, { 6, 0, -4, 12, 20, 2, 0xE09820, 2 }, { -18, 18, -24, 18, 46, 18, 0xF0F0F0, 0 },
      { -22, 24, -18, -18, 40, 10, 0xD8D8D8, 0 }, { 18, 24, -18, 22, 40, 10, 0xD8D8D8, 0 }, { -10, 40, 10, 10, 68, 28, 0xF4F4F4, 3 },
      { -6, 46, 28, 6, 54, 36, 0xE09820, 0 }, { -3, 38, 26, 3, 46, 30, 0xD03028, 0 }, { -3, 68, 14, 3, 75, 24, 0xD03028, 0 } },
    /* Schaf */
    { { -24, 0, -32, -10, 42, -18, 0xC8A888, 1 }, { 10, 0, -32, 24, 42, -18, 0xC8A888, 2 }, { -24, 0, 16, -10, 42, 30, 0xC8A888, 2 },
      { 10, 0, 16, 24, 42, 30, 0xC8A888, 1 }, { -34, 36, -42, 34, 94, 34, 0xE8E8E4, 0 }, { -18, 66, 30, 18, 102, 54, 0xD0B098, 3 },
      { -20, 92, 28, 20, 108, 46, 0xE8E8E4, 0 } },
    /* Kuh */
    { { -30, 0, -44, -14, 56, -28, 0x403028, 1 }, { 14, 0, -44, 30, 56, -28, 0x403028, 2 }, { -30, 0, 26, -14, 56, 42, 0x403028, 2 },
      { 14, 0, 26, 30, 56, 42, 0x403028, 1 }, { -36, 52, -52, 36, 112, 46, 0x5A3820, 0 }, { -37, 72, -30, 37, 100, 8, 0xE8E4DC, 0 },
      { -23, 84, 44, 23, 130, 72, 0x6A4428, 3 }, { -30, 122, 52, -22, 140, 60, 0xE0D8C0, 0 }, { 22, 122, 52, 30, 140, 60, 0xE0D8C0, 0 },
      { -16, 46, -20, 16, 56, 10, 0xE0A0A0, 0 } },
    /* Schwein */
    { { -26, 0, -34, -12, 30, -20, 0xD88890, 1 }, { 12, 0, -34, 26, 30, -20, 0xD88890, 2 }, { -26, 0, 18, -12, 30, 32, 0xD88890, 2 },
      { 12, 0, 18, 26, 30, 32, 0xD88890, 1 }, { -32, 26, -44, 32, 76, 36, 0xF0A0A8, 0 }, { -24, 40, 36, 24, 84, 62, 0xF4A8B0, 3 },
      { -12, 46, 62, 12, 62, 70, 0xD87880, 0 } } };

static inline void ww_kiste(float o, float i, float lo, float hi, float* t0, float* t1, int achse, int* seite) {
    float a = (lo - o) * i, b = (hi - o) * i, u0 = a < b ? a : b, u1 = a < b ? b : a;
    if (u0 > *t0) { *t0 = u0; *seite = achse; }
    if (u1 < *t1) *t1 = u1;
}
/* gemerkt je Bild: wohin die Figur schaut; art -1: herumliegende Sache */
struct ww_bildfigur { int art; float x, y, z, s, c, schwung, zuend, treffer, gross; uint32_t farbe; };
#define WW_FIGUREN (WW_WESEN + WW_SPIELER + WW_TIERE + WW_DINGE)
/* mittlere Farbe eines Gegenstands (fuer liegende Sachen) */
static inline uint32_t ww_mittel(int g) {
    for (int p = 8 * 16 + 4; p < 256; p++) if (ww_tex[g][1][p] != WW_LOCH) return ww_tex[g][1][p];
    return 0xC0C0C0;
}
static inline int ww_sichtbar(const struct ww_welt* w, float x, float z) {
    float dx = x - w->s.x, dz = z - w->s.z;
    return dx * dx + dz * dz < WW_SICHT * WW_SICHT;
}
static inline int ww_figuren_sammeln(const struct ww_welt* w, struct ww_bildfigur* f) {
    int n = 0;
    for (int i = 0; i < WW_WESEN; i++) {
        const struct ww_wesen* e = &w->w[i];
        if (!e->art || !ww_sichtbar(w, e->x, e->z)) continue;
        struct ww_bildfigur b = { e->art, e->x, e->y, e->z, ww_sin(e->gier), ww_cos(e->gier), ww_sin(e->gang * 6.0f) * 0.16f, e->zuend, e->treffer_t, 1, 0 };
        f[n++] = b;
    }
    for (int i = 0; i < WW_TIERE; i++) {
        const struct ww_tier* t = &w->tier[i];
        if (!t->art || !ww_sichtbar(w, t->x, t->z)) continue;
        struct ww_bildfigur b = { t->art, t->x, t->y, t->z, ww_sin(t->gier), ww_cos(t->gier), ww_sin(t->gang * 9.0f) * 0.09f, 0, t->treffer_t,
                                  t->kind > 0 ? 0.6f : 1.0f, 0 };
        f[n++] = b;
    }
    for (int i = 0; i < WW_DINGE; i++) {
        const struct ww_ding* d = &w->ding[i];
        if (!d->was || !ww_sichtbar(w, d->x, d->z)) continue;
        struct ww_bildfigur b = { -1, d->x, d->y, d->z, 0, 1, 0, 0, 0, 1, ww_mittel(d->was) };
        f[n++] = b;
    }
    for (int i = 1; i < WW_SPIELER; i++) {
        if (!w->mit[i].da) continue;
        struct ww_bildfigur b = { W_MENSCH, w->mit[i].x, w->mit[i].y, w->mit[i].z, ww_sin(w->mit[i].gier), ww_cos(w->mit[i].gier),
                                  ww_sin((w->mit[i].x + w->mit[i].z) * 6.0f) * 0.16f, 0, 0, 1, 0 };
        f[n++] = b;
    }
    return n;
}

/* Strahl gegen alle Figuren; liefert den naechsten Treffer vor bis */
static inline int ww_wesen_strahl(const struct ww_bildfigur* fig, int nf, float ox, float oy, float oz, float dx, float dy, float dz,
                                  float bis, uint32_t* farbe, float* wo) {
    int gefunden = 0;
    for (int i = 0; i < nf; i++) {
        const struct ww_bildfigur* e = &fig[i];
        /* grob: ein Zylinder um die Figur */
        float rx = e->x - ox, rz = e->z - oz, q = dx * dx + dz * dz + 1e-9f, tm = (rx * dx + rz * dz) / q;
        float ax = rx - dx * tm, az = rz - dz * tm;
        if (ax * ax + az * az > 0.7f || tm < -0.8f || tm - 0.9f > bis) continue;
        /* in das Koordinatensystem der Figur drehen */
        float lox = -rx * e->c + rz * e->s, loz = -rx * e->s - rz * e->c, loy = oy - e->y;
        float ldx = dx * e->c - dz * e->s, ldz = dx * e->s + dz * e->c, ldy = dy;
        float ix = ldx != 0 ? 1 / ldx : 1e9f, iy = ldy != 0 ? 1 / ldy : 1e9f, iz = ldz != 0 ? 1 / ldz : 1e9f;
        static const struct ww_teil sache = { -13, 8, -13, 13, 34, 13, 0, 0 };
        float kl = e->gross * 0.01f;
        for (int k = 0; k < WW_TEILE; k++) {
            const struct ww_teil* t = e->art < 0 ? &sache : &ww_figur[e->art][k];
            if (!t->y1 || (e->art < 0 && k)) break;
            float schwung = t->art == 1 ? e->schwung : t->art == 2 ? -e->schwung : 0;
            float t0 = -1e9f, t1 = 1e9f; int seite = 0;
            ww_kiste(lox, ix, t->x0 * kl, t->x1 * kl, &t0, &t1, 0, &seite);
            ww_kiste(loy, iy, t->y0 * kl, t->y1 * kl, &t0, &t1, 1, &seite);
            ww_kiste(loz, iz, t->z0 * kl + schwung, t->z1 * kl + schwung, &t0, &t1, 2, &seite);
            if (t0 > t1 || t0 < 0.05f || t0 >= bis) continue;
            float px = lox + ldx * t0, py = loy + ldy * t0, pz = loz + ldz * t0;
            int rausch = (int)(ww_hash((uint32_t)k, (int)(px * 14), (int)(py * 14), (int)(pz * 14)) % 26) - 13;
            uint32_t c = ww_ton(e->art < 0 ? e->farbe : t->farbe, rausch);
            if (t->art == 3 && seite == 2 && ldz < 0) {             /* Gesicht auf der Vorderseite */
                float u = px / (t->x1 * kl), v = (py - t->y0 * kl) / ((t->y1 - t->y0) * kl), au = ww_abs(u);
                int auge = au > 0.22f && au < 0.62f && v > 0.52f && v < 0.72f;
                if (e->art == W_SKELETT) { if (auge || (v > 0.16f && v < 0.3f && au < 0.5f && ((int)((u + 1) * 9) & 1))) c = 0x181410; }
                else if (e->art == W_ZOMBIE) { if (auge) c = 0x200808; else if (v > 0.2f && v < 0.3f && au < 0.4f) c = 0x405038; }
                else if (e->art == W_KNALLER) {
                    if (auge && v < 0.56f + au * 0.3f) c = 0xFFF0C0;
                    else if (v > 0.2f && v < 0.34f && au < 0.55f && v < 0.36f - au * 0.2f) c = 0x200808;
                } else if (auge) c = 0x101820;
            }
            if (t->art == 4) c = e->zuend > 0 ? (((int)(e->zuend * 16) & 1) ? 0xFFFFFF : 0xFF5010) : 0xFFB030;
            if (e->art == W_KNALLER && e->zuend > 0 && ((int)(e->zuend * 7) & 1)) c = ww_mische(c, 0xFFFFFF, 150);
            if (e->treffer > 0) c = ww_mische(c, 0xFF2020, 160);
            *farbe = t->art == 4 ? c : seite == 1 ? c : ww_licht(c, seite == 2 ? 220 : 175);
            *wo = t0; bis = t0; gefunden = 1;
        }
    }
    return gefunden;
}
/* Pfeile als kurze helle Striche: Abstand Strahl-Punkt */
static inline int ww_pfeil_strahl(const struct ww_welt* w, float ox, float oy, float oz, float dx, float dy, float dz, float bis) {
    for (int i = 0; i < WW_PFEILE; i++) {
        const struct ww_pfeil* p = &w->pfeil[i];
        if (!p->da) continue;
        float x = p->x - ox, y = p->y - oy, z = p->z - oz, t = x * dx + y * dy + z * dz;
        if (t < 0.3f || t > bis) continue;
        x -= dx * t; y -= dy * t; z -= dz * t;
        if (x * x + y * y + z * z < 0.012f) return 1;
    }
    return 0;
}

/* Felder, die keine ganzen Wuerfel sind: Kaesten in 1/16 Block {x0,y0,z0,x1,y1,z1}. 0 = ganzer Wuerfel */
#define WW_KAESTEN 6
static inline int ww_form(const struct ww_welt* w, int b, int x, int y, int z, uint8_t k[WW_KAESTEN][6]) {
    int n = 0;
    #define KI(a, c, d, e, f, g) do { uint8_t* q = k[n++]; q[0] = a; q[1] = c; q[2] = d; q[3] = e; q[4] = f; q[5] = g; } while (0)
    if (b == B_TUER_X) KI(6, 0, 0, 9, 16, 16);
    else if (b == B_TUER_Z) KI(0, 0, 6, 16, 16, 9);
    else if (b == B_TUER_X_AUF) KI(0, 0, 0, 16, 16, 3);
    else if (b == B_TUER_Z_AUF) KI(0, 0, 0, 3, 16, 16);
    else if (b == B_TRUHE) KI(1, 0, 1, 15, 14, 15);
    else if (b == B_BETT_FUSS || b == B_BETT_KOPF) KI(0, 0, 0, 16, 9, 16);
    else if (ww_weizen(b)) {
        int h = b == B_WEIZEN1 ? 5 : b == B_WEIZEN2 ? 10 : 15;
        KI(4, 0, 0, 5, h, 16); KI(11, 0, 0, 12, h, 16); KI(0, 0, 4, 16, h, 5); KI(0, 0, 11, 16, h, 12);
    } else if (b == B_GATTER_X || b == B_GATTER_Z || b == B_GATTER_AUF) {
        int quer = b == B_GATTER_X || (b == B_GATTER_AUF && (ww_block(w, x, y, z - 1) == B_ZAUN || ww_block(w, x, y, z + 1) == B_ZAUN));
        if (quer) { KI(6, 0, 0, 10, 16, 2); KI(6, 0, 14, 10, 16, 16); if (b != B_GATTER_AUF) { KI(7, 5, 2, 9, 8, 14); KI(7, 11, 2, 9, 14, 14); KI(7, 8, 7, 9, 11, 9); } }
        else { KI(0, 0, 6, 2, 16, 10); KI(14, 0, 6, 16, 16, 10); if (b != B_GATTER_AUF) { KI(2, 5, 7, 14, 8, 9); KI(2, 11, 7, 14, 14, 9); KI(7, 8, 7, 9, 11, 9); } }
    } else if (b == B_ZAUN) {
        KI(6, 0, 6, 10, 16, 10);
        static const signed char d[4][2] = { {-1,0}, {1,0}, {0,-1}, {0,1} };
        for (int i = 0; i < 4; i++) {
            int nb = ww_block(w, x + d[i][0], y, z + d[i][1]);
            if (nb != B_ZAUN && !ww_gatter(nb) && ww_sperre(nb) != 1) continue;
            if (i == 0) KI(0, 9, 7, 6, 13, 9); else if (i == 1) KI(10, 9, 7, 16, 13, 9);
            else if (i == 2) KI(7, 9, 0, 9, 13, 6); else KI(7, 9, 10, 9, 13, 16);
        }
    }
    #undef KI
    return n;
}

/* Bild w x h in ziel (w Bildpunkte je Zeile) */
static inline void ww_zeichnen(const struct ww_welt* w, uint32_t* ziel, int bw, int bh) {
    float ox = w->s.x, oy = w->s.y + WW_AUGE, oz = w->s.z;
    float sg = ww_sin(w->s.gier), cg = ww_cos(w->s.gier), sn = ww_sin(w->s.neigung), cn = ww_cos(w->s.neigung);
    float fx = sg * cn, fy = sn, fz = cg * cn;          /* vorwaerts */
    float rx = cg, rz = -sg;                            /* rechts */
    float ux = -sg * sn, uy = cn, uz = -cg * sn;        /* oben */
    float hell = ww_helligkeit(w->zeit);
    int kopf_nass = ww_wasser(ww_block(w, ww_floor(ox), ww_floor(oy), ww_floor(oz)));
    int nah[24], nn = 0;
    for (int i = 0; i < w->nlampen && nn < 24; i++) {
        int p = w->lampen[i];
        float ex = p % WW_B - ox, ez = (p / WW_B) % WW_T - oz;
        if (ex * ex + ez * ez < 900) nah[nn++] = i;
    }
    struct ww_treffer ziel_tr; int hat_ziel = ww_ziel(w, &ziel_tr);
    struct ww_bildfigur fig[WW_FIGUREN]; int nf = ww_figuren_sammeln(w, fig);
    int pfeile = 0; for (int i = 0; i < WW_PFEILE; i++) pfeile |= w->pfeil[i].da;
    for (int py = 0; py < bh; py++) {
        float v = (bh * 0.5f - (py + 0.5f)) / (bw * 0.5f) * 0.82f;
        for (int px = 0; px < bw; px++) {
            float u = ((px + 0.5f) - bw * 0.5f) / (bw * 0.5f) * 0.82f;
            float dx = fx + rx * u + ux * v, dy = fy + uy * v, dz = fz + rz * u + uz * v;
            float il = 1.0f / ww_wurzel(dx * dx + dy * dy + dz * dz);
            dx *= il; dy *= il; dz *= il;
            int x = ww_floor(ox), y = ww_floor(oy), z = ww_floor(oz);
            int sx = dx > 0 ? 1 : -1, sy = dy > 0 ? 1 : -1, sz = dz > 0 ? 1 : -1;
            float ax = dx != 0 ? ww_abs(1 / dx) : 1e9f, ay = dy != 0 ? ww_abs(1 / dy) : 1e9f, az = dz != 0 ? ww_abs(1 / dz) : 1e9f;
            float tx = (dx > 0 ? x + 1 - ox : ox - x) * ax, ty = (dy > 0 ? y + 1 - oy : oy - y) * ay, tz = (dz > 0 ? z + 1 - oz : oz - z) * az;
            uint32_t farbe = 0; float t = 0; int getroffen = 0; float wasser = -1;
            for (;;) {
                int achse;
                if (tx < ty && tx < tz) { t = tx; x += sx; tx += ax; achse = 0; }
                else if (ty < tz)       { t = ty; y += sy; ty += ay; achse = 1; }
                else                    { t = tz; z += sz; tz += az; achse = 2; }
                if (t > WW_SICHT || (y >= WW_H && sy > 0) || (y < 0 && sy < 0)) break;
                if (!ww_in(x, y, z)) continue;
                int b = w->b[ww_idx(x, y, z)];
                if (b == B_LUFT) continue;
                if (ww_wasser(b)) { if (wasser < 0 && !kopf_nass) wasser = t; continue; }
                uint8_t kasten[WW_KAESTEN][6];
                int nk = b >= B_TRUHE ? ww_form(w, b, x, y, z, kasten) : 0;
                float th = t;
                if (nk) {                          /* naechster Kasten im Feld; trifft keiner, geht der Strahl weiter */
                    float best = 1e9f, ix = dx != 0 ? 1 / dx : 1e9f, iy = dy != 0 ? 1 / dy : 1e9f, iz = dz != 0 ? 1 / dz : 1e9f;
                    for (int k = 0; k < nk; k++) {
                        float t0 = -1e9f, t1 = 1e9f; int seite = 0;
                        ww_kiste(ox - x, ix, kasten[k][0] / 16.0f, kasten[k][3] / 16.0f, &t0, &t1, 0, &seite);
                        ww_kiste(oy - y, iy, kasten[k][1] / 16.0f, kasten[k][4] / 16.0f, &t0, &t1, 1, &seite);
                        ww_kiste(oz - z, iz, kasten[k][2] / 16.0f, kasten[k][5] / 16.0f, &t0, &t1, 2, &seite);
                        if (t0 <= t1 && t0 > 0.02f && t0 < best) { best = t0; achse = seite; }
                    }
                    if (best > 1e8f) continue;
                    th = best;
                }
                float hx = ox + dx * th, hy = oy + dy * th, hz = oz + dz * th, tu, tv;
                int f, schatten;
                if (achse == 0)      { tu = hz - ww_floor(hz); tv = 1 - (hy - ww_floor(hy)); f = 1; schatten = 205; }
                else if (achse == 2) { tu = hx - ww_floor(hx); tv = 1 - (hy - ww_floor(hy)); f = 1; schatten = 170; }
                else                 { tu = hx - ww_floor(hx); tv = hz - ww_floor(hz); f = sy < 0 ? 0 : 2; schatten = sy < 0 ? 256 : 135; }
                int iu = (int)(tu * 16) & 15, iv = (int)(tv * 16) & 15;
                if (ww_tuer(b) && f != 2) f = y > 0 && w->b[ww_idx(x, y - 1, z)] == b && achse != 1 ? 0 : 1;
                uint32_t c = ww_tex[b][f][iv * 16 + iu];
                if (c == WW_LOCH) continue;
                if (hat_ziel && x == ziel_tr.x && y == ziel_tr.y && z == ziel_tr.z) {
                    if (iu == 0 || iu == 15 || iv == 0 || iv == 15) c = 0x101010;
                    else if (w->ab_p > 0 && ww_hash(41, iu / 2, 0, iv / 2) % 100 < (uint32_t)(w->ab_p * 90)) c = ww_licht(c, 90);
                }
                if (b != B_LAMPE) {
                    float l = ww_licht_an(w, nah, nn, hx, hy, hz, hell);
                    c = ww_licht(c, (int)(schatten * l));
                }
                farbe = c; getroffen = 1; t = th;
                break;
            }
            float tmax = getroffen ? t : WW_SICHT;
            uint32_t wc; float wt;
            if (ww_wesen_strahl(fig, nf, ox, oy, oz, dx, dy, dz, tmax, &wc, &wt)) {
                farbe = ww_licht(wc, (int)(256 * ww_licht_an(w, nah, nn, ox + dx * wt, oy + dy * wt, oz + dz * wt, hell)));
                t = wt; getroffen = 1;
                if (wasser > wt) wasser = -1;
            }
            uint32_t himmel = ww_himmel(dx, dy, dz, hell, w->zeit);
            if (!getroffen) farbe = himmel;
            else if (t > WW_SICHT * 0.6f) {
                int n = (int)((t - WW_SICHT * 0.6f) / (WW_SICHT * 0.4f) * 256);
                farbe = ww_mische(farbe, himmel, n > 256 ? 256 : n);
            }
            if (wasser >= 0) farbe = ww_mische(farbe, ww_licht(0x2C5CB8, (int)(256 * hell)), 150);
            if (kopf_nass) farbe = ww_mische(farbe, ww_licht(0x14387C, (int)(256 * hell)), t > 10 ? 240 : 90 + (int)(t * 15));
            if (pfeile && ww_pfeil_strahl(w, ox, oy, oz, dx, dy, dz, getroffen ? t : WW_SICHT)) farbe = 0xE8E0C8;
            if (w->s.weh_t > 0.2f) farbe = ww_mische(farbe, 0xC01010, 90);
            ziel[py * bw + px] = farbe;
        }
    }
}

/* ─── Anzeige im fertigen Bild ─── */
static inline void ww_kasten(uint32_t* p, int bw, int bh, int x, int y, int w, int h, uint32_t c, int anteil) {
    for (int j = y < 0 ? 0 : y; j < y + h && j < bh; j++)
        for (int i = x < 0 ? 0 : x; i < x + w && i < bw; i++) p[j * bw + i] = ww_mische(p[j * bw + i], c, anteil);
}
static inline void ww_symbol(uint32_t* p, int bw, int bh, int x, int y, int g, int fach) {
    for (int j = 0; j < 16 * fach; j++) for (int i = 0; i < 16 * fach; i++) {
        uint32_t c = ww_tex[g][1][(j / fach) * 16 + i / fach];
        if (c != WW_LOCH && x + i >= 0 && x + i < bw && y + j >= 0 && y + j < bh) p[(y + j) * bw + x + i] = c;
    }
}
static inline void ww_herz(uint32_t* p, int bw, int bh, int x, int y, int voll /* 0, 1 halb, 2 */) {
    static const char* const h = ".mm..mm." "mmmmmmmm" "mmmmmmmm" "mmmmmmmm" ".mmmmmm." "..mmmm.." "...mm..." "........";
    for (int j = 0; j < 16; j++) for (int i = 0; i < 16; i++) {
        if (h[(j / 2) * 8 + i / 2] != 'm' || x + i >= bw || y + j >= bh) continue;
        p[(y + j) * bw + x + i] = voll == 2 || (voll == 1 && i < 8) ? 0xE02828 : 0x403038;
    }
}
/* Fadenkreuz, Leiste, Herzen, Luft, Abbaubalken. Plaetze der Leiste: 40 x 40, Mitte unten. */
#define WW_PLATZ 40
static inline void ww_anzeige(const struct ww_welt* w, uint32_t* p, int bw, int bh) {
    for (int i = -9; i <= 9; i++) { ww_kasten(p, bw, bh, bw / 2 + i, bh / 2, 1, 1, 0xFFFFFF, 220); ww_kasten(p, bw, bh, bw / 2, bh / 2 + i, 1, 1, 0xFFFFFF, 220); }
    int x0 = (bw - 9 * WW_PLATZ) / 2, y0 = bh - WW_PLATZ - 4;
    for (int i = 0; i < 9; i++) {
        int x = x0 + i * WW_PLATZ;
        ww_kasten(p, bw, bh, x, y0, WW_PLATZ - 2, WW_PLATZ - 2, i == w->wahl ? 0xFFFFFF : 0x202028, i == w->wahl ? 130 : 150);
        if (w->leiste[i]) ww_symbol(p, bw, bh, x + 3, y0 + 3, w->leiste[i], 2);
    }
    for (int i = 0; i < 10; i++) { int l = w->s.leben - 2 * i; ww_herz(p, bw, bh, x0 + i * 18, y0 - 20, l >= 2 ? 2 : l == 1 ? 1 : 0); }
    /* Hunger: Brote von rechts */
    for (int i = 0; i < 10; i++) {
        int l = w->s.hunger - 2 * i, x = x0 + 9 * WW_PLATZ - 16 - i * 17;
        ww_kasten(p, bw, bh, x + 2, y0 - 17, 12, 10, 0x302820, 230);
        if (l > 0) ww_kasten(p, bw, bh, x + 2, y0 - 17, l >= 2 ? 12 : 6, 10, 0xD89838, 255);
    }
    /* Ruestung: je zwei Punkte ein Plaettchen */
    int r = ww_ruest_punkte(w);
    for (int i = 0; i < (r + 1) / 2; i++) ww_kasten(p, bw, bh, x0 + i * 18 + 2, y0 - 36, 2 * i + 1 < r ? 12 : 6, 12, 0xD8D8E0, 240);
    if (w->s.luft < 10) for (int i = 0; i < w->s.luft; i++) ww_kasten(p, bw, bh, x0 + 9 * WW_PLATZ - 14 - i * 16, y0 - 36, 12, 12, 0xA0E0FF, 220);
    if (w->ab_p > 0) { ww_kasten(p, bw, bh, bw / 2 - 30, bh / 2 + 16, 60, 6, 0x000000, 180); ww_kasten(p, bw, bh, bw / 2 - 29, bh / 2 + 17, (int)(w->ab_p * 58), 4, 0xFFFFFF, 240); }
}
#endif
