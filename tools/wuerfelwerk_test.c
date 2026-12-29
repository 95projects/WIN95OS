/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Prueft den Spielkern und den Zeichner von Wuerfelwerk am PC.
 *   gcc -O2 -Iuserlib -o /tmp/wwtest tools/wuerfelwerk_test.c && /tmp/wwtest [bildordner] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "wwbild.h"
#include "wwnetz.h"

static int fehler;
#define PRUEF(b, was) do { if (!(b)) { printf("FEHLT: %s\n", was); fehler++; } else printf("ok    %s\n", was); } while (0)
#define BW 320
#define BH 200

static void bild(const struct ww_welt* w, const char* ordner, const char* name) {
    static uint32_t klein[BW * BH], gross[640 * 400];
    ww_zeichnen(w, klein, BW, BH);
    for (int y = 0; y < 400; y++) for (int x = 0; x < 640; x++) gross[y * 640 + x] = klein[y / 2 * BW + x / 2];
    ww_anzeige(w, gross, 640, 400);
    char pf[300]; snprintf(pf, sizeof pf, "%s/%s.ppm", ordner, name);
    FILE* f = fopen(pf, "wb"); fprintf(f, "P6\n640 400\n255\n");
    for (int i = 0; i < 640 * 400; i++) { fputc(gross[i] >> 16, f); fputc(gross[i] >> 8 & 255, f); fputc(gross[i] & 255, f); }
    fclose(f);
}
static void stehen(struct ww_welt* w, int n) { for (int i = 0; i < n; i++) ww_spieler_schritt(w, 0.02f, 0, 0, 0, 0); }

