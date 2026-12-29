/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * ameisen3d.c — "Ameisen 3D": Ameisenkolonie unter der Erde, in 3D (Software, userlib/dreid.h).
 * Regeln, Karten und Figuren sind eigene.
 * Spielkern: userlib/a3kern.h (am PC pruefbar: tools/a3_test.c). Nur als Paket AMEISEN3D.PKG.
 */
#include "w95lib.h"
#include "leiste.h"
#include "widgets.h"
#include "a3kern.h"
#include "dreid.h"
#include "spielstand.h"

#define VW 640
#define VH 360
#define INFO_H 62
#define BODEN_H 0.0f
#define ERDE_H  0.75f
#define MM_X (VW - A3_B * 3 - 6)
#define MM_Y 6

enum { M_MENUE, M_SPIEL };
enum { W_WAHL, W_GRABEN, W_BRUT, W_LAGER };

static int win = -1, LH;
static uint32_t* vp;
static float* zb;
static d3_bild BILD;
static d3_kam KAM;
static a3_welt* W;
static int stand_meldung;                     /* Meldung zum Spielstand auch waehrend der Pause zeigen */
static int modus = M_MENUE, werkzeug = W_WAHL, pause_an, hilfe;
static float kam_x = 16.0f, kam_z = 11.0f, kam_weit = 11.0f;
static int ziehen, zx0, zy0, zx1, zy1, mal_an;    /* Auswahlrahmen bzw. Malen */
static int maus_x = -1, maus_y = -1;
static int menue_wahl = 1, abbruch_frage;

/* ───────────── Werkzeugleiste ───────────── */
static int an_wahl(void) { return werkzeug == W_WAHL; }
static int an_graben(void) { return werkzeug == W_GRABEN; }
static int an_brut(void) { return werkzeug == W_BRUT; }
static int an_lager(void) { return werkzeug == W_LAGER; }
static int an_pause(void) { return pause_an; }
static int an_hilfe(void) { return hilfe; }

static const lk_t KN_SPIEL[] = {
    { "Waehlen (A)", 'a', 0, an_wahl, 0 },
    { "Graben (G)", 'g', 0, an_graben, 0 },
    { "Brutkammer (B)", 'b', 0, an_brut, 0 },
    { "Vorrat (V)", 'v', 0, an_lager, 0 },
    LK_TRENNER,
    { "Arbeiterin (1)", '1', 0, 0, 0 },
    { "Soldatin (2)", '2', 0, 0, 0 },
    { "Major (3)", '3', 0, 0, 0 },
    LK_TRENNER,
    { "Alle Kaempfer (S)", 's', 0, 0, 0 },
    { "Zum Nest (N)", 'n', 0, 0, 0 },
    { "+", '+', 0, 0, 0 },
    { "-", '-', 0, 0, 0 },
    { "Speichern", 's', MOD_STRG, 0, 0 },
    { "Laden", 'o', MOD_STRG, 0, 0 },
    { "Pause (P)", 'p', 0, an_pause, 0 },
    { "Hilfe (H)", 'h', 0, an_hilfe, 0 },
    { "Menue (Esc)", 27, 0, 0, 0 },
};
static const lk_t KN_MENUE[] = {
    { "Mission 1", '1', 0, 0, 0 },
    { "Mission 2", '2', 0, 0, 0 },
    { "Mission 3", '3', 0, 0, 0 },
    LK_TRENNER,
    { "Start (Enter)", '\n', 0, 0, 0 },
    { "Laden", 'o', MOD_STRG, 0, 0 },
    { "Hilfe (H)", 'h', 0, an_hilfe, 0 },
};
static const lk_t* leiste_aktuell(int* n) {
    if (modus == M_SPIEL) { *n = LK_N(KN_SPIEL); return KN_SPIEL; }
    *n = LK_N(KN_MENUE); return KN_MENUE;
}

/* ───────────── kleine Texthilfen ───────────── */
static int anhaengen(char* d, int n, const char* s) { while (*s) d[n++] = *s++; d[n] = 0; return n; }
static int zahl(char* d, int n, int v) {
    char t[12]; int k = 0;
    if (v < 0) { d[n++] = '-'; v = -v; }
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) d[n++] = t[--k];
    d[n] = 0; return n;
}

/* ───────────── Kamera ───────────── */
static void kamera(void) {
    d3_nebel_ab = 500; d3_nebel_bis = 600;
    d3_nebel_farbe = 0x00140E0Au;
    d3_kam_setzen(&KAM, kam_x, kam_weit, kam_z + kam_weit * 0.62f, kam_x, 0, kam_z, 560.0f);
}
static void kam_grenzen(void) {
    kam_x = d3_klemm(kam_x, 3.0f, A3_B - 3.0f);
    kam_z = d3_klemm(kam_z, 2.0f, A3_H - 2.0f);
    kam_weit = d3_klemm(kam_weit, 6.0f, 22.0f);
}
/* Kachel unter dem Bildpunkt (Bildkoordinaten), -1 = keine */
static int kachel_unter(int mx, int my) {
    float x, z;
    if (d3_boden(&BILD, &KAM, (float)mx, (float)my, ERDE_H, &x, &z) && x >= 0 && z >= 0 && x < A3_B && z < A3_H) {
        int k = (int)z * A3_B + (int)x;
        if (!a3_frei(W, k) || !W->gesehen[k]) return k;
    }
    if (d3_boden(&BILD, &KAM, (float)mx, (float)my, BODEN_H, &x, &z) && x >= 0 && z >= 0 && x < A3_B && z < A3_H)
        return (int)z * A3_B + (int)x;
    return -1;
}

