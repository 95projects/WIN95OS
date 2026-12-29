/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* kommandant3d.c — "Kommandant 3D": Echtzeitstrategie in 3D (Software, userlib/dreid.h).
 * Regeln, Karten und Figuren sind eigene. Spielregeln und KI:
 * userlib/rtskern.h (derselbe Kern wie beim Programm Kommandant, hier mit Forschung).
 * Stufenlose Ansicht von nah bis zur ganzen Karte; weit weg werden Einheiten als Zeichen gezeigt.
 * Jede Taste gibt es auch als Knopf. */
#include "spiel.h"
#include "widgets.h"
#include "framebuffer_user.h"
#include "leiste.h"
#include "rtskern.h"
#include "spielton.h"
#include "dreid.h"
#include "spielstand.h"

#define VW 640                       /* Kartenansicht (Pixel) */
#define VH 340
#define PHH 100                      /* Bedienfeld unten */
#define HUD 18
#define BRENN 520.0f
#define SYMBOL_AB 30.0f              /* ab dieser Hoehe: Zeichen statt Modelle */

enum { M_MENU, M_PLAY, M_ENDE };

static int win, LH;
static uint32_t* vp;
static float* zb;
static d3_bild BILD;
static d3_kam KAM;
static uint32_t mm[RK_N];
static uint32_t mm_ter[RK_N];
static rk_welt_t* W;
static uint8_t sel[RK_MAXE];
static int modus = M_MENU, szen = 0, msel = 0, pause_an = 0, tempo = 1, rand_an = 1, dirty = 1, hilfe = 0, forsch_an = 0;
static float kx = 48, kz = 48, kweit = 12;
static int mx = -1, my = -1, zeiger = 0;          /* letzte Mausposition (Fenster), zeiger = Maus in der Karte aktiv */
static int plac = -1, amode = 0;
static int verbraucht = 0;                  /* dieser Tastendruck hat schon gewirkt (Bauplatz, Angriffsziel): kein Ziehen daraus machen */
static int drag = 0, drag_x0, drag_y0, drag_bewegt = 0, mm_drag = 0;
static uint64_t letzter_klick = 0; static int letzter_ent = -1;
static int best[3];
static int cyc_ing = 0, cyc_fab = 0, cyc_all = 0;
static int marke_x, marke_y, marke_t = 0;
static int meldung_t = 0; static const char* meldung = "";
static char tempo_txt[] = "Tempo 1x";
static uint32_t rahmen_nr = 0;
static int ende_neu_rekord = 0;
static uint64_t sim_letzte = 0; static int sim_acc = 0;

static const char* HI_NAME[3] = { "KMD3D1", "KMD3D2", "KMD3D3" };

#define TEAM_FARBE(t) ((t) == 0 ? 0x3E86FF : 0xFF4545)
#define TEAM_DUNKEL(t) ((t) == 0 ? 0x16337A : 0x7A1A1A)

/* ───────── 2D-Hilfen (Zwischenpuffer) ───────── */
static inline void pxl(int x, int y, uint32_t c) { if ((unsigned)x < VW && (unsigned)y < VH) vp[y * VW + x] = c; }
static void rect(int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > VW) w = VW - x;
    if (y + h > VH) h = VH - y;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) vp[(y + j) * VW + x + i] = c;
}
static void rahmen(int x, int y, int w, int h, uint32_t c) {
    rect(x, y, w, 1, c); rect(x, y + h - 1, w, 1, c); rect(x, y, 1, h, c); rect(x + w - 1, y, 1, h, c);
}
static uint32_t hash2(int x, int y) { uint32_t h = (uint32_t)(x * 73856093) ^ (uint32_t)(y * 19349663); h ^= h >> 13; h *= 0x5bd1e995u; return h ^ (h >> 15); }

/* ───────── Kamera ───────── */
static void kamera(void) {
    d3_nebel_ab = 4000; d3_nebel_bis = 5000;
    d3_kam_setzen(&KAM, kx, kweit, kz + kweit * 0.62f, kx, 0, kz, BRENN);
}
static void kamera_klemmen(void) {
    kweit = d3_klemm(kweit, 7.0f, 105.0f);
    kx = d3_klemm(kx, 4.0f, RK_W - 4.0f);
    kz = d3_klemm(kz, 3.0f, RK_H + 10.0f);
    kamera();
}
/* Bildpunkt (Ansicht) -> Weltkoordinaten des Spielkerns */
static int welt_bei(int sx, int sy, int32_t* wx, int32_t* wy) {
    float x, z;
    if (!d3_boden(&BILD, &KAM, (float)sx, (float)sy, 0, &x, &z)) return 0;
    x = d3_klemm(x, 0, RK_W - 0.01f); z = d3_klemm(z, 0, RK_H - 0.01f);
    *wx = (int32_t)(x * 256); *wy = (int32_t)(z * 256);
    return 1;
}
static int schirm(int32_t wx, int32_t wy, float h, int* sx, int* sy) {
    float a, b;
    if (!d3_punkt(&BILD, &KAM, (float)wx / 256, h, (float)wy / 256, &a, &b)) return 0;
    if (a < -200 || a > VW + 200 || b < -200 || b > VH + 200) return 0;
    *sx = (int)a; *sy = (int)b;
    return 1;
}
static void zentrieren(int32_t x, int32_t y) { kx = (float)x / 256; kz = (float)y / 256; kamera_klemmen(); dirty = 1; }
/* ganze Karte auf einen Blick und wieder zurueck an die alte Stelle */
static float vor_x = 48, vor_z = 48, vor_weit = 10;
static void ganze_karte(void) {
    if (kweit < 80) { vor_x = kx; vor_z = kz; vor_weit = kweit; kx = RK_W * 0.5f; kz = RK_H * 0.5f + 10.0f; kweit = 103.0f; }
    else { kx = vor_x; kz = vor_z; kweit = vor_weit; }
    kamera_klemmen(); dirty = 1;
}
static void zoomen(int d) { kweit = d > 0 ? kweit * 1.25f : kweit / 1.25f; kamera_klemmen(); dirty = 1; }

/* ───────── Auswahl ───────── */
static int nsel_ids(int* ids, int nur_eigene_bewegliche) {
    int n = 0;
    for (int i = 0; i < RK_MAXE; i++) {
        if (!sel[i]) continue;
        if (!W->e[i].used) { sel[i] = 0; continue; }
        if (W->e[i].team != 0) continue;
        if (nur_eigene_bewegliche && !rk_beweglich(W->e[i].kind)) continue;
        ids[n++] = i;
    }
    return n;
}
static void sel_leeren(void) { for (int i = 0; i < RK_MAXE; i++) sel[i] = 0; }
static int sel_anzahl(void) { int n = 0; for (int i = 0; i < RK_MAXE; i++) if (sel[i] && W->e[i].used) n++; return n; }
static void meld(const char* t) { meldung = t; meldung_t = 70; dirty = 1; }

static int ent_bei(int32_t x, int32_t y, int nur_beweglich) {
    int best_i = -1; int32_t bd = 0x7FFFFFFF;
    for (int i = 0; i < RK_MAXE; i++) {
        const rk_ent_t* e = &W->e[i];
        if (!e->used) continue;
        if (rk_beweglich(e->kind)) {
            int32_t r = RK_ST[e->kind].radius + 90, d = rk_dist(e->x - x, e->y - y);
            if (RK_ST[e->kind].luft) d -= 60;
            if (d <= r && d < bd) { bd = d; best_i = i; }
        } else if (!nur_beweglich) {
            int fp = RK_ST[e->kind].fp * 128 + 48;
            if (rk_abs(e->x - x) <= fp && rk_abs(e->y - y) <= fp) { if (bd > 100000) { bd = 100000; best_i = i; } }
        }
    }
    return best_i;
}

static void auswahl_rahmen(int x0, int y0, int x1, int y1) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    sel_leeren();
    int n = 0;
    for (int i = 0; i < RK_MAXE; i++) {
        const rk_ent_t* e = &W->e[i];
        if (!e->used || e->team != 0 || !rk_beweglich(e->kind)) continue;
        int sx, sy;
        if (schirm(e->x, e->y, 0.3f, &sx, &sy) && sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1) { sel[i] = 1; n++; }
    }
    if (n == 0)
        for (int i = 0; i < RK_MAXE; i++) {
            const rk_ent_t* e = &W->e[i];
            if (!e->used || e->team != 0 || rk_beweglich(e->kind)) continue;
            int sx, sy;
            if (schirm(e->x, e->y, 0.3f, &sx, &sy) && sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1) sel[i] = 1;
        }
    dirty = 1;
}

/* Einheit unter dem Bildpunkt: zuerst nach Abstand auf dem Schirm, dann Gebaeude am Boden */
static int ent_am_schirm(int sx, int sy) {
    int bester = -1, bd = 15 * 15;
    for (int i = 0; i < RK_MAXE; i++) {
        const rk_ent_t* e = &W->e[i];
        int ex, ey;
        if (!e->used || !rk_beweglich(e->kind) || !schirm(e->x, e->y, RK_ST[e->kind].luft ? 1.2f : 0.3f, &ex, &ey)) continue;
        int d = (ex - sx) * (ex - sx) + (ey - sy) * (ey - sy);
        if (d < bd) { bd = d; bester = i; }
    }
    if (bester >= 0) return bester;
    int32_t x, y;
    return welt_bei(sx, sy, &x, &y) ? ent_bei(x, y, 0) : -1;
}
static void auswahl_klick(int sx, int sy) {
    int i = ent_am_schirm(sx, sy);
    uint64_t jetzt = sys_get_ticks();
    int doppel = i >= 0 && letzter_ent >= 0 && W->e[letzter_ent].used && W->e[letzter_ent].kind == W->e[i].kind
                 && W->e[i].team == 0 && rk_beweglich(W->e[i].kind) && jetzt - letzter_klick < 45;
    sel_leeren();
    if (i >= 0) {
        sel[i] = 1;
        if (doppel)
            for (int j = 0; j < RK_MAXE; j++) {
                const rk_ent_t* e = &W->e[j];
                int ex, ey;
                if (e->used && e->team == 0 && e->kind == W->e[i].kind && schirm(e->x, e->y, 0.3f, &ex, &ey)
                    && ex >= 0 && ex < VW && ey >= HUD && ey < VH) sel[j] = 1;
            }
        letzter_klick = jetzt;
    }
    letzter_ent = i;
    dirty = 1;
}

