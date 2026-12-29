/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* kommandant.c — Kommandant fuer Win95OS: Echtzeitstrategie mit fliessender Wirtschaft.
 * Base bauen (Masse + Energie), Fabriken, Land-/Luft-/Experimentaleinheiten, KI-Gegner; Ziel: gegnerischen
 * Kommandanten (ACU) ausschalten. Spielregeln/KI: userlib/rtskern.h (am PC geprueft, tools/rts_test.c).
 * Bedienung: Maus (Links: waehlen/Rahmen, Rechts: Befehl, Rad: Zoom) ODER nur Tastatur (Pfeile = Bild,
 * Enter = Befehl/Bauen in Bildmitte, siehe Knopfleiste: jede Taste gibt es auch als Knopf).
 * Gezeichnet wird in einen Zwischenpuffer (Karte), der mit EINEM Aufruf ins Fenster kopiert wird. */
#include "spiel.h"
#include "widgets.h"
#include "framebuffer_user.h"
#include "leiste.h"
#include "rtskern.h"
#include "spielton.h"
#include "spielstand.h"

#define VW 560                       /* Kartenansicht (Pixel) */
#define VH 300
#define PHH 100                      /* Bedienfeld unten */
#define KLIENT_B VW
#define HUD 16

enum { M_MENU, M_PLAY, M_ENDE };
static const int PPT[3] = { 16, 12, 8 };

static int win, LH;
static uint32_t* vp;
static uint32_t mm[RK_N];
static uint32_t mm_ter[RK_N];
static rk_welt_t* W;
static uint8_t sel[RK_MAXE];
static int modus = M_MENU, szen = 0, msel = 0, pause_an = 0, tempo = 1, rand_an = 1, dirty = 1;
static int camx, camy, zi = 0;
static int mx = -1, my = -1, zeiger = 0;          /* letzte Mausposition (Fenster), zeiger = Maus in der Karte aktiv */
static int plac = -1, amode = 0;                  /* Bauplatzwahl / Angriffsbewegung */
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

static const char* HI_NAME[3] = { "KMD1", "KMD2", "KMD3" };

#define TEAM_FARBE(t) ((t) == 0 ? 0x3E86FF : 0xFF4545)
#define TEAM_DUNKEL(t) ((t) == 0 ? 0x16337A : 0x7A1A1A)

/* ───────── Zeichenhilfen (Zwischenpuffer) ───────── */
static inline void pxl(int x, int y, uint32_t c) { if ((unsigned)x < VW && (unsigned)y < VH) vp[y * VW + x] = c; }
static void rect(int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > VW) w = VW - x;
    if (y + h > VH) h = VH - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) { uint32_t* z = vp + (y + j) * VW + x; for (int i = 0; i < w; i++) z[i] = c; }
}
static uint32_t mix(uint32_t a, uint32_t b, int t) {      /* t = 0..256 */
    int r = (int)(((a >> 16) & 255) * (256 - t) + ((b >> 16) & 255) * t) >> 8;
    int g = (int)(((a >> 8) & 255) * (256 - t) + ((b >> 8) & 255) * t) >> 8;
    int bl = (int)((a & 255) * (256 - t) + (b & 255) * t) >> 8;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}
static void rect_a(int x, int y, int w, int h, uint32_t c, int a) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > VW) w = VW - x;
    if (y + h > VH) h = VH - y;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) { uint32_t* p = vp + (y + j) * VW + x + i; *p = mix(*p, c, a); }
}
static void rahmen(int x, int y, int w, int h, uint32_t c) {
    rect(x, y, w, 1, c); rect(x, y + h - 1, w, 1, c); rect(x, y, 1, h, c); rect(x + w - 1, y, 1, h, c);
}
static void linie(int x0, int y0, int x1, int y1, uint32_t c) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;   /* dy negativ */
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy, n = 0;
    for (;;) {
        pxl(x0, y0, c);
        if ((x0 == x1 && y0 == y1) || ++n > 2000) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}
static void kreis(int cx, int cy, int r, uint32_t c) {
    for (int dy = -r; dy <= r; dy++) {
        int d = rk_isqrt((uint32_t)(r * r - dy * dy + r));
        rect(cx - d, cy + dy, 2 * d + 1, 1, c);
    }
}
static void ring(int cx, int cy, int r, uint32_t c) {
    int x = r, y = 0, e = 1 - r;
    while (x >= y) {
        pxl(cx + x, cy + y, c); pxl(cx - x, cy + y, c); pxl(cx + x, cy - y, c); pxl(cx - x, cy - y, c);
        pxl(cx + y, cy + x, c); pxl(cx - y, cy + x, c); pxl(cx + y, cy - x, c); pxl(cx - y, cy - x, c);
        y++;
        if (e < 0) e += 2 * y + 1; else { x--; e += 2 * (y - x) + 1; }
    }
}

/* ───────── Kamera ───────── */
static inline int ppt(void) { return PPT[zi]; }
static inline int sxw(int32_t wx) { return (int)(((int64_t)(wx - camx) * ppt()) >> 8); }
static inline int syw(int32_t wy) { return (int)(((int64_t)(wy - camy) * ppt()) >> 8); }
static inline int32_t wxs(int sx) { return camx + sx * 256 / ppt(); }
static inline int32_t wys(int sy) { return camy + sy * 256 / ppt(); }
static void kamera_klemmen(void) {
    int maxx = RK_W * 256 - VW * 256 / ppt(), maxy = RK_H * 256 - (VH - HUD) * 256 / ppt();
    if (maxx < 0) maxx = 0; if (maxy < 0) maxy = 0;
    if (camx > maxx) camx = maxx; if (camx < 0) camx = 0;
    if (camy > maxy) camy = maxy; if (camy < 0) camy = 0;
}
static void zentrieren(int32_t x, int32_t y) {
    camx = x - VW * 128 / ppt(); camy = y - (VH + HUD) * 128 / ppt();
    kamera_klemmen(); dirty = 1;
}
static void zoomen(int d) {
    int32_t cx = wxs(VW / 2), cy = wys(VH / 2);
    zi += d; if (zi < 0) zi = 0; if (zi > 2) zi = 2;
    zentrieren(cx, cy);
}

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
        int sx = sxw(e->x), sy = syw(e->y);
        if (sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1) { sel[i] = 1; n++; }
    }
    if (n == 0)
        for (int i = 0; i < RK_MAXE; i++) {
            const rk_ent_t* e = &W->e[i];
            if (!e->used || e->team != 0 || rk_beweglich(e->kind)) continue;
            int sx = sxw(e->x), sy = syw(e->y);
            if (sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1) sel[i] = 1;
        }
    dirty = 1;
}