/* ───────────── Ameisen und Tiere ───────────── */
static void bein(float x, float y, float z, float fx, float fz, float l, float q, float lf, float qf, uint32_t c) {
    float a[3] = { x + fx * l - fz * q, y, z + fz * l + fx * q };
    float m[3] = { x + fx * (l + lf * 0.5f) - fz * (q + qf * 0.6f), y + 0.06f, z + fz * (l + lf * 0.5f) + fx * (q + qf * 0.6f) };
    float e[3] = { x + fx * (l + lf) - fz * (q + qf), 0.01f, z + fz * (l + lf) + fx * (q + qf) };
    d3_linie_w(&BILD, &KAM, a, m, c);
    d3_linie_w(&BILD, &KAM, m, e, c);
}
static void teil(const a3_e* e, float l, float y, float r, float ry, int ecken, uint32_t c) {
    d3_kugel(&BILD, &KAM, e->x + e->rx * l, y, e->y + e->ry * l, r, ry, r, ecken, c);
}
static void tier(const a3_e* e) {
    static const uint32_t FARBE[3] = { 0x00403028u, 0x00E02818u, 0x00406838u };
    float s = e->art == A3_ARB ? 0.75f : e->art == A3_SOLD ? 1.0f : e->art == A3_MAJOR ? 1.45f
            : e->art == A3_KAEFER ? 1.6f : e->art == A3_SPINNE ? 1.5f : 3.0f;
    if (e->art != A3_GROSSE) s *= 1.3f;
    uint32_t c = e->art == A3_KAEFER ? 0x00286048u : e->art == A3_SPINNE ? 0x00484050u : e->art == A3_GROSSE ? 0x00381828u : FARBE[e->seite];
    if (e->seite == A3_WIR) c = e->art == A3_ARB ? 0x00E09850u : e->art == A3_SOLD ? 0x00C86830u : 0x00A04820u;
    uint32_t beinf = d3_hell(c, 150);
    float y = 0.14f * s;
    int ecken = kam_weit > 15 ? 4 : 6;
    float tritt = ((e->uid + (uint32_t)(e->x * 14 + e->y * 14)) & 1) ? 0.05f * s : -0.05f * s;
    if (e->art == A3_KAEFER) {
        teil(e, -0.05f * s, y, 0.19f * s, 0.14f * s, 8, c);
        teil(e, 0.17f * s, y * 0.8f, 0.09f * s, 0.07f * s, ecken, d3_hell(c, 180));
    } else if (e->art == A3_SPINNE || e->art == A3_GROSSE) {
        teil(e, -0.14f * s, y * 1.3f, 0.15f * s, 0.12f * s, 8, c);
        teil(e, 0.08f * s, y, 0.10f * s, 0.08f * s, ecken, d3_hell(c, 300));
        teil(e, 0.17f * s, y * 1.1f, 0.03f * s, 0.03f * s, 4, 0x00E02020u);
    } else {
        teil(e, -0.15f * s, y, 0.11f * s, 0.09f * s, ecken, c);
        teil(e, 0.00f, y, 0.065f * s, 0.055f * s, ecken, d3_hell(c, 290));
        teil(e, 0.13f * s, y, (e->art == A3_ARB ? 0.07f : 0.095f) * s, 0.06f * s, ecken, c);
        float k0[3] = { e->x + e->rx * 0.19f * s - e->ry * 0.04f * s, y, e->y + e->ry * 0.19f * s + e->rx * 0.04f * s };
        float k1[3] = { e->x + e->rx * 0.29f * s, y * 0.7f, e->y + e->ry * 0.29f * s };
        float k2[3] = { e->x + e->rx * 0.19f * s + e->ry * 0.04f * s, y, e->y + e->ry * 0.19f * s - e->rx * 0.04f * s };
        if (e->art != A3_ARB) { d3_linie_w(&BILD, &KAM, k0, k1, 0x00E0C090u); d3_linie_w(&BILD, &KAM, k1, k2, 0x00E0C090u); }
    }
    int beine = e->art == A3_SPINNE || e->art == A3_GROSSE ? 4 : 3;
    for (int i = 0; i < beine; i++) {
        float l = (0.08f - 0.07f * (float)i) * s, lang = beine == 4 ? 0.30f * s : 0.19f * s;
        float vor = (0.10f - 0.10f * (float)i) * s + ((i & 1) ? tritt : -tritt);
        bein(e->x, y, e->y, e->rx, e->ry, l, 0.03f * s, vor, lang, beinf);
        bein(e->x, y, e->y, e->rx, e->ry, l, -0.03f * s, vor, -lang, beinf);
    }
    if (e->last) d3_kugel(&BILD, &KAM, e->x + e->rx * 0.24f * s, y + 0.05f, e->y + e->ry * 0.24f * s, 0.07f, 0.07f, 0.07f, 4, 0x00E8D050u);
    if (e->gewaehlt) {
        float r = 0.28f * s;
        for (int i = 0; i < 8; i++) {
            float a = 0.785398f * (float)i, b = a + 0.785398f;
            float p[3] = { e->x + r * d3_cos(a), 0.02f, e->y + r * d3_sin(a) }, q[3] = { e->x + r * d3_cos(b), 0.02f, e->y + r * d3_sin(b) };
            d3_linie_w(&BILD, &KAM, p, q, 0x0040FF40u);
        }
    }
}

