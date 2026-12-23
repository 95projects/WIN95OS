/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* kmd_uitest.c — prueft die Bedienlogik von Kommandant (Maus: Klick, Rahmen, Rechtsklick, Bauplatz, Panel) am PC.
 *   gcc -O2 -Wall -o kmd_uitest tools/kmd_uitest.c -Itools/kmd_stub -Iuserlib && ./kmd_uitest [bilder]
 * Die Oberflaeche wird mit Attrappen der System-Funktionen uebersetzt (tools/kmd_stub). Exit 0 = alles ok. */
#include <stdio.h>
#include "w95lib.h"
uint32_t FB[1024 * 768]; uint64_t g_ticks; int g_held;
void gfx_draw_text(int win, int x, int y, const char* t, uint32_t c) { (void)win; (void)x; (void)y; (void)t; (void)c; }
#define _start kmd_start_unused
#include "../userprog/kommandant.c"

static int fehler = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FEHLER: " __VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); fehler++; } } while (0)

static void bild(const char* name) {
    FILE* f = fopen(name, "wb"); if (!f) return;
    fprintf(f, "P6\n1024 768\n255\n");
    for (int i = 0; i < 1024 * 768; i++) { fputc((FB[i] >> 16) & 255, f); fputc((FB[i] >> 8) & 255, f); fputc(FB[i] & 255, f); }
    fclose(f);
}
static void schritte(int n) { for (int i = 0; i < n; i++) rk_schritt(W); }
static int sel_n(void) { return sel_anzahl(); }
/* Bildschirm (Klientkoordinaten, y inkl. Leiste) einer Welt-Position */
static int bx(const rk_ent_t* e) { return sxw(e->x); }
static int by(const rk_ent_t* e) { return syw(e->y) + LH; }