/* ───────── Befehle ───────── */
static int panel_art(void);                 /* 0 nichts, 1 Baumenue, 2 Fabrik */
static int sel_menue_kind(void);

static void befehl_an(int32_t x, int32_t y) {
    int ids[RK_MAXE]; int n = nsel_ids(ids, 0);
    if (n == 0) return;
    int mob[RK_MAXE], nm = 0, fab[RK_MAXE], nf = 0;
    for (int i = 0; i < n; i++) { if (rk_beweglich(W->e[ids[i]].kind)) mob[nm++] = ids[i]; else fab[nf++] = ids[i]; }
    int ziel = ent_bei(x, y, 0);
    if (ziel >= 0 && W->e[ziel].team == 0 && rk_beweglich(W->e[ziel].kind)) ziel = -1;      /* eigene Einheit: einfach hinlaufen */
    if (ziel < 0 && nm > 0) {
        /* Bauhelfer: Baustelle / arbeitende Fabrik in der Naehe des Zielpunkts = Assistieren (auch per Tastatur) */
        int hat_bauer = 0; for (int i = 0; i < nm; i++) if (RK_ST[W->e[mob[i]].kind].bp > 0) hat_bauer = 1;
        int32_t bd = 0x7FFFFFFF;
        for (int j = 0; hat_bauer && j < RK_MAXE; j++) {
            const rk_ent_t* o = &W->e[j];
            if (!o->used || o->team != 0 || !RK_IST_BAU(o->kind) || (rk_fertig(o) && o->qn == 0)) continue;
            int32_t d = rk_dist(o->x - x, o->y - y) - RK_ST[o->kind].fp * 128;
            if (d < 512 && d < bd) { bd = d; ziel = j; }
        }
    }
    if (nm > 0) {
        if (ziel >= 0 && W->e[ziel].team == 1) {
            rk_befehl_angriff(W, mob, nm, ziel);
            marke_x = W->e[ziel].x; marke_y = W->e[ziel].y; marke_t = 14;
        } else if (ziel >= 0 && W->e[ziel].team == 0 && RK_IST_BAU(W->e[ziel].kind) && (!rk_fertig(&W->e[ziel]) || W->e[ziel].qn > 0)) {
            rk_befehl_assist(W, mob, nm, ziel);
            marke_x = W->e[ziel].x; marke_y = W->e[ziel].y; marke_t = 14;
        } else {
            rk_befehl_bewegen(W, mob, nm, x, y, amode);
            marke_x = x; marke_y = y; marke_t = 14;
        }
        amode = 0;
    } else {
        for (int i = 0; i < nf; i++) {
            const rk_ent_t* f = &W->e[fab[i]];
            if (rk_fertig(f) && rk_menue_n(f->kind) > 0 && rk_menue(f->kind, 0) >= K_ING) { rk_rally(W, fab[i], x, y); marke_x = x; marke_y = y; marke_t = 14; }
        }
    }
    dirty = 1;
}

static void bau_platzieren(int32_t x, int32_t y) {
    int ids[RK_MAXE]; int n = nsel_ids(ids, 1);
    int fp = RK_ST[plac].fp, tx, ty;
    if (plac == K_MEX) {
        int s = rk_spot_nah(W, (int)(x >> 8), (int)(y >> 8), zeiger ? 2 : 14, 1);
        if (s < 0) { meld("Extraktoren nur auf Massepunkten (orange)"); return; }
        tx = W->sx[s]; ty = W->sy[s];
    } else { tx = (int)((x - fp * 128 + 128) >> 8); ty = (int)((y - fp * 128 + 128) >> 8); }
    if (rk_befehl_bauen(W, ids, n, plac, tx, ty, 0)) { plac = -1; dirty = 1; }
    else meld("Hier kann nicht gebaut werden");
}

static void befehl_zeiger(int rechts) {
    /* Zielpunkt: Maus (wenn aktiv) oder Bildmitte */
    int sx = zeiger ? mx : VW / 2, sy = zeiger ? my - LH : VH / 2;
    int32_t x, y;
    if (!welt_bei(sx, sy, &x, &y)) return;
    if (plac >= 0) { bau_platzieren(x, y); return; }
    (void)rechts;
    befehl_an(x, y);
}

static int sel_menue_kind(void) {
    int ids[RK_MAXE]; int n = nsel_ids(ids, 0);
    for (int i = 0; i < n; i++) { int k = W->e[ids[i]].kind; if (k == K_ACU || k == K_ING) return k; }
    for (int i = 0; i < n; i++) {
        const rk_ent_t* e = &W->e[ids[i]];
        if (RK_IST_BAU(e->kind) && rk_fertig(e) && rk_menue_n(e->kind) > 0) return e->kind;
    }
    return -1;
}
static int panel_art(void) {
    int k = sel_menue_kind();
    if (k < 0) return 0;
    return (k == K_ACU || k == K_ING) ? 1 : 2;
}
static void panel_taste(int i, int rechts) {
    int k = sel_menue_kind();
    if (k < 0 || i >= rk_menue_n(k)) return;
    int was = rk_menue(k, i);
    if (panel_art() == 1) { if (rechts) { plac = -1; return; } plac = was; amode = 0; dirty = 1; return; }
    int ids[RK_MAXE]; int n = nsel_ids(ids, 0);
    for (int j = 0; j < n; j++) {
        rk_ent_t* f = &W->e[ids[j]];
        if (f->kind != k) continue;
        if (rechts) rk_fabrik_abbruch(W, ids[j]);
        else if (!rk_fabrik_auftrag(W, ids[j], was)) meld("Warteschlange voll");
    }
    dirty = 1;
}

/* ───────── Spielstart / Ende ───────── */
static void spiel_starten(int s) {
    szen = s % 3;
    rk_neues_spiel(W, szen);
    W->forschen = 1;
    sel_leeren(); plac = -1; amode = 0; pause_an = 0; ende_neu_rekord = 0; marke_t = 0; letzter_ent = -1; forsch_an = 0; hilfe = 0;
    cyc_ing = cyc_fab = cyc_all = 0;
    for (int y = 0; y < RK_H; y++) for (int x = 0; x < RK_W; x++)
        mm_ter[y * RK_W + x] = W->ter[y][x] == T_GRAS ? 0x3F7A3A : (W->ter[y][x] == T_FELS ? 0x777780 : 0x2A5C9E);
    kweit = 10;
    int a = rk_acu(W, 0);
    if (a >= 0) { sel[a] = 1; zentrieren(W->e[a].x, W->e[a].y); }
    sim_letzte = sys_get_ticks(); sim_acc = 0;
    modus = M_PLAY; dirty = 1;
}

static void ende_pruefen(void) {
    if (modus != M_PLAY || !W->ende) return;
    modus = M_ENDE; dirty = 1;
    st_spielen(W->ende == 1 ? ST_GEWONNEN : ST_VERLOREN);
    if (W->ende == 1) {
        int sek = (int)(W->t / RK_HZ);
        if (best[szen] == 0 || sek < best[szen]) { best[szen] = sek; ende_neu_rekord = 1; sp_hi_speichern(HI_NAME[szen], sek); }
    }
}

static void forschen(int i) {
    if (rk_forsche(W, 0, i)) { meld("Erforscht"); st_spielen(ST_PUNKT); }
    else meld(W->stufe[0][i] >= 2 ? "Schon ganz erforscht" : "Dafuer fehlen Forschungspunkte");
}
/* ───────── Tastatur ───────── */
static void waehle_acu(void) {
    int a = rk_acu(W, 0);
    if (a < 0) return;
    sel_leeren(); sel[a] = 1; zentrieren(W->e[a].x, W->e[a].y); dirty = 1;
}
static void waehle_armee(void) {
    sel_leeren(); int n = 0;
    for (int i = 0; i < RK_MAXE; i++) {
        const rk_ent_t* e = &W->e[i];
        if (e->used && e->team == 0 && rk_beweglich(e->kind) && e->kind != K_ACU && e->kind != K_ING) { sel[i] = 1; n++; }
    }
    if (!n) meld("Keine Kampfeinheiten"); dirty = 1;
}
static void waehle_zyklisch(int* pos, int modus_k) {      /* 0 Ingenieure, 1 Fabriken, 2 alle beweglichen */
    for (int k = 1; k <= RK_MAXE; k++) {
        int i = (*pos + k) % RK_MAXE;
        const rk_ent_t* e = &W->e[i];
        if (!e->used || e->team != 0) continue;
        int ok = modus_k == 0 ? e->kind == K_ING : modus_k == 1 ? (RK_IST_BAU(e->kind) && rk_fertig(e) && rk_menue_n(e->kind) > 0 && rk_menue(e->kind, 0) >= K_ING) : rk_beweglich(e->kind);
        if (!ok) continue;
        *pos = i; sel_leeren(); sel[i] = 1; zentrieren(e->x, e->y); return;
    }
    meld(modus_k == 0 ? "Keine Ingenieure" : modus_k == 1 ? "Keine Fabrik" : "Keine Einheiten");
}