/* ───────────── Landschaft ───────────── */
static unsigned rauschen(int k) { unsigned h = (unsigned)k * 2654435761u; return (h >> 13) & 15; }
static void rahmen_boden(int k, float y, uint32_t c, float ein) {
    float x = (float)(k % A3_B) + ein, z = (float)(k / A3_B) + ein, s = 1.0f - 2 * ein;
    float a[3] = { x, y, z }, b[3] = { x + s, y, z }, cc[3] = { x + s, y, z + s }, d[3] = { x, y, z + s };
    d3_linie_w(&BILD, &KAM, a, b, c); d3_linie_w(&BILD, &KAM, b, cc, c); d3_linie_w(&BILD, &KAM, cc, d, c); d3_linie_w(&BILD, &KAM, d, a, c);
}
static void kachel(int k) {
    float x = (float)(k % A3_B), z = (float)(k / A3_B);
    int art = W->art[k], r = (int)rauschen(k);
    if (!W->gesehen[k]) {
        /* Unerforschtes sieht wie Erde aus, nur dunkel: Hoehlen bleiben verborgen */
        int f = art == A3_FELS ? A3_FELS : A3_ERDE;
        d3_flaeche(&BILD, &KAM, x, z, x + 1, z + 1, ERDE_H, f == A3_FELS ? d3_rgb(40 + r, 40 + r, 44 + r) : d3_rgb(48 + r, 32 + r, 20 + r / 2));
        return;
    }
    if (art == A3_ERDE) {
        d3_kasten(&BILD, &KAM, x, 0, z, x + 1, ERDE_H, z + 1, d3_rgb(112 + r * 2, 76 + r, 46 + r));
        if (W->arbeit[k]) d3_flaeche(&BILD, &KAM, x + 0.15f, z + 0.15f, x + 0.15f + 0.7f * (float)W->arbeit[k] / A3_GRABZEIT, z + 0.3f, ERDE_H + 0.01f, 0x00F0D060u);
        if (W->nahrung_ort[k] > 0) d3_kugel(&BILD, &KAM, x + 0.5f, ERDE_H, z + 0.5f, 0.2f, 0.08f, 0.2f, 5, 0x00D0B040u);
    } else if (art == A3_FELS || art == A3_STEIN) {
        float h = ERDE_H + 0.12f + 0.015f * (float)r;
        d3_kasten(&BILD, &KAM, x, 0, z, x + 1, h, z + 1, d3_rgb(104 + r * 2, 104 + r * 2, 112 + r * 2));
    } else {
        uint32_t c = art == A3_GRAS ? d3_rgb(70 + r, 120 + r * 3, 46 + r) : d3_rgb(74 + r, 56 + r, 40 + r / 2);
        if (W->kammer[k] == A3_THRON) c = d3_rgb(130 + r, 96 + r, 56);
        else if (W->kammer[k] == A3_BRUT) c = d3_rgb(150, 112 + r, 130);
        else if (W->kammer[k] == A3_LAGER) c = d3_rgb(146 + r, 126 + r, 50);
        else if (W->kammer[k] == A3_FEINDBAU) c = d3_rgb(110 + r, 40, 30);
        d3_flaeche(&BILD, &KAM, x, z, x + 1, z + 1, BODEN_H, c);
        if (W->kammer[k] == A3_BRUT)
            for (int i = 0; i < 3; i++) d3_kugel(&BILD, &KAM, x + 0.25f + 0.25f * (float)i, 0.05f, z + 0.3f + 0.2f * (float)((r + i) % 3), 0.07f, 0.05f, 0.1f, 4, 0x00F0ECE0u);
        if (W->nahrung_ort[k] > 0) {
            int n = 1 + W->nahrung_ort[k] / 20; if (n > 5) n = 5;
            for (int i = 0; i < n; i++)
                d3_kugel(&BILD, &KAM, x + 0.3f + 0.1f * (float)((i * 7 + r) % 5), 0.07f, z + 0.3f + 0.1f * (float)((i * 3 + r) % 5), 0.11f, 0.08f, 0.11f, 4, 0x00E8C848u);
        }
    }
}
static void koenigin(int bau, int rot) {
    float x = (float)(bau % A3_B) + 1.0f, z = (float)(bau / A3_B) + 1.0f;
    uint32_t c = rot ? 0x00A02818u : 0x00804820u;
    d3_kugel(&BILD, &KAM, x - 0.45f, 0.32f, z, 0.55f, 0.32f, 0.38f, 9, c);
    d3_kugel(&BILD, &KAM, x + 0.20f, 0.28f, z, 0.22f, 0.20f, 0.22f, 7, d3_hell(c, 300));
    d3_kugel(&BILD, &KAM, x + 0.55f, 0.30f, z, 0.20f, 0.18f, 0.24f, 7, c);
    for (int i = 0; i < 3; i++) {
        bein(x + 0.2f, 0.28f, z, 1, 0, 0.1f - 0.12f * (float)i, 0.12f, 0.25f - 0.25f * (float)i, 0.5f, d3_hell(c, 150));
        bein(x + 0.2f, 0.28f, z, 1, 0, 0.1f - 0.12f * (float)i, -0.12f, 0.25f - 0.25f * (float)i, -0.5f, d3_hell(c, 150));
    }
    d3_kegel(&BILD, &KAM, x + 0.55f, z, 0.45f, 0.72f, 0.14f, 0.02f, 5, 0x00F0C830u);   /* Krone */
}

static void balken(float x, float y, float z, int wert, int max, int breit, uint32_t c) {
    float sx, sy;
    if (!d3_punkt(&BILD, &KAM, x, y, z, &sx, &sy)) return;
    int px = (int)sx - breit / 2, py = (int)sy;
    if (px < 0 || py < 0 || px + breit >= VW || py + 3 >= VH) return;
    int voll = max > 0 ? wert * breit / max : 0;
    for (int j = 0; j < 3; j++) for (int i = 0; i < breit; i++) vp[(py + j) * VW + px + i] = i < voll ? c : 0x00300808u;
}
static void minikarte(void) {
    for (int y = -1; y <= A3_H * 3; y++) for (int x = -1; x <= A3_B * 3; x++) {
        uint32_t c = 0x00C0C0C0u;
        if (x >= 0 && y >= 0 && x < A3_B * 3 && y < A3_H * 3) {
            int k = y / 3 * A3_B + x / 3;
            if (!W->gesehen[k]) c = 0x00201810u;
            else if (W->art[k] == A3_ERDE) c = W->marke[k] ? 0x00F0D060u : 0x00704C30u;
            else if (W->art[k] == A3_FELS || W->art[k] == A3_STEIN) c = 0x00787880u;
            else c = W->art[k] == A3_GRAS ? 0x004C8030u : 0x00B09870u;
        }
        vp[(MM_Y + y) * VW + MM_X + x] = c;
    }
    for (int i = 0; i < A3_MAXE; i++) {
        const a3_e* e = &W->e[i];
        if (!e->lebt || !W->gesehen[a3_kachel(e)]) continue;
        int x = MM_X + (int)(e->x * 3), y = MM_Y + (int)(e->y * 3);
        uint32_t c = e->seite == A3_WIR ? 0x0040FF40u : e->seite == A3_ROT ? 0x00FF3020u : 0x00FF60FFu;
        vp[y * VW + x] = c; vp[y * VW + x + 1] = c; vp[(y + 1) * VW + x] = c; vp[(y + 1) * VW + x + 1] = c;
    }
}