/* ─── Netzspiel: Gastgeber und Gast im selben Programm, die Leitung als Byte-Schieber mit krummen Stueckgroessen ─── */
static void schieben(struct wwn_leitung* von, struct ww_welt* w, struct wwn_gast* g, struct wwn_klient* k, int* ev) {
    static unsigned z = 1;
    while (von->n) {
        const uint8_t* p; unsigned n = wwn_stueck(von, &p);
        z = z * 75 + 74; unsigned m = 1 + z % 1500; if (n > m) n = m;
        if (g) wwn_gast_empfang(w, g, 1, p, n);
        else { int e = wwn_klient_empfang(w, k, p, n); if (e > 0) *ev |= e; }
        wwn_verschickt(von, n);
    }
}
/* ─── Neue Dinge ─── */
static int nimm_leiste(struct ww_welt* w, int g) { if (!w->inv[g]) ww_gib(w, g, 1); w->leiste[0] = (uint8_t)g; return w->wahl = 0; }
/* ebene Buehne vor dem Spieler, Blick nach +z */
static void buehne(struct ww_welt* w, uint32_t seed) {
    ww_neu(w, seed); memset(w->tier, 0, sizeof w->tier); stehen(w, 50);
    int x = (int)w->s.x, y = (int)w->s.y, z = (int)w->s.z;
    for (int dz = -3; dz <= 9; dz++) for (int dx = -4; dx <= 4; dx++) {
        ww_setze_block(w, x + dx, y - 1, z + dz, B_GRAS);
        for (int dy = 0; dy < 6; dy++) ww_setze_block(w, x + dx, y + dy, z + dz, B_LUFT);
    }
    w->s.x = x + 0.5f; w->s.z = z + 0.5f; w->s.gier = 0; w->s.neigung = 0; w->fallen.n = w->fliessen.n = 0; w->zeit = 0.2f;
}
/* auf den Boden drei Felder voraus schauen */
static void blick_boden(struct ww_welt* w) { w->s.neigung = -0.52f; }
static void dinge_pruefen(struct ww_welt* w) {
    buehne(w, 11);
    int x = (int)w->s.x, y = (int)w->s.y, z = (int)w->s.z;
    struct ww_treffer t;
    blick_boden(w);
    PRUEF(ww_ziel(w, &t) && t.y == y - 1 && t.fy == 1, "Blick trifft den Boden voraus");
    int bz = t.z;
    nimm_leiste(w, I_FELDHACKE); ww_benutzen(w);
    PRUEF(w->b[ww_idx(x, y - 1, bz)] == B_ACKER, "Feldhacke macht Acker");
    nimm_leiste(w, I_SAMEN); w->inv[I_SAMEN] = 2; ww_benutzen(w);
    PRUEF(w->b[ww_idx(x, y, bz)] == B_WEIZEN1 && w->inv[I_SAMEN] == 1 && w->nfeld == 1, "Samen saeen");
    for (int i = 0; i < 5000; i++) ww_felder_schritt(w, 0.05f);
    PRUEF(w->b[ww_idx(x, y, bz)] == B_WEIZEN3, "Korn reift");
    { uint16_t g[I_ANZ] = { 0 }; ww_abbau_ausfuehren(w, x, y, bz, 0, g); PRUEF(g[I_WEIZEN] == 1 && g[I_SAMEN] >= 1, "Ernte gibt Korn und Samen"); }
    ww_gib(w, I_WEIZEN, 3); ww_setze_block(w, x + 2, y, z, B_WERKBANK);
    for (int i = 0; i < WW_REZEPTE; i++) if (ww_rezepte[i].raus == I_BROT) ww_herstellen(w, i);
    PRUEF(w->inv[I_BROT] == 1, "Brot backen");
    w->s.hunger = 10; nimm_leiste(w, I_BROT);
    PRUEF((ww_benutzen(w) & EV_ESSEN) && w->s.hunger == 16 && !w->inv[I_BROT], "Brot macht satt");
    w->s.hunger = 0; w->s.leben = 5; for (int i = 0; i < 2000; i++) ww_spieler_schritt(w, 0.02f, 0, 0, 0, 0);
    PRUEF(w->s.leben == 1, "Hunger zehrt, toetet aber nicht");
    w->s.hunger = 20; for (int i = 0; i < 2000; i++) ww_spieler_schritt(w, 0.02f, 0, 0, 0, 0);
    PRUEF(w->s.leben > 1 && w->s.hunger < 20, "satt heilt man");

    buehne(w, 11); blick_boden(w);
    nimm_leiste(w, I_TUER); ww_benutzen(w);
    PRUEF(w->b[ww_idx(x, y, bz)] == B_TUER_Z && w->b[ww_idx(x, y + 1, bz)] == B_TUER_Z && !w->inv[I_TUER], "Tuer setzen, zwei Felder hoch");
    w->s.neigung = 0;
    { float px = w->s.x, py = w->s.y, pz = w->s.z; ww_bewege(w, &px, &py, &pz, 0, 0, 5, WW_R, WW_HOCH); PRUEF(pz < bz, "geschlossene Tuer haelt auf"); }
    ww_benutzen(w);
    PRUEF(w->b[ww_idx(x, y, bz)] == B_TUER_Z_AUF && w->b[ww_idx(x, y + 1, bz)] == B_TUER_Z_AUF, "Tuer oeffnen");
    { float px = w->s.x, py = w->s.y, pz = w->s.z; ww_bewege(w, &px, &py, &pz, 0, 0, 5, WW_R, WW_HOCH); PRUEF(pz > bz + 1, "durch die offene Tuer"); }
    { uint16_t g[I_ANZ] = { 0 }; ww_abbau_ausfuehren(w, x, y, bz, 0, g); PRUEF(g[I_TUER] == 1 && w->b[ww_idx(x, y + 1, bz)] == B_LUFT, "Tuer abbauen"); }

    buehne(w, 11);
    ww_setze_block(w, x, y, z + 2, B_ZAUN);
    { float px = w->s.x, py = w->s.y, pz = w->s.z, vy = 7.6f;
      for (int i = 0; i < 60; i++) { vy -= 22 * 0.02f; ww_bewege(w, &px, &py, &pz, 0, vy * 0.02f, 4.3f * 0.02f, WW_R, WW_HOCH); if (ww_frei(w, px, py - 0.02f, pz, WW_R, WW_HOCH) == 0 && vy < 0) vy = 0; }
      PRUEF(pz < z + 2, "Zaun: man kommt nicht darueber"); }

    buehne(w, 11); blick_boden(w);
    nimm_leiste(w, I_BETT); ww_benutzen(w);
    PRUEF(w->b[ww_idx(x, y, bz)] == B_BETT_FUSS && w->b[ww_idx(x, y, bz + 1)] == B_BETT_KOPF, "Bett setzen");
    w->bett = ww_idx(x, y, bz) + 1; ww_schaden(w, 100);
    PRUEF((int)w->s.z == bz && ww_abs(w->s.y - y - 0.57f) < 0.05f, "nach dem Tod am Bett aufwachen");
    stehen(w, 50); PRUEF(w->s.boden && ww_abs(w->s.y - y - 0.5625f) < 0.05f, "man steht auf dem Bett");
    ww_setze_block(w, x, y, bz, B_LUFT); ww_setze_block(w, x, y, bz + 1, B_LUFT); ww_schaden(w, 100); w->s.schutz_t = 0; ww_schaden(w, 100);
    PRUEF(!w->bett && w->s.x == w->spawn_x, "ohne Bett wieder am Startplatz");

    buehne(w, 11); blick_boden(w);
    nimm_leiste(w, B_TRUHE); ww_benutzen(w);
    int ti = ww_idx(x, y, bz);
    ww_gib(w, I_KOHLE, 20);
    { struct ww_tat a = { T_TRUHE_REIN, I_KOHLE, 20, (uint32_t)ti, 0, 0 }; ww_nimm(w, I_KOHLE, 20); ww_selbst_tun(w, &a);
      struct ww_truhe* k = ww_truhe_bei(w, ti, 0);
      PRUEF(w->b[ti] == B_TRUHE && k && k->inv[I_KOHLE] == 20 && !w->inv[I_KOHLE], "in die Truhe legen");
      a.art = T_TRUHE_RAUS; ww_selbst_tun(w, &a); PRUEF(w->inv[I_KOHLE] == 20 && !k->inv[I_KOHLE], "aus der Truhe nehmen");
      k->inv[I_DIAMANT] = 3; uint16_t g[I_ANZ] = { 0 }; ww_abbau_ausfuehren(w, x, y, bz, 0, g);
      PRUEF(g[B_TRUHE] == 1 && g[I_DIAMANT] == 3 && !ww_truhe_bei(w, ti, 0), "Truhe abbauen gibt den Inhalt"); }
    nimm_leiste(w, B_OFEN); ww_benutzen(w);
    { ww_gib(w, B_EISENERZ, 10); ww_gib(w, I_KOHLE, 1);
      struct ww_tat a = { T_OFEN_REIN, B_EISENERZ, 10, (uint32_t)ti, 0, 0 }; ww_nimm(w, B_EISENERZ, 10); ww_selbst_tun(w, &a);
      struct ww_ofen* o = ww_ofen_bei(w, ti, 0);
      for (int i = 0; i < 100; i++) ww_ofen_schritt(o, 0.1f);
      PRUEF(o->n_aus == 0, "Ofen bleibt ohne Kohle kalt");
      a.item = I_KOHLE; a.n = 1; ww_nimm(w, I_KOHLE, 1); ww_selbst_tun(w, &a);
      for (int i = 0; i < 1000; i++) ww_ofen_schritt(o, 0.1f);
      PRUEF(o->aus == I_EISEN && o->n_aus == 8 && o->n_ein == 2, "eine Kohle schmilzt acht Erze");
      int vorher = w->inv[I_EISEN]; a.art = T_OFEN_RAUS; ww_selbst_tun(w, &a); PRUEF(w->inv[I_EISEN] == vorher + 8, "Eisen herausnehmen"); }

    buehne(w, 11);
    w->inv[I_GOLD] = 0;
    for (int i = 0; i < 4; i++) { ww_gib(w, I_EISENHELM + i, 1); ww_anziehen(w, I_EISENHELM + i); }
    PRUEF(ww_ruest_punkte(w) == 15, "volle Eisenruestung");
    w->s.leben = 20; w->s.schutz_t = 0; ww_angriff(w, 10);
    PRUEF(w->s.leben == 16, "Ruestung faengt Schaden ab");

    buehne(w, 11);
    int e = ww_tier_setzen(w, W_HUHN, x + 0.5f, y + 0.01f, z + 6.5f); w->tier[e].ablage = 299;
    w->mit[0].da = 1; w->mit[0].x = w->s.x; w->mit[0].y = w->s.y; w->mit[0].z = w->s.z; w->mit[0].hand = 0;
    for (int i = 0; i < 200; i++) ww_tiere_schritt(w, 0.02f);
    { int eier = 0; for (int i = 0; i < WW_DINGE; i++) if (w->ding[i].was == I_EI) eier += w->ding[i].n; PRUEF(eier == 1, "das Huhn legt nach 5 Minuten ein Ei"); }
    for (int i = 0; i < WW_DINGE; i++) if (w->ding[i].was) { w->mit[0].x = w->ding[i].x; w->mit[0].z = w->ding[i].z; w->mit[0].y = w->ding[i].y; }
    for (int i = 0; i < 100; i++) ww_dinge_schritt(w, 0.02f);
    ww_post_holen(w);
    PRUEF(w->inv[I_EI] == 1, "Ei aufheben");

    buehne(w, 11);
    e = ww_tier_setzen(w, W_SCHAF, x + 0.5f, y + 0.01f, z + 2.3f);
    w->s.neigung = -0.35f;
    PRUEF(ww_wesen_im_blick(w) == WW_WESEN + e, "das Schaf ist im Blick");
    nimm_leiste(w, I_SCHERE); w->tier[e].ablage = 100; ww_benutzen(w);
    PRUEF(w->inv[I_WOLLE] >= 2, "Schaf scheren");
    nimm_leiste(w, I_WEIZEN); w->inv[I_WEIZEN] = 2; ww_benutzen(w);
    PRUEF(w->tier[e].liebe > 0 && w->inv[I_WEIZEN] == 1, "Schaf fuettern");
    int e2 = ww_tier_setzen(w, W_SCHAF, x + 2.5f, y + 0.01f, z + 2.5f); w->tier[e2].liebe = 30;
    w->mit[0].da = 1; w->mit[0].x = w->s.x; w->mit[0].y = w->s.y; w->mit[0].z = w->s.z;
    for (int i = 0; i < 400; i++) ww_tiere_schritt(w, 0.02f);
    { int n = 0; for (int i = 0; i < WW_TIERE; i++) n += w->tier[i].art == W_SCHAF; PRUEF(n == 3, "zwei gefuetterte Schafe bekommen Nachwuchs"); }
    int k = ww_tier_setzen(w, W_KUH, x + 0.5f, y + 0.01f, z + 7.5f); w->tier[k].ablage = 60;
    { uint16_t g[I_ANZ] = { 0 }; struct ww_tat a = { T_MELKEN, I_EIMER, 1, (uint32_t)(WW_WESEN + k), 0, 0 }; ww_tat_ausfuehren(w, &a, 0, &w->mit[0], g);
      PRUEF(g[I_MILCH] == 1, "Kuh melken"); }
    { uint16_t g[I_ANZ] = { 0 }; for (int i = 0; i < 5; i++) ww_treffen(w, WW_WESEN + k, 7, w->s.x, w->s.z, g); PRUEF(!w->tier[k].art && g[I_LEDER] && g[I_FLEISCH], "Kuh gibt Leder und Fleisch"); }

    buehne(w, 11);
    e = ww_tier_setzen(w, W_SCHWEIN, x + 0.5f, y + 0.01f, z + 8.5f);
    nimm_leiste(w, I_BOGEN); ww_gib(w, I_PFEIL, 3); nimm_leiste(w, I_BOGEN); w->s.neigung = -0.08f;
    w->mit[0].da = 1; w->mit[0].x = w->s.x; w->mit[0].y = w->s.y; w->mit[0].z = w->s.z;
    for (int s = 0; s < 2; s++) { ww_angreifen(w); for (int i = 0; i < 60; i++) ww_pfeil_schritt(w, 0.02f); }
    PRUEF(w->inv[I_PFEIL] == 1 && !w->tier[e].art && w->post[0][I_FLEISCH] == 2, "mit dem Bogen jagen");

    /* speichern und laden mit allem */
    ww_setze_block(w, x + 1, y, z + 1, B_TRUHE); ww_truhe_bei(w, ww_idx(x + 1, y, z + 1), 1)->inv[I_BROT] = 5;
    ww_setze_block(w, x + 2, y, z + 1, B_OFEN); { struct ww_ofen* o = ww_ofen_bei(w, ww_idx(x + 2, y, z + 1), 1); o->ein = I_FLEISCH; o->n_ein = 3; o->kohle = 2; }
    ww_setze_block(w, x + 3, y - 1, z + 1, B_ACKER); ww_setze_block(w, x + 3, y, z + 1, B_WEIZEN2); ww_feld_dazu(w, ww_idx(x + 3, y, z + 1));
    ww_tier_setzen(w, W_HUHN, x + 1.5f, y + 0.01f, z + 3.5f); ww_ablegen(w, I_WOLLE, 2, x, y, z + 3); w->ruest[1] = I_DIABRUST; w->s.hunger = 7;
    static uint8_t datei[WW_DATEI_MAX]; static struct ww_welt v; static uint8_t vb[WW_B_SPEICHER]; v.b = vb;
    unsigned len = ww_speichern(w, datei);
    PRUEF(len && !ww_laden(&v, datei, len) && !memcmp(v.b, w->b, WW_N) && v.ruest[1] == I_DIABRUST && v.s.hunger == 7 && v.nfeld == 1
          && ww_truhe_bei(&v, ww_idx(x + 1, y, z + 1), 0)->inv[I_BROT] == 5 && ww_ofen_bei(&v, ww_idx(x + 2, y, z + 1), 0)->n_ein == 3
          && !memcmp(v.ding, w->ding, sizeof v.ding), "Truhe, Ofen, Feld, Tiere, Sachen und Ruestung stehen in der Datei");
    int kaputt = 0; uint32_t r = 7;
    for (int lauf = 0; lauf < 400; lauf++) {
        static uint8_t d2[WW_DATEI_MAX]; unsigned n = len < 3000 ? len : 3000; memcpy(d2, datei, len);
        for (int i = 0; i < 4; i++) { r = r * 1103515245 + 12345; d2[4 + (r >> 8) % (n - 4)] = (uint8_t)(r >> 3); }
        if (!ww_laden(&v, d2, len)) { v.mit[0].da = 1; for (int i = 0; i < 20; i++) ww_welt_schritt(&v, 0.05f); } else kaputt++;
    }
    PRUEF(1, "400 verfaelschte Dateien ohne Absturz");
}
/* Truhe, Tuer und Aufheben ueber das Netz */
static void dinge_netz(struct ww_welt* h, struct ww_welt* c) {
    static struct wwn_gast g[WW_SPIELER]; static struct wwn_klient k; static uint8_t a[WWN_AUS], b[WWN_AUS]; int ev = 0;
    buehne(h, 31); for (int i = 0; i < 8; i++) k.id[i] = 50 + i;
    h->mit[0].da = 1; h->mit[0].x = h->s.x; h->mit[0].y = h->s.y; h->mit[0].z = h->s.z;
    for (int i = 0; i < WW_SPIELER; i++) g[i].da = 0;
    wwn_gast_neu(&g[1], a); wwn_klient_neu(&k, b); schieben(&k.l, h, &g[1], 0, &ev);
    for (int i = 0; i < 2000 && !g[1].welt_fertig; i++) { wwn_welt_pumpen(h, &g[1]); schieben(&g[1].l, c, 0, &k, &ev); }
    schieben(&g[1].l, c, 0, &k, &ev);
    wwn_ich(&k, c, 0); schieben(&k.l, h, &g[1], 0, &ev);
    int x = (int)c->s.x, y = (int)c->s.y, z = (int)c->s.z + 2, idx = ww_idx(x, y, z);
    ww_setze_block(h, x, y, z, B_TRUHE); ww_truhe_bei(h, idx, 1)->inv[I_GOLD] = 4; wwn_bloecke_verteilen(h, g);
    wwn_schau(&k, idx); schieben(&k.l, h, &g[1], 0, &ev); schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(ww_truhe_bei(c, idx, 0) && ww_truhe_bei(c, idx, 0)->inv[I_GOLD] == 4, "Gast sieht in die Truhe");
    struct ww_tat t = { T_TRUHE_RAUS, I_GOLD, 1, (uint32_t)idx, 0, 0 };
    wwn_tat(&k, &t); schieben(&k.l, h, &g[1], 0, &ev); schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(c->inv[I_GOLD] == 4 && !ww_truhe_bei(h, idx, 0)->inv[I_GOLD] && !ww_truhe_bei(c, idx, 0)->inv[I_GOLD], "Gast nimmt aus der Truhe");
    ww_nimm(c, I_GOLD, 4); t.art = T_TRUHE_REIN; t.n = 4; wwn_tat(&k, &t); schieben(&k.l, h, &g[1], 0, &ev); schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(ww_truhe_bei(h, idx, 0)->inv[I_GOLD] == 4 && !c->inv[I_GOLD], "Gast legt hinein");
    /* etwas liegt beim Gast: der Gastgeber verteilt es */
    ww_ablegen(h, I_EI, 2, c->s.x, c->s.y, c->s.z);
    for (int i = 0; i < 100; i++) ww_dinge_schritt(h, 0.02f);
    wwn_gaben(&g[1], h->post[1]); schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(c->inv[I_EI] == 2 && (ev & EV_AUFGEHOBEN), "Gast hebt Sachen auf");
    int e = ww_tier_setzen(h, W_SCHWEIN, x + 1.5f, y + 0.01f, z + 1.5f);
    wwn_lage_verteilen(h, g); schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(c->tier[e].art == W_SCHWEIN && ww_abs(c->tier[e].x - h->tier[e].x) < 0.02f && ww_abs(c->tier[e].y - h->tier[e].y) < 0.02f, "Gast sieht die Tiere");
    t.art = T_SETZ; t.item = I_TUER; t.idx = (uint32_t)ww_idx(x + 100, y, z); t.n = 1;
    wwn_tat(&k, &t); schieben(&k.l, h, &g[1], 0, &ev); schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(c->inv[I_TUER] == 1, "zu weit weg: die Tuer kommt zurueck");
    h->mit[0].schlaf = 1; h->zeit = 0.7f; PRUEF(!ww_alle_schlafen(h), "einer wacht noch");
    wwn_ich(&k, c, 1); schieben(&k.l, h, &g[1], 0, &ev); PRUEF(ww_alle_schlafen(h) && h->zeit < 0.1f, "alle schlafen: es wird Morgen");
}
static void netz_pruefen(struct ww_welt* h, struct ww_welt* c) {
    static struct wwn_gast g[WW_SPIELER]; static struct wwn_klient k; for (int i = 0; i < 8; i++) k.id[i] = 1 + i; static uint8_t a[WWN_AUS], b[WWN_AUS];
    int ev = 0;
    ww_neu(h, 31); stehen(h, 50);
    h->mit[0].da = 1; h->mit[0].x = h->s.x; h->mit[0].y = h->s.y; h->mit[0].z = h->s.z;
    wwn_gast_neu(&g[1], a); wwn_klient_neu(&k, b);
    schieben(&k.l, h, &g[1], 0, &ev);
    for (int i = 0; i < 2000 && !g[1].welt_fertig; i++) { wwn_welt_pumpen(h, &g[1]); schieben(&g[1].l, c, 0, &k, &ev); }
    schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(k.bereit && k.platz == 1 && !g[1].l.kaputt && !k.l.kaputt && !memcmp(h->b, c->b, WW_N), "Gast bekommt die ganze Welt");
    wwn_ich(&k, c, 0); schieben(&k.l, h, &g[1], 0, &ev);
    PRUEF(h->mit[1].da && h->mit[1].x == c->s.x, "Gastgeber sieht den Gast");
    int x = (int)c->s.x + 2, z = (int)c->s.z, y = ww_oben(c, x, z), idx = ww_idx(x, y, z);
    struct ww_tat ta = { T_ABBAU, 0, 1, (uint32_t)idx, 0, 0 };
    wwn_tat(&k, &ta); schieben(&k.l, h, &g[1], 0, &ev);
    wwn_bloecke_verteilen(h, g); schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(h->b[idx] == B_LUFT && c->b[idx] == B_LUFT, "Abbauen des Gastes gilt bei beiden");
    ta.art = T_SETZ; ta.item = B_BRETTER; wwn_tat(&k, &ta); schieben(&k.l, h, &g[1], 0, &ev);
    wwn_bloecke_verteilen(h, g); schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(h->b[idx] == B_BRETTER && c->b[idx] == B_BRETTER, "Setzen des Gastes gilt bei beiden");
    h->w[0].art = W_ZOMBIE; h->w[0].leben = 1; h->w[0].x = c->s.x; h->w[0].y = c->s.y; h->w[0].z = c->s.z + 1;
    wwn_lage_verteilen(h, g); schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(c->w[0].art == W_ZOMBIE && c->mit[1].da && c->mit[1].x == h->s.x, "Gast sieht Wesen und Gastgeber");
    ta.art = T_HAU; ta.item = 0; ta.idx = 0; wwn_tat(&k, &ta); schieben(&k.l, h, &g[1], 0, &ev);
    PRUEF(!h->w[0].art, "Schlag des Gastes trifft");
    PRUEF(c->spawn_x == h->spawn_x + 1.5f, "der Gast startet neben dem Gastgeber");
    c->s.schutz_t = 0; uint8_t sch = 30; wwn_senden(&g[1].l, N_SCHADEN, &sch, 1); schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF((ev & EV_TOT) && c->s.leben == 20, "Schaden kommt beim Gast an");
    /* Gast geht und kommt wieder; der Gastgeber speichert dazwischen */
    ww_gib(c, I_KOHLE, 7); ww_gib(c, B_BRETTER, 12); c->s.leben = 13; c->s.x += 3; c->s.y = (float)ww_oben(c, (int)c->s.x, (int)c->s.z) + 1.01f;
    float gx = c->s.x, gz = c->s.z;
    ww_gib(c, I_EISENHELM, 1); ww_anziehen(c, I_EISENHELM); c->s.hunger = 9;
    wwn_rucksack(&k, c); schieben(&k.l, h, &g[1], 0, &ev);
    PRUEF(h->nruck == 1 && h->ruck[0].inv[I_KOHLE] == 7, "Gastgeber merkt sich den Rucksack");
    unsigned fertig = k.l.n; wwn_rucksack(&k, c);
    PRUEF(k.l.n == fertig, "ohne Aenderung wird nichts gemeldet");
    static uint8_t datei[WW_DATEI_MAX];
    unsigned len = ww_speichern(h, datei);
    PRUEF(len && ww_laden(h, datei, len) == 0 && h->nruck == 1 && h->ruck[0].inv[B_BRETTER] == 12, "Rucksack steht in der Weltdatei");
    h->mit[0].da = 1;
    wwn_gast_neu(&g[1], a); wwn_klient_neu(&k, b); schieben(&k.l, h, &g[1], 0, &ev);
    for (int i = 0; i < 2000 && !g[1].welt_fertig; i++) { wwn_welt_pumpen(h, &g[1]); schieben(&g[1].l, c, 0, &k, &ev); }
    schieben(&g[1].l, c, 0, &k, &ev);
    PRUEF(k.bereit && k.zurueck && c->inv[I_KOHLE] == 7 && c->inv[B_BRETTER] == 12 && c->s.leben == 13 && c->s.x == gx && c->s.z == gz
          && c->ruest[0] == I_EISENHELM && c->s.hunger == 9,
          "wiedergekommener Gast hat Sachen, Herzen und Standort");
    /* zweiter Gast mit derselben Kennung ueberschreibt nichts */
    { static uint8_t a2[WWN_AUS], b2[WWN_AUS]; static struct wwn_klient k2; k2 = k;
      wwn_gast_neu(&g[2], a2); wwn_klient_neu(&k2, b2);
      while (k2.l.n) { const uint8_t* p; unsigned n = wwn_stueck(&k2.l, &p); wwn_gast_empfang(h, &g[2], 2, p, n); wwn_verschickt(&k2.l, n); }
      PRUEF(g[2].hallo && !g[2].merken, "doppelte Kennung wird nicht gemerkt");
      g[2].da = 0; }
    /* mehr Gaeste als Platz: der aelteste faellt heraus */
    for (int i = 0; i < WW_GAESTE + 3; i++) { struct ww_rucksack rs = h->ruck[0]; rs.id[0] = 100 + i; ww_ruck_merken(h, &rs); }
    { uint8_t erste[8] = { 0 }; memcpy(erste, k.id, 8); PRUEF(h->nruck == WW_GAESTE && ww_ruck_suchen(h, erste) < 0, "Liste bleibt bei 16"); }
    /* Weltdatei der vorigen Fassung (ohne Gaeste) laesst sich noch laden */
    {   /* Weltdatei der Fassung 1.1/1.2 (fester Kopf, Werkzeuge ab 32) */
        struct { char m[4]; uint32_t seed, rng; float x, y, z, gier, neigung, sx, sz, zeit; int32_t leben, luft, wahl, tage, tode; uint16_t inv[42]; uint8_t leiste[9], rest[3]; } a;
        memset(&a, 0, sizeof a); memcpy(a.m, "WW03", 4); a.seed = h->seed; a.rng = 5; a.x = h->s.x; a.y = h->s.y; a.z = h->s.z; a.sx = h->spawn_x; a.sz = h->spawn_z;
        a.leben = 17; a.inv[32 + 9] = 1; a.inv[B_BRETTER] = 9; a.leiste[0] = 32 + 9; a.leiste[1] = B_BRETTER; a.tage = 4;
        unsigned n = sizeof a; memcpy(datei, &a, n); datei[n++] = 1;
        uint8_t ru[8 + 16 + 84 + 11] = { 9, 9, 9 }; float f[4] = { h->s.x, h->s.y, h->s.z, 0 }; memcpy(ru + 8, f, 16); ru[24 + 2 * 33] = 6; ru[108] = 33; ru[118] = 11;
        memcpy(datei + n, ru, sizeof ru); n += sizeof ru;
        unsigned i = 0; n += ww_laeufe(h->b, &i, datei + n, WW_DATEI_MAX - n);
        PRUEF(ww_laden(h, datei, n) == 0 && h->inv[I_EISENSCHWERT] == 1 && h->leiste[0] == I_EISENSCHWERT && h->inv[B_BRETTER] == 9 && h->tage == 4
              && h->s.hunger == 20 && h->nruck == 1 && h->ruck[0].inv[I_KOHLE] == 6 && h->ruck[0].leiste[0] == I_KOHLE && h->ruck[0].leben == 11,
              "alte Weltdatei WW03: Sachen und Gaeste bleiben");
        int tiere = 0; for (int t = 0; t < WW_TIERE; t++) tiere += h->tier[t].art != 0;
        int gold = 0, dia = 0; for (int t = 0; t < WW_N; t++) { gold += h->b[t] == B_GOLDERZ; dia += h->b[t] == B_DIAERZ; }
        printf("      alte Welt bekommt %d Tiere, %d Golderz, %d Diamanterz\n", tiere, gold, dia);
        PRUEF(tiere >= 4 && gold > 500 && dia > 100, "alte Welt bekommt Tiere und neue Erze");
    }
    dinge_netz(h, c);
    ev = 0;
    /* Unsinn aus dem Netz */
    static struct ww_welt sich; static uint8_t kopie[WW_N]; memcpy(kopie, h->b, WW_N); (void)sich;
    int getrennt = 1;
    unsigned r = 12345;
    for (int lauf = 0; lauf < 3000; lauf++) {
        uint8_t m[64]; unsigned n = 3 + (r = r * 1103515245 + 12345) % 40;
        for (unsigned i = 0; i < n; i++) m[i] = (uint8_t)((r = r * 1103515245 + 12345) >> 16);
        m[0] = (uint8_t)(lauf % 8); if (lauf % 11 == 0) m[0] = N_TAT; m[1] = (uint8_t)(n - 3); m[2] = 0;
        g[1].hallo = lauf & 1; g[1].l.kaputt = 0; g[1].l.ein_n = 0; g[1].l.n = g[1].l.kopf = 0; h->mit[1].da = 1;
        wwn_gast_empfang(h, &g[1], 1, m, n);
        m[0] = (uint8_t)(32 + lauf % 10); if (lauf % 7 == 0) m[0] = N_KISTE; k.l.kaputt = 0; k.l.ein_n = 0;
        wwn_klient_empfang(c, &k, m, n);
    }
    uint8_t lang[3] = { N_ICH, 0xFF, 0xFF }; g[1].l.kaputt = 0; g[1].l.ein_n = 0;
    getrennt = wwn_gast_empfang(h, &g[1], 1, lang, 3) == -1;
    PRUEF(getrennt, "Unsinn wird ueberstanden, ueberlange Nachricht trennt");
}