static void dirty_setzen(void) { dirty = 1; }
static void stand_weiter(void) { sim_letzte = sys_get_ticks(); sim_acc = 0; drag = 0; mm_drag = 0; }
static void stand_ok(const char* t) { meld(t); }
/* ───────── Spielstaende ───────── */
typedef struct { int szen, tempo; float kx, kz, kweit; } stand_t;
static void stand_speichern(void) {
    char p[260];
    if (!(modus == M_PLAY)) { spst_melden(win, VW, LH + VH + PHH, "Es laeuft kein Spiel."); dirty_setzen(); return; }
    int r = spst_waehlen(win, VW, LH + VH + PHH, 1, "K3S", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) {
        stand_t z; z.szen = szen; z.tempo = tempo; z.kx = kx; z.kz = kz; z.kweit = kweit;
        if (spst_schreiben(p, "K3S1", W, sizeof *W, &z, sizeof z) == 0) stand_ok("Spielstand gespeichert.");
        else spst_melden(win, VW, LH + VH + PHH, "Speichern nicht moeglich.");
    }
    stand_weiter(); dirty_setzen();
}
static void stand_laden(const char* p) {
    stand_t z;
    int r = spst_lesen(p, "K3S1", W, sizeof *W, &z, sizeof z);
    if (r != SPST_OK) spst_melden(win, VW, LH + VH + PHH, spst_text(r));
    else {
        szen = z.szen % 3; msel = szen; tempo = z.tempo >= 1 && z.tempo <= 3 ? z.tempo : 1; tempo_txt[6] = (char)('0' + tempo);
        kx = z.kx; kz = z.kz; kweit = z.kweit;
        sel_leeren(); plac = -1; amode = 0; ende_neu_rekord = 0; marke_t = 0; letzter_ent = -1; forsch_an = 0; hilfe = 0; cyc_ing = cyc_fab = cyc_all = 0;
        for (int y = 0; y < RK_H; y++) for (int x = 0; x < RK_W; x++)
            mm_ter[y * RK_W + x] = W->ter[y][x] == T_GRAS ? 0x3F7A3A : (W->ter[y][x] == T_FELS ? 0x777780 : 0x2A5C9E);
        modus = M_PLAY; pause_an = 1; kamera_klemmen();
        stand_ok("Spielstand geladen. Das Spiel ist angehalten.");
    }
    stand_weiter(); dirty_setzen();
}
static void stand_waehlen_laden(void) {
    char p[260];
    int r = spst_waehlen(win, VW, LH + VH + PHH, 0, "K3S", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) stand_laden(p);
    else { stand_weiter(); dirty_setzen(); }
}
static int stand_ext(const char* p) {
    int n = 0; while (p[n]) n++;
    const char* e = ".K3S";
    int l = 0; while (e[l]) l++;
    if (n < l) return 0;
    for (int i = 0; i < l; i++) { char c = p[n - l + i]; if (c >= 'a' && c <= 'z') c = (char)(c - 32); if (c != e[i]) return 0; }
    return 1;
}
static void taste(int c, int m) {
    if (st_taste(c)) { dirty = 1; return; }
    if (m & MOD_STRG) {                          /* Spielstaende: Strg+S speichern, Strg+O laden */
        if (c == 's' || c == 'S') { stand_speichern(); return; }
        if (c == 'o' || c == 'O') { stand_waehlen_laden(); return; }
    }
    if (c >= 'A' && c <= 'Z') c += 32;
    if (c == 'h') { hilfe = !hilfe; dirty = 1; return; }
    if (hilfe) { if (c == 27) { hilfe = 0; dirty = 1; } return; }
    if (modus == M_MENU) {
        if (c == KEY_HOCH) { msel = (msel + 2) % 3; dirty = 1; }
        else if (c == KEY_RUNTER || c == 's') { msel = (msel + 1) % 3; dirty = 1; }
        else if (c == 13 || c == 10 || c == ' ' || c == 'n') spiel_starten(msel);
        else if (c >= '1' && c <= '3') spiel_starten(c - '1');
        return;
    }
    if (modus == M_ENDE) {
        if (c == 'n') spiel_starten(szen);
        else if (c == ' ' || c == 13 || c == 10 || c == 'm' || c == 27) { modus = M_MENU; msel = szen; dirty = 1; }
        return;
    }
    if (c == 'q') { forsch_an = !forsch_an; plac = -1; dirty = 1; return; }
    if (forsch_an && c >= '1' && c <= '5') { forschen(c - '1'); return; }
    if (forsch_an && c == 27) { forsch_an = 0; dirty = 1; return; }
    if (c >= '1' && c <= '6') { panel_taste(c - '1', 0); return; }
    switch (c) {
        case 'n': spiel_starten(szen); return;
        case 'p': pause_an = !pause_an; dirty = 1; return;
        case 'm': modus = M_MENU; msel = szen; dirty = 1; return;
        case 27: if (plac >= 0 || amode) { plac = -1; amode = 0; } else if (sel_anzahl()) sel_leeren(); else { modus = M_MENU; msel = szen; } dirty = 1; return;
        case 'x': plac = -1; amode = 0; { int ids[RK_MAXE], n = nsel_ids(ids, 0); for (int i = 0; i < n; i++) if (!rk_beweglich(W->e[ids[i]].kind)) rk_fabrik_abbruch(W, ids[i]); } dirty = 1; return;
        case '+': case '=': zoomen(-1); return;
        case '-': zoomen(1); return;
        case 'k': ganze_karte(); return;
        case 't': tempo = tempo % 3 + 1; tempo_txt[6] = (char)('0' + tempo); dirty = 1; return;
        case 'r': rand_an = !rand_an; dirty = 1; return;
        case 'c': case KEY_POS1: waehle_acu(); return;
        case 'a': waehle_armee(); return;
        case 'e': waehle_zyklisch(&cyc_ing, 0); return;
        case 'f': waehle_zyklisch(&cyc_fab, 1); return;
        case 'u': waehle_zyklisch(&cyc_all, 2); return;
        case 's': { int ids[RK_MAXE], n = nsel_ids(ids, 1); rk_befehl_stopp(W, ids, n); plac = -1; amode = 0; dirty = 1; return; }
        case 'g': amode = !amode; plac = -1; dirty = 1; return;
        case 13: case 10: befehl_zeiger(0); return;
        case KEY_LINKS: zeiger = 0; kx -= kweit * 0.18f; kamera_klemmen(); dirty = 1; return;
        case KEY_RECHTS: zeiger = 0; kx += kweit * 0.18f; kamera_klemmen(); dirty = 1; return;
        case KEY_HOCH: zeiger = 0; kz -= kweit * 0.18f; kamera_klemmen(); dirty = 1; return;
        case KEY_RUNTER: zeiger = 0; kz += kweit * 0.18f; kamera_klemmen(); dirty = 1; return;
    }
}

static int an_pause(void) { return pause_an; }
static int an_rand(void) { return rand_an; }
static int an_amode(void) { return amode; }
static int an_forsch(void) { return forsch_an; }
static int an_hilfe(void) { return hilfe; }
static int an_karte(void) { return kweit >= 80; }
static lk_t K[] = {
    {"Neu", 'n', 0, 0, 0}, {"Speichern", 's', MOD_STRG, 0, 0}, {"Laden", 'o', MOD_STRG, 0, 0}, {"Pause", 'p', 0, an_pause, 0}, {"Menue", 'm', 0, 0, 0}, {"Hilfe (H)", 'h', 0, an_hilfe, 0}, LK_TRENNER,
    {"Zoom+", '+', 0, 0, 0}, {"Zoom-", '-', 0, 0, 0}, {"Karte (K)", 'k', 0, an_karte, 0}, {tempo_txt, 't', 0, 0, 0}, {"Rand", 'r', 0, an_rand, 0}, LK_TRENNER,
    {"ACU", 'c', 0, 0, 0}, {"Armee", 'a', 0, 0, 0}, {"Ing", 'e', 0, 0, 0}, {"Fabrik", 'f', 0, 0, 0}, {"Naechste", 'u', 0, 0, 0}, LK_TRENNER,
    {"Stopp", 's', 0, 0, 0}, {"AngBew", 'g', 0, an_amode, 0}, {"Abbruch", 'x', 0, 0, 0}, {"Befehl", 13, 0, 0, 0}, {"Esc", 27, 0, 0, 0}, {"Forschung (Q)", 'q', 0, an_forsch, 0}, LK_TRENNER, ST_LEISTE,
};

/* ───────── Gelaende ───────── */
/* Der Boden wird Zeile fuer Zeile abgetastet (die Kamera rollt nie: eine Bildzeile hat eine feste Tiefe). */
static void zeichne_boden(void) {
    for (int sy = 0; sy < VH; sy++) {
        float x0, z0, x1, z1;
        uint32_t* z = vp + sy * VW;
        if (!d3_boden(&BILD, &KAM, 0.5f, (float)sy + 0.5f, 0, &x0, &z0) || !d3_boden(&BILD, &KAM, VW - 0.5f, (float)sy + 0.5f, 0, &x1, &z1)) {
            for (int x = 0; x < VW; x++) z[x] = 0x10141C;
            continue;
        }
        float dx = (x1 - x0) / (VW - 1), dz = (z1 - z0) / (VW - 1), x = x0, y = z0;
        int fein = kweit < SYMBOL_AB;
        for (int sx = 0; sx < VW; sx++, x += dx, y += dz) {
            uint32_t c = 0x10141C;
            if (x >= 0 && y >= 0 && x < RK_W && y < RK_H) {
                int tx = (int)x, ty = (int)y;
                uint32_t h = hash2(tx, ty);
                switch (W->ter[ty][tx]) {
                    case T_FELS: c = d3_mix(0x5C5C64, 0x74747E, (int)(h & 63) * 4); break;
                    case T_WASSER: {
                        int welle = ((int)(x * 6 + y * 3) + (int)(rahmen_nr >> 1)) & 15;
                        c = welle < 2 ? 0x4A8AD0 : d3_mix(0x24508C, 0x2F68AC, welle * 16);
                        break; }
                    default:
                        c = d3_mix(0x376F33, 0x468A3E, (int)(h & 127) * 2);
                        if (fein) c = d3_hell(c, 240 + (int)(hash2((int)(x * 5), (int)(y * 5)) & 31));
                        break;
                }
            }
            z[sx] = c;
        }
    }
    for (int i = 0; i < VW * VH; i++) zb[i] = 0.0f;
}
static void zeichne_felsen(void) {
    if (kweit >= SYMBOL_AB) return;
    int r = (int)(kweit * 1.3f) + 3;
    for (int ty = (int)kz - r; ty <= (int)kz + r / 2 + 2; ty++) for (int tx = (int)kx - r; tx <= (int)kx + r; tx++) {
        if ((unsigned)tx >= RK_W || (unsigned)ty >= RK_H || W->ter[ty][tx] != T_FELS) continue;
        if (!d3_sichtbar(&KAM, tx + 0.5f, ty + 0.5f, 1.5f, 200)) continue;
        uint32_t h = hash2(tx, ty);
        float hoehe = 0.35f + (float)(h & 15) * 0.04f, a = (float)((h >> 4) & 7) * 0.03f;
        d3_kegel(&BILD, &KAM, tx + 0.45f + a, ty + 0.55f - a, 0, hoehe, 0.62f, 0.2f + a, 5, d3_mix(0x6C6C75, 0x8A8A94, (int)((h >> 8) & 255)));
    }
}
static void kreis_boden(float x, float z, float r, float y, uint32_t c) {
    float a[3] = { x + r, y, z };
    for (int i = 1; i <= 16; i++) {
        float w = 0.392699f * (float)i;
        float b[3] = { x + r * d3_cos(w), y, z + r * d3_sin(w) };
        d3_linie_w(&BILD, &KAM, a, b, c);
        a[0] = b[0]; a[1] = b[1]; a[2] = b[2];
    }
}
static void zeichne_massepunkte(void) {
    for (int s = 0; s < W->nspot; s++) {
        if (W->sent[s] >= 0) continue;
        float x = W->sx[s] + 0.5f, z = W->sy[s] + 0.5f;
        if (!d3_sichtbar(&KAM, x, z, 1, 200)) continue;
        d3_kegel(&BILD, &KAM, x, z, 0, 0.08f, 0.45f, 0.35f, 8, 0x00FFA21C);
        kreis_boden(x, z, 0.5f, 0.1f, 0x00FFE9A8);
    }
}