static int kammer_passt(int k) {
    if (k < 0 || k % A3_B >= A3_B - 1 || k / A3_B >= A3_H - 1) return 0;
    for (int i = 0; i < 4; i++) { int f = k + (i & 1) + (i >> 1) * A3_B; if (W->art[f] != A3_GANG || W->kammer[f] || !W->gesehen[f]) return 0; }
    return 1;
}
static void szene(void) {
    kamera();
    for (int i = 0; i < VW * VH; i++) { vp[i] = 0x00140E0Au; zb[i] = 0; }
    int x0 = (int)(kam_x - kam_weit * 1.1f) - 1, x1 = (int)(kam_x + kam_weit * 1.1f) + 1;
    int z0 = (int)(kam_z - kam_weit * 1.3f) - 1, z1 = (int)(kam_z + kam_weit * 0.7f) + 1;
    if (x0 < 0) x0 = 0;
    if (z0 < 0) z0 = 0;
    if (x1 >= A3_B) x1 = A3_B - 1;
    if (z1 >= A3_H) z1 = A3_H - 1;
    for (int z = z0; z <= z1; z++) for (int x = x0; x <= x1; x++) kachel(z * A3_B + x);
    for (int z = z0; z <= z1; z++) for (int x = x0; x <= x1; x++) {
        int k = z * A3_B + x;
        if (W->marke[k]) rahmen_boden(k, ERDE_H + 0.02f, 0x00FFE060u, 0.08f);
    }
    koenigin(W->thron, 0);
    if (W->rot_bau && W->rot_hp > 0 && W->gesehen[W->rot_bau]) koenigin(W->rot_bau, 1);
    for (int i = 0; i < A3_MAXE; i++) {
        const a3_e* e = &W->e[i];
        if (e->lebt && W->gesehen[a3_kachel(e)] && e->x >= x0 - 1 && e->x <= x1 + 2 && e->y >= z0 - 1 && e->y <= z1 + 2) tier(e);
    }
    /* Vorschau der Kammer unter der Maus */
    if ((werkzeug == W_BRUT || werkzeug == W_LAGER) && maus_y >= 0) {
        int k = kachel_unter(maus_x, maus_y);
        if (k >= 0 && k % A3_B < A3_B - 1 && k / A3_B < A3_H - 1) {
            int gut = kammer_passt(k);
            for (int i = 0; i < 4; i++) rahmen_boden(k + (i & 1) + (i >> 1) * A3_B, 0.03f, gut ? 0x0060FF60u : 0x00FF4040u, 0.04f);
        }
    }
    /* Balken erst nach allen Koerpern */
    balken(W->thron % A3_B + 1.0f, 1.2f, W->thron / A3_B + 1.0f, W->koenigin_hp, 600, 48, 0x0040E040u);
    if (W->rot_bau && W->rot_hp > 0 && W->gesehen[W->rot_bau]) balken(W->rot_bau % A3_B + 1.0f, 1.2f, W->rot_bau / A3_B + 1.0f, W->rot_hp, 700, 48, 0x00E04030u);
    for (int i = 0; i < A3_MAXE; i++) {
        const a3_e* e = &W->e[i];
        if (!e->lebt || e->hp >= A3_ART[e->art].hp || !W->gesehen[a3_kachel(e)]) continue;
        balken(e->x, 0.55f, e->y, e->hp, A3_ART[e->art].hp, e->art == A3_GROSSE ? 44 : 16, e->seite == A3_WIR ? 0x0040E040u : 0x00E04030u);
    }
    if (ziehen && werkzeug == W_WAHL) {
        int a = zx0 < zx1 ? zx0 : zx1, b = zx0 < zx1 ? zx1 : zx0, c = zy0 < zy1 ? zy0 : zy1, d = zy0 < zy1 ? zy1 : zy0;
        if (a < 0) a = 0;
        if (c < 0) c = 0;
        if (b >= VW) b = VW - 1;
        if (d >= VH) d = VH - 1;
        for (int x = a; x <= b; x++) vp[c * VW + x] = vp[d * VW + x] = 0x0080FF80u;
        for (int y = c; y <= d; y++) vp[y * VW + a] = vp[y * VW + b] = 0x0080FF80u;
    }
    minikarte();
}

/* ───────────── Systemzeiger (Formen wie unter Systemsteuerung > Maus) ───────────── */
static int zeiger_form(void) {
    if (maus_y < 0) return ZG_PFEIL;
    if (maus_x >= MM_X && maus_y >= MM_Y && maus_x < MM_X + A3_B * 3 && maus_y < MM_Y + A3_H * 3) return ZG_HAND;
    int k = kachel_unter(maus_x, maus_y);
    if (werkzeug == W_GRABEN) return k >= 0 && (W->art[k] == A3_ERDE || (!W->gesehen[k] && W->art[k] != A3_FELS)) ? ZG_FADENKREUZ : ZG_VERBOTEN;
    if (werkzeug == W_BRUT || werkzeug == W_LAGER) return kammer_passt(k) ? ZG_FADENKREUZ : ZG_VERBOTEN;
    if (ziehen) return ZG_FADENKREUZ;                          /* Rahmen ziehen */
    int gewaehlt = 0;
    for (int i = 0; i < A3_MAXE; i++) {
        const a3_e* e = &W->e[i];
        float sx, sy;
        if (!e->lebt || e->seite != A3_WIR) continue;
        gewaehlt |= e->gewaehlt;
        if (d3_punkt(&BILD, &KAM, e->x, 0.15f, e->y, &sx, &sy) && (sx - maus_x) * (sx - maus_x) + (sy - maus_y) * (sy - maus_y) < 18 * 18) return ZG_HAND;
    }
    if (!gewaehlt || k < 0) return ZG_PFEIL;
    return a3_frei(W, k) ? ZG_ALTERNATIV : ZG_VERBOTEN;        /* Ziel fuer den Rechtsklick */
}

