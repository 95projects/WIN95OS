/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Test des Kerns der CAD Werkstatt (userlib/werkkern.h) auf dem PC:
 *   gcc -O2 -w -Iuserlib -Ikernel -o cad_test tools/cad_test.c -lm && ./cad_test
 * Prueft Volumen gegen die Formeln und ob der Koerper geschlossen ist. */
#include <stdint.h>
#include <stddef.h>
#include "werkimport.h"

int printf(const char*, ...);
void* malloc(size_t);
static int schlecht = 0;
static wk_teil_t T;

/* geschlossen = die Flaechenvektoren aller Dreiecke heben sich auf */
static double offen(void) {
    D3 s = d3(0, 0, 0);
    for (int i = 0; i < wk_nt; i++) {
        D3 c = d_cross(d_sub(wk_tri[i*3+1], wk_tri[i*3]), d_sub(wk_tri[i*3+2], wk_tri[i*3]));
        s.x += c.x; s.y += c.y; s.z += c.z;
    }
    return w_sqrt(d_dot(s, s)) / 2;
}
static void pruefe(const char* was, double soll, double tol) {
    int r = wk_berechne(&T);
    double v = wk_volumen(wk_tri, wk_nt);
    int ok = r == WK_OK && d_abs(v - soll) <= tol && offen() < 0.05;
    printf("%-44s r=%d  V=%10.1f (soll %10.1f)  offen=%.4f  %d Dreiecke  %s\n", was, r, v, soll, offen(), wk_nt, ok ? "ok" : "FEHLER");
    if (!ok) schlecht++;
}
static double wi_v; static int wi_n, wi_offen;
static int nimm(const char* name, const D3* t, int n) {
    double v = wk_volumen(t, n); wi_v += v; wi_n++; wi_offen += wk_offene_raender(t, n);
    printf("  Objekt %-10s %4d Dreiecke  V=%.1f\n", name, n, v); return 0;
}
static uint32_t schreib32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); return 4; }
static uint32_t schreibf(uint8_t* p, float f) { union { float f; uint32_t u; } c; c.f = f; return schreib32(p, c.u); }
static wk_merkmal_t* dazu(int art, int form) { wk_merkmal_t* m = &T.m[T.n++]; wk_neu(m, art, form); return m; }