/* ───────── Gebaeude ───────── */
static const float DXR[8] = { 1, 0.707f, 0, -0.707f, -1, -0.707f, 0, 0.707f };
static const float DZR[8] = { 0, 0.707f, 1, 0.707f, 0, -0.707f, -1, -0.707f };

static void block(float x0, float y0, float z0, float x1, float y1, float z1, uint32_t c) { d3_kasten(&BILD, &KAM, x0, y0, z0, x1, y1, z1, c); }
static void zeichne_bau(int i) {
    const rk_ent_t* e = &W->e[i];
    float x = (float)e->x / 256, z = (float)e->y / 256, h = (float)RK_ST[e->kind].fp * 0.5f;
    if (!d3_sichtbar(&KAM, x, z, h + 1, 200)) return;
    uint32_t tf = TEAM_FARBE(e->team), td = TEAM_DUNKEL(e->team);
    float r = h * 0.92f;
    block(x - r, 0, z - r, x + r, 0.08f, z + r, d3_mix(0x30343C, td, 120));
    if (!rk_fertig(e)) {
        float p = (float)e->prog / (float)RK_BRAUCH(e->kind);
        block(x - r * 0.75f, 0.08f, z - r * 0.75f, x + r * 0.75f, 0.1f + p * h, z + r * 0.75f, d3_mix(0x8F7A50, tf, 80));
        for (int k = 0; k < 4; k++) {              /* Geruest */
            float px = x + (k & 1 ? r : -r), pz = z + (k & 2 ? r : -r);
            float a[3] = { px, 0, pz }, b[3] = { px, h + 0.3f, pz };
            d3_linie_w(&BILD, &KAM, a, b, 0x00E0C060);
        }
        return;
    }
    switch (e->kind) {
        case K_MEX:
            d3_kegel(&BILD, &KAM, x, z, 0.08f, 0.45f, 0.42f, 0.28f, 8, d3_mix(0x808890, tf, 70));
            d3_dreh_kasten(&BILD, &KAM, x, z, DXR[(rahmen_nr >> 2) & 7], DZR[(rahmen_nr >> 2) & 7], -0.45f, 0.45f, 0.5f, 0.58f, -0.07f, 0.07f, 0x00FFA21C);
            break;
        case K_KRAFT:
            block(x - r * 0.8f, 0.08f, z - r * 0.8f, x + r * 0.8f, 0.45f, z + r * 0.8f, d3_mix(0x9098A0, tf, 60));
            for (int k = 0; k < 2; k++) {
                float px = x + (k ? 0.38f : -0.38f);
                d3_kegel(&BILD, &KAM, px, z, 0.45f, 1.0f, 0.28f, 0.2f, 8, 0x00B8BEC8);
                d3_kugel(&BILD, &KAM, px, 1.05f, z, 0.14f, 0.1f, 0.14f, 5, 0x00FFE24A);
            }
            break;
        case K_LANDF:
            block(x - r, 0.08f, z - r, x + r, 0.7f, z - r * 0.55f, d3_mix(0x6A7078, tf, 60));
            block(x - r, 0.08f, z - r * 0.55f, x - r * 0.6f, 0.7f, z + r, d3_mix(0x6A7078, tf, 60));
            block(x + r * 0.6f, 0.08f, z - r * 0.55f, x + r, 0.7f, z + r, d3_mix(0x6A7078, tf, 60));
            block(x - r, 0.7f, z - r, x + r, 0.86f, z - r * 0.5f, tf);
            break;
        case K_LUFTF:
            block(x - r, 0.08f, z - r, x + r, 0.35f, z + r, d3_mix(0x58687C, tf, 70));
            kreis_boden(x, z, r * 0.6f, 0.37f, 0x00F0F0F0);
            block(x - r, 0.35f, z - r, x - r * 0.6f, 1.1f, z - r * 0.6f, d3_mix(0x9098A0, tf, 90));
            d3_kugel(&BILD, &KAM, x - r * 0.8f, 1.2f, z - r * 0.8f, 0.14f, 0.14f, 0.14f, 5, 0x00FFD24A);
            break;
        case K_TOR:
            for (int k = 0; k < 2; k++) {
                float px = x + (k ? r * 0.7f : -r * 0.7f);
                block(px - 0.3f, 0.08f, z - 0.5f, px + 0.3f, 2.2f, z + 0.5f, d3_mix(0x4A3A68, tf, 60));
            }
            block(x - r * 0.9f, 2.2f, z - 0.55f, x + r * 0.9f, 2.6f, z + 0.55f, tf);
            d3_kugel(&BILD, &KAM, x, 1.1f, z, 0.45f, 0.45f, 0.45f, 8, (rahmen_nr & 8) ? 0x00D08CFF : 0x00B070E8);
            break;
        case K_TURM: {
            d3_kegel(&BILD, &KAM, x, z, 0.08f, 0.5f, 0.4f, 0.3f, 8, 0x00707880);
            int d = 2;
            if (e->at >= 0 && W->e[e->at].used) { rk_ent_t tmp = *e; rk_richtung(&tmp, W->e[e->at].x - e->x, W->e[e->at].y - e->y); d = tmp.dir; }
            d3_kugel(&BILD, &KAM, x, 0.62f, z, 0.26f, 0.18f, 0.26f, 8, tf);
            d3_dreh_kasten(&BILD, &KAM, x, z, DXR[d], DZR[d], 0.1f, 0.75f, 0.58f, 0.68f, -0.06f, 0.06f, 0x00303438);
            break; }
    }
    if (e->qn > 0) {                               /* es wird gebaut: Funke ueber dem Gebaeude */
        float a = (float)(rahmen_nr & 15) / 16;
        d3_kugel(&BILD, &KAM, x - r * 0.5f + r * a, h * 0.6f + 0.4f, z + r * 0.5f, 0.08f, 0.08f, 0.08f, 4, 0x0060FF60);
    }
}

/* ───────── Einheiten ───────── */
static float mass = 1.0f;                    /* Bodeneinheiten etwas groesser als ihre Grundflaeche, damit man sie erkennt */
static void kasten_r(float x, float z, int d, float l0, float l1, float y0, float y1, float q0, float q1, uint32_t c) {
    float m = mass;
    d3_dreh_kasten(&BILD, &KAM, x, z, DXR[d], DZR[d], l0 * m, l1 * m, y0 * m, y1 * m, q0 * m, q1 * m, c);
}
/* Laeufer (ACU, Mech, Bot): zwei Beine, Rumpf, Kopf, Waffenarm */
static void laeufer(float x, float z, int d, float s, uint32_t tf, uint32_t td, int schritt) {
    float a = schritt ? 0.08f * s : -0.08f * s;
    kasten_r(x, z, d, -0.1f * s + a, 0.1f * s + a, 0, 0.34f * s, -0.22f * s, -0.08f * s, td);
    kasten_r(x, z, d, -0.1f * s - a, 0.1f * s - a, 0, 0.34f * s, 0.08f * s, 0.22f * s, td);
    kasten_r(x, z, d, -0.17f * s, 0.15f * s, 0.34f * s, 0.7f * s, -0.24f * s, 0.24f * s, tf);
    kasten_r(x, z, d, -0.07f * s, 0.12f * s, 0.7f * s, 0.86f * s, -0.1f * s, 0.1f * s, d3_hell(tf, 320));
    kasten_r(x, z, d, -0.05f * s, 0.42f * s, 0.45f * s, 0.58f * s, 0.24f * s, 0.36f * s, 0x00484E58);
}
static void zeichne_einheit(int i) {
    const rk_ent_t* e = &W->e[i];
    float x = (float)e->x / 256, z = (float)e->y / 256;
    if (!d3_sichtbar(&KAM, x, z, 1, 200)) return;
    uint32_t tf = TEAM_FARBE(e->team), td = TEAM_DUNKEL(e->team);
    int d = e->dir & 7;
    int tritt = (e->cmd != C_IDLE) && ((rahmen_nr + i) & 4);
    mass = e->kind == K_GUNSHIP ? 1.0f : 1.35f;
    switch (e->kind) {
        case K_ACU:
            laeufer(x, z, d, 1.25f, tf, td, tritt);
            kasten_r(x, z, d, -0.25f, -0.12f, 0.55f, 1.0f, -0.18f, 0.18f, 0x00E8C040);
            break;
        case K_ING:
            kasten_r(x, z, d, -0.22f, 0.2f, 0, 0.2f, -0.18f, 0.18f, 0x00E0B830);
            kasten_r(x, z, d, -0.15f, 0.05f, 0.2f, 0.36f, -0.12f, 0.12f, tf);
            kasten_r(x, z, d, 0.0f, 0.34f, 0.26f, 0.32f, 0.04f, 0.1f, 0x00E0B830);
            break;
        case K_BOT: laeufer(x, z, d, 0.6f, tf, td, tritt); break;
        case K_PANZER: case K_ART: {
            float s = e->kind == K_ART ? 1.05f : 1.0f;
            kasten_r(x, z, d, -0.34f * s, 0.34f * s, 0, 0.17f, -0.28f, -0.14f, 0x00303438);
            kasten_r(x, z, d, -0.34f * s, 0.34f * s, 0, 0.17f, 0.14f, 0.28f, 0x00303438);
            kasten_r(x, z, d, -0.3f * s, 0.3f * s, 0.1f, 0.26f, -0.16f, 0.16f, td);
            if (e->kind == K_PANZER) {
                kasten_r(x, z, d, -0.16f, 0.12f, 0.26f, 0.4f, -0.13f, 0.13f, tf);
                kasten_r(x, z, d, 0.12f, 0.46f, 0.3f, 0.35f, -0.03f, 0.03f, 0x00D8D8E0);
            } else {
                kasten_r(x, z, d, -0.26f, 0.0f, 0.26f, 0.38f, -0.14f, 0.14f, d3_mix(tf, 0x808080, 90));
                float a[3] = { x - DXR[d] * 0.1f, 0.38f, z - DZR[d] * 0.1f }, b[3] = { x + DXR[d] * 0.55f, 0.75f, z + DZR[d] * 0.55f };
                d3_linie_w(&BILD, &KAM, a, b, 0x00FFC040);
                a[1] += 0.03f; b[1] += 0.03f; d3_linie_w(&BILD, &KAM, a, b, 0x00FFC040);
            }
            break; }
        case K_GUNSHIP: {
            kreis_boden(x, z, 0.2f, 0.02f, 0x00182818);
            float y = 1.2f;
            kasten_r(x, z, d, -0.2f, 0.22f, y - 0.1f, y + 0.08f, -0.11f, 0.11f, tf);
            kasten_r(x, z, d, -0.48f, -0.2f, y - 0.03f, y + 0.02f, -0.03f, 0.03f, td);
            int r = (int)((rahmen_nr + i) & 3) * 2;
            for (int k = 0; k < 2; k++) {
                int q = (r + k * 2) & 7;
                float a[3] = { x + DXR[q] * 0.42f, y + 0.16f, z + DZR[q] * 0.42f }, b[3] = { x - DXR[q] * 0.42f, y + 0.16f, z - DZR[q] * 0.42f };
                d3_linie_w(&BILD, &KAM, a, b, 0x00EEEEEE);
            }
            break; }
        case K_MECH:
            laeufer(x, z, d, 2.3f, tf, td, tritt);
            kasten_r(x, z, d, -0.05f, 0.75f, 1.05f, 1.3f, -0.84f, -0.58f, 0x00484E58);
            d3_kugel(&BILD, &KAM, x, 1.25f * mass, z, 0.3f, 0.3f, 0.3f, 6, 0x00FFE24A);
            break;
    }
    mass = 1.0f;
}
static float hoehe_von(int kind) {
    static const float H[K_N] = { 1.7f, 0.65f, 0.8f, 0.75f, 0.95f, 1.5f, 3.1f, 0.8f, 1.3f, 1.1f, 1.4f, 2.8f, 1.0f };
    return H[kind];
}