/* ───────────── Fenster zeichnen ───────────── */
static const char* const HILFE[] = {
    "Du fuehrst eine Ameisenkolonie unter der Erde.",
    "Graben (G): Erde anklicken oder darueberziehen. Arbeiterinnen",
    "graben sie ab und holen Nahrung. Rechtsklick nimmt die Marke weg.",
    "Brutkammer (B) / Vorrat (V): auf 2x2 freie, gegrabene Felder.",
    "Jede Brutkammer: Platz fuer 6 Ameisen mehr. Major ab zwei.",
    "Jede Vorratskammer: Platz fuer 150 Nahrung mehr.",
    "Waehlen (A): Ameise anklicken oder Rahmen ziehen. Rechtsklick",
    "schickt sie los. S waehlt alle Soldatinnen und Majore.",
    "Pfeiltasten oder Klick in die kleine Karte: Ausschnitt.",
    "Mausrad oder + und -: naeher und weiter. P: Pause.",
    "Faellt deine Koenigin (mit Krone), ist die Kolonie verloren.",
};
#define HILFE_N ((int)(sizeof HILFE / sizeof HILFE[0]))

static void tafel(int w, int h, const char* titel) {
    int x = (VW - w) / 2, y = LH + (VH - h) / 2;
    gfx_fill_rect(win, x, y, w, h, COLOR_GREY);
    gfx_draw_bevel(win, x, y, w, h, 1);
    gfx_fill_rect(win, x + 3, y + 3, w - 6, 18, rgb(0, 0, 128));
    gfx_draw_text(win, x + 8, y + 4, titel, COLOR_WHITE);
}
static void hilfe_zeichnen(void) {
    int w = 560, h = 30 + HILFE_N * 18 + 8;
    tafel(w, h, "Ameisen 3D - Hilfe (H oder Klick: schliessen)");
    for (int i = 0; i < HILFE_N; i++) gfx_draw_text(win, (VW - w) / 2 + 12, LH + (VH - h) / 2 + 28 + i * 18, HILFE[i], COLOR_BLACK);
}
#define MZ_Y 110
static void menue_zeichnen(void) {
    /* Hintergrund: eine grosse Ameise auf Erde */
    a3_e a; uint8_t* p = (uint8_t*)&a; for (unsigned i = 0; i < sizeof a; i++) p[i] = 0;
    a.lebt = 1; a.art = A3_MAJOR; a.seite = A3_WIR; a.x = 0; a.y = 0; a.rx = 0.86f; a.ry = 0.5f;
    d3_nebel_ab = 500; d3_nebel_bis = 600;
    d3_kam_setzen(&KAM, -1.10f, 2.20f, 2.60f, -1.10f, 0.1f, 0, 560.0f);
    for (int i = 0; i < VW * VH; i++) { vp[i] = 0x003A2818u; zb[i] = 0; }
    d3_flaeche(&BILD, &KAM, -3, -2, 2, 2, -0.01f, 0x00705038u);
    float w0 = kam_weit; kam_weit = 8; tier(&a); kam_weit = w0;
    gfx_blit(win, 0, LH, VW, VH, vp);
    int x = 14, y = LH + 14;
    gfx_fill_rect(win, x, y, 412, 250, COLOR_GREY);
    gfx_draw_bevel(win, x, y, 412, 250, 1);
    gfx_draw_text(win, x + 14, y + 12, "A M E I S E N   3 D", COLOR_BLACK);
    for (int i = 1; i <= 3; i++) {
        int zy = LH + MZ_Y + (i - 1) * 36;
        gfx_fill_rect(win, x + 12, zy, 366, 28, i == menue_wahl ? rgb(0, 0, 128) : COLOR_WHITE);
        gfx_draw_bevel(win, x + 11, zy - 1, 368, 30, 0);
        char t[64]; int n = anhaengen(t, 0, "Mission "); n = zahl(t, n, i); n = anhaengen(t, n, ": "); anhaengen(t, n, A3_MISSION[i]);
        gfx_draw_text(win, x + 20, zy + 6, t, i == menue_wahl ? COLOR_WHITE : COLOR_BLACK);
    }
    gfx_draw_text(win, x + 14, y + 208, A3_AUFTRAG[menue_wahl], COLOR_BLACK);
    gfx_draw_text(win, x + 14, y + 228, "Enter oder Klick auf die gewaehlte Mission: Start", COLOR_DARK_GREY);
    gfx_fill_rect(win, 0, LH + VH, VW, INFO_H, COLOR_GREY);
    wg_text(12, LH + VH + 8, "Graben, Kammern anlegen, Nachwuchs ziehen, das Nest verteidigen.", 0);
    wg_text(12, LH + VH + 28, "1-3: Mission waehlen   H: Hilfe", 1);
}
/* Jeder Teil wird einzeln gezeichnet, damit die Uebersetzung ihn als Ganzes oder als Vorsatz erkennt. */
static void info_teil(int spalte, int y, const char* vorsatz, int wert, const char* mitte, int wert2, int farbe) {
    char t[48]; int n = anhaengen(t, 0, vorsatz); n = zahl(t, n, wert); n = anhaengen(t, n, mitte);
    if (wert2 >= 0) zahl(t, n, wert2);
    gfx_draw_text(win, 8 + spalte * 8, y, t, farbe);
}
static void info_zeichnen(void) {
    int y = LH + VH;
    gfx_fill_rect(win, 0, y, VW, INFO_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, y, VW, INFO_H, 1);
    info_teil(0, y + 5, "Nahrung ", W->nahrung, "/", a3_lagerraum(W), COLOR_BLACK);
    if (W->nahrung >= a3_lagerraum(W)) gfx_draw_text(win, 8 + 17 * 8, y + 5, "(voll)", COLOR_BLACK);
    info_teil(26, y + 5, "Ameisen ", a3_zahl(W, A3_WIR, -1), "/", a3_platz(W), COLOR_BLACK);
    info_teil(42, y + 5, "Koenigin ", W->koenigin_hp * 100 / 600, " %", -1, COLOR_BLACK);
    if (W->mission == 1) info_teil(59, y + 5, "Gesammelt ", W->gesammelt, "/", 400, COLOR_BLACK);
    if (W->q_n) {
        gfx_draw_text(win, 8, y + 23, "Brut: ", COLOR_DARK_GREY);
        gfx_draw_text(win, 8 + 6 * 8, y + 23, A3_NAME[W->q[0]], COLOR_DARK_GREY);
        info_teil(22, y + 23, "", W->q_t * 100 / A3_ART[W->q[0]].brutzeit, " %", -1, COLOR_DARK_GREY);
        if (W->q_n > 1) info_teil(28, y + 23, "(+", W->q_n - 1, ")", -1, COLOR_DARK_GREY);
    } else gfx_draw_text(win, 8, y + 23, "Brut: nichts. Kosten: Arbeiterin 10, Soldatin 25, Major 70", COLOR_DARK_GREY);
    gfx_draw_text(win, 8, y + 42, pause_an && !stand_meldung ? "Pause." : W->meldung_t ? W->meldung : A3_AUFTRAG[W->mission], COLOR_BLACK);
}
static void zeichnen(void) {
    wg_fenster_setzen(win);
    int n; const lk_t* K = leiste_aktuell(&n);
    gfx_fill_rect(win, 0, 0, VW, LH, COLOR_GREY);
    if (modus == M_MENUE) {
        menue_zeichnen();
        if (!hilfe) zeiger_bereich(26, LH + MZ_Y, 366, 3 * 36 - 8, ZG_HAND);
    } else {
        szene();
        gfx_blit(win, 0, LH, VW, VH, vp);
        info_zeichnen();
        if (!W->ende && !abbruch_frage && !hilfe) zeiger_bereich(0, LH, VW, VH, zeiger_form());
        if (W->ende || abbruch_frage) {
            tafel(420, 90, abbruch_frage ? "Mission abbrechen?" : W->ende == 1 ? "Gewonnen" : "Verloren");
            gfx_draw_text(win, (VW - 420) / 2 + 12, LH + VH / 2 - 14,
                          abbruch_frage ? "Der Spielstand wird nicht gespeichert." : W->ende == 1 ? "Der Auftrag ist erfuellt." : "Die Koenigin ist gefallen.", COLOR_BLACK);
            gfx_draw_text(win, (VW - 420) / 2 + 12, LH + VH / 2 + 8,
                          abbruch_frage ? "Enter: abbrechen   Esc: weiterspielen" : "Enter: zum Menue", COLOR_DARK_GREY);
        }
    }
    if (hilfe) hilfe_zeichnen();
    leiste_zeichnen(win, K, n, VW);
    gfx_flush();
}