static void auswahl_klick(int sx, int sy) {
    int i = ent_bei(wxs(sx), wys(sy), 0);
    sel_leeren();
    if (i >= 0) {
        sel[i] = 1;
        uint64_t jetzt = sys_get_ticks();
        if (i == letzter_ent || (letzter_ent >= 0 && W->e[letzter_ent].used && W->e[letzter_ent].kind == W->e[i].kind && W->e[i].team == 0 && jetzt - letzter_klick < 45 && rk_beweglich(W->e[i].kind))) {
            if (jetzt - letzter_klick < 45 && W->e[i].team == 0 && rk_beweglich(W->e[i].kind)) {
                for (int j = 0; j < RK_MAXE; j++) {
                    const rk_ent_t* e = &W->e[j];
                    if (e->used && e->team == 0 && e->kind == W->e[i].kind) {
                        int px = sxw(e->x), py = syw(e->y);
                        if (px >= 0 && px < VW && py >= HUD && py < VH) sel[j] = 1;
                    }
                }
            }
        }
        letzter_klick = jetzt; letzter_ent = i;
    } else letzter_ent = -1;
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
    int sx = zeiger ? mx : VW / 2, sy = zeiger ? my - LH : (VH + HUD) / 2;
    int32_t x = wxs(sx), y = wys(sy);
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
    sel_leeren(); plac = -1; amode = 0; pause_an = 0; ende_neu_rekord = 0; marke_t = 0; letzter_ent = -1;
    cyc_ing = cyc_fab = cyc_all = 0;
    for (int y = 0; y < RK_H; y++) for (int x = 0; x < RK_W; x++) {
        uint32_t c = W->ter[y][x] == T_GRAS ? 0x3F7A3A : (W->ter[y][x] == T_FELS ? 0x777780 : 0x2A5C9E);
        mm_ter[y * RK_W + x] = c;
    }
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
typedef struct { int szen, camx, camy, zi, tempo; } stand_t;
static void stand_speichern(void) {
    char p[260];
    if (!(modus == M_PLAY)) { spst_melden(win, KLIENT_B, LH + VH + PHH, "Es laeuft kein Spiel."); dirty_setzen(); return; }
    int r = spst_waehlen(win, KLIENT_B, LH + VH + PHH, 1, "KMS", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) {
        stand_t z; z.szen = szen; z.camx = camx; z.camy = camy; z.zi = zi; z.tempo = tempo;
        if (spst_schreiben(p, "KMS1", W, sizeof *W, &z, sizeof z) == 0) stand_ok("Spielstand gespeichert.");
        else spst_melden(win, KLIENT_B, LH + VH + PHH, "Speichern nicht moeglich.");
    }
    stand_weiter(); dirty_setzen();
}
static void stand_laden(const char* p) {
    stand_t z;
    int r = spst_lesen(p, "KMS1", W, sizeof *W, &z, sizeof z);
    if (r != SPST_OK) spst_melden(win, KLIENT_B, LH + VH + PHH, spst_text(r));
    else {
        szen = z.szen % 3; msel = szen; camx = z.camx; camy = z.camy; zi = z.zi; tempo = z.tempo >= 1 && z.tempo <= 3 ? z.tempo : 1; tempo_txt[6] = (char)('0' + tempo);
        sel_leeren(); plac = -1; amode = 0; ende_neu_rekord = 0; marke_t = 0; letzter_ent = -1; cyc_ing = cyc_fab = cyc_all = 0;
        for (int y = 0; y < RK_H; y++) for (int x = 0; x < RK_W; x++)
            mm_ter[y * RK_W + x] = W->ter[y][x] == T_GRAS ? 0x3F7A3A : (W->ter[y][x] == T_FELS ? 0x777780 : 0x2A5C9E);
        modus = M_PLAY; pause_an = 1; kamera_klemmen();
        stand_ok("Spielstand geladen. Das Spiel ist angehalten.");
    }
    stand_weiter(); dirty_setzen();
}
static void stand_waehlen_laden(void) {
    char p[260];
    int r = spst_waehlen(win, KLIENT_B, LH + VH + PHH, 0, "KMS", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) stand_laden(p);
    else { stand_weiter(); dirty_setzen(); }
}
static int stand_ext(const char* p) {
    int n = 0; while (p[n]) n++;
    const char* e = ".KMS";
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
    if (c >= '1' && c <= '6') { panel_taste(c - '1', 0); return; }
    switch (c) {
        case 'n': spiel_starten(szen); return;
        case 'p': pause_an = !pause_an; dirty = 1; return;
        case 'm': modus = M_MENU; msel = szen; dirty = 1; return;
        case 27: if (plac >= 0 || amode) { plac = -1; amode = 0; } else if (sel_anzahl()) sel_leeren(); else { modus = M_MENU; msel = szen; } dirty = 1; return;
        case 'x': plac = -1; amode = 0; { int ids[RK_MAXE], n = nsel_ids(ids, 0); for (int i = 0; i < n; i++) if (!rk_beweglich(W->e[ids[i]].kind)) rk_fabrik_abbruch(W, ids[i]); } dirty = 1; return;
        case '+': case '=': zoomen(-1); return;
        case '-': zoomen(1); return;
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
        case KEY_LINKS: zeiger = 0; camx -= 2 * 256; kamera_klemmen(); dirty = 1; return;
        case KEY_RECHTS: zeiger = 0; camx += 2 * 256; kamera_klemmen(); dirty = 1; return;
        case KEY_HOCH: zeiger = 0; camy -= 2 * 256; kamera_klemmen(); dirty = 1; return;
        case KEY_RUNTER: zeiger = 0; camy += 2 * 256; kamera_klemmen(); dirty = 1; return;
    }
}

static int an_pause(void) { return pause_an; }
static int an_rand(void) { return rand_an; }
static int an_amode(void) { return amode; }
static lk_t K[] = {
    {"Neu", 'n', 0, 0, 0}, {"Speichern", 's', MOD_STRG, 0, 0}, {"Laden", 'o', MOD_STRG, 0, 0}, {"Pause", 'p', 0, an_pause, 0}, {"Menue", 'm', 0, 0, 0}, LK_TRENNER,
    {"Zoom+", '+', 0, 0, 0}, {"Zoom-", '-', 0, 0, 0}, {tempo_txt, 't', 0, 0, 0}, {"Rand", 'r', 0, an_rand, 0}, LK_TRENNER,
    {"ACU", 'c', 0, 0, 0}, {"Armee", 'a', 0, 0, 0}, {"Ing", 'e', 0, 0, 0}, {"Fabrik", 'f', 0, 0, 0}, {"Naechste", 'u', 0, 0, 0}, LK_TRENNER,
    {"Stopp", 's', 0, 0, 0}, {"AngBew", 'g', 0, an_amode, 0}, {"Abbruch", 'x', 0, 0, 0}, {"Befehl", 13, 0, 0, 0}, LK_TRENNER, ST_LEISTE,
};

/* ───────── Zeichnen: Karte ───────── */
static const int DX8[8] = { 4, 3, 0, -3, -4, -3, 0, 3 }, DY8[8] = { 0, 3, 4, 3, 0, -3, -4, -3 };
static uint32_t hash2(int x, int y) { uint32_t h = (uint32_t)(x * 73856093) ^ (uint32_t)(y * 19349663); h ^= h >> 13; h *= 0x5bd1e995u; return h ^ (h >> 15); }

static void zeichne_gelaende(void) {
    int p = ppt();
    int tx0 = camx >> 8, ty0 = camy >> 8;
    int ox = -(int)(((int64_t)(camx & 255) * p) >> 8), oy = -(int)(((int64_t)(camy & 255) * p) >> 8) + 0;
    int nx = VW / p + 2, ny = (VH) / p + 2;
    rect(0, 0, VW, VH, 0x10141C);
    for (int j = 0; j < ny; j++) for (int i = 0; i < nx; i++) {
        int tx = tx0 + i, ty = ty0 + j;
        int px = ox + i * p, py = oy + j * p;
        if ((unsigned)tx >= RK_W || (unsigned)ty >= RK_H) continue;
        uint32_t h = hash2(tx, ty), c;
        switch (W->ter[ty][tx]) {
            case T_FELS: c = mix(0x6C6C75, 0x8A8A94, (int)(h & 63) * 2); break;
            case T_WASSER: c = mix(0x24508C, 0x3470B8, (((tx + ty) * 40 + (int)(rahmen_nr >> 2)) & 127) + 20); break;
            default: c = mix(0x376F33, 0x468A3E, (int)(h & 127)); break;
        }
        rect(px, py, p, p, c);
        if (W->ter[ty][tx] == T_FELS && p >= 12) { rect(px + 2, py + 2, p - 6, 2, 0xA4A4AE); rect(px + 3, py + p - 4, p - 5, 2, 0x4C4C54); }
        if (W->ter[ty][tx] == T_GRAS && (h & 0x1F0) == 0x40) rect(px + p / 2, py + p / 2, 2, 2, 0x2E5C2A);
    }
    for (int s = 0; s < W->nspot; s++) {
        if (W->sent[s] >= 0) continue;
        int px = sxw(W->sx[s] * 256 + 128), py = syw(W->sy[s] * 256 + 128), r = p / 2 - 1;
        kreis(px, py, r, 0x5A3A10); kreis(px, py, r - 2, 0xFFA21C);
        pxl(px - 1, py - 1, 0xFFE9A8); pxl(px, py - 1, 0xFFE9A8);
    }
}

static void zeichne_bau(int i) {
    const rk_ent_t* e = &W->e[i];
    int p = ppt(), fp = RK_ST[e->kind].fp;
    int x0 = sxw(e->x - fp * 128), y0 = syw(e->y - fp * 128), w = fp * p, h = fp * p, t = e->team;
    int cx = x0 + w / 2, cy = y0 + h / 2;
    if (x0 + w < 0 || y0 + h < HUD || x0 > VW || y0 > VH) return;
    int fertig = rk_fertig(e);
    rect(x0, y0, w, h, fertig ? mix(0x30343C, TEAM_DUNKEL(t), 110) : 0x6B5A3C);
    rahmen(x0, y0, w, h, TEAM_FARBE(t));
    if (!fertig) {
        int ph = (int)((int64_t)h * e->prog / RK_BRAUCH(e->kind));
        rect(x0 + 1, y0 + h - ph, w - 2, ph > 1 ? ph - 1 : 0, mix(0x8F7A50, TEAM_FARBE(t), 90));
        for (int k = 0; k < w + h; k += 5) linie(x0 + k, y0, x0, y0 + k, 0x4C3E26);
    } else {
        uint32_t ak = 0xF0F0F0;
        switch (e->kind) {
            case K_MEX: kreis(cx, cy, p / 2 - 2, 0xFFA21C); kreis(cx, cy, p / 4, 0x40280A); break;
            case K_KRAFT:
                linie(cx + 2, y0 + 3, cx - 2, cy, 0xFFE24A); linie(cx - 2, cy, cx + 2, cy + 1, 0xFFE24A); linie(cx + 2, cy + 1, cx - 2, y0 + h - 3, 0xFFE24A);
                linie(cx + 3, y0 + 3, cx - 1, cy, 0xFFE24A); break;
            case K_LANDF: rect(x0 + 4, y0 + 4, w - 8, h - 8, 0x50565F); rect(cx - p / 2, y0 + h - p / 2 - 2, p, p / 2 - 2, 0x14181E); rect(x0 + 4, y0 + 4, w - 8, 3, ak); break;
            case K_LUFTF: rect(x0 + 4, y0 + 4, w - 8, h - 8, 0x4C5A70); linie(cx, y0 + 5, cx, y0 + h - 6, ak); linie(x0 + 6, cy, x0 + w - 7, cy, ak); kreis(cx, cy, 3, 0xFFD24A); break;
            case K_TOR: rect(x0 + 4, y0 + 4, w - 8, h - 8, 0x3A2F58); ring(cx, cy, w / 3, 0xD08CFF); ring(cx, cy, w / 3 - 2, 0xD08CFF); kreis(cx, cy, w / 6, 0xFFE24A); break;
            case K_TURM: {
                kreis(cx, cy, p / 2 - 2, 0x55595F);
                int d = 4; if (e->at >= 0 && W->e[e->at].used) { int32_t dx = W->e[e->at].x - e->x, dy = W->e[e->at].y - e->y; rk_ent_t tmp = *e; rk_richtung(&tmp, dx, dy); d = tmp.dir; }
                linie(cx, cy, cx + DX8[d] * p / 8 * 2, cy + DY8[d] * p / 8 * 2, ak); break; }
        }
        if (e->qn > 0) { int bw = (int)((int64_t)(w - 4) * e->uprog / RK_BRAUCH(e->q[0])); rect(x0 + 2, y0 + h - 4, bw, 2, 0x60FF60); }
    }
}

static void zeichne_einheit(int i) {
    const rk_ent_t* e = &W->e[i];
    int p = ppt(), sx = sxw(e->x), sy = syw(e->y), t = e->team, k = e->kind;
    uint32_t c = TEAM_FARBE(t), d = TEAM_DUNKEL(t);
    if (sx < -20 || sx > VW + 20 || sy < HUD - 20 || sy > VH + 20) return;
    int u = p / 4; if (u < 2) u = 2;           /* Grundmass */
    int ddx = DX8[e->dir], ddy = DY8[e->dir];
    switch (k) {
        case K_ACU: rect(sx - u - 2, sy - u - 2, 2 * u + 5, 2 * u + 5, d); rect(sx - u, sy - u, 2 * u + 1, 2 * u + 1, c); rect(sx - 1, sy - 1, 3, 3, 0xFFFFFF); linie(sx, sy, sx + ddx * u / 2, sy + ddy * u / 2, 0xFFFFFF); rahmen(sx - u - 2, sy - u - 2, 2 * u + 5, 2 * u + 5, 0xFFE24A); break;
        case K_ING: rect(sx - u + 1, sy - u + 1, 2 * u - 1, 2 * u - 1, c); rahmen(sx - u + 1, sy - u + 1, 2 * u - 1, 2 * u - 1, 0xFFE24A); pxl(sx, sy, 0xFFE24A); break;
        case K_BOT: kreis(sx, sy, u, c); pxl(sx, sy, 0xFFFFFF); linie(sx, sy, sx + ddx * u / 4, sy + ddy * u / 4, 0xFFFFFF); break;
        case K_PANZER: rect(sx - u, sy - u + 1, 2 * u + 1, 2 * u - 1, d); rect(sx - u + 1, sy - u + 2, 2 * u - 1, 2 * u - 3, c); linie(sx, sy, sx + ddx * u / 2, sy + ddy * u / 2, 0xFFFFFF); break;
        case K_ART: rect(sx - u, sy - u + 1, 2 * u + 1, 2 * u - 1, d); rect(sx - u + 1, sy - u + 2, 2 * u - 1, 2 * u - 3, mix(c, 0x808080, 80)); linie(sx, sy, sx + ddx * u * 3 / 4, sy + ddy * u * 3 / 4, 0xFFC040); break;
        case K_GUNSHIP:
            rect(sx - u + 3, sy - u + 4, 2 * u, 2 * u, 0x1A3A18);                      /* Schatten */
            kreis(sx, sy, u, c); kreis(sx, sy, u / 2, d);
            if (rahmen_nr & 2) { linie(sx - u - 2, sy - u - 2, sx + u + 2, sy + u + 2, 0xEEEEEE); linie(sx - u - 2, sy + u + 2, sx + u + 2, sy - u - 2, 0xEEEEEE); }
            else { linie(sx - u - 3, sy, sx + u + 3, sy, 0xEEEEEE); linie(sx, sy - u - 3, sx, sy + u + 3, 0xEEEEEE); }
            break;
        case K_MECH: {
            int m = u * 2;
            rect(sx - m, sy - m + 2, 2 * m + 1, 2 * m - 3, d); rect(sx - m + 2, sy - m + 4, 2 * m - 3, 2 * m - 7, c);
            rect(sx - m - 2, sy - m + 5, 3, m, 0x40444C); rect(sx + m, sy - m + 5, 3, m, 0x40444C);
            kreis(sx, sy, u, 0xFFE24A); linie(sx, sy, sx + ddx * m / 3, sy + ddy * m / 3, 0xFFFFFF); linie(sx + 1, sy, sx + 1 + ddx * m / 3, sy + ddy * m / 3, 0xFFFFFF); break; }
    }
}

static void lebensbalken(int i, int immer) {
    const rk_ent_t* e = &W->e[i];
    int mh = RK_ST[e->kind].hp;
    if (!immer && e->hp >= mh) return;
    int w = rk_beweglich(e->kind) ? RK_ST[e->kind].radius * ppt() / 256 * 2 + 6 : RK_ST[e->kind].fp * ppt();
    if (w < 8) w = 8;
    int sx = sxw(e->x), sy = syw(e->y) - (rk_beweglich(e->kind) ? RK_ST[e->kind].radius * ppt() / 256 + 6 : RK_ST[e->kind].fp * ppt() / 2 + 4);
    int f = e->hp * w / mh; if (f < 1) f = 1;
    rect(sx - w / 2 - 1, sy - 1, w + 2, 4, 0x000000);
    int pr = e->hp * 100 / mh;
    rect(sx - w / 2, sy, f, 2, pr > 60 ? 0x30E030 : (pr > 30 ? 0xE8D020 : 0xE03030));
}

static void auswahlring(int i) {
    const rk_ent_t* e = &W->e[i];
    int sx = sxw(e->x), sy = syw(e->y);
    if (rk_beweglich(e->kind)) { int r = RK_ST[e->kind].radius * ppt() / 256 + 4; ring(sx, sy, r, e->team == 0 ? 0x40FF60 : 0xFF6060); }
    else { int fp = RK_ST[e->kind].fp, w = fp * ppt(); rahmen(sx - w / 2 - 2, sy - w / 2 - 2, w + 4, w + 4, e->team == 0 ? 0x40FF60 : 0xFF6060); }
}

static void zeichne_karte(void) {
    zeichne_gelaende();
    for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used && RK_IST_BAU(W->e[i].kind)) zeichne_bau(i);
    for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used && rk_beweglich(W->e[i].kind) && !RK_ST[W->e[i].kind].luft) zeichne_einheit(i);
    for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used && RK_ST[W->e[i].kind].luft) zeichne_einheit(i);
    for (int i = 0; i < RK_MAXE; i++) if (W->e[i].used) { if (sel[i]) auswahlring(i); lebensbalken(i, sel[i]); }
    /* Sammelpunkte ausgewaehlter Fabriken */
    for (int i = 0; i < RK_MAXE; i++) {
        const rk_ent_t* e = &W->e[i];
        if (sel[i] && e->used && e->team == 0 && !rk_beweglich(e->kind) && (e->rx != e->x || e->ry != e->y)) {
            linie(sxw(e->x), syw(e->y), sxw(e->rx), syw(e->ry), 0x60FF60); kreis(sxw(e->rx), syw(e->ry), 3, 0x60FF60);
        }
    }
    /* Schuesse / Explosionen */
    for (int i = 0; i < RK_NFX; i++) {
        const rk_fx_t* f = &W->fx[i];
        if (f->life <= 0) continue;
        if (f->art == 0) linie(sxw(f->x1), syw(f->y1), sxw(f->x2), syw(f->y2), f->team == 0 ? 0xA0D0FF : 0xFFB0A0);
        else { int r = (9 - f->life) * ppt() / 7 + 2; kreis(sxw(f->x1), syw(f->y1), r, f->life > 4 ? 0xFFE060 : 0xFF7A20); }
    }
    if (marke_t > 0) { int r = marke_t / 2 + 2; ring(sxw(marke_x), syw(marke_y), r, 0x70FF70); }
    /* Bauplatz-Vorschau */
    if (plac >= 0) {
        int sx = zeiger ? mx : VW / 2, sy = zeiger ? my - LH : (VH + HUD) / 2, fp = RK_ST[plac].fp, tx, ty;
        int32_t x = wxs(sx), y = wys(sy);
        if (plac == K_MEX) { int s = rk_spot_nah(W, (int)(x >> 8), (int)(y >> 8), zeiger ? 2 : 14, 1); tx = s >= 0 ? W->sx[s] : (int)(x >> 8); ty = s >= 0 ? W->sy[s] : (int)(y >> 8); }
        else { tx = (int)((x - fp * 128 + 128) >> 8); ty = (int)((y - fp * 128 + 128) >> 8); }
        int ok = rk_platz_ok(W, plac, tx, ty, 0);
        int px = sxw(tx * 256), py = syw(ty * 256), w = fp * ppt();
        rect_a(px, py, w, w, ok ? 0x30FF50 : 0xFF3030, 110); rahmen(px, py, w, w, ok ? 0x80FF90 : 0xFF8080);
        if (plac == K_TURM) ring(px + w / 2, py + w / 2, RK_ST[K_TURM].reich * ppt() / 256, 0xFFFFFF);
    }
    if (!zeiger && modus == M_PLAY) { int cx = VW / 2, cy = (VH + HUD) / 2; linie(cx - 8, cy, cx + 8, cy, 0xFFFFFF); linie(cx, cy - 8, cx, cy + 8, 0xFFFFFF); }
    if (drag && drag_bewegt) rahmen(drag_x0 < mx ? drag_x0 : mx, (drag_y0 < my - LH ? drag_y0 : my - LH), rk_abs(mx - drag_x0), rk_abs(my - LH - drag_y0), 0xFFFFFF);
    /* HUD-Streifen */
    rect(0, 0, VW, HUD, 0x0E131C); rect(0, HUD - 1, VW, 1, 0x3A4658);
}