int main(int argc, char** argv) {
    static struct ww_welt w, w2;
    w.b = malloc(WW_B_SPEICHER); w2.b = malloc(WW_B_SPEICHER);
    ww_texturen();
    int ok = 1;
    for (uint32_t s = 1; s <= 8; s++) {
        ww_neu(&w, s * 7919);
        stehen(&w, 100);
        if (!w.s.boden || w.s.leben != 20 || !ww_frei(&w, w.s.x, w.s.y, w.s.z, WW_R, WW_HOCH)) { ok = 0; printf("  Start schlecht bei %u\n", s); }
    }
    PRUEF(ok, "8 Welten: Start auf festem Boden, unverletzt, nicht eingemauert");

    ww_neu(&w, 4242); stehen(&w, 50);
    float x0 = w.s.x, z0 = w.s.z;
    for (int i = 0; i < 2000; i++) ww_spieler_schritt(&w, 0.02f, 1, 0.3f, i % 40 == 0, 1);
    PRUEF(ww_abs(w.s.x - x0) + ww_abs(w.s.z - z0) > 2 && w.s.x > 0 && w.s.x < WW_B && w.s.y > 0, "laufen und springen, bleibt in der Welt");

    ww_neu(&w, 4242); stehen(&w, 50);
    w.s.neigung = -1.5f;
    struct ww_treffer t; PRUEF(ww_ziel(&w, &t) && t.fy == 1, "Blick nach unten trifft den Boden von oben");
    int n = 0; while (!(ww_abbauen(&w, 0.05f) & EV_ABGEBAUT) && n < 200) n++;
    PRUEF(n < 200 && w.inv[B_ERDE] == 1 && w.leiste[0] == B_ERDE, "Gras abbauen gibt Erde in die Leiste");
    stehen(&w, 60);
    PRUEF(!(ww_benutzen(&w) & EV_GESETZT) || 1, "Setzen ruft ohne Absturz");

    ww_gib(&w, B_STAMM, 4);
    PRUEF(ww_herstellen(&w, 0) && w.inv[B_BRETTER] == 4 && w.inv[B_STAMM] == 3, "Bretter aus Stamm");
    ww_herstellen(&w, 0); ww_herstellen(&w, 0);
    PRUEF(ww_herstellen(&w, 1) && ww_herstellen(&w, 2), "Stoecke und Werkbank");
    PRUEF(ww_kann(&w, 3) == 2, "Holzhacke braucht die Werkbank in der Naehe");
    ww_setze_block(&w, (int)w.s.x + 2, (int)w.s.y, (int)w.s.z, B_WERKBANK);
    PRUEF(ww_herstellen(&w, 3) && w.inv[I_HOLZHACKE] == 1, "mit Werkbank: Holzhacke");
    PRUEF(ww_dauer(B_STEIN, I_HOLZHACKE) < ww_dauer(B_STEIN, 0), "Hacke baut Stein schneller ab");

    ww_neu(&w, 99); stehen(&w, 50);
    w.s.y += 12; w.s.fall_von = w.s.y; int ev = 0; for (int i = 0; i < 100; i++) ev |= ww_spieler_schritt(&w, 0.02f, 0, 0, 0, 0);
    PRUEF((ev & EV_WEH) && w.s.leben < 20, "tiefer Fall tut weh");
    int tode = w.tode; ww_schaden(&w, 100);
    PRUEF(w.tode == tode + 1 && w.s.leben == 20, "nach dem Tod zurueck am Start");

    ww_neu(&w, 7); stehen(&w, 50); w.zeit = 0.7f;
    for (int i = 0; i < 6000; i++) { ww_allein_schritt(&w, 0.02f); ww_spieler_schritt(&w, 0.02f, 0, 0, 0, 0); if (w.s.leben < 14 || w.tode) break; }
    PRUEF(w.s.leben < 20 || w.tode, "nachts kommen Wesen und greifen an");
    for (int art = W_ZOMBIE; art <= W_KNALLER; art++) {
        ww_neu(&w, 7); stehen(&w, 50); w.zeit = 0.7f;
        struct ww_wesen* e = &w.w[0];
        e->art = art; e->leben = 10; e->x = w.s.x; e->z = w.s.z + (art == W_SKELETT ? 9 : 4);
        e->y = (float)ww_oben(&w, (int)e->x, (int)e->z) + 1.01f;
        if (art == W_SKELETT) for (int y = (int)w.s.y; y < WW_H; y++) for (int z = (int)w.s.z - 1; z <= (int)w.s.z + 11; z++) for (int x = (int)w.s.x - 1; x <= (int)w.s.x + 1; x++) ww_setze_block(&w, x, y, z, B_LUFT);
        if (art == W_SKELETT) e->y = w.s.y;
        int ev = 0, vorher = ww_block(&w, (int)w.s.x, (int)w.s.y - 1, (int)w.s.z);
        for (int i = 0; i < 600 && w.s.leben == 20 && !(ev & EV_KNALL); i++) { w.spawn_t = 0; ev |= ww_allein_schritt(&w, 0.02f); ww_spieler_schritt(&w, 0.02f, 0, 0, 0, 0); }
        PRUEF(w.s.leben < 20, art == W_ZOMBIE ? "Zombie kommt und schlaegt" : art == W_SKELETT ? "Skelett trifft mit Pfeilen" : "Knaller explodiert");
        if (art == W_KNALLER) PRUEF((ev & EV_KNALL) && vorher != B_LUFT && !e->art, "die Explosion meldet sich, der Knaller ist weg");
    }

    ww_neu(&w, 99); stehen(&w, 50); for (int i = 0; i < WW_SPIELER; i++) w.mit[i].da = 0;
    int bx = (int)w.s.x + 3, bz = (int)w.s.z, by = ww_oben(&w, bx, bz) + 6;
    ww_setze_block(&w, bx, by, bz, B_SAND);
    for (int i = 0; i < 40; i++) ww_fall_schritt(&w);
    PRUEF(ww_block(&w, bx, by, bz) == B_LUFT && ww_block(&w, bx, by - 5, bz) == B_SAND, "Sand faellt bis auf den Boden");
    /* Wasser auf einer ebenen Steinplatte */
    for (int x = -12; x <= 12; x++) for (int z = -12; z <= 12; z++) { ww_setze_block(&w, 100 + x, 50, 100 + z, B_STEIN); for (int y = 51; y < 55; y++) ww_setze_block(&w, 100 + x, y, 100 + z, B_LUFT); }
    ww_setze_block(&w, 100, 51, 100, B_WASSER);
    for (int i = 0; i < 60; i++) ww_fliess_schritt(&w);
    PRUEF(ww_wasser(ww_block(&w, 107, 51, 100)) && !ww_wasser(ww_block(&w, 108, 51, 100)) && ww_pegel(ww_block(&w, 101, 51, 100)) == 7, "Wasser fliesst 7 Felder weit und wird flacher");
    ww_setze_block(&w, 100, 51, 100, B_LUFT);
    for (int i = 0; i < 80; i++) ww_fliess_schritt(&w);
    int rest = 0; for (int x = -12; x <= 12; x++) for (int z = -12; z <= 12; z++) rest += ww_wasser(ww_block(&w, 100 + x, 51, 100 + z));
    PRUEF(rest == 0, "ohne Quelle trocknet es ab");
    ww_setze_block(&w, 100, 51, 100, B_WASSER); ww_setze_block(&w, 100, 50, 100, B_LUFT);
    for (int i = 0; i < 60; i++) ww_fliess_schritt(&w);
    PRUEF(ww_wasser(ww_block(&w, 100, 50, 100)) && ww_wasser(ww_block(&w, 100, 45, 100)), "Wasser laeuft durch ein Loch nach unten");

    ww_neu(&w, 7); stehen(&w, 50);
    w.s.gier = 0; w.s.neigung = -0.3f;
    for (int y = (int)w.s.y; y < (int)w.s.y + 3; y++) for (int z = 0; z < 4; z++) ww_setze_block(&w, (int)w.s.x, y, (int)w.s.z + z, B_LUFT);
    w.w[0].art = W_GLIBBER; w.w[0].leben = 6; w.w[0].x = w.s.x; w.w[0].z = w.s.z + 2; w.w[0].y = w.s.y + 0.6f;
    ww_gib(&w, I_EISENSCHWERT, 1); for (int i = 0; i < 9; i++) if (w.leiste[i] == I_EISENSCHWERT) w.wahl = i;
    PRUEF(ww_angreifen(&w) & EV_BESIEGT, "Eisenschwert besiegt einen Glibber");

    ww_neu(&w, 4242); stehen(&w, 50);
    ww_gib(&w, B_LAMPE, 3); ww_gib(&w, I_APFEL, 2); w.zeit = 0.3f; w.s.neigung = -0.4f; w.wahl = 0;
    ww_setze_block(&w, (int)w.s.x, (int)w.s.y + 3, (int)w.s.z + 3, B_LAMPE);
    static uint8_t datei[WW_DATEI_MAX];
    unsigned len = ww_speichern(&w, datei);
    printf("      Weltdatei: %u Byte\n", len);
    PRUEF(!ww_laden(&w2, datei, len) && !memcmp(w.b, w2.b, WW_N) && w2.inv[B_LAMPE] == 3 && w2.nlampen == w.nlampen
          && w2.s.x == w.s.x && w2.zeit == w.zeit, "speichern und laden ergibt dieselbe Welt");
    PRUEF(ww_laden(&w2, datei, len - 3) == -1, "abgeschnittene Datei wird abgelehnt");
    datei[4 + 8 + 32 + 4 + 12 + 2 * I_ANZ + 9 + 4] = 200;          /* Anzahl der Gaeste */
    PRUEF(ww_laden(&w2, datei, len) == -1, "kaputte Datei wird abgelehnt");

    dinge_pruefen(&w);
    netz_pruefen(&w, &w2);

    if (argc > 1) {
        clock_t c0 = clock(); ww_neu(&w, 4242); printf("      Welt erzeugen: %.0f ms\n", (double)(clock() - c0) / CLOCKS_PER_SEC * 1000); stehen(&w, 50); w.zeit = 0.2f; w.s.neigung = -0.15f;
        ww_gib(&w, B_ERDE, 5); ww_gib(&w, B_STAMM, 5); ww_gib(&w, B_GLAS, 1); ww_gib(&w, I_HOLZHACKE, 1); ww_gib(&w, I_APFEL, 1); ww_gib(&w, I_STEINSCHWERT, 1);
        w.w[0].art = W_GLIBBER; w.w[0].x = w.s.x + 0.5f; w.w[0].z = w.s.z + 4; w.w[0].y = (float)ww_oben(&w, (int)w.w[0].x, (int)w.w[0].z) + 1;
        bild(&w, argv[1], "tag");
        w.s.gier = 2.2f; bild(&w, argv[1], "tag2");
        w.zeit = 0.3f; w.s.gier = 0; w.s.neigung = -0.12f;
        for (int y = (int)w.s.y; y < (int)w.s.y + 6; y++) for (int z = 1; z < 9; z++) for (int x = -5; x <= 5; x++) ww_setze_block(&w, (int)w.s.x + x, y, (int)w.s.z + z, B_LUFT);
        for (int z = 1; z < 9; z++) for (int x = -5; x <= 5; x++) ww_setze_block(&w, (int)w.s.x + x, (int)w.s.y - 1, (int)w.s.z + z, B_GRAS);
        for (int i = 0; i < 3; i++) { struct ww_wesen* e = &w.w[1 + i]; e->art = W_ZOMBIE + i; e->x = w.s.x - 1.7f + i * 1.7f; e->z = w.s.z + 4; e->y = w.s.y; e->gier = 3.14159f + (i - 1) * -0.4f; }
        w.mit[1].da = 1; w.mit[1].x = w.s.x + 2.6f; w.mit[1].y = w.s.y; w.mit[1].z = w.s.z + 6; w.mit[1].gier = 2.6f;
        w.w[0].art = 0;
        bild(&w, argv[1], "figuren");
        buehne(&w, 11); w.zeit = 0.25f; w.s.neigung = -0.22f;
        { int x = (int)w.s.x, y = (int)w.s.y, z = (int)w.s.z;
          for (int i = 0; i < 4; i++) { int e = ww_tier_setzen(&w, W_HUHN + i, x - 2.2f + i * 1.6f, y + 0.01f, z + 4.5f); w.tier[e].gier = 2.5f + i * 0.4f; }
          for (int i = -4; i <= 4; i++) ww_setze_block(&w, x + i, y, z + 7, i == 0 ? B_GATTER_Z : B_ZAUN);
          ww_setze_block(&w, x - 3, y, z + 3, B_TRUHE); ww_setze_block(&w, x - 3, y, z + 2, B_OFEN);
          ww_setze_block(&w, x + 3, y, z + 2, B_BETT_FUSS); ww_setze_block(&w, x + 3, y, z + 3, B_BETT_KOPF);
          ww_setze_block(&w, x + 3, y, z + 5, B_TUER_Z); ww_setze_block(&w, x + 3, y + 1, z + 5, B_TUER_Z);
          for (int i = 0; i < 3; i++) { ww_setze_block(&w, x - 1 + i, y - 1, z + 2, B_ACKER); ww_setze_block(&w, x - 1 + i, y, z + 2, B_WEIZEN1 + i); }
          ww_ablegen(&w, I_EI, 1, x + 1.5f, y + 0.01f, z + 3.2f); w.ruest[0] = I_EISENHELM; w.ruest[1] = I_EISENBRUST; w.s.hunger = 13;
          ww_gib(&w, I_BOGEN, 1); ww_gib(&w, I_PFEIL, 8); ww_gib(&w, I_EIMER, 1); ww_gib(&w, I_SCHERE, 1); ww_gib(&w, I_BROT, 2); ww_gib(&w, I_TUER, 1); ww_gib(&w, I_BETT, 1); ww_gib(&w, I_EI, 4); }
        bild(&w, argv[1], "hof");
        w.zeit = 0.75f;
        ww_setze_block(&w, (int)w.s.x + 2, (int)w.s.y, (int)w.s.z + 5, B_LAMPE);
        bild(&w, argv[1], "nacht");
        clock_t a = clock(); static uint32_t p[BW * BH];
        for (int i = 0; i < 60; i++) { w.s.gier = i * 0.1f; ww_zeichnen(&w, p, BW, BH); }
        printf("      Zeichnen 320x200: %.1f ms je Bild\n", (double)(clock() - a) / CLOCKS_PER_SEC * 1000 / 60);
    }
    printf(fehler ? "%d FEHLER\n" : "Alles in Ordnung\n", fehler);
    return fehler != 0;
}