int main(int argc, char** argv) {
    int bilder = argc > 1;
    LH = 54; win = 1;
    vp = (uint32_t*)calloc(VW * VH, 4);
    W = (rk_welt_t*)calloc(1, sizeof(rk_welt_t));
    spiel_starten(1);
    CHECK(modus == M_PLAY, "Spiel startet nicht");
    CHECK(sel_n() == 1, "Start: ACU soll ausgewaehlt sein");
    zeichnen(); if (bilder) bild("/tmp/kmd_0.ppm");

    int a = rk_acu(W, 0);
    int ing[2], ni = 0;
    for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used && W->e[i].team == 0 && W->e[i].kind == K_ING) ing[ni++] = i;
    CHECK(ni == 2, "zwei Ingenieure erwartet");

    /* 1. Klick auf leere Karte = abwaehlen; Klick auf Ingenieur = waehlen */
    klick(10, LH + 60); g_held = 0; drag_ende();
    CHECK(sel_n() == 0, "Klick ins Leere soll abwaehlen (%d)", sel_n());
    klick(bx(&W->e[ing[0]]), by(&W->e[ing[0]])); g_held = 0; drag_ende();
    CHECK(sel_n() == 1 && sel[ing[0]], "Klick auf Ingenieur waehlt ihn nicht");

    /* 2. Rahmen ziehen um beide Ingenieure + ACU */
    int x0 = bx(&W->e[a]) - 60, y0 = by(&W->e[a]) - 60, x1 = bx(&W->e[a]) + 80, y1 = by(&W->e[a]) + 80;
    klick(x0, y0); g_held = 1; bewegt(x1, y1); g_held = 0; drag_ende();
    CHECK(sel_n() == 3, "Rahmenauswahl: %d statt 3", sel_n());

    /* 3. Rechtsklick: Bewegen -- alle drei */
    rk_ent_t* e0 = &W->e[ing[0]];
    int32_t zielx = e0->x + 6 * 256, ziely = e0->y - 2 * 256;
    rklick(sxw(zielx), syw(ziely) + LH);
    CHECK(e0->cmd == C_MOVE, "Rechtsklick gibt keinen Bewegungsbefehl");
    schritte(300);
    CHECK(rk_abs(e0->x - zielx) < 4 * 256 && rk_abs(e0->y - ziely) < 4 * 256, "Ingenieur kommt nicht am Ziel an (%d,%d) -> (%d,%d)", e0->x >> 8, e0->y >> 8, zielx >> 8, ziely >> 8);

    /* 4. Bauen: nur ACU waehlen, Panel-Knopf 3 (Landfabrik), auf Karte klicken */
    sel_leeren(); sel[a] = 1;
    klick(BTN_X0 + 20 + 2 * (BTN_W + 2), LH + VH + 4 + 10);
    CHECK(plac == K_LANDF, "Panel-Knopf 3 soll Landfabrik-Bauplatz setzen (plac=%d)", plac);
    int px = sxw(W->e[a].x) + 50, py = syw(W->e[a].y) + LH - 20;
    bewegt(px, py); zeichnen(); if (bilder) bild("/tmp/kmd_1.ppm");
    klick(px, py);
    CHECK(plac < 0, "Bauplatz bleibt nach dem Klick aktiv");
    CHECK(rk_zaehle(W, 0, K_LANDF, 1) == 1, "Landfabrik-Baustelle fehlt");
    CHECK(W->e[a].cmd == C_BAU, "ACU soll bauen");
    /* beide Ingenieure helfen per Rechtsklick auf die Baustelle */
    int site = -1; for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used && W->e[i].kind == K_LANDF) site = i;
    sel_leeren(); sel[ing[0]] = 1; sel[ing[1]] = 1;
    rklick(sxw(W->e[site].x), syw(W->e[site].y) + LH);
    CHECK(W->e[ing[0]].cmd == C_BAU && W->e[ing[0]].tgt == site, "Rechtsklick auf Baustelle soll assistieren");
    schritte(20 * 40);
    CHECK(rk_fertig(&W->e[site]), "Landfabrik wird nicht fertig");
    CHECK(W->e[site].hp == RK_ST[K_LANDF].hp, "Fertige Fabrik hat %d/%d Leben", W->e[site].hp, RK_ST[K_LANDF].hp);

    /* 5. Fabrik auswaehlen, Panzer bestellen, Sammelpunkt setzen */
    zentrieren(W->e[site].x, W->e[site].y); zeichnen();
    sel_leeren();
    klick(sxw(W->e[site].x), syw(W->e[site].y) + LH); g_held = 0; drag_ende();
    CHECK(sel_n() == 1 && sel[site], "Klick auf Fabrik waehlt sie nicht");
    CHECK(panel_art() == 2 && sel_menue_kind() == K_LANDF, "Panel soll das Fabrikmenue zeigen");
    klick(BTN_X0 + 20 + 2 * (BTN_W + 2), LH + VH + 4 + 10);          /* Panzer */
    klick(BTN_X0 + 20 + 2 * (BTN_W + 2), LH + VH + 4 + 10);
    CHECK(W->e[site].qn == 2 && W->e[site].q[0] == K_PANZER, "Warteschlange: %d", W->e[site].qn);
    rklick(BTN_X0 + 20 + 2 * (BTN_W + 2), LH + VH + 4 + 10);        /* Rechtsklick entfernt einen Auftrag */
    CHECK(W->e[site].qn == 1, "Rechtsklick auf Knopf soll Auftrag entfernen");
    int32_t rx = W->e[site].x + 8 * 256, ry = W->e[site].y;
    rklick(sxw(rx), syw(ry) + LH);
    CHECK(W->e[site].rx == rx, "Sammelpunkt nicht gesetzt");
    schritte(20 * 25);
    int tank = -1; for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used && W->e[i].team == 0 && W->e[i].kind == K_PANZER) tank = i;
    CHECK(tank >= 0, "Kein Panzer produziert");
    if (tank >= 0) CHECK(rk_abs(W->e[tank].x - rx) < 3 * 256, "Panzer geht nicht zum Sammelpunkt");

    /* 6. Extraktor per Tastatur (Bildmitte) und per Maus-Snap */
    sel_leeren(); sel[ing[0]] = 1;
    taste('1', 0);
    CHECK(plac == K_MEX, "Taste 1 soll Extraktor-Bauplatz setzen");
    int s = rk_spot_nah(W, W->e[ing[0]].x >> 8, W->e[ing[0]].y >> 8, 30, 1);
    zentrieren(W->sx[s] * 256 + 128 + 3 * 256, W->sy[s] * 256 + 128); zeichnen();
    zeiger = 1; bewegt(sxw(W->sx[s] * 256 + 128) + 3, syw(W->sy[s] * 256 + 128) + LH + 2);
    klick(mx, my);
    CHECK(W->sent[s] >= 0, "Extraktor wurde nicht auf den Massepunkt gesetzt");
    schritte(20 * 30);
    CHECK(W->sent[s] >= 0 && rk_fertig(&W->e[W->sent[s]]), "Extraktor wird nicht fertig");

    /* 7. Zoom, Minikarte */
    zoomen(1); zoomen(1); CHECK(zi == 2, "Zoom");
    klick(2 + 48, VH + LH + 2 + 48);                                  /* Minikarte: Bildmitte der Karte */
    CHECK(rk_abs((camx + VW * 128 / ppt()) - 48 * 256) < 6 * 256, "Minikartenklick zentriert nicht (%d)", camx >> 8);
    g_held = 0; mm_drag = 0;
    zeichnen(); if (bilder) bild("/tmp/kmd_2.ppm");

    /* 8. Angriffsbefehl auf Feind: Einheit nahe Feind-ACU */
    int ea = rk_acu(W, 1);
    sel_leeren(); if (tank >= 0) sel[tank] = 1;
    zoomen(-2); zentrieren(W->e[ea].x, W->e[ea].y);
    W->e[tank].x = W->e[ea].x - 3 * 256; W->e[tank].y = W->e[ea].y;
    rklick(sxw(W->e[ea].x), syw(W->e[ea].y) + LH);
    CHECK(W->e[tank].cmd == C_ATTACK && W->e[tank].tgt == ea, "Rechtsklick auf Feind soll Angriff befehlen");

    /* 9. Spielende erkannt */
    W->e[ea].hp = 1; rk_schaden(W, ea, 5); ende_pruefen();
    CHECK(modus == M_ENDE && W->ende == 1, "Sieg wird nicht erkannt");
    zeichnen(); if (bilder) bild("/tmp/kmd_3.ppm");
    taste(' ', 0); CHECK(modus == M_MENU, "Leertaste im Endbild soll ins Menue");

    printf(fehler ? "UI-TEST FEHLGESCHLAGEN (%d)\n" : "UI-TEST OK\n", fehler);
    return fehler ? 1 : 0;
}