/* ───────── Zeichnen: Bedienfeld ───────── */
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
    int x0 = camx >> 8, y0 = camy >> 8, x1 = (camx + VW * 256 / ppt()) >> 8, y1 = (camy + (VH - HUD) * 256 / ppt()) >> 8;
    if (x1 >= RK_W) x1 = RK_W - 1; if (y1 >= RK_H) y1 = RK_H - 1;
    for (int x = x0; x <= x1; x++) { mm[y0 * RK_W + x] = 0xFFFFFF; mm[y1 * RK_W + x] = 0xFFFFFF; }
    for (int y = y0; y <= y1; y++) { mm[y * RK_W + x0] = 0xFFFFFF; mm[y * RK_W + x1] = 0xFFFFFF; }
    gfx_blit(win, 2, LH + VH + 2, RK_W, RK_H, mm);
}

#define BTN_X0 284
#define BTN_W 88
#define BTN_H 46

static void zeichne_panel(void) {
    int y0 = LH + VH;
    gfx_fill_rect(win, 0, y0, VW, PHH, COLOR_GREY);
    gfx_draw_line(win, 0, y0, VW - 1, y0, COLOR_WHITE);
    gfx_draw_bevel(win, 1, y0 + 1, RK_W + 2, RK_H + 2, 0);
    minikarte();
    int ids[RK_MAXE]; int n = 0, nsel = 0;
    for (int i = 0; i < RK_MAXE; i++) if (sel[i] && W->e[i].used) { ids[n++] = i; nsel++; }
    int tx = 104, ty = y0 + 6;
    char b[96]; int p;
    if (n == 0) {
        gfx_draw_text(win, tx, ty, "Nichts ausgewaehlt", COLOR_BLACK);
        gfx_draw_text(win, tx, ty + 16, "Ziehen: Rahmen", COLOR_DARK_GREY);
        gfx_draw_text(win, tx, ty + 32, "Rechtsklick: Befehl", COLOR_DARK_GREY);
        gfx_draw_text(win, tx, ty + 48, "Rad: Zoom  Pfeile: Bild", COLOR_DARK_GREY);
        gfx_draw_text(win, tx, ty + 64, "ACU/Ing/Fabrik: Knoepfe", COLOR_DARK_GREY);
    } else if (n == 1) {
        const rk_ent_t* e = &W->e[ids[0]];
        p = 0; b[0] = 0; anhaengen(b, &p, RK_NAME[e->kind]); if (e->team) anhaengen(b, &p, " (Gegner)");
        gfx_draw_text(win, tx, ty, b, e->team ? 0x00B01818 : COLOR_BLACK);
        p = 0; b[0] = 0; anhaengen(b, &p, "Leben "); zahl_an(b, &p, e->hp); anhaengen(b, &p, "/"); zahl_an(b, &p, RK_ST[e->kind].hp);
        gfx_draw_text(win, tx, ty + 16, b, COLOR_BLACK);
        if (RK_IST_BAU(e->kind) && !rk_fertig(e)) {
            p = 0; b[0] = 0; anhaengen(b, &p, "Im Bau "); zahl_an(b, &p, (int)((int64_t)e->prog * 100 / RK_BRAUCH(e->kind))); anhaengen(b, &p, "%");
            gfx_draw_text(win, tx, ty + 32, b, COLOR_BLACK);
        } else if (e->team == 0 && rk_menue_n(e->kind) > 0 && RK_IST_BAU(e->kind)) {
            if (e->qn) {
                p = 0; b[0] = 0; anhaengen(b, &p, "Baut "); anhaengen(b, &p, RK_NAME[e->q[0]]); anhaengen(b, &p, " "); zahl_an(b, &p, (int)((int64_t)e->uprog * 100 / RK_BRAUCH(e->q[0]))); anhaengen(b, &p, "%");
                gfx_draw_text(win, tx, ty + 32, b, COLOR_BLACK);
                p = 0; b[0] = 0; anhaengen(b, &p, "Warte: ");
                for (int q = 1; q < e->qn; q++) { anhaengen(b, &p, RK_KURZ[e->q[q]]); anhaengen(b, &p, " "); }
                gfx_draw_text(win, tx, ty + 48, b, COLOR_BLACK);
            } else gfx_draw_text(win, tx, ty + 32, "Leerlauf", COLOR_DARK_GREY);
        } else if (e->team == 0 && e->kind == K_MEX) gfx_draw_text(win, tx, ty + 32, "Masse +2 pro s", COLOR_BLACK);
        else if (e->team == 0 && e->kind == K_KRAFT) gfx_draw_text(win, tx, ty + 32, "Energie +25 pro s", COLOR_BLACK);
        else if (e->team == 0 && e->cmd == C_BAU) gfx_draw_text(win, tx, ty + 32, e->baut ? "Baut" : "Geht zur Baustelle", COLOR_BLACK);
    } else {
        int zaehl[K_N]; for (int k = 0; k < K_N; k++) zaehl[k] = 0;
        for (int i = 0; i < n; i++) zaehl[W->e[ids[i]].kind]++;
        p = 0; b[0] = 0; zahl_an(b, &p, nsel); anhaengen(b, &p, " ausgewaehlt");
        gfx_draw_text(win, tx, ty, b, COLOR_BLACK);
        int zl = 1;
        for (int k = 0; k < K_N && zl < 6; k++) if (zaehl[k]) {
            p = 0; b[0] = 0; zahl_an(b, &p, zaehl[k]); anhaengen(b, &p, "x "); anhaengen(b, &p, RK_NAME[k]);
            gfx_draw_text(win, tx, ty + zl * 16, b, COLOR_BLACK); zl++;
        }
    }
    /* Knoepfe */
    int art = panel_art(), k = sel_menue_kind();
    if (art) {
        for (int i = 0; i < rk_menue_n(k) && i < 6; i++) {
            int was = rk_menue(k, i);
            int bx = BTN_X0 + (i % 3) * (BTN_W + 2), by = y0 + 4 + (i / 3) * (BTN_H + 2);
            int an = art == 1 && plac == was;
            wg_fenster_setzen(win); wg_knopf(bx, by, BTN_W, BTN_H, "", an, 1);
            p = 0; b[0] = (char)('1' + i); b[1] = ' '; b[2] = 0; p = 2; anhaengen(b, &p, RK_KURZ[was]);
            if (art == 2) {
                int q = 0; for (int j = 0; j < n; j++) if (W->e[ids[j]].kind == k) for (int z = 0; z < W->e[ids[j]].qn; z++) if (W->e[ids[j]].q[z] == was) q++;
                if (q) { anhaengen(b, &p, " x"); zahl_an(b, &p, q); }
            }
            gfx_draw_text(win, bx + 4, by + 5, b, COLOR_BLACK);
            p = 0; b[0] = 'M'; p = 1; zahl_an(b, &p, RK_ST[was].kost_m); anhaengen(b, &p, " E"); zahl_an(b, &p, RK_ST[was].kost_e);
            gfx_draw_text(win, bx + 4, by + 24, b, 0x00404040);
        }
    }
}

