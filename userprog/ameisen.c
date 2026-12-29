/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* ameisen.c — Ameisenreich fuer Win95OS: Ameisenkolonie in Echtzeit.
 * Nahrung sammeln, Nachwuchs bruten, Kammern graben, Wildtiere jagen und das gegnerische Nest erobern.
 * Spielregeln und KI: userlib/ameisenkern.h (am PC geprueft, tools/ameisen_test.c).
 * Bedienung: Maus (Links: waehlen/Rahmen, Rechts: Befehl) ODER nur Tastatur (Pfeile = Cursor, Leertaste = waehlen,
 * Enter = Befehl). Jede Taste gibt es auch als Knopf in der Leiste.
 * Gezeichnet wird in einen Zwischenpuffer (Karte), der mit EINEM Aufruf ins Fenster kopiert wird. */
#include "spiel.h"
#include "leiste.h"
#include "ameisenkern.h"
#include "spielton.h"
#include "spielstand.h"

#define TS 12                          /* Pixel je Kachel */
#define VW (AK_W * TS)                 /* 552 */
#define VH (AK_H * TS)                 /* 300 */
#define INFO_H 44
#define KLIENT_B VW

enum { M_MENU, M_PLAY, M_ENDE };

static int win, LH;
static uint32_t* vp;                   /* Bild */
static uint32_t* gelaende;             /* vorgezeichnetes Gelaende */
static ak_welt_t* W;
static uint8_t sel[AK_MAXE];
static int modus = M_MENU, szen = 0, msel = 0, pause_an = 0, tempo = 1, dirty = 1, hilfe = 0;
static int curx, cury, kbd = 0;        /* Tastatur-Cursor (Kachel) */
static int amode = 0;
static int mx = -1, my = -1, drag = 0, drag_x0, drag_y0, drag_bewegt = 0;
static uint64_t letzter_klick = 0; static int letzter_typ = -1;
static uint64_t sim_letzte = 0; static int sim_acc = 0;
static int meldung_t = 0; static const char* meldung = "";
static int best[3], ende_punkte = 0, ende_rekord = 0;
static uint32_t rahmen_nr = 0;
static char tempo_txt[] = "Tempo 1x";
static char txt_arb[24], txt_sold[24], txt_major[24], txt_kammer[24];

static const char* HI_NAME[3] = { "AME1", "AME2", "AME3" };
static const char* SZEN_NAME[3] = { "Wiese", "Gartenbeet", "Hinterhof" };
static const char* SZEN_TEXT[3] = {
    "Offene Wiese, behaebiger Gegner, wenige Tiere.",
    "Mehr Steine, erste Spinnen, groessere Wellen.",
    "Enges Gelaende, viele Spinnen, harter Gegner.",
};

static void meld(const char* t) { meldung = t; meldung_t = 160; dirty = 1; }