/* ───────── Zeichen fuer die weite Ansicht ───────── */
static void zeichen(int i) {
    const rk_ent_t* e = &W->e[i];
    int sx, sy;
    if (!schirm(e->x, e->y, 0.2f, &sx, &sy)) return;
    uint32_t c = TEAM_FARBE(e->team), k = 0x00101418;
    switch (e->kind) {
        case K_ACU:                                /* Raute mit Kern */
            for (int d = -7; d <= 7; d++) { int b = 7 - (d < 0 ? -d : d); rect(sx - b, sy + d, 2 * b + 1, 1, c); }
            rect(sx - 2, sy - 2, 5, 5, 0x00FFE24A); break;
        case K_MECH: for (int d = -6; d <= 6; d++) { int b = 6 - (d < 0 ? -d : d); rect(sx - b, sy + d, 2 * b + 1, 1, c); } rect(sx - 1, sy - 3, 3, 7, 0x00FFFFFF); break;
        case K_ING: rect(sx - 2, sy - 2, 5, 5, c); pxl(sx, sy, 0x00FFE24A); break;
        case K_BOT: rect(sx - 2, sy - 1, 5, 3, c); rect(sx - 1, sy - 2, 3, 5, c); break;
        case K_PANZER: rect(sx - 3, sy - 3, 7, 6, c); break;
        case K_ART: rect(sx - 3, sy - 2, 7, 5, c); rect(sx - 1, sy - 4, 3, 2, 0x00FFC040); break;
        case K_GUNSHIP: for (int d = 0; d <= 4; d++) rect(sx - d, sy - 2 + d, 2 * d + 1, 1, c); break;
        case K_TURM: rahmen(sx - 3, sy - 3, 7, 7, c); pxl(sx, sy, c); break;
        default: {                                 /* Gebaeude: Kaestchen mit Kennfarbe */
            static const uint32_t KF[K_N] = { 0,0,0,0,0,0,0, 0x00FFA21C, 0x00FFE24A, 0x00C0C8D0, 0x0080C0FF, 0x00D08CFF, 0 };
            int r = RK_ST[e->kind].fp + 2;
            rect(sx - r, sy - r, 2 * r + 1, 2 * r + 1, c); rect(sx - r + 2, sy - r + 2, 2 * r - 3, 2 * r - 3, k);
            rect(sx - 1, sy - 1, 3, 3, KF[e->kind]); break; }
    }
    if (sel[i]) rahmen(sx - 9, sy - 9, 19, 19, 0x0040FF60);
}

static void lebensbalken(int i, int immer) {
    const rk_ent_t* e = &W->e[i];
    int mh = RK_ST[e->kind].hp;
    if (!immer && e->hp >= mh) return;
    int sx, sy;
    if (!schirm(e->x, e->y, hoehe_von(e->kind) + 0.15f, &sx, &sy)) return;
    int w = rk_beweglich(e->kind) ? 18 : RK_ST[e->kind].fp * 14;
    int f = e->hp * w / mh; if (f < 1) f = 1;
    rect(sx - w / 2 - 1, sy - 1, w + 2, 4, 0x000000);
    int pr = e->hp * 100 / mh;
    rect(sx - w / 2, sy, f, 2, pr > 60 ? 0x30E030 : (pr > 30 ? 0xE8D020 : 0xE03030));
    if (e->kind == K_ACU && W->stufe[e->team][RF_SCHILD])
        rect(sx - w / 2, sy - 3, W->schild[e->team] * w / (RF_SCHILD_JE * W->stufe[e->team][RF_SCHILD]), 2, 0x0050C8FF);
}

/* Bauplatz unter dem Zeiger: Kachel und ob dort gebaut werden kann */
static int bauplatz(int* tx, int* ty) {
    int sx = zeiger ? mx : VW / 2, sy = zeiger ? my - LH : VH / 2;
    int32_t x, y;
    if (!welt_bei(sx, sy, &x, &y)) return 0;
    int fp = RK_ST[plac].fp;
    if (plac == K_MEX) {
        int s = rk_spot_nah(W, (int)(x >> 8), (int)(y >> 8), zeiger ? 2 : 14, 1);
        *tx = s >= 0 ? W->sx[s] : (int)(x >> 8); *ty = s >= 0 ? W->sy[s] : (int)(y >> 8);
    } else { *tx = (int)((x - fp * 128 + 128) >> 8); *ty = (int)((y - fp * 128 + 128) >> 8); }
    return rk_platz_ok(W, plac, *tx, *ty, 0) ? 1 : -1;
}

static void zeichne_karte(void) {
    int nah = kweit < SYMBOL_AB;
    kamera();
    zeichne_boden();
    zeichne_felsen();
    zeichne_massepunkte();
    if (nah) {
        for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used) { if (RK_IST_BAU(W->e[i].kind)) zeichne_bau(i); else zeichne_einheit(i); }
        for (int t = 0; t < 2; t++) {             /* Schildkuppel um den Kommandanten */
            int a = rk_acu(W, t);
            if (a < 0 || W->schild[t] <= 0) continue;
            float x = (float)W->e[a].x / 256, z = (float)W->e[a].y / 256;
            kreis_boden(x, z, 1.1f, 0.05f, 0x0050C8FF); kreis_boden(x, z, 0.95f, 0.7f, 0x0050C8FF); kreis_boden(x, z, 0.55f, 1.35f, 0x0080E0FF);
        }
        for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used && sel[i]) {
            const rk_ent_t* e = &W->e[i];
            float r = rk_beweglich(e->kind) ? (e->kind == K_MECH ? 0.9f : 0.48f) : RK_ST[e->kind].fp * 0.62f;
            kreis_boden((float)e->x / 256, (float)e->y / 256, r, 0.04f, e->team == 0 ? 0x0040FF60 : 0x00FF6060);
        }
    }
    /* Sammelpunkte ausgewaehlter Fabriken */
    for (int i = 0; i < RK_MAXE; i++) {
        const rk_ent_t* e = &W->e[i];
        if (sel[i] && e->used && e->team == 0 && !rk_beweglich(e->kind) && (e->rx != e->x || e->ry != e->y)) {
            float a[3] = { (float)e->x / 256, 0.1f, (float)e->y / 256 }, b[3] = { (float)e->rx / 256, 0.1f, (float)e->ry / 256 };
            d3_linie_w(&BILD, &KAM, a, b, 0x0060FF60); kreis_boden(b[0], b[2], 0.25f, 0.1f, 0x0060FF60);
        }
    }
    /* Schuesse / Explosionen */
    for (int i = 0; i < RK_NFX; i++) {
        const rk_fx_t* f = &W->fx[i];
        if (f->life <= 0) continue;
        if (f->art == 0) {
            float a[3] = { (float)f->x1 / 256, 0.45f, (float)f->y1 / 256 }, b[3] = { (float)f->x2 / 256, 0.3f, (float)f->y2 / 256 };
            d3_linie_w(&BILD, &KAM, a, b, f->team == 0 ? 0x00A0D0FF : 0x00FFB0A0);
        } else {
            float r = (float)(9 - f->life) * 0.09f + 0.12f;
            d3_kugel(&BILD, &KAM, (float)f->x1 / 256, 0.3f, (float)f->y1 / 256, r, r, r, 6, f->life > 4 ? 0x00FFE060 : 0x00FF7A20);
        }
    }
    if (marke_t > 0) kreis_boden((float)marke_x / 256, (float)marke_y / 256, 0.1f + marke_t * 0.04f, 0.05f, 0x0070FF70);
    if (nah) { for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used) lebensbalken(i, sel[i]); }
    else for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used) zeichen(i);
    /* Bauplatz-Vorschau */
    if (plac >= 0) {
        int tx, ty, ok = bauplatz(&tx, &ty);
        if (ok) {
            float fp = RK_ST[plac].fp;
            uint32_t c = ok > 0 ? 0x0060FF70 : 0x00FF4040;
            for (int k = 0; k <= 3; k++) {
                float y = 0.05f + 0.25f * k;
                float a[3] = { (float)tx, y, (float)ty }, b[3] = { tx + fp, y, (float)ty }, cc[3] = { tx + fp, y, ty + fp }, d[3] = { (float)tx, y, ty + fp };
                d3_linie_w(&BILD, &KAM, a, b, c); d3_linie_w(&BILD, &KAM, b, cc, c); d3_linie_w(&BILD, &KAM, cc, d, c); d3_linie_w(&BILD, &KAM, d, a, c);
            }
            if (plac == K_TURM) kreis_boden(tx + 0.5f, ty + 0.5f, (float)RK_ST[K_TURM].reich / 256, 0.05f, 0x00FFFFFF);
        }
    }
    if (!zeiger && modus == M_PLAY) { rect(VW / 2 - 8, VH / 2, 17, 1, 0xFFFFFF); rect(VW / 2, VH / 2 - 8, 1, 17, 0xFFFFFF); }
    if (drag && drag_bewegt)
        rahmen(drag_x0 < mx ? drag_x0 : mx, (drag_y0 < my - LH ? drag_y0 : my - LH), rk_abs(mx - drag_x0) + 1, rk_abs(my - LH - drag_y0) + 1, 0xFFFFFF);
    /* HUD-Streifen */
    rect(0, 0, VW, HUD, 0x0E131C); rect(0, HUD - 1, VW, 1, 0x3A4658);
}