static void zeichne_hud_text(void) {
    char b[120]; int p;
    const int t = 0;
    p = 0; b[0] = 0; anhaengen(b, &p, "Masse "); zahl_an(b, &p, W->stock_m[t] / 256); anhaengen(b, &p, " +"); zahl_an(b, &p, W->sek_im[t]); anhaengen(b, &p, "/-"); zahl_an(b, &p, W->sek_um[t]);
    gfx_draw_text(win, 4, LH, b, 0x0070FF70);
    p = 0; b[0] = 0; anhaengen(b, &p, "Energie "); zahl_an(b, &p, W->stock_e[t] / 256); anhaengen(b, &p, " +"); zahl_an(b, &p, W->sek_ie[t]); anhaengen(b, &p, "/-"); zahl_an(b, &p, W->sek_ue[t]);
    gfx_draw_text(win, 190, LH, b, 0x00FFE060);
    p = 0; b[0] = 0; zahl_an(b, &p, W->pop[t]); anhaengen(b, &p, "/"); zahl_an(b, &p, RK_LIMIT); anhaengen(b, &p, " ");
    char z[16]; zeit_text(z, (int)(W->t / RK_HZ)); anhaengen(b, &p, z);
    gfx_draw_text(win, 440, LH, b, 0x00FFFFFF);
    if (meldung_t > 0) sp_mitte(win, VW / 2, LH + HUD + 4, meldung, 0x00FFD060);
    if (plac >= 0) { p = 0; b[0] = 0; anhaengen(b, &p, "Bauplatz: "); anhaengen(b, &p, RK_NAME[plac]); anhaengen(b, &p, " (Klick/Enter, Esc bricht ab)"); sp_mitte(win, VW / 2, LH + VH - 18, b, 0x00FFFFFF); }
    else if (amode) sp_mitte(win, VW / 2, LH + VH - 18, "Angriffsbewegung: Ziel anklicken / Enter", 0x00FFFFFF);
    if (pause_an) sp_mitte(win, VW / 2, LH + 120, "PAUSE", 0x00FFFFFF);
}