/* ───────── Zeichenhilfen ───────── */
static inline void pxl(int x, int y, uint32_t c) { if ((unsigned)x < VW && (unsigned)y < VH) vp[y * VW + x] = c; }
static void rect(int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > VW) w = VW - x;
    if (y + h > VH) h = VH - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) { uint32_t* z = vp + (y + j) * VW + x; for (int i = 0; i < w; i++) z[i] = c; }
}
static void rahmen(int x, int y, int w, int h, uint32_t c) {
    rect(x, y, w, 1, c); rect(x, y + h - 1, w, 1, c); rect(x, y, 1, h, c); rect(x + w - 1, y, 1, h, c);
}
static void scheibe(int cx, int cy, int r, uint32_t c) {
    for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++) if (dx * dx + dy * dy <= r * r + r / 2) pxl(cx + dx, cy + dy, c);
}
static void ring(int cx, int cy, int r, uint32_t c) {
    for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++) {
        int d = dx * dx + dy * dy;
        if (d <= r * r + r && d >= (r - 1) * (r - 1)) pxl(cx + dx, cy + dy, c);
    }
}
static void linie(int x0, int y0, int x1, int y1, uint32_t c) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (int n = 0; n < 64; n++) {
        pxl(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
static uint32_t hash2(int x, int y) { uint32_t h = (uint32_t)(x * 73856093) ^ (uint32_t)(y * 19349663); h ^= h >> 13; h *= 0x5bd1e995u; return h ^ (h >> 15); }
static uint32_t mix(uint32_t a, uint32_t b, int t) {      /* t = 0..256 */
    int r = (int)(((a >> 16) & 255) * (256 - t) + ((b >> 16) & 255) * t) >> 8;
    int g = (int)(((a >> 8) & 255) * (256 - t) + ((b >> 8) & 255) * t) >> 8;
    int bl = (int)((a & 255) * (256 - t) + (b & 255) * t) >> 8;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}
static int ter_at(int tx, int ty, int sonst) { return (unsigned)tx < AK_W && (unsigned)ty < AK_H ? W->ter[ty * AK_W + tx] : sonst; }

/* Gelaende einmal vorzeichnen */
static void gelaende_zeichnen(void) {
    for (int ty = 0; ty < AK_H; ty++) for (int tx = 0; tx < AK_W; tx++) {
        int t = W->ter[ty * AK_W + tx];
        for (int ly = 0; ly < TS; ly++) for (int lx = 0; lx < TS; lx++) {
            int x = tx * TS + lx, y = ty * TS + ly;
            uint32_t h = hash2(x, y), c;
            if (t == T_STEIN) {
                c = mix(0x6E6C66, 0x8E8C86, (int)(h & 127) * 2);
                int rand_ = (lx == 0 && ter_at(tx - 1, ty, t) != t) || (ly == 0 && ter_at(tx, ty - 1, t) != t);
                int rand2 = (lx == TS - 1 && ter_at(tx + 1, ty, t) != t) || (ly == TS - 1 && ter_at(tx, ty + 1, t) != t);
                if (rand_) c = 0xB4B2AA; else if (rand2) c = 0x4C4A46;
            } else if (t == T_PFUETZE) {
                c = mix(0x2C5C9C, 0x3C78C0, (int)((h & 63) * 2 + ((x + y) & 31)));
                if (((x * 3 + y) % 17) == 0 && (h & 3) == 0) c = 0x9CC8F0;
                int rand2 = (lx == TS - 1 && ter_at(tx + 1, ty, t) != t) || (ly == TS - 1 && ter_at(tx, ty + 1, t) != t) ||
                            (lx == 0 && ter_at(tx - 1, ty, t) != t) || (ly == 0 && ter_at(tx, ty - 1, t) != t);
                if (rand2) c = 0x1E4478;
            } else {
                c = mix(0x376F33, 0x4A8E40, (int)(h & 127) * 2 / 2 + ((tx * 5 + ty * 3) & 15));
                if ((h & 0x1FF0) == 0x400) c = 0x2A5A28;       /* Halme */
                else if ((h & 0x3FF0) == 0x1230) c = 0x6AA85A;
            }
            gelaende[y * VW + x] = c;
        }
    }
}

/* ───────── Zeichnen: Spielwelt ───────── */
static const int DX8[8] = { 1, 1, 0, -1, -1, -1, 0, 1 }, DY8[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
static int sx_(int32_t x) { return (int)(((int64_t)x * TS) >> 8); }

static void hpbalken(int cx, int cy, int breite, int hp, int maxhp, uint32_t farbe) {
    int w = hp * breite / (maxhp ? maxhp : 1);
    if (w < 1) w = 1;
    rect(cx - breite / 2 - 1, cy - 1, breite + 2, 4, 0x101010);
    rect(cx - breite / 2, cy, breite, 2, 0x602020);
    rect(cx - breite / 2, cy, w, 2, farbe);
}

static void ameise(int px, int py, int dir, int typ, int team, int traegt) {
    uint32_t c = team == 0 ? 0x24243C : 0xB02A1E, kopf = team == 0 ? 0x5A5A96 : 0xE05A3C;
    int sa, st, sh, sp;
    if (typ == U_ARB) { sa = 3; st = 2; sh = 2; sp = 3; }
    else if (typ == U_SOLD) { sa = 4; st = 3; sh = 3; sp = 4; }
    else { sa = 6; st = 4; sh = 4; sp = 5; }
    int dx = DX8[dir], dy = DY8[dir];
    /* Beine: je zwei Striche quer zur Laufrichtung */
    uint32_t bein = team == 0 ? 0x101018 : 0x601410;
    linie(px - dy * 2 - dx, py + dx * 2 - dy, px + dy * 2 - dx, py - dx * 2 - dy, bein);
    linie(px - dy * 2 + dx, py + dx * 2 + dy, px + dy * 2 + dx, py - dx * 2 + dy, bein);
    rect(px - dx * sp - sa / 2, py - dy * sp - sa / 2, sa, sa, c);
    rect(px - st / 2, py - st / 2, st, st, c);
    rect(px + dx * sp - sh / 2, py + dy * sp - sh / 2, sh, sh, kopf);
    if (typ == U_MAJOR) { pxl(px + dx * (sp + 3) - dy, py + dy * (sp + 3) + dx, 0xFFE080); pxl(px + dx * (sp + 3) + dy, py + dy * (sp + 3) - dx, 0xFFE080); }
    if (traegt) rect(px + dx * (sp + 2) - 1, py + dy * (sp + 2) - 1, 3, 3, 0xFFD040);
}
static void kaefer(int px, int py, int dir) {
    int dx = DX8[dir], dy = DY8[dir];
    for (int i = -4; i <= 4; i++) {
        int bx = px + dx * i, by = py + dy * i, r = i > -4 && i < 4 ? 3 : 2;
        scheibe(bx, by, r, i < 3 ? 0x1E5A46 : 0x143A2C);
    }
    linie(px - dx * 4, py - dy * 4, px + dx * 3, py + dy * 3, 0x3C9C78);
    pxl(px + dx * 5 - dy, py + dy * 5 + dx, 0x101010); pxl(px + dx * 5 + dy, py + dy * 5 - dx, 0x101010);
}
static void spinne(int px, int py, int dir) {
    for (int k = 0; k < 4; k++) {
        int a = (k - 1) * 2 - 1;
        for (int s = -1; s <= 1; s += 2) {
            int lx = px + s * (6 + (k & 1)), ly = py + a * 2 + (k - 2);
            linie(px, py, lx, ly, 0x1C1414);
            linie(lx, ly, lx + s * 2, ly + 3, 0x1C1414);
        }
    }
    scheibe(px, py, 4, 0x4A2C24);
    scheibe(px + DX8[dir] * 4, py + DY8[dir] * 4, 2, 0x30201C);
    pxl(px + 2, py - 1, 0xD04040);
}

static void nest_zeichnen(int t) {
    ak_nest_t* n = &W->nest[t];
    if (n->hp <= 0) return;
    int cx = n->x * TS + TS / 2, cy = n->y * TS + TS / 2;
    uint32_t tc = t == 0 ? 0x5A78FF : 0xFF5A40;
    scheibe(cx, cy, 15, 0x6E5030);
    scheibe(cx, cy, 13, 0x8A6A44);
    scheibe(cx, cy, 6, 0x2A1A10);
    ring(cx, cy, 16, tc); ring(cx, cy, 15, tc);
    for (int i = 0; i < 6; i++) { uint32_t h = hash2(n->x * 7 + i, n->y); pxl(cx - 12 + (int)(h % 25), cy - 12 + (int)((h >> 8) % 25), 0xA48660); }
    scheibe(cx, cy, 3, 0xEEE4BC);                                       /* Koenigin */
    pxl(cx + 1, cy - 1, 0x404040);
    for (int k = 0; k < n->kammern; k++) rect(cx - 8 + k * 5, cy + 19, 3, 3, 0xC8A878);
    if (n->kammer_t > 0) rect(cx - 8 + n->kammern * 5, cy + 19, 3, 3, 0x808080);
    hpbalken(cx, cy - 22, 30, n->hp, n->maxhp, t == 0 ? 0x4C8CFF : 0xFF6040);
}

static void knoten_zeichnen(void) {
    for (int i = 0; i < AK_MAXF; i++) {
        ak_kn_t* k = &W->kn[i];
        if (!k->aktiv) continue;
        int cx = k->x * TS + TS / 2, cy = k->y * TS + TS / 2;
        int n = 3 + k->menge * 8 / (k->start ? k->start : 1);
        for (int j = 0; j < n; j++) {
            uint32_t h = hash2(k->x * 31 + j, k->y * 17 + j * 5);
            int ox = (int)(h % 13) - 6, oy = (int)((h >> 8) % 13) - 6;
            uint32_t c = (h & 0x10000) ? 0xF0B030 : 0xD88A20;
            rect(cx + ox, cy + oy, 3, 3, c);
            pxl(cx + ox, cy + oy, 0xFFE490);
        }
    }
}

static void zeichne_welt(void) {
    w95_memcpy(vp, gelaende, (size_t)VW * VH * 4);
    knoten_zeichnen();
    nest_zeichnen(0); nest_zeichnen(1);
    for (int pass = 0; pass < 2; pass++) {                  /* erst Tiere/Arbeiterinnen, dann Kaempfer obenauf */
        for (int i = 0; i < AK_MAXE; i++) {
            ak_e_t* e = &W->e[i];
            if (!e->lebt) continue;
            int kampf = e->typ == U_SOLD || e->typ == U_MAJOR;
            if (pass != kampf) continue;
            int px = sx_(e->x), py = sx_(e->y);
            if (e->typ == U_KAEFER) kaefer(px, py, e->dir);
            else if (e->typ == U_SPINNE) spinne(px, py, e->dir);
            else ameise(px, py, e->dir, e->typ, e->team, e->tragen > 0);
        }
    }
    for (int i = 0; i < AK_MAXE; i++) {
        ak_e_t* e = &W->e[i];
        if (!e->lebt) continue;
        int px = sx_(e->x), py = sx_(e->y), mh = AK_ST[e->typ].hp;
        if (sel[i]) {
            int r = e->typ == U_MAJOR ? 8 : e->typ >= U_KAEFER ? 9 : 6;
            ring(px, py, r, 0x40FF40);
        }
        if (sel[i] || e->hp < mh) hpbalken(px, py - (e->typ == U_MAJOR ? 10 : 8), 10, e->hp, mh, e->team == 0 ? 0x40E040 : e->team == 1 ? 0xFF6040 : 0xE0C040);
    }
    if (kbd && modus == M_PLAY) { rahmen(curx * TS, cury * TS, TS, TS, 0xFFFF40); rahmen(curx * TS - 1, cury * TS - 1, TS + 2, TS + 2, 0x303000); }
    if (drag && drag_bewegt) {
        int x0 = drag_x0 < mx ? drag_x0 : mx, x1 = drag_x0 < mx ? mx : drag_x0;
        int y0 = drag_y0 < my - LH ? drag_y0 : my - LH, y1 = drag_y0 < my - LH ? my - LH : drag_y0;
        rahmen(x0, y0, x1 - x0 + 1, y1 - y0 + 1, 0xFFFFFF);
    }
}

/* ───────── Auswahl ───────── */
static int sel_anzahl(void) { int n = 0; for (int i = 0; i < AK_MAXE; i++) if (sel[i] && W->e[i].lebt) n++; return n; }
static void sel_leeren(void) { for (int i = 0; i < AK_MAXE; i++) sel[i] = 0; dirty = 1; }
static void sel_typ(int typmask) {                 /* Bit je Einheitentyp */
    sel_leeren();
    int n = 0;
    for (int i = 0; i < AK_MAXE; i++) if (W->e[i].lebt && W->e[i].team == 0 && (typmask & (1 << W->e[i].typ))) { sel[i] = 1; n++; }
    if (!n) meld("Keine solchen Einheiten.");
}
static void waehle_bei(int px, int py) {           /* Pixel der Karte */
    int wx = px * 256 / TS, wy = py * 256 / TS;
    int i = ak_einheit_bei(W, wx, wy, 0, 300);
    sel_leeren();
    if (i < 0) return;
    uint64_t jetzt = sys_get_ticks();
    if (letzter_typ == W->e[i].typ && jetzt - letzter_klick < 40) {            /* Doppelklick: alle gleichen im Bild */
        for (int j = 0; j < AK_MAXE; j++) if (W->e[j].lebt && W->e[j].team == 0 && W->e[j].typ == W->e[i].typ) sel[j] = 1;
        letzter_typ = -1;
    } else { sel[i] = 1; letzter_typ = W->e[i].typ; letzter_klick = jetzt; }
}
static void waehle_rahmen(int x0, int y0, int x1, int y1) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    sel_leeren();
    int n = 0;
    for (int i = 0; i < AK_MAXE; i++) {
        ak_e_t* e = &W->e[i];
        if (!e->lebt || e->team != 0) continue;
        int px = sx_(e->x), py = sx_(e->y);
        if (px >= x0 && px <= x1 && py >= y0 && py <= y1) { sel[i] = 1; n++; }
    }
    if (!n) meld("Keine eigenen Einheiten im Rahmen.");
}

/* ───────── Befehle ───────── */
static void befehl_an(int wx, int wy) {            /* Weltkoordinaten (Teilpixel) */
    if (!sel_anzahl()) { meld("Nichts gewaehlt - erst Ameisen auswaehlen."); return; }
    /* 1. Feind (Tier oder gegnerische Ameise) */
    int ziel = -1, bd = 300;
    for (int i = 0; i < AK_MAXE; i++) {
        ak_e_t* e = &W->e[i];
        if (!e->lebt || e->team == 0) continue;
        int d = ak_dist(e->x, e->y, wx, wy);
        if (d <= bd) { bd = d; ziel = i; }
    }
    if (ziel < 0 && W->nest[1].hp > 0 && ak_dist(W->nest[1].x * 256 + 128, W->nest[1].y * 256 + 128, wx, wy) <= 480) ziel = AK_ZNEST + 1;
    if (ziel >= 0) {
        for (int i = 0; i < AK_MAXE; i++) if (sel[i] && W->e[i].lebt) ak_befehl_angriff(W, i, ziel);
        amode = 0; dirty = 1; return;
    }
    /* 2. Nahrungsquelle */
    int kn = ak_knoten_bei(W, wx, wy, 330);
    int k = 0, ox, oy, tx = wx >> 8, ty = wy >> 8;
    if (kn >= 0) { tx = W->kn[kn].x; ty = W->kn[kn].y; }
    for (int i = 0; i < AK_MAXE; i++) {
        if (!sel[i] || !W->e[i].lebt) continue;
        if (kn >= 0 && W->e[i].typ == U_ARB) { ak_befehl_sammeln(W, i, kn); continue; }
        ak_spirale(W, tx, ty, k++, &ox, &oy);
        ak_befehl_gehe(W, i, ox, oy, amode && W->e[i].typ != U_ARB);
    }
    amode = 0; dirty = 1;
}

static void brueten(int typ) {
    int r = typ < 0 ? ak_kammer(W, 0) : ak_brueten(W, 0, typ);
    st_spielen(r == AKE_BRUT_OK ? ST_KLICK : ST_FEHLER);
    switch (r) {
        case AKE_BRUT_OK: dirty = 1; return;
        case AKE_NAHRUNG: meld("Zu wenig Nahrung."); return;
        case AKE_POP: meld("Bevoelkerungsgrenze erreicht - eine Kammer graben (K)."); return;
        case AKE_SCHLANGE: meld("Die Brutschlange ist voll."); return;
        case AKE_KAMMER_MAX: meld("Mehr als vier Kammern gibt es nicht."); return;
        case AKE_KAMMER_BAUT: meld("Es wird schon eine Kammer gegraben."); return;
        default: return;
    }
}


static void spiel_starten(int s) {
    szen = s; msel = s; modus = M_PLAY; pause_an = 0; amode = 0; kbd = 0; hilfe = 0; drag = 0; ende_rekord = 0; ende_punkte = 0;
    sp_seed();
    ak_neues_spiel(W, s, sp_zufall());
    sel_leeren();
    curx = W->nest[0].x + 3; cury = W->nest[0].y - 2;
    gelaende_zeichnen();
    sim_letzte = sys_get_ticks(); sim_acc = 0;
    meld("Arbeiterinnen sammeln selbststaendig. Brute Nachwuchs und erobere das rote Nest!");
}

static void ende_pruefen(void) {
    if (!W->ende || modus != M_PLAY) return;
    modus = M_ENDE;
    st_spielen(W->ende == 1 ? ST_GEWONNEN : ST_VERLOREN);
    int sek = W->tick / AK_HZ;
    ende_punkte = W->nest[0].gesammelt + 15 * W->nest[0].kills;
    if (W->ende == 1) { int bonus = 3000 - sek * 3; ende_punkte += bonus > 0 ? bonus : 0; }
    if (W->ende == 1 && ende_punkte > best[szen]) { best[szen] = ende_punkte; sp_hi_speichern(HI_NAME[szen], ende_punkte); ende_rekord = 1; }
    dirty = 1;
}

/* ───────── Tasten ───────── */
static void zu_nest(void) {
    int n = 0, ox, oy;
    int ids = sel_anzahl();
    if (!ids) { meld("Nichts gewaehlt."); return; }
    for (int i = 0; i < AK_MAXE; i++) if (sel[i] && W->e[i].lebt) { ak_spirale(W, W->nest[0].x, W->nest[0].y, 1 + n++ % 20, &ox, &oy); ak_befehl_gehe(W, i, ox, oy, 0); }
    dirty = 1;
}
static void sammeln_befehl(void) {
    int n = 0;
    for (int i = 0; i < AK_MAXE; i++) {
        ak_e_t* e = &W->e[i];
        if (!e->lebt || e->team != 0 || e->typ != U_ARB) continue;
        if (sel_anzahl() && !sel[i]) continue;
        ak_befehl_frei(W, i); n++;
    }
    meld(n ? "Arbeiterinnen sammeln wieder selbststaendig." : "Keine Arbeiterinnen.");
}

static void cursor_wirkt(int befehl) {
    int wx = curx * 256 + 128, wy = cury * 256 + 128;
    if (befehl) { befehl_an(wx, wy); return; }
    int i = ak_einheit_bei(W, wx, wy, 0, 384);
    uint64_t jetzt = sys_get_ticks();
    if (i >= 0 && letzter_typ == W->e[i].typ && jetzt - letzter_klick < 60) {
        for (int j = 0; j < AK_MAXE; j++) if (W->e[j].lebt && W->e[j].team == 0 && W->e[j].typ == W->e[i].typ) sel[j] = 1;
        letzter_typ = -1; dirty = 1; return;
    }
    sel_leeren();
    if (i >= 0) { sel[i] = 1; letzter_typ = W->e[i].typ; letzter_klick = jetzt; }
    else meld("Hier ist keine eigene Ameise.");
}

static void dirty_setzen(void) { dirty = 1; }
static void stand_weiter(void) { sim_letzte = sys_get_ticks(); sim_acc = 0; drag = 0; }
static void stand_ok(const char* t) { meld(t); }
/* ───────── Spielstaende ───────── */
typedef struct { int szen, curx, cury, tempo; } stand_t;
static void stand_speichern(void) {
    char p[260];
    if (!(modus == M_PLAY)) { spst_melden(win, KLIENT_B, LH + VH + INFO_H, "Es laeuft kein Spiel."); dirty_setzen(); return; }
    int r = spst_waehlen(win, KLIENT_B, LH + VH + INFO_H, 1, "AMS", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) {
        stand_t z; z.szen = szen; z.curx = curx; z.cury = cury; z.tempo = tempo;
        if (spst_schreiben(p, "AMS1", W, sizeof *W, &z, sizeof z) == 0) stand_ok("Spielstand gespeichert.");
        else spst_melden(win, KLIENT_B, LH + VH + INFO_H, "Speichern nicht moeglich.");
    }
    stand_weiter(); dirty_setzen();
}
static void stand_laden(const char* p) {
    stand_t z;
    int r = spst_lesen(p, "AMS1", W, sizeof *W, &z, sizeof z);
    if (r != SPST_OK) spst_melden(win, KLIENT_B, LH + VH + INFO_H, spst_text(r));
    else {
        szen = z.szen % 3; msel = szen; curx = z.curx; cury = z.cury; tempo = z.tempo >= 1 && z.tempo <= 3 ? z.tempo : 1; tempo_txt[6] = (char)('0' + tempo);
        modus = M_PLAY; pause_an = 1; amode = 0; kbd = 0; hilfe = 0; drag = 0; ende_rekord = 0; ende_punkte = 0;
        sel_leeren(); gelaende_zeichnen();
        stand_ok("Spielstand geladen. Das Spiel ist angehalten.");
    }
    stand_weiter(); dirty_setzen();
}
static void stand_waehlen_laden(void) {
    char p[260];
    int r = spst_waehlen(win, KLIENT_B, LH + VH + INFO_H, 0, "AMS", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) stand_laden(p);
    else { stand_weiter(); dirty_setzen(); }
}
static int stand_ext(const char* p) {
    int n = 0; while (p[n]) n++;
    const char* e = ".AMS";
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
        else if (c == KEY_RUNTER) { msel = (msel + 1) % 3; dirty = 1; }
        else if (c == 13 || c == 10 || c == ' ' || c == 'n') spiel_starten(msel);
        else if (c >= '1' && c <= '3') spiel_starten(c - '1');
        else if (c == 'i') { hilfe = !hilfe; dirty = 1; }
        return;
    }
    if (modus == M_ENDE) {
        if (c == 'n') spiel_starten(szen);
        else if (c == ' ' || c == 13 || c == 10 || c == 'm' || c == 27) { modus = M_MENU; msel = szen; dirty = 1; }
        return;
    }
    switch (c) {
        case 'n': spiel_starten(szen); return;
        case 'm': modus = M_MENU; msel = szen; dirty = 1; return;
        case 'p': pause_an = !pause_an; dirty = 1; return;
        case 't': tempo = tempo % 3 + 1; tempo_txt[6] = (char)('0' + tempo); dirty = 1; return;
        case 'i': hilfe = !hilfe; dirty = 1; return;
        case 'a': brueten(U_ARB); return;
        case 's': brueten(U_SOLD); return;
        case 'g': brueten(U_MAJOR); return;
        case 'k': brueten(-1); return;
        case 'e': sel_typ((1 << U_SOLD) | (1 << U_MAJOR)); dirty = 1; return;
        case 'w': sel_typ(1 << U_ARB); dirty = 1; return;
        case 'q': sel_typ((1 << U_ARB) | (1 << U_SOLD) | (1 << U_MAJOR)); dirty = 1; return;
        case 'f': amode = !amode; if (amode) meld("Angriffsmarsch: naechster Befehl sucht unterwegs Feinde."); dirty = 1; return;
        case 'h': zu_nest(); return;
        case 'v': sammeln_befehl(); return;
        case 'c': curx = W->nest[0].x; cury = W->nest[0].y; kbd = 1; dirty = 1; return;
        case ' ': kbd = 1; cursor_wirkt(0); return;
        case 13: case 10: kbd = 1; cursor_wirkt(1); return;
        case 27: if (hilfe) hilfe = 0; else if (amode) amode = 0; else sel_leeren(); dirty = 1; return;
        case KEY_LINKS: kbd = 1; if (curx > 0) curx--; dirty = 1; return;
        case KEY_RECHTS: kbd = 1; if (curx < AK_W - 1) curx++; dirty = 1; return;
        case KEY_HOCH: kbd = 1; if (cury > 0) cury--; dirty = 1; return;
        case KEY_RUNTER: kbd = 1; if (cury < AK_H - 1) cury++; dirty = 1; return;
    }
}

/* ───────── Leiste ───────── */
static int an_pause(void) { return pause_an; }
static int an_amode(void) { return amode; }
static int spielt(void) { return modus == M_PLAY; }
static int kann_arb(void) { return modus == M_PLAY && W->nest[0].nahrung >= AK_ST[U_ARB].kost && W->nest[0].q_n < AK_Q && ak_pop(W, 0) < ak_cap(W, 0); }
static int kann_sold(void) { return modus == M_PLAY && W->nest[0].nahrung >= AK_ST[U_SOLD].kost && W->nest[0].q_n < AK_Q && ak_pop(W, 0) < ak_cap(W, 0); }
static int kann_major(void) { return modus == M_PLAY && W->nest[0].nahrung >= AK_ST[U_MAJOR].kost && W->nest[0].q_n < AK_Q && ak_pop(W, 0) < ak_cap(W, 0); }
static int kann_kammer(void) { return modus == M_PLAY && W->nest[0].kammer_t == 0 && W->nest[0].kammern < AK_KAMMER_MAX && W->nest[0].nahrung >= ak_kammer_kosten(W, 0); }

static lk_t K[] = {
    {"Neu", 'n', 0, 0, 0}, {"Speichern", 's', MOD_STRG, 0, 0}, {"Laden", 'o', MOD_STRG, 0, 0}, {"Pause", 'p', 0, an_pause, spielt}, {"Menue", 'm', 0, 0, 0}, {tempo_txt, 't', 0, 0, spielt}, {"Hilfe", 'i', 0, 0, 0}, LK_TRENNER,
    {txt_arb, 'a', 0, 0, kann_arb}, {txt_sold, 's', 0, 0, kann_sold}, {txt_major, 'g', 0, 0, kann_major}, {txt_kammer, 'k', 0, 0, kann_kammer}, LK_TRENNER,
    {"Soldaten", 'e', 0, 0, spielt}, {"Arbeiter", 'w', 0, 0, spielt}, {"Alle", 'q', 0, 0, spielt}, {"Abwaehlen", 27, 0, 0, spielt}, LK_TRENNER,
    {"Angriffsmarsch", 'f', 0, an_amode, spielt}, {"Zum Nest", 'h', 0, 0, spielt}, {"Sammeln", 'v', 0, 0, spielt}, LK_TRENNER,
    {"Nest", 'c', 0, 0, spielt}, {"<", KEY_LINKS, 0, 0, spielt}, {"^", KEY_HOCH, 0, 0, spielt}, {"v", KEY_RUNTER, 0, 0, spielt}, {">", KEY_RECHTS, 0, 0, spielt},
    {"Waehlen", ' ', 0, 0, spielt}, {"Befehl", 13, 0, 0, spielt}, LK_TRENNER, ST_LEISTE,
};

static void kosten_texte(void) {
    int p;
    p = 0; { const char* t = "Arbeiterin "; while (*t) txt_arb[p++] = *t++; } sp_zahl(txt_arb + p, AK_ST[U_ARB].kost);
    p = 0; { const char* t = "Soldatin "; while (*t) txt_sold[p++] = *t++; } sp_zahl(txt_sold + p, AK_ST[U_SOLD].kost);
    p = 0; { const char* t = "Major "; while (*t) txt_major[p++] = *t++; } sp_zahl(txt_major + p, AK_ST[U_MAJOR].kost);
    p = 0; { const char* t = "Kammer "; while (*t) txt_kammer[p++] = *t++; } sp_zahl(txt_kammer + p, 60);
}
static void kosten_aktualisieren(void) {
    if (!W || modus == M_MENU) return;
    int p = 0; { const char* t = "Kammer "; while (*t) txt_kammer[p++] = *t++; }
    sp_zahl(txt_kammer + p, ak_kammer_kosten(W, 0));
}

/* ───────── Zeichnen: Fenster ───────── */
static void zeit_text(char* b, int sek) { int p = sp_zahl(b, sek / 60); b[p++] = ':'; b[p++] = (char)('0' + (sek % 60) / 10); b[p++] = (char)('0' + sek % 10); b[p] = 0; }

static void info_zeichnen(void) {
    int y = LH + VH;
    gfx_fill_rect(win, 0, y, VW, INFO_H, COLOR_GREY);
    gfx_draw_line(win, 0, y, VW - 1, y, COLOR_DARK_GREY);
    ak_nest_t* n = &W->nest[0];
    char b[100]; int p = 0;
    const char* t = "Nahrung "; while (*t) b[p++] = *t++;
    p += sp_zahl(b + p, n->nahrung);
    t = "   Bevoelkerung "; while (*t) b[p++] = *t++;
    p += sp_zahl(b + p, ak_pop(W, 0)); b[p++] = '/'; p += sp_zahl(b + p, ak_cap(W, 0));
    t = "   Kammern "; while (*t) b[p++] = *t++;
    p += sp_zahl(b + p, n->kammern); if (n->kammer_t > 0) { t = " (+1 in "; while (*t) b[p++] = *t++; p += sp_zahl(b + p, n->kammer_t / AK_HZ + 1); b[p++] = 's'; b[p++] = ')'; }
    t = "   Zeit "; while (*t) b[p++] = *t++;
    zeit_text(b + p, W->tick / AK_HZ);
    gfx_draw_text(win, 6, y + 4, b, COLOR_BLACK);
    /* Zeile 2: Meldung, sonst Auswahl / Brut */
    p = 0; b[0] = 0;
    uint32_t farbe = COLOR_BLACK;
    if (meldung_t > 0) { const char* m2 = meldung; while (*m2 && p < 98) b[p++] = *m2++; farbe = 0x00A00000; }
    else {
        int na = 0, ns = 0, nm = 0;
        for (int i = 0; i < AK_MAXE; i++) if (sel[i] && W->e[i].lebt) { int ty = W->e[i].typ; if (ty == U_ARB) na++; else if (ty == U_SOLD) ns++; else if (ty == U_MAJOR) nm++; }
        if (na + ns + nm > 0) {
            t = "Gewaehlt: "; while (*t) b[p++] = *t++;
            p += sp_zahl(b + p, na); t = " Arb., "; while (*t) b[p++] = *t++;
            p += sp_zahl(b + p, ns); t = " Sold., "; while (*t) b[p++] = *t++;
            p += sp_zahl(b + p, nm); t = " Major"; while (*t) b[p++] = *t++;
        } else {
            t = "Brut: "; while (*t) b[p++] = *t++;
            if (!n->q_n) { t = "leer"; while (*t) b[p++] = *t++; }
            for (int k = 0; k < n->q_n; k++) b[p++] = n->q[k] == U_ARB ? 'A' : n->q[k] == U_SOLD ? 'S' : 'M';
            if (n->q_n) { b[p++] = ' '; p += sp_zahl(b + p, (AK_ST[n->q[0]].zeit - n->q_t) * 100 / AK_ST[n->q[0]].zeit); b[p++] = '%'; }
        }
        if (W->nest[1].hp > 0) { t = "   Feindnest: "; while (*t) b[p++] = *t++; p += sp_zahl(b + p, W->nest[1].hp * 100 / W->nest[1].maxhp); b[p++] = '%'; }
    }
    b[p] = 0;
    gfx_draw_text(win, 6, y + 24, b, farbe);
    if (pause_an) sp_mitte(win, VW / 2, LH + VH / 2 - 8, "PAUSE", COLOR_WHITE);
    if (amode) gfx_draw_text(win, VW - 130, y + 4, "ANGRIFFSMARSCH", 0x00A00000);
}

static void kasten(int x, int y, int w, int h) {
    gfx_fill_rect(win, x, y, w, h, COLOR_GREY);
    gfx_draw_bevel(win, x, y, w, h, 1);
}

static void hilfe_zeichnen(int yb) {
    static const char* Z[] = {
        "Ziel: Zerstoere das ROTE Nest, bevor es dein BLAUES Nest zerstoert.",
        "Arbeiterinnen sammeln Nahrung von allein. Beutetiere (Kaefer, Spinnen)",
        "bringen die meiste Nahrung - aber sie beissen. Schicke Soldatinnen.",
        "",
        "Maus:   Links = waehlen / Rahmen ziehen (Doppelklick: alle gleichen)",
        "        Rechts = Befehl: Boden = hin, Feind = angreifen, Nahrung = sammeln",
        "Tasten: Pfeile = Cursor, Leertaste = waehlen, Enter = Befehl am Cursor",
        "        A/S/G = Arbeiterin/Soldatin/Major bruten, K = Kammer (+8 Platz)",
        "        E/W/Q = Soldaten/Arbeiter/Alle waehlen, F = Angriffsmarsch",
        "        H = zum Nest, V = Arbeiterinnen wieder sammeln lassen, C = Cursor ans Nest",
        "        P = Pause, T = Tempo, N = Neu, M = Menue, Esc = abwaehlen",
        "Jede Taste gibt es auch als Knopf in der Leiste.",
    };
    int n = (int)(sizeof Z / sizeof Z[0]);
    int h = n * 16 + 44, w = 520, x = (VW - w) / 2, y = yb + 10;
    kasten(x, y, w, h);
    sp_mitte(win, VW / 2, y + 8, "Ameisenreich - Hilfe", COLOR_NAVY);
    for (int i = 0; i < n; i++) gfx_draw_text(win, x + 10, y + 30 + i * 16, Z[i], COLOR_BLACK);
}

static void menue_zeichnen(void) {
    gfx_fill_rect(win, 0, LH, VW, VH + INFO_H, rgb(30, 70, 30));
    sp_mitte(win, VW / 2, LH + 16, "A M E I S E N R E I C H", rgb(255, 225, 120));
    sp_mitte(win, VW / 2, LH + 38, "Fuehre deine Kolonie zum Sieg ueber das rote Nest.", COLOR_WHITE);
    for (int i = 0; i < 3; i++) {
        int y = LH + 70 + i * 56;
        uint32_t f = i == msel ? rgb(110, 140, 60) : rgb(60, 100, 50);
        gfx_fill_rect(win, 80, y, 392, 48, f);
        gfx_draw_bevel(win, 80, y, 392, 48, i != msel);
        char t[40]; int p = 0; t[p++] = (char)('1' + i); t[p++] = '.'; t[p++] = ' ';
        const char* s = SZEN_NAME[i]; while (*s) t[p++] = *s++;
        t[p] = 0;
        gfx_draw_text(win, 92, y + 6, t, COLOR_WHITE);
        gfx_draw_text(win, 92, y + 26, SZEN_TEXT[i], rgb(220, 230, 200));
        if (best[i] > 0) sp_beschriftet(win, 380, y + 6, "Best ", best[i], rgb(255, 225, 120));
    }
    sp_mitte(win, VW / 2, LH + 250, "1-3 / Pfeile + Enter waehlt - I = Hilfe", rgb(220, 230, 200));
    if (hilfe) hilfe_zeichnen(LH + 0);
}

static void ende_overlay(void) {
    int sieg = W->ende == 1;
    int x = (VW - 300) / 2, y = LH + 70;
    kasten(x, y, 300, 150);
    sp_mitte(win, VW / 2, y + 12, sieg ? "SIEG!" : "NIEDERLAGE", sieg ? rgb(0, 120, 0) : rgb(160, 0, 0));
    gfx_draw_text(win, x + 20, y + 40, sieg ? "Das rote Nest ist erobert." : "Dein Nest wurde zerstoert.", COLOR_BLACK);
    char b[40]; int p = 0; const char* t = "Zeit "; while (*t) b[p++] = *t++; zeit_text(b + p, W->tick / AK_HZ);
    gfx_draw_text(win, x + 20, y + 60, b, COLOR_BLACK);
    sp_beschriftet(win, x + 20, y + 80, "Nahrung gesammelt: ", W->nest[0].gesammelt, COLOR_BLACK);
    sp_beschriftet(win, x + 20, y + 100, "Punkte: ", ende_punkte, COLOR_BLACK);
    if (ende_rekord) gfx_draw_text(win, x + 150, y + 100, "Neuer Rekord!", rgb(180, 100, 0));
    sp_mitte(win, VW / 2, y + 126, "N: nochmal    Leertaste: Menue", COLOR_BLACK);
}

static void zeichnen(void) {
    rahmen_nr++;
    kosten_aktualisieren();
    if (modus == M_MENU) { menue_zeichnen(); leiste_zeichnen(win, K, LK_N(K), KLIENT_B); return; }
    zeichne_welt();
    zeiger_bereich(0, LH, VW, VH, ZG_FADENKREUZ);
    gfx_blit(win, 0, LH, VW, VH, vp);
    info_zeichnen();
    if (hilfe) hilfe_zeichnen(LH);
    if (modus == M_ENDE) ende_overlay();
    leiste_zeichnen(win, K, LK_N(K), KLIENT_B);
}

/* ───────── Maus ───────── */
static void klick(int x, int y) {
    if (y < LH) { int c, m; if (leiste_klick(K, LK_N(K), KLIENT_B, x, y, &c, &m)) taste(c, m); return; }
    y -= LH;
    if (modus == M_MENU) {
        for (int i = 0; i < 3; i++) if (x >= 80 && x < 472 && y >= 70 + i * 56 && y < 70 + i * 56 + 48) { spiel_starten(i); return; }
        return;
    }
    if (modus == M_ENDE) { modus = M_MENU; msel = szen; dirty = 1; return; }
    kbd = 0; mx = x; my = y + LH;
    if (y < VH) {
        if (amode) { befehl_an(x * 256 / TS, y * 256 / TS); return; }
        drag = 1; drag_x0 = x; drag_y0 = y; drag_bewegt = 0;
    }
}
static void rklick(int x, int y) {
    if (modus != M_PLAY || y < LH) return;
    y -= LH;
    if (y >= VH) return;
    kbd = 0;
    if (amode) { amode = 0; dirty = 1; }
    befehl_an(x * 256 / TS, y * 256 / TS);
}
static void drag_ende(void) {
    if (!drag) return;
    drag = 0;
    if (drag_bewegt) waehle_rahmen(drag_x0, drag_y0, mx, my - LH);
    else waehle_bei(drag_x0, drag_y0);
    dirty = 1;
}
static void bewegt(int x, int y) {
    mx = x; my = y;
    int vy = y - LH;
    if (modus != M_PLAY) return;
    if (drag) {
        if (ak_abs(x - drag_x0) + ak_abs(vy - drag_y0) > 5) drag_bewegt = 1;
        dirty = 1;
    } else if (mouse_left_held() && !amode && vy >= 0 && vy < VH) {
        drag = 1; drag_x0 = x; drag_y0 = vy; drag_bewegt = 1; dirty = 1;      /* Klick-Ereignis kam noch nicht an */
    }
}

void _start(void) {
    kosten_texte();
    LH = leiste_hoehe(K, LK_N(K), KLIENT_B);
    win = win_create("Ameisenreich", 60, 6, KLIENT_B + 6, LH + VH + INFO_H + 24);
    if (win < 0) sys_exit();
    win_capture_rightclick(win);
    vp = (uint32_t*)sys_alloc(((uint64_t)VW * VH * 4 + 4095) / 4096);
    gelaende = (uint32_t*)sys_alloc(((uint64_t)VW * VH * 4 + 4095) / 4096);
    W = (ak_welt_t*)sys_alloc(((uint64_t)sizeof(ak_welt_t) + 4095) / 4096);
    if (!vp || !gelaende || !W) sys_exit();
    sp_seed();
    for (int i = 0; i < 3; i++) best[i] = sp_hi_laden(HI_NAME[i]);
    ak_neues_spiel(W, 0, 1);               /* Hintergrund fuer das Menue */
    gelaende_zeichnen();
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
        }
        if (drag && !mouse_left_held()) drag_ende();
        if (modus == M_PLAY) {
            uint64_t jetzt = sys_get_ticks();
            if (pause_an) sim_letzte = jetzt;
            else {
                sim_acc += (int)(jetzt - sim_letzte) * tempo; sim_letzte = jetzt;
                int n = 0;
                while (sim_acc >= 5 && n < 6) { ak_schritt(W); sim_acc -= 5; n++; dirty = 1; }
                if (sim_acc > 60) sim_acc = 0;
                if (n) { if (meldung_t > 0) meldung_t -= n; ende_pruefen(); }
            }
        }
        if (dirty) { zeichnen(); dirty = 0; }
        sys_sleep(6);
    }
    win_destroy(win);
    sys_exit();
}