/* ───────────── Bedienung ───────────── */
static void starten(int m) {
    a3_neues_spiel(W, m, (uint32_t)sys_get_ticks());
    modus = M_SPIEL; werkzeug = W_WAHL; pause_an = 0; abbruch_frage = 0; ziehen = 0;
    kam_x = 16; kam_z = 11; kam_weit = 11;
}
static void brut(int art) {
    static const char* const F[] = { "", "Dafuer fehlt Nahrung.", "Kein Platz: dafuer braucht es eine weitere Brutkammer.",
        "Die Brutschlange ist voll.", "Majore gibt es erst mit zwei Brutkammern.", "", "" };
    int r = a3_brut(W, art);
    if (r) a3_melden(W, F[r]);
}
static void alle_kaempfer(void) {
    int n = 0;
    for (int i = 0; i < A3_MAXE; i++) {
        W->e[i].gewaehlt = W->e[i].lebt && W->e[i].seite == A3_WIR && W->e[i].art != A3_ARB;
        n += W->e[i].gewaehlt;
    }
    werkzeug = W_WAHL;
    a3_melden(W, n ? "Kaempfer gewaehlt. Rechtsklick schickt sie los." : "Es gibt keine Soldatinnen oder Majore.");
}
static int neu_zeichnen;
static void dirty_setzen(void) { neu_zeichnen = 1; }
static void stand_weiter(void) { ziehen = 0; }
static void stand_ok(const char* t) { a3_melden(W, t); stand_meldung = 1; }
/* ───────── Spielstaende ───────── */
typedef struct { float x, z, weit; } stand_t;
static void stand_speichern(void) {
    char p[260];
    if (!(modus == M_SPIEL && !W->ende)) { spst_melden(win, VW, LH + VH + INFO_H, "Es laeuft kein Spiel."); dirty_setzen(); return; }
    int r = spst_waehlen(win, VW, LH + VH + INFO_H, 1, "A3S", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) {
        stand_t z; z.x = kam_x; z.z = kam_z; z.weit = kam_weit;
        if (spst_schreiben(p, "A3S1", W, sizeof *W, &z, sizeof z) == 0) stand_ok("Spielstand gespeichert.");
        else spst_melden(win, VW, LH + VH + INFO_H, "Speichern nicht moeglich.");
    }
    stand_weiter(); dirty_setzen();
}
static void stand_laden(const char* p) {
    stand_t z;
    int r = spst_lesen(p, "A3S1", W, sizeof *W, &z, sizeof z);
    if (r != SPST_OK) spst_melden(win, VW, LH + VH + INFO_H, spst_text(r));
    else {
        kam_x = z.x; kam_z = z.z; kam_weit = z.weit; menue_wahl = W->mission >= 1 && W->mission <= 3 ? W->mission : 1;
        modus = M_SPIEL; werkzeug = W_WAHL; pause_an = 1; abbruch_frage = 0; ziehen = 0; hilfe = 0; kam_grenzen();
        stand_ok("Spielstand geladen. Das Spiel ist angehalten.");
    }
    stand_weiter(); dirty_setzen();
}
static void stand_waehlen_laden(void) {
    char p[260];
    int r = spst_waehlen(win, VW, LH + VH + INFO_H, 0, "A3S", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) stand_laden(p);
    else { stand_weiter(); dirty_setzen(); }
}
static int stand_ext(const char* p) {
    int n = 0; while (p[n]) n++;
    const char* e = ".A3S";
    int l = 0; while (e[l]) l++;
    if (n < l) return 0;
    for (int i = 0; i < l; i++) { char c = p[n - l + i]; if (c >= 'a' && c <= 'z') c = (char)(c - 32); if (c != e[i]) return 0; }
    return 1;
}
static void taste(int c, int m) {
    stand_meldung = 0;
    if (m & MOD_STRG) {                          /* Spielstaende: Strg+S speichern, Strg+O laden */
        if (c == 's' || c == 'S') { stand_speichern(); return; }
        if (c == 'o' || c == 'O') { stand_waehlen_laden(); return; }
    }
    if (c >= 'A' && c <= 'Z') c += 32;
    if (c == 'h') { hilfe = !hilfe; return; }
    if (hilfe && c == 27) { hilfe = 0; return; }
    if (modus == M_MENUE) {
        if (c >= '1' && c <= '3') menue_wahl = c - '0';
        else if (c == KEY_HOCH && menue_wahl > 1) menue_wahl--;
        else if (c == KEY_RUNTER && menue_wahl < 3) menue_wahl++;
        else if (c == '\n' || c == '\r') starten(menue_wahl);
        return;
    }
    if (abbruch_frage) {
        if (c == '\n' || c == '\r') { modus = M_MENUE; abbruch_frage = 0; }
        else if (c == 27) abbruch_frage = 0;
        return;
    }
    if (W->ende) { if (c == '\n' || c == '\r' || c == 27) modus = M_MENUE; return; }
    if (c == 27) { abbruch_frage = 1; return; }
    if (c == 'a') werkzeug = W_WAHL;
    else if (c == 'g') werkzeug = W_GRABEN;
    else if (c == 'b') werkzeug = W_BRUT;
    else if (c == 'v') werkzeug = W_LAGER;
    else if (c >= '1' && c <= '3') brut(c == '1' ? A3_ARB : c == '2' ? A3_SOLD : A3_MAJOR);
    else if (c == 's') alle_kaempfer();
    else if (c == 'n') { kam_x = 16; kam_z = 11; }
    else if (c == 'p' || c == ' ') pause_an = !pause_an;
    else if (c == '+') kam_weit -= 1.5f;
    else if (c == '-') kam_weit += 1.5f;
    else if (c == KEY_LINKS) kam_x -= 2;
    else if (c == KEY_RECHTS) kam_x += 2;
    else if (c == KEY_HOCH) kam_z -= 2;
    else if (c == KEY_RUNTER) kam_z += 2;
    kam_grenzen();
}
static void waehlen(void) {
    int a = zx0 < zx1 ? zx0 : zx1, b = zx0 < zx1 ? zx1 : zx0, c = zy0 < zy1 ? zy0 : zy1, d = zy0 < zy1 ? zy1 : zy0;
    int klick = b - a < 5 && d - c < 5, bester = -1, n = 0;
    float bd = 18 * 18;
    for (int i = 0; i < A3_MAXE; i++) {
        a3_e* e = &W->e[i];
        e->gewaehlt = 0;
        float sx, sy;
        if (!e->lebt || e->seite != A3_WIR || !d3_punkt(&BILD, &KAM, e->x, 0.15f, e->y, &sx, &sy)) continue;
        if (klick) {
            float dd = (sx - zx0) * (sx - zx0) + (sy - zy0) * (sy - zy0);
            if (dd < bd) { bd = dd; bester = i; }
        } else if (sx >= a && sx <= b && sy >= c && sy <= d) { e->gewaehlt = 1; n++; }
    }
    if (bester >= 0) { W->e[bester].gewaehlt = 1; a3_melden(W, A3_NAME[W->e[bester].art]); }
}
/* grenzt die Marke an einen Gang (auch ueber andere Marken)? */
static int erreichbar(int k) {
    static uint8_t war[A3_N];
    static int16_t stapel[A3_N];
    for (int i = 0; i < A3_N; i++) war[i] = 0;
    int n = 0; stapel[n++] = (int16_t)k; war[k] = 1;
    while (n) {
        int c = stapel[--n], x = c % A3_B, y = c / A3_B;
        for (int i = 0; i < 4; i++) {
            int nx = x + (i == 0) - (i == 1), ny = y + (i == 2) - (i == 3), m = ny * A3_B + nx;
            if (!a3_drin(nx, ny)) continue;
            if (a3_frei(W, m)) return 1;
            if (W->marke[m] && !war[m]) { war[m] = 1; stapel[n++] = (int16_t)m; }
        }
    }
    return 0;
}
/* Klick in die Ansicht (Bildkoordinaten) */
static void ansicht_klick(int x, int y) {
    if (x >= MM_X && y >= MM_Y && x < MM_X + A3_B * 3 && y < MM_Y + A3_H * 3) {
        kam_x = (float)(x - MM_X) / 3; kam_z = (float)(y - MM_Y) / 3; kam_grenzen(); return;
    }
    int k = kachel_unter(x, y);
    if (werkzeug == W_WAHL) { ziehen = 1; zx0 = zx1 = x; zy0 = zy1 = y; }
    else if (k < 0) return;
    else if (werkzeug == W_GRABEN) {
        ziehen = 1; mal_an = !W->marke[k]; a3_markieren(W, k, mal_an);
        if (mal_an && !W->marke[k]) a3_melden(W, "Hier gibt es nichts zu graben.");
        else if (mal_an && !erreichbar(k)) a3_melden(W, "Noch fuehrt kein Gang dorthin: erst ein Feld daneben freigraben.");
    } else {
        int r = a3_kammer_bauen(W, k, werkzeug == W_BRUT ? A3_BRUT : A3_LAGER);
        if (r == A3F_ORT) a3_melden(W, "Eine Kammer braucht 2x2 freie, gegrabene Felder (rechts und unterhalb).");
        else if (r == A3F_NAHRUNG) a3_melden(W, werkzeug == W_BRUT ? "Eine Brutkammer kostet 50 Nahrung." : "Eine Vorratskammer kostet 40 Nahrung.");
        else if (!r) { a3_melden(W, werkzeug == W_BRUT ? "Brutkammer angelegt." : "Vorratskammer angelegt."); werkzeug = W_WAHL; }
    }
}
static void klick(int x, int y) {
    int c, m, n; const lk_t* K = leiste_aktuell(&n);
    if (leiste_klick(K, n, VW, x, y, &c, &m)) { taste(c, m); return; }
    if (y < LH) return;
    y -= LH;
    if (hilfe) { hilfe = 0; return; }
    if (modus == M_MENUE) {
        int i = y >= MZ_Y ? (y - MZ_Y) / 36 + 1 : 0;
        if (x >= 26 && x < 392 && i >= 1 && i <= 3 && (y - MZ_Y) % 36 < 28) { if (i == menue_wahl) starten(i); else menue_wahl = i; }
        return;
    }
    if (W->ende || abbruch_frage || y >= VH) return;
    ansicht_klick(x, y);
}