static void zeichne_menue(void) {
    for (int y = 0; y < VH; y++) rect(0, y, VW, 1, mix(0x101A2C, 0x30486E, y * 256 / VH));
    for (int i = 0; i < 40; i++) { uint32_t h = hash2(i, 7); pxl((int)(h % VW), (int)((h >> 10) % VH), 0x6E86B0); }
    /* kleine Dekoration: Panzer in Reihe */
    for (int i = 0; i < 6; i++) {
        int sx = 40 + i * 90, sy = 270;
        rect(sx - 8, sy - 6, 17, 12, 0x16337A); rect(sx - 6, sy - 4, 13, 8, 0x3E86FF); linie(sx, sy, sx + 14, sy - 2, 0xFFFFFF);
    }
    gfx_blit(win, 0, LH, VW, VH, vp);
    for (int dx = 0; dx < 2; dx++) sp_mitte(win, VW / 2 + dx, LH + 16, "K O M M A N D A N T", 0x00FFE24A);
    sp_mitte(win, VW / 2, LH + 40, "Basis bauen, Armee ausheben, Kommandanten besiegen", 0x00C8D8F0);
    static const uint32_t FARB[3] = { 0x0060D060, 0x00E0C040, 0x00E05050 };
    for (int i = 0; i < 3; i++) {
        int y = LH + 70 + i * 40;
        gfx_fill_rect(win, 90, y, 380, 34, i == msel ? 0x00506EAA : 0x00203050);
        gfx_draw_rect(win, 90, y, 380, 34, i == msel ? COLOR_WHITE : 0x00506080);
        gfx_fill_rect(win, 94, y + 4, 6, 26, FARB[i]);
        char b[16]; b[0] = (char)('1' + i); b[1] = 0;
        gfx_draw_text(win, 108, y + 5, b, COLOR_WHITE);
        gfx_draw_text(win, 128, y + 5, RK_SZEN_NAME[i], COLOR_WHITE);
        char r[40]; int p = 0; r[0] = 0;
        if (best[i]) { anhaengen(r, &p, "Bestzeit "); char z[16]; zeit_text(z, best[i]); anhaengen(r, &p, z); } else anhaengen(r, &p, "noch kein Sieg");
        gfx_draw_text(win, 128, y + 19, r, 0x00B0C0E0);
    }
    sp_mitte(win, VW / 2, LH + 196, "Linksklick: waehlen / Rahmen ziehen    Rechtsklick: Befehl", COLOR_WHITE);
    sp_mitte(win, VW / 2, LH + 212, "Mausrad: Zoom    Fensterrand oder Pfeiltasten: Bild bewegen", COLOR_WHITE);
    sp_mitte(win, VW / 2, LH + 228, "1-6: Bauen / Einheiten bestellen    Enter: Befehl in Bildmitte", COLOR_WHITE);
    sp_mitte(win, VW / 2, LH + 248, "Pfeil hoch/runter: Szenario    Leertaste oder Enter: Start", 0x00FFE24A);
    gfx_fill_rect(win, 0, LH + VH, VW, PHH, COLOR_GREY);
    gfx_draw_line(win, 0, LH + VH, VW - 1, LH + VH, COLOR_WHITE);
    sp_mitte(win, VW / 2, LH + VH + 12, "Masse: Extraktoren auf orangen Punkten.  Energie: Kraftwerke.", COLOR_BLACK);
    sp_mitte(win, VW / 2, LH + VH + 30, "Bauen und Produzieren verbraucht beides stetig - fehlt eines,", COLOR_BLACK);
    sp_mitte(win, VW / 2, LH + VH + 46, "wird alles langsamer. Ingenieure helfen beim Bauen (Rechtsklick).", COLOR_BLACK);
    sp_mitte(win, VW / 2, LH + VH + 66, "Verlierst du den Kommandanten, ist das Spiel verloren.", 0x00A01010);
}