int main(void) {
    wk_speicher(malloc(WK_SPEICHER)); csg_arena(malloc(48u << 20), 48u << 20);
    wk_merkmal_t* m;

    T.n = 0; m = dazu(WK_HOCH, WK_RECHTECK); pruefe("Platte 40x30x10", 12000, 1);
    m = dazu(WK_HOCH, WK_KREIS); m->op = WK_WEG; m->b = 10; m->durch = 1;
    double kreis = 0.5 * 40 * 25 * w_sin(2 * W_PI / 40);
    pruefe("Bohrung durch alles", 12000 - kreis * 10, 1);
    m->durch = 0; m->w = 10; m->tiefe = 4; pruefe("Sackloch 4 tief", 12000 - kreis * 4, 1);
    m->oben = 1; m->kante_fase = 1; pruefe("Sackloch mit Senkung", 12000 - kreis * 4 - 16.6, 3);

    T.n = 0; m = dazu(WK_HOCH, WK_RECHTECK); m->ecke = 5; pruefe("Ecken gerundet r5", 12000 - (4 - W_PI) * 25 * 10, 15);
    m->ecke_fase = 1; pruefe("Ecken gefast 5", 12000 - 2 * 25 * 10, 1);
    T.n = 0; m = dazu(WK_HOCH, WK_RECHTECK); m->oben = 2; m->kante_fase = 1; pruefe("obere Kante gefast 2", 12000 - 0.5 * 4 * 140 + 4.0 / 3 * 8, 6);
    m->kante_fase = 0; pruefe("obere Kante gerundet 2", 12000 - (4 - W_PI) * 140 + 8, 15);
    m->unten = 2; m->ecke = 3; pruefe("oben, unten und Ecken gerundet", 11610, 130);
    T.n = 0; m = dazu(WK_HOCH, WK_KREIS); m->oben = 3; pruefe("Zylinder mit runder Kante", 0.5*40*100*w_sin(2*W_PI/40)*10 - 115, 25);

    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); m = dazu(WK_HOCH, WK_KREIS); m->w = 10; m->tiefe = 8; m->b = 16;
    double k16 = 0.5 * 40 * 64 * w_sin(2 * W_PI / 40);
    pruefe("Zapfen auf der Platte", 12000 + k16 * 8, 1);
    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); m = dazu(WK_HOCH, WK_KREIS); m->op = WK_WEG; m->durch = 1; m->b = 4; m->u = -14; m->muster = 3; m->du = 14;
    double k4 = 0.5 * 40 * 4 * w_sin(2 * W_PI / 40);
    pruefe("gerades Muster 3 Bohrungen", 12000 - 3 * k4 * 10, 1);
    m->muster = 1; m->u = 12; m->kreis = 6; pruefe("Kreismuster 6 Bohrungen", 12000 - 6 * k4 * 10, 1);

    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); m = dazu(WK_HOCH, WK_KREIS); m->op = WK_GEMEINSAM; m->b = 20;
    pruefe("Schnittmenge Platte/Kreis", 0.5*40*100*w_sin(2*W_PI/40)*10, 1);

    T.n = 0; dazu(WK_HOCH, WK_FREI); pruefe("Freiform L", (40*15 + 20*15) * 10.0, 1);
    T.n = 0; m = dazu(WK_HOCH, WK_VIELECK); pruefe("Sechseck", 3 * w_sqrt(3) / 2 * 144 * 10, 1);
    T.n = 0; m = dazu(WK_HOCH, WK_RECHTECK); m->ebene = 1; pruefe("Ebene vorne", 12000, 1);
    m->ebene = 2; pruefe("Ebene Seite", 12000, 1);

    double fak = 48 / (2 * W_PI) * w_sin(2 * W_PI / 48);
    T.n = 0; m = dazu(WK_DREH, WK_FREI); pruefe("Drehteil Buchse", W_PI * ((400-25)*8 + (100-25)*22) * fak, 2);
    m->winkel = 180; pruefe("Drehteil halb", W_PI * ((400-25)*8 + (100-25)*22) * fak / 2, 2);

    T.n = 0; dazu(WK_HOCH, WK_KREIS)->b = 100; m = dazu(WK_HOCH, WK_KREIS); m->op = WK_WEG; m->durch = 1; m->b = 8; m->u = 35; m->kreis = 12;
    m = dazu(WK_HOCH, WK_KREIS); m->op = WK_WEG; m->durch = 1; m->b = 30;
    pruefe("Flansch: 12 Loecher und Mittelbohrung", 10 * 0.5 * 40 * w_sin(2*W_PI/40) * (2500 - 12 * 16 - 225), 2);

    /* Fehlerfaelle: sauber melden statt kaputt rechnen */
    T.n = 0; m = dazu(WK_HOCH, WK_RECHTECK); m->ecke = 30;
    int r1 = wk_berechne(&T); printf("Radius zu gross -> %d %s\n", r1, r1 == WK_E_GROSS ? "ok" : (schlecht++, "FEHLER"));
    m->ecke = 0; m->form = WK_FREI; m->np = 4; { double s[4][2] = {{0,0},{10,10},{10,0},{0,10}}; for (int i = 0; i < 4; i++) { m->p[i][0] = s[i][0]; m->p[i][1] = s[i][1]; } }
    int r2 = wk_berechne(&T); printf("Umriss kreuzt sich -> %d %s\n", r2, r2 == WK_E_PROFIL ? "ok" : (schlecht++, "FEHLER"));
    T.n = 0; m = dazu(WK_DREH, WK_FREI); m->u = -30;
    int r3 = wk_berechne(&T); printf("Umriss kreuzt die Achse -> %d %s\n", r3, r3 == WK_E_ACHSE ? "ok" : (schlecht++, "FEHLER"));

    /* Koerperkanten runden: Kante am Punkt p mit Richtung r waehlen */
    #define KANTE(px,py,pz, rx,ry,rz, mass, fase) do { wk_berechne(&T); wk_merkmal_t* k = dazu(WK_HOCH, WK_RECHTECK); k->art = WK_KANTE; k->ecke = mass; k->kante_fase = fase; \
        wk_kante_merken(k, d3(px,py,pz), d3(rx,ry,rz)); } while (0)
    double q4 = (1 - W_PI / 4);
    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); KANTE(20, 0, 10, 0, 1, 0, 3, 1); pruefe("Kante oben rechts gefast 3", 12000 - 4.5 * 30, 1);
    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); KANTE(20, 0, 10, 0, 1, 0, 3, 0); pruefe("Kante oben rechts gerundet 3", 12000 - q4 * 9 * 30, 2);
    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); KANTE(20, 15, 5, 0, 0, 1, 4, 0); pruefe("senkrechte Kante gerundet 4", 12000 - q4 * 16 * 10, 2);
    KANTE(20, -15, 5, 0, 0, 1, 4, 0); pruefe("zweite senkrechte Kante", 12000 - 2 * q4 * 16 * 10, 3);
    KANTE(0, -15, 10, 1, 0, 0, 2, 0); pruefe("vordere obere Kante: laeuft tangential um 3 Seiten", 11840, 10);
    T.n = 0; dazu(WK_HOCH, WK_KREIS); KANTE(10, 0, 10, 0, 1, 0, 2, 1); pruefe("Kreiskante oben gefast 2", 0.5*40*100*w_sin(2*W_PI/40)*10 - 2 * 2 * W_PI * (10 - 2.0/3), 4);
    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); m = dazu(WK_HOCH, WK_KREIS); m->op = WK_WEG; m->durch = 1; m->b = 10; KANTE(5, 0, 10, 0, 1, 0, 1, 1);
    pruefe("Lochrand gefast 1 (Senkung)", 12000 - kreis * 10 - 0.5 * 2 * W_PI * (5 + 1.0/3), 2);
    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); m = dazu(WK_HOCH, WK_KREIS); m->w = 10; m->tiefe = 8; m->b = 16; KANTE(8, 0, 10, 0, 1, 0, 2, 1);
    pruefe("Kehle am Zapfen (innen, Fase 2)", 12000 + k16 * 8 + 2 * 2 * W_PI * (8 + 2.0/3), 4);
    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); m = dazu(WK_HOCH, WK_KREIS); m->w = 10; m->tiefe = 8; m->b = 16; KANTE(8, 0, 10, 0, 1, 0, 2, 0);
    pruefe("Kehle am Zapfen (innen, gerundet 2)", 12000 + k16 * 8 + q4 * 4 * 2 * W_PI * (8 + 0.45), 3);
    T.n = 0; dazu(WK_HOCH, WK_FREI); KANTE(0, 0, 5, 0, 0, 1, 3, 0); pruefe("einspringende Kante der L-Form", (40*15 + 20*15) * 10.0 + q4 * 9 * 10, 2);
    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); KANTE(20, 0, 10, 0, 1, 0, 3, 0); T.m[0].b = 60;
    pruefe("Breite geaendert: Kante wiedergefunden", 18000 - q4 * 9 * 30, 2);
    T.n = 0; dazu(WK_HOCH, WK_KREIS)->b = 6; KANTE(3, 0, 10, 0, 1, 0, 5, 0); { int r = wk_berechne(&T); printf("Rundung groesser als der Kreis -> %d %s\n", r, r != WK_OK ? "ok" : (schlecht++, "FEHLER")); }

    /* Netze: eingefuegte Teile, Drehung, Massstab, Datei */
    {
        static D3 kopie[3000]; static uint8_t puf2[1u << 20]; static wk_teil_t z2;
        T.n = 0; dazu(WK_HOCH, WK_RECHTECK); wk_berechne(&T);
        int n = wk_nt; for (int i = 0; i < n * 3; i++) kopie[i] = wk_tri[i];
        printf("geschlossen: offene Raender %d %s\n", wk_offene_raender(kopie, n), wk_offene_raender(kopie, n) == 0 ? "ok" : (schlecht++, "FEHLER"));
        printf("Loch erkannt: %d %s\n", wk_offene_raender(kopie, n - 1), wk_offene_raender(kopie, n - 1) == 3 ? "ok" : (schlecht++, "FEHLER"));
        int ab = wk_pool_dazu(kopie, n);
        T.n = 0; wk_netz_neu(&T.m[T.n++], ab, n, "Platte"); pruefe("Netz als Merkmal", 12000, 1);
        T.m[0].b = 50; pruefe("Massstab 50 %", 1500, 1);
        T.m[0].b = 100; T.m[0].p[1][0] = 90; T.m[0].p[2][0] = 30; pruefe("Netz gedreht", 12000, 1);
        wk_netz_neu(&T.m[T.n], ab, n, "zweite"); T.m[T.n].op = WK_EIGEN; T.m[T.n].u = 100; T.n++; pruefe("Baugruppe aus zwei Teilen", 24000, 2);
        m = dazu(WK_HOCH, WK_KREIS); m->op = WK_WEG; m->durch = 1; m->b = 10; m->u = 100;
        pruefe("Bohrung laesst eigenstaendiges Teil in Ruhe", 24000, 2);
        uint32_t len = wk_speichern(&T, puf2, sizeof puf2); int l = wk_laden(&z2, puf2, len);
        printf("Netz speichern/laden (%u Byte) %s\n", len, len && l == 0 && z2.n == 3 ? "ok" : (schlecht++, "FEHLER"));
        T = z2; pruefe("nach dem Laden", 24000, 2);
        printf("abgeschnittenes Netz %s\n", wk_laden(&z2, puf2, len - 8) != 0 ? "ok" : (schlecht++, "FEHLER"));
    }

    /* Import: CAD.ELF-Szene mit allen vier Grundkoerpern, und STL binaer/Text */
    {
        static uint8_t f[1u << 16]; static D3 t[3000];
        uint32_t p = 0; const char* mg = "W95CAD1"; for (int i = 0; i < 8; i++) f[p++] = (uint8_t)mg[i];
        p += schreib32(f + p, 1); p += schreib32(f + p, 4); p += schreib32(f + p, 0);
        for (int i = 0; i < 7; i++) p += schreib32(f + p, 0);
        static const char* nam[4] = { "Quader", "Zylinder", "Kugel", "Kegel" };
        for (int o = 0; o < 4; o++) {
            p += schreib32(f + p, o); p += schreib32(f + p, 1); p += schreib32(f + p, 0); p += schreib32(f + p, 0xFFFFFFFF);
            for (int k = 0, z0 = 0; k < 20; k++) { if (!z0 && !nam[o][k]) z0 = 1; f[p++] = (uint8_t)(z0 ? 0 : nam[o][k]); }
            float w[9] = { 10.0f * o, 0, 0, 30, 20, 10, 2, 3, 4 };
            for (int k = 0; k < 9; k++) p += schreibf(f + p, w[k]);
        }
        int r = wk_cadelf_lesen(f, p, t, 1000, nimm);
        double soll = 24 + 24 * (0.5 * 24 * 0.25 * w_sin(2 * W_PI / 24)) * (1 + 1.0 / 3);
        printf("CAD.ELF-Import r=%d offen=%d V=%.1f %s\n", r, wi_offen, wi_v, r == 4 && wi_offen == 0 && wi_v > soll + 11 && wi_v < soll + 12.6 ? "ok" : (schlecht++, "FEHLER"));
        printf("abgeschnittene CAD-Datei %s\n", wk_cadelf_lesen(f, p - 9, t, 1000, nimm) < 0 ? "ok" : (schlecht++, "FEHLER"));

        T.n = 0; dazu(WK_HOCH, WK_RECHTECK); wk_berechne(&T);
        static uint8_t stl[4096]; int nt = wk_nt;
        for (int i = 0; i < 4096; i++) stl[i] = 0;
        schreib32(stl + 80, nt);
        for (int i = 0; i < nt; i++) for (int k = 0; k < 3; k++) { uint8_t* q = stl + 84 + 50 * i + 12 + 12 * k;
            schreibf(q, (float)wk_tri[i*3+k].x); schreibf(q + 4, (float)wk_tri[i*3+k].y); schreibf(q + 8, (float)wk_tri[i*3+k].z); }
        int n = wk_stl_lesen(stl, 84 + 50 * nt, t, 1000);
        printf("STL binaer: %d Dreiecke V=%.1f %s\n", n, wk_volumen(t, n), n == 12 && d_abs(wk_volumen(t, n) - 12000) < 1 ? "ok" : (schlecht++, "FEHLER"));
        const char* text = "solid a\n facet normal 0 0 0\n outer loop\n vertex 0 0 0\n vertex 0 10 0\n vertex 10 0 0\n endloop\n endfacet\n"
          "facet normal 0 0 0\nouter loop\nvertex 0 0 0\nvertex 10 0 0\nvertex 0 0 1e1\nendloop\nendfacet\n"
          "facet normal 0 0 0\nouter loop\nvertex 0 0 0\nvertex 0 0 10\nvertex 0 10 0\nendloop\nendfacet\n"
          "facet normal 0 0 0\nouter loop\nvertex 10 0 0\nvertex 0 10 0\nvertex 0 0 10\nendloop\nendfacet\nendsolid a\n";
        int l = 0; while (text[l]) l++;
        n = wk_stl_lesen((const uint8_t*)text, l, t, 1000);
        printf("STL Text: %d Dreiecke V=%.1f %s\n", n, wk_volumen(t, n), n == 4 && d_abs(wk_volumen(t, n) - 1000.0 / 6) < 0.1 ? "ok" : (schlecht++, "FEHLER"));
        printf("keine STL %s\n", wk_stl_lesen((const uint8_t*)"hallo welt, keine datei", 23, t, 1000) == -1 ? "ok" : (schlecht++, "FEHLER"));
    }

    /* Datei hin und zurueck */
    static uint8_t puf[1u << 16]; static wk_teil_t z;
    T.n = 0; dazu(WK_HOCH, WK_RECHTECK); dazu(WK_HOCH, WK_KREIS)->op = WK_WEG;
    uint32_t len = wk_speichern(&T, puf, sizeof puf);
    int l = wk_laden(&z, puf, len);
    printf("Speichern/Laden (%u Byte) %s\n", len, l == 0 && z.n == 2 && z.m[1].op == WK_WEG ? "ok" : (schlecht++, "FEHLER"));
    printf("abgeschnittene Datei %s\n", wk_laden(&z, puf, len - 5) != 0 ? "ok" : (schlecht++, "FEHLER"));

    printf("%s (%d)\n", schlecht ? "FEHLER" : "Alles in Ordnung", schlecht);
    return schlecht != 0;
}