void _start(void) {
    int n1 = leiste_hoehe(KN_SPIEL, LK_N(KN_SPIEL), VW), n2 = leiste_hoehe(KN_MENUE, LK_N(KN_MENUE), VW);
    LH = n1 > n2 ? n1 : n2;
    win = win_create("Ameisen 3D", 60, 4, VW + 6, LH + VH + INFO_H + 24);
    if (win < 0) sys_exit();
    win_capture_rightclick(win);
    vp = (uint32_t*)sys_alloc(((uint64_t)VW * VH * 4 + 4095) / 4096);
    zb = (float*)sys_alloc(((uint64_t)VW * VH * 4 + 4095) / 4096);
    W = (a3_welt*)sys_alloc((sizeof(a3_welt) + 4095) / 4096);
    if (!vp || !zb || !W) { win_destroy(win); sys_exit(); }
    BILD.vp = vp; BILD.zb = zb; BILD.vw = VW; BILD.vh = VH;

    { static char arg[264]; if (start_arg(arg, sizeof arg) > 0 && stand_ext(arg)) stand_laden(arg); }
    struct event e;
    uint64_t alt = sys_get_ticks();           /* 100 Takte je Sekunde, 20 Spielschritte je Sekunde */
    int rest = 0, laeuft = 1, neu = 1;
    while (laeuft) {
        while (evt_poll(&e)) {
            neu = 1;
            if (e.type == EVT_CLOSE) { laeuft = 0; break; }
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_SCROLL && modus == M_SPIEL) { kam_weit += e.param1 > 0 ? 1.0f : -1.0f; kam_grenzen(); }
            else if (e.type == EVT_RKLICK && modus == M_SPIEL && !W->ende && !abbruch_frage && e.param2 >= LH && e.param2 < LH + VH) {
                int k = kachel_unter(e.param1, e.param2 - LH);
                if (k >= 0) {
                    if (werkzeug == W_GRABEN) a3_markieren(W, k, 0);
                    else if (werkzeug != W_WAHL) werkzeug = W_WAHL;
                    else if (!a3_frei(W, k)) a3_melden(W, "Dorthin fuehrt kein Gang. Erst graben (G).");
                    else if (!a3_schicken(W, k)) a3_melden(W, "Keine Ameise gewaehlt (A, dann anklicken oder Rahmen ziehen).");
                }
            } else if (e.type == EVT_MOVE) {
                maus_x = e.param1; maus_y = e.param2 >= LH && e.param2 < LH + VH ? e.param2 - LH : -1;
                if (ziehen && modus == M_SPIEL && mouse_left_held()) {
                    zx1 = e.param1; zy1 = e.param2 - LH;
                    if (werkzeug == W_GRABEN && maus_y >= 0) { int k = kachel_unter(maus_x, maus_y); if (k >= 0) a3_markieren(W, k, mal_an); }
                }
            }
        }
        if (!laeuft) break;
        if (ziehen && !mouse_left_held()) {
            ziehen = 0; neu = 1;
            if (modus == M_SPIEL && werkzeug == W_WAHL) waehlen();
        }
        uint64_t jetzt = sys_get_ticks();
        rest += (int)(jetzt - alt); alt = jetzt;
        if (rest > 40) rest = 40;
        while (rest >= 5) {
            rest -= 5;
            if (modus == M_SPIEL && !pause_an && !hilfe && !abbruch_frage && !W->ende) { a3_schritt(W); neu = 1; }
        }
        if (neu || neu_zeichnen) { zeichnen(); neu = 0; neu_zeichnen = 0; }
        sys_sleep(20);
    }
    win_destroy(win);
    sys_exit();
}