static void zeichne_ende_overlay(void) {
    int sieg = W->ende == 1;
    gfx_fill_rect(win, 110, LH + 80, 340, 120, 0x00101828);
    gfx_draw_rect(win, 110, LH + 80, 340, 120, sieg ? 0x0060FF60 : 0x00FF6060);
    for (int dx = 0; dx < 2; dx++) sp_mitte(win, VW / 2 + dx, LH + 96, sieg ? "SIEG!" : "NIEDERLAGE", sieg ? 0x0060FF60 : 0x00FF6060);
    char b[64]; int p = 0; b[0] = 0; anhaengen(b, &p, "Zeit "); char z[16]; zeit_text(z, (int)(W->t / RK_HZ)); anhaengen(b, &p, z);
    sp_mitte(win, VW / 2, LH + 122, b, COLOR_WHITE);
    if (sieg && ende_neu_rekord) sp_mitte(win, VW / 2, LH + 140, "Neue Bestzeit!", 0x00FFE24A);
    sp_mitte(win, VW / 2, LH + 164, "N: nochmal    Leertaste: Menue", COLOR_WHITE);
}

static void zeichnen(void) {
    rahmen_nr++;
    if (modus == M_MENU) { zeichne_menue(); leiste_zeichnen(win, K, LK_N(K), KLIENT_B); return; }
    zeichne_karte();
    zeiger_bereich(0, LH, VW, VH, ZG_FADENKREUZ);
    gfx_blit(win, 0, LH, VW, VH, vp);
    zeichne_hud_text();
    zeichne_panel();
    if (modus == M_ENDE) zeichne_ende_overlay();
    leiste_zeichnen(win, K, LK_N(K), KLIENT_B);
}