/* ───────── Bedienfeld ───────── */
static void zeit_text(char* b, int sek) {
    int m = sek / 60, s = sek % 60, p = 0;
    p += sp_zahl(b + p, m); b[p++] = ':'; if (s < 10) b[p++] = '0'; p += sp_zahl(b + p, s); b[p] = 0;
}
static void anhaengen(char* b, int* p, const char* s) { while (*s) b[(*p)++] = *s++; b[*p] = 0; }
static void zahl_an(char* b, int* p, int n) { *p += sp_zahl(b + *p, n); }

static void minikarte(void) {
    for (int i = 0; i < RK_N; i++) mm[i] = mm_ter[i];
    for (int s = 0; s < W->nspot; s++) if (W->sent[s] < 0) mm[W->sy[s] * RK_W + W->sx[s]] = 0xFFA21C;
    for (int i = 0; i < RK_MAXE; i++) {
        const rk_ent_t* e = &W->e[i];
        if (!e->used) continue;
        int tx = e->x >> 8, ty = e->y >> 8;
        if ((unsigned)tx >= RK_W || (unsigned)ty >= RK_H) continue;
        uint32_t c = TEAM_FARBE(e->team);
        mm[ty * RK_W + tx] = c;
        if (RK_IST_BAU(e->kind) || e->kind == K_ACU) {
            if (tx + 1 < RK_W) mm[ty * RK_W + tx + 1] = c;
            if (ty + 1 < RK_H) mm[(ty + 1) * RK_W + tx] = c;
        }
    }
    /* Sichtfeld: die vier Ecken der Ansicht am Boden */
    static const int EX[5] = { 0, VW - 1, VW - 1, 0, 0 }, EY[5] = { HUD, HUD, VH - 1, VH - 1, HUD };
    int32_t x0, y0, x1, y1;
    for (int k = 0; k < 4; k++) {
        if (!welt_bei(EX[k], EY[k], &x0, &y0) || !welt_bei(EX[k + 1], EY[k + 1], &x1, &y1)) continue;
        for (int i = 0; i <= 60; i++) {
            int x = (int)((x0 + (x1 - x0) * i / 60) >> 8), y = (int)((y0 + (y1 - y0) * i / 60) >> 8);
            if ((unsigned)x < RK_W && (unsigned)y < RK_H) mm[y * RK_W + x] = 0xFFFFFF;
        }
    }
    gfx_blit(win, 2, LH + VH + 2, RK_W, RK_H, mm);
}

#define BTN_X0 278
#define BTN_W 118
#define BTN_H 46
static int btn_x(int i) { return BTN_X0 + (i % 3) * (BTN_W + 2); }
static int btn_y(int i) { return 4 + (i / 3) * (BTN_H + 2); }

static void zeichne_panel(void) {
    int y0 = LH + VH;
    gfx_fill_rect(win, 0, y0, VW, PHH, COLOR_GREY);
    gfx_draw_line(win, 0, y0, VW - 1, y0, COLOR_WHITE);
    gfx_draw_bevel(win, 1, y0 + 1, RK_W + 2, RK_H + 2, 0);
    minikarte();
    int ids[RK_MAXE]; int n = 0;
    for (int i = 0; i < RK_MAXE; i++) if (sel[i] && W->e[i].used) ids[n++] = i;
    int tx = 104, ty = y0 + 6;
    char b[96]; int p;
    if (n == 0) {
        gfx_draw_text(win, tx, ty, "Nichts ausgewaehlt", COLOR_BLACK);
        gfx_draw_text(win, tx, ty + 16, "Ziehen: Rahmen", COLOR_DARK_GREY);
        gfx_draw_text(win, tx, ty + 32, "Rechtsklick: Befehl", COLOR_DARK_GREY);
        gfx_draw_text(win, tx, ty + 48, "Rad: Zoom", COLOR_DARK_GREY);
        gfx_draw_text(win, tx, ty + 64, "Q: Forschung", COLOR_DARK_GREY);
    } else if (n == 1) {
        const rk_ent_t* e = &W->e[ids[0]];
        gfx_draw_text(win, tx, ty, RK_NAME[e->kind], e->team ? 0x00B01818 : COLOR_BLACK);
        p = 0; b[0] = 0; anhaengen(b, &p, "Leben "); zahl_an(b, &p, e->hp); anhaengen(b, &p, "/"); zahl_an(b, &p, RK_ST[e->kind].hp);
        gfx_draw_text(win, tx, ty + 16, b, COLOR_BLACK);
        if (e->kind == K_ACU && W->stufe[e->team][RF_SCHILD]) {
            p = 0; b[0] = 0; anhaengen(b, &p, "Schild "); zahl_an(b, &p, W->schild[e->team]);
            gfx_draw_text(win, tx, ty + 48, b, 0x00104890);
        }
        if (RK_IST_BAU(e->kind) && !rk_fertig(e)) {
            p = 0; b[0] = 0; anhaengen(b, &p, "Im Bau "); zahl_an(b, &p, (int)((int64_t)e->prog * 100 / RK_BRAUCH(e->kind))); anhaengen(b, &p, "%");
            gfx_draw_text(win, tx, ty + 32, b, COLOR_BLACK);
        } else if (e->team == 0 && RK_IST_BAU(e->kind) && rk_menue_n(e->kind) > 0) {
            if (e->qn) {
                gfx_draw_text(win, tx, ty + 32, RK_NAME[e->q[0]], COLOR_BLACK);
                p = 0; b[0] = 0; zahl_an(b, &p, (int)((int64_t)e->uprog * 100 / RK_BRAUCH(e->q[0]))); anhaengen(b, &p, "%  +"); zahl_an(b, &p, e->qn - 1);
                gfx_draw_text(win, tx, ty + 48, b, COLOR_BLACK);
            } else gfx_draw_text(win, tx, ty + 32, "Leerlauf", COLOR_DARK_GREY);
        } else if (e->team == 0 && e->kind == K_MEX) gfx_draw_text(win, tx, ty + 32, "Masse +2 pro s", COLOR_BLACK);
        else if (e->team == 0 && e->kind == K_KRAFT) gfx_draw_text(win, tx, ty + 32, "Energie +25 pro s", COLOR_BLACK);
        else if (e->team == 0 && e->cmd == C_BAU) gfx_draw_text(win, tx, ty + 32, e->baut ? "Baut" : "Geht zur Baustelle", COLOR_BLACK);
    } else {
        int zaehl[K_N]; for (int k = 0; k < K_N; k++) zaehl[k] = 0;
        for (int i = 0; i < n; i++) zaehl[W->e[ids[i]].kind]++;
        p = 0; b[0] = 0; zahl_an(b, &p, n); anhaengen(b, &p, " ausgewaehlt");
        gfx_draw_text(win, tx, ty, b, COLOR_BLACK);
        int zl = 1;
        for (int k = 0; k < K_N && zl < 6; k++) if (zaehl[k]) {
            p = 0; b[0] = 0; zahl_an(b, &p, zaehl[k]); anhaengen(b, &p, "x");
            gfx_draw_text(win, tx, ty + zl * 16, b, COLOR_BLACK);
            gfx_draw_text(win, tx + (p + 1) * 8, ty + zl * 16, RK_KURZ[k], COLOR_BLACK); zl++;   /* Name einzeln: so wird er uebersetzt */
        }
    }
    /* Knoepfe: Forschung oder Bauen/Produzieren */
    wg_fenster_setzen(win);
    if (forsch_an) {
        for (int i = 0; i < RF_N; i++) {
            int bx = btn_x(i), by = y0 + btn_y(i), st = W->stufe[0][i];
            int geht = st < 2 && W->fpunkte[0] >= RF_KOSTEN[st];
            wg_knopf(bx, by, BTN_W, BTN_H, "", 0, geht);
            b[0] = (char)('1' + i); b[1] = 0;
            gfx_draw_text(win, bx + 4, by + 5, b, COLOR_BLACK);
            gfx_draw_text(win, bx + 20, by + 5, RF_NAME[i], geht ? COLOR_BLACK : COLOR_DARK_GREY);
            if (st >= 2) gfx_draw_text(win, bx + 4, by + 24, "fertig", 0x00206020);
            else { p = 0; b[0] = 0; zahl_an(b, &p, st); anhaengen(b, &p, "/2   "); zahl_an(b, &p, RF_KOSTEN[st]); anhaengen(b, &p, " P"); gfx_draw_text(win, bx + 4, by + 24, b, 0x00404040); }
        }
        return;
    }
    int art = panel_art(), k = sel_menue_kind();
    if (!art) return;
    for (int i = 0; i < rk_menue_n(k) && i < 6; i++) {
        int was = rk_menue(k, i), bx = btn_x(i), by = y0 + btn_y(i);
        wg_knopf(bx, by, BTN_W, BTN_H, "", art == 1 && plac == was, 1);
        p = 0; b[0] = 0;
        if (art == 2) {
            int q = 0; for (int j = 0; j < n; j++) if (W->e[ids[j]].kind == k) for (int z = 0; z < W->e[ids[j]].qn; z++) if (W->e[ids[j]].q[z] == was) q++;
            if (q) { anhaengen(b, &p, "x"); zahl_an(b, &p, q); }
        }
        gfx_draw_text(win, bx + 4, by + 5, (const char[]){ (char)('1' + i), 0 }, COLOR_BLACK);
        gfx_draw_text(win, bx + 20, by + 5, RK_KURZ[was], COLOR_BLACK);   /* Name einzeln: so wird er uebersetzt */
        if (p) gfx_draw_text(win, bx + 20 + 7 * 8, by + 5, b, COLOR_BLACK);   /* "xN" bestellt */
        p = 0; b[0] = 'M'; p = 1; zahl_an(b, &p, RK_ST[was].kost_m); anhaengen(b, &p, " E"); zahl_an(b, &p, RK_ST[was].kost_e);
        gfx_draw_text(win, bx + 4, by + 24, b, 0x00404040);
    }
}

static void zeichne_hud_text(void) {
    char b[64]; int p;
    p = 0; b[0] = 0; anhaengen(b, &p, "Masse "); zahl_an(b, &p, W->stock_m[0] / 256); anhaengen(b, &p, " +"); zahl_an(b, &p, W->sek_im[0]); anhaengen(b, &p, "/-"); zahl_an(b, &p, W->sek_um[0]);
    gfx_draw_text(win, 4, LH + 1, b, 0x0070FF70);
    p = 0; b[0] = 0; anhaengen(b, &p, "Energie "); zahl_an(b, &p, W->stock_e[0] / 256); anhaengen(b, &p, " +"); zahl_an(b, &p, W->sek_ie[0]); anhaengen(b, &p, "/-"); zahl_an(b, &p, W->sek_ue[0]);
    gfx_draw_text(win, 180, LH + 1, b, 0x00FFE060);
    p = 0; b[0] = 0; anhaengen(b, &p, "Forschung "); zahl_an(b, &p, W->fpunkte[0]);
    gfx_draw_text(win, 392, LH + 1, b, 0x0080D0FF);
    p = 0; b[0] = 0; zahl_an(b, &p, W->pop[0]); anhaengen(b, &p, "/"); zahl_an(b, &p, RK_LIMIT); anhaengen(b, &p, " ");
    char z[16]; zeit_text(z, (int)(W->t / RK_HZ)); anhaengen(b, &p, z);
    gfx_draw_text(win, VW - 8 * p - 6, LH + 1, b, 0x00FFFFFF);
    if (meldung_t > 0) sp_mitte(win, VW / 2, LH + HUD + 4, meldung, 0x00FFD060);
    if (plac >= 0) sp_mitte(win, VW / 2, LH + VH - 18, "Bauplatz waehlen: Klick oder Enter, Esc bricht ab", 0x00FFFFFF);
    else if (amode) sp_mitte(win, VW / 2, LH + VH - 18, "Angriffsbewegung: Ziel anklicken / Enter", 0x00FFFFFF);
    if (pause_an) sp_mitte(win, VW / 2, LH + 120, "PAUSE", 0x00FFFFFF);
}

static void zeile(int y, const char* s, uint32_t c) { sp_mitte(win, VW / 2, LH + y, s, c); }
static void zeichne_menue(void) {
    static const uint32_t FARB[3] = { 0x0060D060, 0x00E0C040, 0x00E05050 };
    /* Schmuck: eine kleine Truppe in 3D */
    for (int y = 0; y < VH; y++) rect(0, y, VW, 1, d3_mix(0x101A2C, 0x30486E, y * 256 / VH));
    for (int i = 0; i < VW * VH; i++) zb[i] = 0.0f;
    d3_nebel_ab = 4000; d3_nebel_bis = 5000;
    d3_kam_setzen(&KAM, 0, 4.2f, 9.0f, 0, 1.9f, 0, BRENN);
    for (int i = -3; i <= 3; i++) {
        if (i == 0) laeufer(0, 0.4f, 2, 1.7f, 0x3E86FF, 0x16337A, 0);
        else {
            float x = (float)i * 1.25f;
            kasten_r(x, 0, 2, -0.34f, 0.34f, 0, 0.17f, -0.28f, 0.28f, 0x00303438);
            kasten_r(x, 0, 2, -0.16f, 0.12f, 0.17f, 0.4f, -0.16f, 0.16f, 0x3E86FF);
            kasten_r(x, 0, 2, 0.12f, 0.5f, 0.27f, 0.33f, -0.03f, 0.03f, 0x00D8D8E0);
        }
    }
    gfx_blit(win, 0, LH, VW, VH, vp);
    for (int dx = 0; dx < 2; dx++) sp_mitte(win, VW / 2 + dx, LH + 16, "K O M M A N D A N T   3 D", 0x00FFE24A);
    zeile(40, "Basis bauen, forschen, den gegnerischen Kommandanten besiegen", 0x00C8D8F0);
    for (int i = 0; i < 3; i++) {
        int y = LH + 66 + i * 40;
        gfx_fill_rect(win, 130, y, 380, 34, i == msel ? 0x00506EAA : 0x00203050);
        gfx_draw_rect(win, 130, y, 380, 34, i == msel ? COLOR_WHITE : 0x00506080);
        gfx_fill_rect(win, 134, y + 4, 6, 26, FARB[i]);
        char b[16]; b[0] = (char)('1' + i); b[1] = 0;
        gfx_draw_text(win, 148, y + 5, b, COLOR_WHITE);
        gfx_draw_text(win, 168, y + 5, RK_SZEN_NAME[i], COLOR_WHITE);
        char r[40]; int p = 0; r[0] = 0;
        if (best[i]) { anhaengen(r, &p, "Bestzeit "); char z[16]; zeit_text(z, best[i]); anhaengen(r, &p, z); } else anhaengen(r, &p, "noch kein Sieg");
        gfx_draw_text(win, 168, y + 19, r, 0x00B0C0E0);
    }
    gfx_fill_rect(win, 0, LH + VH, VW, PHH, COLOR_GREY);
    gfx_draw_line(win, 0, LH + VH, VW - 1, LH + VH, COLOR_WHITE);
    sp_mitte(win, VW / 2, LH + VH + 12, "Masse: Extraktoren auf orangen Punkten.  Energie: Kraftwerke.", COLOR_BLACK);
    sp_mitte(win, VW / 2, LH + VH + 32, "Forschungspunkte kommen mit der Zeit und je zwei Abschuessen.", COLOR_BLACK);
    sp_mitte(win, VW / 2, LH + VH + 52, "Pfeil hoch/runter: Szenario    Leertaste oder Enter: Start", COLOR_BLACK);
    sp_mitte(win, VW / 2, LH + VH + 72, "H: Hilfe", COLOR_DARK_GREY);
}

static void zeichne_hilfe(void) {
    static const char* const H[] = {
        "Verlierst du den Kommandanten, ist das Spiel verloren.",
        "Links: waehlen oder Rahmen ziehen (Doppelklick: alle gleichen).",
        "Rechts: bewegen, angreifen, helfen; Fabrik: Sammelpunkt.",
        "Kommandant oder Ingenieur waehlen: 1-6 baut Gebaeude.",
        "Fabrik waehlen: 1-4 bestellt Einheiten, Rechtsklick nimmt zurueck.",
        "Q: Forschung (Waffen, Panzerung, Antrieb, Wirtschaft, Schild).",
        "Mausrad oder + und -: Zoom. K: ganze Karte und zurueck.",
        "Pfeiltasten oder Fensterrand (R): Bild bewegen. Kleine Karte: springen.",
        "C: Kommandant, A: Armee, E: Ingenieur, F: Fabrik, U: naechste.",
        "S: Stopp, G: Angriffsbewegung, X: Auftrag abbrechen.",
        "P: Pause, T: Tempo, N: neu, M: Menue, F9: Ton.",
    };
    int w = 600, h = 34 + 11 * 18, x = (VW - w) / 2, y = LH + (VH - h) / 2;
    gfx_fill_rect(win, x, y, w, h, COLOR_GREY);
    gfx_draw_bevel(win, x, y, w, h, 1);
    gfx_fill_rect(win, x + 3, y + 3, w - 6, 18, 0x00000080);
    gfx_draw_text(win, x + 8, y + 4, "Kommandant 3D - Hilfe (H oder Klick: schliessen)", COLOR_WHITE);
    for (int i = 0; i < 11; i++) gfx_draw_text(win, x + 10, y + 28 + i * 18, H[i], COLOR_BLACK);
}

static void zeichne_ende_overlay(void) {
    int sieg = W->ende == 1;
    gfx_fill_rect(win, 150, LH + 80, 340, 120, 0x00101828);
    gfx_draw_rect(win, 150, LH + 80, 340, 120, sieg ? 0x0060FF60 : 0x00FF6060);
    for (int dx = 0; dx < 2; dx++) sp_mitte(win, VW / 2 + dx, LH + 96, sieg ? "SIEG!" : "NIEDERLAGE", sieg ? 0x0060FF60 : 0x00FF6060);
    char b[64]; int p = 0; b[0] = 0; anhaengen(b, &p, "Zeit "); char z[16]; zeit_text(z, (int)(W->t / RK_HZ)); anhaengen(b, &p, z);
    sp_mitte(win, VW / 2, LH + 122, b, COLOR_WHITE);
    if (sieg && ende_neu_rekord) sp_mitte(win, VW / 2, LH + 140, "Neue Bestzeit!", 0x00FFE24A);
    sp_mitte(win, VW / 2, LH + 164, "N: nochmal    Leertaste: Menue", COLOR_WHITE);
}