/* ───────── Maus ───────── */
static void minikarte_klick(int x, int y, int rechts) {
    int tx = x - 2, ty = y - 2;
    if (tx < 0) tx = 0; if (ty < 0) ty = 0; if (tx >= RK_W) tx = RK_W - 1; if (ty >= RK_H) ty = RK_H - 1;
    if (rechts) befehl_an(tx * 256 + 128, ty * 256 + 128);
    else zentrieren(tx * 256 + 128, ty * 256 + 128);
}

static void klick(int x, int y) {
    if (y < LH) { int c, m; if (leiste_klick(K, LK_N(K), KLIENT_B, x, y, &c, &m)) taste(c, m); return; }
    y -= LH;
    if (modus == M_MENU) {
        for (int i = 0; i < 3; i++) if (x >= 90 && x < 470 && y >= 70 + i * 40 && y < 70 + i * 40 + 34) { spiel_starten(i); return; }
        return;
    }
    if (modus == M_ENDE) { modus = M_MENU; msel = szen; dirty = 1; return; }
    zeiger = 1; mx = x; my = y + LH;
    if (y < VH) {
        if (y < HUD) return;
        if (plac >= 0) { verbraucht = 1; bau_platzieren(wxs(x), wys(y)); return; }
        if (amode) { verbraucht = 1; befehl_an(wxs(x), wys(y)); return; }
        drag = 1; drag_x0 = x; drag_y0 = y; drag_bewegt = 0;
        return;
    }
    y -= VH;
    if (x >= 2 && x < 2 + RK_W && y >= 2 && y < 2 + RK_H) { mm_drag = 1; minikarte_klick(x, y, 0); return; }
    for (int i = 0; i < 6; i++) {
        int bx = BTN_X0 + (i % 3) * (BTN_W + 2), by = 4 + (i / 3) * (BTN_H + 2);
        if (x >= bx && x < bx + BTN_W && y >= by && y < by + BTN_H) { panel_taste(i, 0); return; }
    }
}

static void rklick(int x, int y) {
    if (modus != M_PLAY) return;
    if (y < LH) return;
    y -= LH; zeiger = 1; mx = x; my = y + LH;
    if (y < VH) {
        if (y < HUD) return;
        if (plac >= 0 || amode) { plac = -1; amode = 0; dirty = 1; return; }
        befehl_an(wxs(x), wys(y)); return;
    }
    y -= VH;
    if (x >= 2 && x < 2 + RK_W && y >= 2 && y < 2 + RK_H) { minikarte_klick(x, y, 1); return; }
    for (int i = 0; i < 6; i++) {
        int bx = BTN_X0 + (i % 3) * (BTN_W + 2), by = 4 + (i / 3) * (BTN_H + 2);
        if (x >= bx && x < bx + BTN_W && y >= by && y < by + BTN_H) { panel_taste(i, 1); return; }
    }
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
    if (modus != M_PLAY) return;
    if (vy >= HUD && vy < VH) { zeiger = 1; }
    if (mm_drag) {
        if (mouse_left_held()) { int yy = y - LH - VH; minikarte_klick(x, yy, 0); }
        else mm_drag = 0;
    }
    if (drag) {
        if (rk_abs(x - drag_x0) + rk_abs(vy - drag_y0) > 5) drag_bewegt = 1;
        dirty = 1;
    } else if (mouse_left_held() && !verbraucht && !mm_drag && plac < 0 && !amode && vy >= HUD && vy < VH && zeiger) {
        /* Falls das Klick-Ereignis erst beim Loslassen kommt: Ziehen trotzdem ab hier beginnen */
        drag = 1; drag_x0 = x; drag_y0 = vy; drag_bewegt = 1;
    }
    if (plac >= 0) dirty = 1;
}

/* ───────── Hauptschleife ───────── */
void _start(void) {
    LH = leiste_hoehe(K, LK_N(K), KLIENT_B);
    win = win_create("Kommandant", 60, 6, KLIENT_B + 6, LH + VH + PHH + 24);
    if (win < 0) sys_exit();
    win_capture_rightclick(win);
    vp = (uint32_t*)sys_alloc(((uint64_t)VW * VH * 4 + 4095) / 4096);
    W = (rk_welt_t*)sys_alloc(((uint64_t)sizeof(rk_welt_t) + 4095) / 4096);
    if (!vp || !W) sys_exit();
    sp_seed();
    for (int i = 0; i < 3; i++) best[i] = sp_hi_laden(HI_NAME[i]);
    rk_neues_spiel(W, 0);
    { static char arg[264]; if (start_arg(arg, sizeof arg) > 0 && stand_ext(arg)) stand_laden(arg); }
    struct event e;
    int laeuft = 1;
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
        if (drag && !mouse_left_held()) { drag_ende(); }
        if (mm_drag && !mouse_left_held()) mm_drag = 0;
        if (!mouse_left_held()) verbraucht = 0;
        if (modus == M_PLAY) {
            /* Bildlauf am Rand (nur wenn die Maus aktiv in der Karte ist) */
            if (rand_an && zeiger && !drag && mx >= 0) {
                int vy = my - LH, dx = 0, dy = 0, sp = 12 * 256 / ppt();
                if (vy >= 0 && vy < VH) {
                    if (mx < 4) dx = -sp; else if (mx >= VW - 4) dx = sp;
                    if (vy < HUD + 4) dy = -sp; else if (vy >= VH - 4) dy = sp;
                }
                if (dx || dy) { camx += dx; camy += dy; kamera_klemmen(); dirty = 1; }
            }
            uint64_t jetzt = sys_get_ticks();
            if (pause_an) sim_letzte = jetzt;
            else {
                sim_acc += (int)(jetzt - sim_letzte) * tempo; sim_letzte = jetzt;
                int n = 0;
                while (sim_acc >= 5 && n < 6) { rk_schritt(W); sim_acc -= 5; n++; dirty = 1; }
                if (sim_acc > 60) sim_acc = 0;
                if (n) { if (marke_t > 0) marke_t--; if (meldung_t > 0) meldung_t--; ende_pruefen(); }
            }
        }
        if (dirty) { zeichnen(); dirty = 0; }
        sys_sleep(6);
    }
    win_destroy(win);
    sys_exit();
}