/* Systemzeiger (die vorhandenen aus Systemsteuerung -> Maus) je nach dem, was ein Klick dort taete */
static void zeiger_melden(void) {
    if (hilfe) return;
    if (modus == M_MENU) { zeiger_bereich(130, LH + 66, 380, 3 * 40 - 6, ZG_HAND); return; }
    if (modus != M_PLAY) return;
    int form = ZG_PFEIL, vy = my - LH;
    if (plac >= 0) { int tx, ty; form = bauplatz(&tx, &ty) > 0 ? ZG_FADENKREUZ : ZG_VERBOTEN; }
    else if (amode || drag) form = ZG_FADENKREUZ;
    else if (mx >= 0 && vy >= HUD && vy < VH) {
        int i = ent_am_schirm(mx, vy), ids[RK_MAXE], n = nsel_ids(ids, 1), kampf = 0;
        for (int k = 0; k < n; k++) if (RK_ST[W->e[ids[k]].kind].schaden) kampf = 1;
        if (i >= 0 && W->e[i].team == 0) form = ZG_HAND;
        else if (i >= 0) form = kampf ? ZG_FADENKREUZ : ZG_HAND;
        else if (n) form = ZG_ALTERNATIV;
    }
    zeiger_bereich(0, LH, VW, VH, form);
    zeiger_bereich(2, LH + VH + 2, RK_W, RK_H, ZG_HAND);
    if (forsch_an || panel_art()) {
        int anz = forsch_an ? RF_N : rk_menue_n(sel_menue_kind());
        for (int i = 0; i < anz && i < 6; i++) zeiger_bereich(btn_x(i), LH + VH + btn_y(i), BTN_W, BTN_H, ZG_HAND);
    }
}

static void zeichnen(void) {
    rahmen_nr++;
    wg_fenster_setzen(win);
    zeiger_melden();
    if (modus == M_MENU) zeichne_menue();
    else {
        zeichne_karte();
        /* den Kopfstreifen nicht mit ueberschreiben: sonst flimmert die Schrift */
        gfx_blit(win, 0, LH + HUD, VW, VH - HUD, vp + HUD * VW);
        gfx_fill_rect(win, 0, LH, VW, HUD, 0x000E131C);
        zeichne_hud_text();
        zeichne_panel();
        if (modus == M_ENDE) zeichne_ende_overlay();
    }
    if (hilfe) zeichne_hilfe();
    leiste_zeichnen(win, K, LK_N(K), VW);
    gfx_flush();
}

/* ───────── Maus ───────── */
static void minikarte_klick(int x, int y, int rechts) {
    int tx = x - 2, ty = y - 2;
    if (tx < 0) tx = 0; if (ty < 0) ty = 0; if (tx >= RK_W) tx = RK_W - 1; if (ty >= RK_H) ty = RK_H - 1;
    if (rechts) befehl_an(tx * 256 + 128, ty * 256 + 128);
    else zentrieren(tx * 256 + 128, ty * 256 + 128);
}
static int knopf_bei(int x, int y) {
    for (int i = 0; i < 6; i++) if (x >= btn_x(i) && x < btn_x(i) + BTN_W && y >= btn_y(i) && y < btn_y(i) + BTN_H) return i;
    return -1;
}
static void klick(int x, int y) {
    { int c, m; if (leiste_klick(K, LK_N(K), VW, x, y, &c, &m)) { taste(c, m); return; } }
    if (y < LH) return;
    y -= LH;
    if (hilfe) { hilfe = 0; dirty = 1; return; }
    if (modus == M_MENU) {
        for (int i = 0; i < 3; i++) if (x >= 130 && x < 510 && y >= 66 + i * 40 && y < 66 + i * 40 + 34) { spiel_starten(i); return; }
        return;
    }
    if (modus == M_ENDE) { modus = M_MENU; msel = szen; dirty = 1; return; }
    zeiger = 1; mx = x; my = y + LH;
    if (y < VH) {
        if (y < HUD) return;
        if (plac >= 0 || amode) {
            verbraucht = 1;
            int32_t wx, wy;
            if (!welt_bei(x, y, &wx, &wy)) return;
            if (plac >= 0) bau_platzieren(wx, wy); else befehl_an(wx, wy);
            return;
        }
        drag = 1; drag_x0 = x; drag_y0 = y; drag_bewegt = 0;
        return;
    }
    y -= VH;
    if (x >= 2 && x < 2 + RK_W && y >= 2 && y < 2 + RK_H) { mm_drag = 1; minikarte_klick(x, y, 0); return; }
    int i = knopf_bei(x, y);
    if (i >= 0) { if (forsch_an) { if (i < RF_N) forschen(i); } else panel_taste(i, 0); dirty = 1; }
}
static void rklick(int x, int y) {
    if (modus != M_PLAY || y < LH || hilfe) return;
    y -= LH; zeiger = 1; mx = x; my = y + LH;
    if (y < VH) {
        if (y < HUD) return;
        if (plac >= 0 || amode) { plac = -1; amode = 0; dirty = 1; return; }
        int32_t wx, wy;
        int i = ent_am_schirm(x, y);
        if (i >= 0) befehl_an(W->e[i].x, W->e[i].y);
        else if (welt_bei(x, y, &wx, &wy)) befehl_an(wx, wy);
        return;
    }
    y -= VH;
    if (x >= 2 && x < 2 + RK_W && y >= 2 && y < 2 + RK_H) { minikarte_klick(x, y, 1); return; }
    int i = knopf_bei(x, y);
    if (i >= 0 && !forsch_an) panel_taste(i, 1);
}
static void drag_ende(void) {
    if (!drag) return;
    drag = 0;
    if (drag_bewegt) auswahl_rahmen(drag_x0, drag_y0, mx, my - LH);
    else auswahl_klick(drag_x0, drag_y0);
}
static void bewegt(int x, int y) {
    mx = x; my = y;
    int vy = y - LH;
    dirty = 1;
    if (modus != M_PLAY) return;
    if (vy >= HUD && vy < VH) zeiger = 1;
    if (mm_drag) {
        if (mouse_left_held()) minikarte_klick(x, vy - VH, 0);
        else mm_drag = 0;
    }
    if (drag) { if (rk_abs(x - drag_x0) + rk_abs(vy - drag_y0) > 5) drag_bewegt = 1; }
    else if (mouse_left_held() && !verbraucht && !mm_drag && plac < 0 && !amode && vy >= HUD && vy < VH && zeiger) {
        drag = 1; drag_x0 = x; drag_y0 = vy; drag_bewegt = 1;
    }
}

/* ───────── Hauptschleife ───────── */
void _start(void) {
    LH = leiste_hoehe(K, LK_N(K), VW);
    win = win_create("Kommandant 3D", 40, 4, VW + 6, LH + VH + PHH + 24);
    if (win < 0) sys_exit();
    win_capture_rightclick(win);
    vp = (uint32_t*)sys_alloc(((uint64_t)VW * VH * 4 + 4095) / 4096);
    zb = (float*)sys_alloc(((uint64_t)VW * VH * 4 + 4095) / 4096);
    W = (rk_welt_t*)sys_alloc(((uint64_t)sizeof(rk_welt_t) + 4095) / 4096);
    if (!vp || !zb || !W) { win_destroy(win); sys_exit(); }
    BILD.vp = vp; BILD.zb = zb; BILD.vw = VW; BILD.vh = VH;
    sp_seed();
    for (int i = 0; i < 3; i++) best[i] = sp_hi_laden(HI_NAME[i]);
    rk_neues_spiel(W, 0);
    kamera();
    { static char arg[264]; if (start_arg(arg, sizeof arg) > 0 && stand_ext(arg)) stand_laden(arg); }
    struct event e;
    int laeuft = 1;
    uint64_t gezeichnet = 0;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) { laeuft = 0; break; }
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_RKLICK) rklick(e.param1, e.param2);
            else if (e.type == EVT_MOVE) bewegt(e.param1, e.param2);
            else if (e.type == EVT_SCROLL && modus == M_PLAY) zoomen(e.param1 > 0 ? 1 : -1);
        }
        if (!laeuft) break;
        if (drag && !mouse_left_held()) drag_ende();
        if (mm_drag && !mouse_left_held()) mm_drag = 0;
        if (!mouse_left_held()) verbraucht = 0;
        if (modus == M_PLAY) {
            uint64_t jetzt = sys_get_ticks();
            if (pause_an || hilfe) sim_letzte = jetzt;
            else {
                /* Bildlauf am Rand (nur wenn die Maus aktiv in der Karte ist) */
                if (rand_an && zeiger && !drag && mx >= 0 && jetzt - gezeichnet >= 5) {
                    int vy = my - LH; float dx = 0, dz = 0, s = kweit * 0.04f;
                    if (vy >= 0 && vy < VH) {
                        if (mx < 4) dx = -s; else if (mx >= VW - 4) dx = s;
                        if (vy < HUD + 4) dz = -s; else if (vy >= VH - 4) dz = s;
                    }
                    if (dx != 0 || dz != 0) { kx += dx; kz += dz; kamera_klemmen(); dirty = 1; }
                }
                sim_acc += (int)(jetzt - sim_letzte) * tempo; sim_letzte = jetzt;
                int n = 0;
                while (sim_acc >= 5 && n < 6) { rk_schritt(W); sim_acc -= 5; n++; dirty = 1; }
                if (sim_acc > 60) sim_acc = 0;
                if (n) {
                    marke_t -= marke_t > n ? n : marke_t; meldung_t -= meldung_t > n ? n : meldung_t;
                    ende_pruefen();
                }
            }
        }
        /* hoechstens 25 Bilder je Sekunde (100 Takte je Sekunde) */
        if (dirty && sys_get_ticks() - gezeichnet >= 4) { gezeichnet = sys_get_ticks(); zeichnen(); dirty = 0; }
        sys_sleep(10);
    }
    win_destroy(win);
    sys_exit();
}
