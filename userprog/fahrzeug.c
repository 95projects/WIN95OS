/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* fahrzeug.c — Fahrzeug fuer Win95OS: 3D-Weichkoerper-Fahrphysik.
 * Das Fahrzeug ist ein Gitter aus Massepunkten und Balken: Aufprall verformt es bleibend, Balken koennen brechen.
 * Physik: userlib/fz3kern.h, Zeichner (Software-3D mit Tiefenpuffer): userlib/fz3bild.h — beides am PC geprueft
 * (tools/fz3_test.c, tools/fz3_bild.c).
 * Bedienung: Pfeile oder W/A/S/D (Gas ist "eingerastet": Hoch/Runter aendern es schrittweise), Leertaste = Bremse,
 * B = Handbremse, X = Leerlauf; optional Maus lenken (O): Maus links/rechts = Lenkung, linke Taste = Vollgas,
 * rechte Taste = Bremse. Jede Taste gibt es auch als Knopf in der Leiste.
 * Gezeichnet wird in einen Zwischenpuffer, der mit EINEM Aufruf ins Fenster kopiert wird. */
#include "spiel.h"
#include "leiste.h"
#include "fz3bild.h"
#include "fz3mod.h"
#include "spielton.h"

#define VW 560
#define VH 320
#define INFO_H 58
#define KLIENT_B VW

enum { M_MENU, M_PLAY, M_ENDE };
#define KAM_N 4

static int win, LH;
static uint32_t* vp;
static float* zb;
static f3_welt W;
static vk_welt V;                        /* Verkehr (nur Strecke "Stadt") */
static int verkehr_an = 0;
static int modus = M_MENU, typ_sel = 0, str_sel = 0, str_lauf = 0, typ_lauf = 0;
static int pause_an = 0, zeitlupe = 0, hilfe = 0, gitter = 0, maus_lenken = 0, zl_an = 1, hbr_an = 0;
static int kam_modus = 0;
static float kam_gier = 0, lenk_ziel = 0;
static float cam_x, cam_y, cam_z, cdir_x = 1, cdir_z = 0;
static int cam_init = 0;
static int mx = VW / 2, rechts_klick = 0;
static float sim_acc = 0;
static uint64_t t_letzte = 0;
static int meldung_t = 0; static const char* meldung = "";
static int best[F3_STRECKEN];
static int ende_punkte = 0, ende_rekord = 0, ende_grund = 0;     /* 0 Zeit, 1 abgestuerzt */
static float zeitlimit = 90.0f;
static int dirty = 1;
static float aufprall_anzeige = 0; static float aufprall_halten = 0;
static uint64_t menue_t0 = 0;

static const char* KAM_NAME[KAM_N] = { "Kamera: Verfolger", "Kamera: Nah", "Kamera: Hoch", "Kamera: Fahrer" };

static void meld(const char* t) { meldung = t; meldung_t = 180; dirty = 1; }

/* ───────── Mods: *.FZG in MOD\ (Programmordner und Datenordner) ───────── */
static char mod_namen[F3_MAXTYP][F3_MOD_NAME];
static char mod_eintrag[F3_MAXTYP][F3_MOD_NAME + 8];
static const char* typ_le[F3_MAXTYP];
static struct wg_liste typ_l;
static int mod_geladen = 0, mod_fehler = 0;

static int endet_fzg(const char* n) {
    int l = 0; while (n[l]) l++;
    return l > 4 && n[l - 4] == '.' && f3m_klein(n[l - 3]) == 'f' && f3m_klein(n[l - 2]) == 'z' && f3m_klein(n[l - 1]) == 'g';
}
static void mods_aus_ordner(const char* ordner) {
    int dh = dir_open(ordner);
    if (dh < 0) return;
    struct dir_eintrag e;
    while (dir_read(dh, &e) == 0) {
        if ((e.attribute & 0x10) || !endet_fzg(e.name)) continue;
        if (F3_TYPEN >= F3_MAXTYP) break;
        char pf[200]; int p = 0;
        for (int i = 0; ordner[i] && p < 150; i++) pf[p++] = ordner[i];
        pf[p++] = '\\';
        for (int i = 0; e.name[i] && p < 198; i++) pf[p++] = e.name[i];
        pf[p] = 0;
        int fd = file_open(pf);
        if (fd < 0) { mod_fehler++; continue; }
        static char tx[2048];
        int n = file_read(fd, tx, sizeof tx - 1);
        file_close(fd);
        if (n <= 0) { mod_fehler++; continue; }
        f3_typ t; int hw = 0;
        int idx = F3_TYPEN;
        if (f3_mod_lesen(tx, n, &t, mod_namen[idx], &hw) != 0 || f3_mod_name_belegt(mod_namen[idx])) { mod_fehler++; continue; }
        t.name = mod_namen[idx];
        F3_TYP[idx] = t;
        F3_TYPEN++;
        mod_geladen++;
    }
    dir_close(dh);
}
static void mods_laden(void) {
    char pf[120], dir[140];
    int p = programm_ordner(pf, 100);
    if (p > 0) {
        int q = 0; for (int i = 0; pf[i] && q < 120; i++) dir[q++] = pf[i];
        const char* m = "\\MOD"; for (int i = 0; m[i]; i++) dir[q++] = m[i]; dir[q] = 0;
        mods_aus_ordner(dir);
    }
    char dd[120];
    int d = programm_datenordner(dd, 100);
    if (d > 0) {
        dir_create(dd);
        int q = 0; for (int i = 0; dd[i] && q < 120; i++) dir[q++] = dd[i];
        const char* m = "\\MOD"; for (int i = 0; m[i]; i++) dir[q++] = m[i]; dir[q] = 0;
        dir_create(dir);                       /* damit der Nutzer den Ordner findet */
        mods_aus_ordner(dir);
    } else {
        mods_aus_ordner("C:\\WIN95OS\\MOD");   /* portabel */
    }
    for (int i = 0; i < F3_TYPEN; i++) {
        if (i >= F3_BASIS) {
            int q = 0; for (int j = 0; F3_TYP[i].name[j] && q < F3_MOD_NAME; j++) mod_eintrag[i][q++] = F3_TYP[i].name[j];
            const char* m = " (Mod)"; for (int j = 0; m[j]; j++) mod_eintrag[i][q++] = m[j]; mod_eintrag[i][q] = 0;
            typ_le[i] = mod_eintrag[i];
        } else typ_le[i] = F3_TYP[i].name;
    }
    wg_liste_init(&typ_l, typ_le, F3_TYPEN);
}

static float strecke_z0(int s) { return s == 3 ? f3_strasse_z(20.0f) : s == F3_STADT ? 2 * F3_ST_ABST + VK_SPUR : 0.0f; }

static void auto_neu(int s, int t) {
    str_lauf = s; typ_lauf = t;
    for (int i = 0; i < B3_TEILCHEN; i++) b3_tl[i].t = 0;
    f3_strecke_bauen(&W, s);
    f3_auto_bauen(&W, &F3_TYP[t], 20.0f, strecke_z0(s));
    cam_init = 0; lenk_ziel = 0; hbr_an = 0; aufprall_anzeige = 0; aufprall_halten = 0;
    for (int i = 0; i < 90; i++) f3_schritt(&W, 1.0f / 60);       /* setzen lassen */
    W.zeit = 0; W.weite = 0; W.vmax_ist = 0; W.aufprall = 0; W.aufprall_max = 0; W.fenster_t = 0; W.fenster_dv = 0;
    W.dmg_prozent = 0;
    verkehr_an = 0;
}

static float limit_fuer(int s) { return s == 1 ? 45.0f : 90.0f; }
static float weite_jetzt(void) { return verkehr_an ? V.weg : W.weite; }     /* in der Stadt zaehlt der gefahrene Weg */
static int punkte_jetzt(void) { return str_lauf == 1 ? (int)(W.dmg_prozent + 0.5f) : (int)(weite_jetzt() + 0.5f); }

static void spiel_starten(void) {
    auto_neu(str_sel, typ_sel);
    if (str_sel == F3_STADT) { vk_start(&V, (unsigned)sys_get_ticks(), 20.0f, strecke_z0(F3_STADT)); verkehr_an = 1; }
    zeitlimit = zl_an ? limit_fuer(str_sel) : 0.0f;
    modus = M_PLAY; pause_an = 0; ende_rekord = 0; dirty = 1;
    t_letzte = sys_get_ticks(); sim_acc = 0;
}

static void ende_setzen(int grund) {
    modus = M_ENDE; ende_grund = grund;
    ende_punkte = punkte_jetzt();
    ende_rekord = 0;
    if (zl_an && zeitlimit > 0 && ende_punkte > best[str_lauf]) {
        best[str_lauf] = ende_punkte; sp_hi_speichern(F3_STRECKE_HI[str_lauf], ende_punkte); ende_rekord = 1;
    }
    st_spielen(grund == 1 ? ST_VERLOREN : ende_rekord ? ST_GEWONNEN : ST_REIHE);
    dirty = 1;
}

static void reparatur(void) {
    float cx, cy, cz, vx, vy, vz; f3_schwerpunkt(&W, &cx, &cy, &cz, &vx, &vy, &vz);
    float zeit = W.zeit, weite = W.weite, vm = W.vmax_ist, sx = W.startx, am = W.aufprall_max;
    f3_auto_bauen(&W, &F3_TYP[typ_lauf], cx, cz);
    W.zeit = zeit; W.weite = weite; W.vmax_ist = vm; W.startx = sx; W.aufprall_max = am;
    cam_init = 0; lenk_ziel = 0; hbr_an = 0;
    meld("Fahrzeug repariert (an dieser Stelle, Blick nach vorn).");
    st_spielen(ST_KLICK);
}

/* ───────── Eingabe ───────── */
static void gas_stufe(float d) {
    float g = W.gas + d;
    W.gas = f3_klemm(g, -1.0f, 1.0f);
    if (f3_abs(W.gas) < 0.01f) W.gas = 0;
    dirty = 1;
}
static void bremse_stoss(void) { W.bremse_t = 1.0f; W.gas = 0; dirty = 1; }

static void menue_wahl(int c) {
    if (c == KEY_LINKS) typ_sel = (typ_sel + F3_TYPEN - 1) % F3_TYPEN;
    else if (c == KEY_RECHTS) typ_sel = (typ_sel + 1) % F3_TYPEN;
    else if (c == KEY_HOCH) str_sel = (str_sel + F3_STRECKEN - 1) % F3_STRECKEN;
    else if (c == KEY_RUNTER) str_sel = (str_sel + 1) % F3_STRECKEN;
    dirty = 1;
}

static void taste(int c, int m) {
    (void)m;
    if (st_taste(c)) { dirty = 1; return; }
    if (c >= 'A' && c <= 'Z') c += 32;
    if (modus == M_MENU) {
        if (c == KEY_LINKS || c == KEY_RECHTS || c == KEY_HOCH || c == KEY_RUNTER) { menue_wahl(c); return; }
        if (c == 'a') { menue_wahl(KEY_LINKS); return; }
        if (c == 'd') { menue_wahl(KEY_RECHTS); return; }
        if (c == 'w') { menue_wahl(KEY_HOCH); return; }
        if (c == 's') { menue_wahl(KEY_RUNTER); return; }
        if (c == 13 || c == 10 || c == ' ' || c == 'n') { spiel_starten(); return; }
        if (c >= '1' && c <= '5') { str_sel = c - '1'; spiel_starten(); return; }
        if (c == 'z') { zl_an = !zl_an; dirty = 1; return; }
        if (c == 'o') { maus_lenken = !maus_lenken; dirty = 1; return; }
        if (c == 'i') { hilfe = !hilfe; dirty = 1; return; }
        if (c == 27) { hilfe = 0; dirty = 1; return; }
        return;
    }
    switch (c) {
        case 'n': spiel_starten(); return;
        case 'm': modus = M_MENU; typ_sel = typ_lauf; str_sel = str_lauf; menue_t0 = sys_get_ticks(); dirty = 1; return;
        case 'i': hilfe = !hilfe; dirty = 1; return;
        case 'c': kam_modus = (kam_modus + 1) % KAM_N; kam_gier = 0; meld(KAM_NAME[kam_modus]); return;
        case 'q': kam_gier -= 0.4f; dirty = 1; return;
        case 'e': kam_gier += 0.4f; dirty = 1; return;
        case 'g': gitter = !gitter; dirty = 1; return;
        case 'o': maus_lenken = !maus_lenken; dirty = 1; return;
        case 27: if (hilfe) hilfe = 0; else if (modus == M_ENDE) { modus = M_MENU; typ_sel = typ_lauf; str_sel = str_lauf; menue_t0 = sys_get_ticks(); } dirty = 1; return;
    }
    if (modus == M_ENDE) {
        if (c == 'f') {
            modus = M_PLAY; zeitlimit = 0; sim_acc = 0; t_letzte = sys_get_ticks();
            if (W.sturz) reparatur();
            meld("Freie Fahrt - ohne Zeitlimit, ohne Rekord.");
        }
        else if (c == ' ' || c == 13 || c == 10) { modus = M_MENU; typ_sel = typ_lauf; str_sel = str_lauf; menue_t0 = sys_get_ticks(); dirty = 1; }
        return;
    }
    switch (c) {
        case 'p': pause_an = !pause_an; t_letzte = sys_get_ticks(); dirty = 1; return;
        case 't': zeitlupe = !zeitlupe; dirty = 1; return;
        case 'r': reparatur(); return;
        case KEY_HOCH: case 'w': gas_stufe(0.5f); return;
        case KEY_RUNTER: case 's': gas_stufe(-0.5f); return;
        case KEY_LINKS: case 'a': lenk_ziel = f3_max(-1.0f, lenk_ziel - 0.45f); dirty = 1; return;
        case KEY_RECHTS: case 'd': lenk_ziel = f3_min(1.0f, lenk_ziel + 0.45f); dirty = 1; return;
        case 'x': W.gas = 0; lenk_ziel = 0; dirty = 1; return;
        case ' ': bremse_stoss(); return;
        case 'b': hbr_an = !hbr_an; W.hbremse = hbr_an; dirty = 1; return;
    }
}

static int spielt(void) { return modus == M_PLAY; }
static int im_ende(void) { return modus == M_ENDE; }
static int an_pause(void) { return pause_an; }
static int an_zeitlupe(void) { return zeitlupe; }
static int an_gitter(void) { return gitter; }
static int an_maus(void) { return maus_lenken; }
static int an_zl(void) { return zl_an; }
static int an_hbr(void) { return hbr_an; }
static int im_spiel(void) { return modus != M_MENU; }

static const lk_t KP[] = {
    {"Neu", 'n', 0, 0, 0}, {"Pause", 'p', 0, an_pause, spielt}, {"Menue", 'm', 0, 0, 0}, {"Zeitlupe", 't', 0, an_zeitlupe, spielt}, {"Hilfe", 'i', 0, 0, 0}, LK_TRENNER,
    {"Gas +", KEY_HOCH, 0, 0, spielt}, {"Gas -", KEY_RUNTER, 0, 0, spielt}, {"Links", KEY_LINKS, 0, 0, spielt}, {"Rechts", KEY_RECHTS, 0, 0, spielt},
    {"Leerlauf", 'x', 0, 0, spielt}, LK_TRENNER,
    {"Bremse", ' ', 0, 0, spielt}, {"Handbremse", 'b', 0, an_hbr, spielt}, LK_TRENNER,
    {"Kamera", 'c', 0, 0, im_spiel}, {"Dreh <", 'q', 0, 0, im_spiel}, {"Dreh >", 'e', 0, 0, im_spiel}, {"Balken", 'g', 0, an_gitter, im_spiel}, LK_TRENNER,
    {"Reparatur", 'r', 0, 0, spielt}, {"Maus lenken", 'o', 0, an_maus, 0}, {"Weiterfahren", 'f', 0, 0, im_ende}, LK_TRENNER, ST_LEISTE,
};
static const lk_t KM[] = {
    {"< Auto", KEY_LINKS, 0, 0, 0}, {"Auto >", KEY_RECHTS, 0, 0, 0}, {"^ Strecke", KEY_HOCH, 0, 0, 0}, {"Strecke v", KEY_RUNTER, 0, 0, 0}, LK_TRENNER,
    {"Zeitlimit", 'z', 0, an_zl, 0}, {"Maus lenken", 'o', 0, an_maus, 0}, {"Hilfe", 'i', 0, 0, 0}, LK_TRENNER,
    {"Start", 13, 0, 0, 0}, LK_TRENNER, ST_LEISTE,
};
static const lk_t* leiste_aktuell(int* n) {
    if (modus == M_MENU) { *n = LK_N(KM); return KM; }
    *n = LK_N(KP); return KP;
}

/* ───────── Kamera ───────── */
static void kamera_bauen(d3_kam* k, float dt) {
    float cx, cy, cz, vx, vy, vz; f3_schwerpunkt(&W, &cx, &cy, &cz, &vx, &vy, &vz);
    f3_dir fd = f3_fahrtrichtung(&W);
    if (!cam_init) { cdir_x = fd.fx; cdir_z = fd.fz; cam_init = 1; cam_x = cx - fd.fx * 9.0f; cam_y = cy + 3.0f; cam_z = cz - fd.fz * 9.0f; }
    float a = f3_min(1.0f, 3.0f * dt);
    cdir_x += (fd.fx - cdir_x) * a; cdir_z += (fd.fz - cdir_z) * a;
    float l = f3_sqrt(cdir_x * cdir_x + cdir_z * cdir_z);
    if (l < 1e-3f) { cdir_x = fd.fx; cdir_z = fd.fz; l = 1; }
    cdir_x /= l; cdir_z /= l;
    float c = f3_cos(kam_gier), s = f3_sin(kam_gier);
    float dx = cdir_x * c - cdir_z * s, dz = cdir_x * s + cdir_z * c;
    if (kam_modus == 3) {
        const f3_k* a2 = &W.k[F3_KN(2, 2)]; const f3_k* b2 = &W.k[F3_KN(2, 3)];
        const f3_k* a0 = &W.k[F3_KN(0, 2)]; const f3_k* b0 = &W.k[F3_KN(0, 3)];
        const f3_k* a4 = &W.k[F3_KN(4, 2)]; const f3_k* b4 = &W.k[F3_KN(4, 3)];
        float px = (a2->x + b2->x) * 0.5f, py = (a2->y + b2->y) * 0.5f - 0.12f, pz = (a2->z + b2->z) * 0.5f;
        float fx = (a4->x + b4->x - a0->x - b0->x) * 0.5f, fy = (a4->y + b4->y - a0->y - b0->y) * 0.5f, fz = (a4->z + b4->z - a0->z - b0->z) * 0.5f;
        float fl = f3_sqrt(fx * fx + fy * fy + fz * fz);
        if (fl < 1e-3f) { fx = fd.fx; fy = 0; fz = fd.fz; fl = 1; }
        fx /= fl; fy /= fl; fz /= fl;
        float rx = fx * c - fz * s, rz = fx * s + fz * c;
        d3_kam_setzen(k, px, py, pz, px + rx * 6.0f, py + fy * 6.0f, pz + rz * 6.0f, 440.0f);
        return;
    }
    float dist = kam_modus == 0 ? 9.0f : (kam_modus == 1 ? 5.5f : 15.0f);
    float hoch = kam_modus == 0 ? 3.0f : (kam_modus == 1 ? 1.7f : 9.0f);
    float tx = cx - dx * dist, ty = cy + hoch, tz = cz - dz * dist;
    float b = f3_min(1.0f, 6.0f * dt);
    cam_x += (tx - cam_x) * b; cam_y += (ty - cam_y) * b; cam_z += (tz - cam_z) * b;
    float px = cam_x, py = cam_y, pz = cam_z;
    float hmin = f3_hoehe(W.strecke, px, pz) + 0.7f;
    for (int q = 0; q < W.nbox; q++) {
        const f3_box* bx = &W.box[q];
        if (px > bx->x0 - 0.6f && px < bx->x1 + 0.6f && pz > bx->z0 - 0.6f && pz < bx->z1 + 0.6f && bx->h + 0.7f > hmin) hmin = bx->h + 0.7f;
    }
    if (py < hmin) py = hmin;
    d3_kam_setzen(k, px, py, pz, cx + dx * 3.0f, cy + 0.8f, cz + dz * 3.0f, 480.0f);
}

/* ───────── Zeichnen ───────── */
static void balken(int x, int y, int w, int h, float f, uint32_t farbe) {
    gfx_fill_rect(win, x, y, w, h, rgb(40, 40, 40));
    int n = (int)(f3_klemm(f, 0.0f, 1.0f) * (float)(w - 2));
    if (n > 0) gfx_fill_rect(win, x + 1, y + 1, n, h - 2, farbe);
    gfx_draw_rect(win, x, y, w, h, COLOR_BLACK);
}
static const char* schaden_wort(float d) {
    if (d < 3.0f) return "Unversehrt";
    if (d < 12.0f) return "Kratzer";
    if (d < 30.0f) return "Beulen";
    if (d < 60.0f) return "Schwer beschaedigt";
    return "Totalschaden";
}
static void num_text(char* b, const char* pre, int n, const char* post) {
    int p = 0;
    while (*pre) b[p++] = *pre++;
    p += sp_zahl(b + p, n);
    while (*post) b[p++] = *post++;
    b[p] = 0;
}

static void info_zeichnen(void) {
    int y = LH + VH;
    gfx_fill_rect(win, 0, y, VW, INFO_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, y, VW, INFO_H, 1);
    float cx, cy, cz, vx, vy, vz; f3_schwerpunkt(&W, &cx, &cy, &cz, &vx, &vy, &vz);
    float v = f3_sqrt(vx * vx + vy * vy + vz * vz);
    char b[64];
    sp_gross_zahl(win, 34, y + 6, (int)(v * 3.6f + 0.5f), 3, rgb(0, 0, 0));
    wg_text(66, y + 8, "km/h", 1);
    num_text(b, "Weite ", (int)weite_jetzt(), " m");
    wg_text(108, y + 6, b, 0);
    if (zeitlimit > 0) { num_text(b, "Rest ", (int)(zeitlimit - W.zeit + 0.99f), " s"); }
    else num_text(b, "Zeit ", (int)W.zeit, " s");
    wg_text(108, y + 22, b, 0);
    num_text(b, "Max ", (int)(W.vmax_ist * 3.6f), " km/h");
    wg_text(108, y + 38, b, 1);
    /* Schaden */
    wg_text(238, y + 6, "Schaden", 0);
    float d = W.dmg_prozent;
    uint32_t sf = d < 15 ? rgb(60, 200, 80) : (d < 45 ? rgb(230, 190, 40) : rgb(220, 50, 40));
    balken(238, y + 22, 120, 12, d / 100.0f, sf);
    num_text(b, "", (int)(d + 0.5f), " %");
    wg_text(364, y + 21, b, 0);
    wg_text(238, y + 38, schaden_wort(d), 0);
    if (verkehr_an) { num_text(b, "Unfaelle ", V.unfaelle, ""); gfx_draw_text(win, 330, y + 6, b, rgb(0, 0, 0)); }
    /* Aufprall */
    if (aufprall_halten > 0) num_text(b, "Stoss ", (int)(aufprall_anzeige * 3.6f), " km/h");
    else num_text(b, "Spitze ", (int)(W.aufprall_max * 3.6f), " km/h");
    wg_text(424, y + 6, b, aufprall_halten > 0 ? 0 : 1);
    /* Gas */
    wg_text(424, y + 22, W.gas < 0 ? "Rueckwaerts" : "Gas", 0);
    balken(424, y + 38, 124, 10, f3_abs(W.gas), W.gas < 0 ? rgb(200, 120, 40) : rgb(70, 160, 230));
    if (hbr_an) gfx_draw_text(win, 520, y + 22, "HBr", rgb(200, 0, 0));
    if (meldung_t > 0) { gfx_fill_rect(win, 0, LH + VH - 20, VW, 20, rgb(20, 20, 20)); sp_mitte(win, VW / 2, LH + VH - 18, meldung, rgb(255, 225, 120)); }
    /* Lenkung */
    gfx_fill_rect(win, 6, y + 46, 80, 6, rgb(60, 60, 60));
    gfx_fill_rect(win, 6 + 40 + (int)(W.lenk * 36.0f) - 2, y + 45, 5, 8, rgb(230, 230, 230));
}

/* Hilfe: Rahmen aus Standard-Widgets; yb = Oberkante (gezeichnet LH, beim Klick 0) */
#define HILFE_N 15
#define HILFE_W 530
static void hilfe_lage(int yb, int* x, int* y, int* h) {
    *h = HILFE_N * 16 + 22 + 40; *x = (VW - HILFE_W) / 2; *y = yb + 8;
}
static void hilfe_zeichnen(int yb) {
    static const char* Z[HILFE_N] = {
        "Ziel: Fahre, springe, crashe. Das Fahrzeug verformt sich wirklich -",
        "Beulen bleiben, Teile koennen brechen. Schaden und Aufprall stehen unten.",
        "",
        "Hoch/Runter (W/S): Gas +/- (bleibt eingerastet)   Links/Rechts (A/D): Lenken",
        "Leertaste: Bremse     B: Handbremse (Heck rutscht)    X: Leerlauf",
        "C: Kamera (Verfolger/Nah/Hoch/Fahrer)   Q/E: Kamera drehen   G: Balkenansicht",
        "R: Reparatur an dieser Stelle   N: Neustart   M: Menue   P: Pause   T: Zeitlupe",
        "O: Maus lenken - Maus links/rechts = Lenkung, linke Taste = Vollgas,",
        "   rechte Taste = Bremse.",
        "Zeitlimit (Menue) zaehlt Rekorde; ohne Limit ist es freie Fahrt.",
        "Rekord: Weite in m, beim Crashtest der Schaden in %.",
        "Stadt: Verkehr faehrt rechts und haelt bei Rot; gezaehlt wird dein Weg.",
        "Jede Taste gibt es auch als Knopf in der Leiste.",
        "Eigene Fahrzeuge: Textdatei NAME.FZG in den Ordner MOD (Programmordner oder",
        "Datenordner) legen - Vorlage und Anleitung: MOD\\LIESMICH.TXT. Neustart noetig.",
    };
    int x, y, h; hilfe_lage(yb, &x, &y, &h);
    gfx_fill_rect(win, x, y, HILFE_W, h, COLOR_GREY);
    gfx_draw_bevel(win, x, y, HILFE_W, h, 1);
    wg_gruppe(x + 6, y + 6, HILFE_W - 12, h - 46, "Fahrzeug - Hilfe");
    for (int i = 0; i < HILFE_N; i++) wg_text(x + 14, y + 26 + i * 16, Z[i], 0);
    wg_knopf(x + HILFE_W / 2 - 45, y + h - 32, 90, WG_KNOPF_H, "Schliessen", 0, 1);
}
static int hilfe_klick(int x, int y) {   /* y ohne Leiste; 1 = Schliessen getroffen */
    int hx, hy, h; hilfe_lage(0, &hx, &hy, &h);
    return wg_knopf_getroffen(hx + HILFE_W / 2 - 45, hy + h - 32, 90, WG_KNOPF_H, x, y);
}

/* Ende-Fenster */
#define ENDE_W 330
#define ENDE_H 160
static void ende_lage(int yb, int* x, int* y) { *x = (VW - ENDE_W) / 2; *y = yb + 60; }
static void ende_overlay(void) {
    int x, y; ende_lage(LH, &x, &y);
    gfx_fill_rect(win, x, y, ENDE_W, ENDE_H, COLOR_GREY);
    gfx_draw_bevel(win, x, y, ENDE_W, ENDE_H, 1);
    wg_gruppe(x + 6, y + 6, ENDE_W - 12, ENDE_H - 50, ende_grund ? "Abgestuerzt" : "Zeit abgelaufen");
    wg_text(x + 16, y + 26, F3_STRECKE_NAME[str_lauf], 0);
    char b[64];
    num_text(b, "Ergebnis: ", ende_punkte, str_lauf == 1 ? " % Schaden" : " m");
    wg_text(x + 16, y + 44, b, 0);
    num_text(b, "Rekord: ", best[str_lauf], str_lauf == 1 ? " % Schaden" : " m");
    wg_text(x + 16, y + 60, b, 0);
    if (ende_rekord) wg_text(x + 200, y + 44, "Neuer Rekord!", 0);
    num_text(b, "Hoechstgeschwindigkeit ", (int)(W.vmax_ist * 3.6f), " km/h");
    wg_text(x + 16, y + 76, b, 1);
    wg_knopf(x + 10, y + ENDE_H - 34, 90, WG_KNOPF_H, "Nochmal", 0, 1);
    wg_knopf(x + 105, y + ENDE_H - 34, 110, WG_KNOPF_H, "Weiterfahren", 0, 1);
    wg_knopf(x + 220, y + ENDE_H - 34, 100, WG_KNOPF_H, "Menue", 0, 1);
}
static int ende_klick(int x, int y) {    /* y ohne Leiste; Rueckgabe Taste oder 0 */
    int ex, ey; ende_lage(0, &ex, &ey);
    if (wg_knopf_getroffen(ex + 10, ey + ENDE_H - 34, 90, WG_KNOPF_H, x, y)) return 'n';
    if (wg_knopf_getroffen(ex + 105, ey + ENDE_H - 34, 110, WG_KNOPF_H, x, y)) return 'f';
    if (wg_knopf_getroffen(ex + 220, ey + ENDE_H - 34, 100, WG_KNOPF_H, x, y)) return 'm';
    return 0;
}

/* Menue: Standard-Widgets (Liste, Auswahlpunkte, Haekchen, Gruppen, Knoepfe) */
#define MN_SG_Y   28
#define MN_FZ_Y   148
#define MN_OP_Y   222
#define MN_KN_Y   278
#define MN_LIST_X 18
#define MN_LIST_W 276
#define MN_LIST_H 84
static char mn_lb[F3_STRECKEN][48];
static const char* mn_le[F3_STRECKEN];
static void menue_liste(struct wg_liste* l) {
    for (int i = 0; i < F3_STRECKEN; i++) {
        int p = 0; const char* s = F3_STRECKE_NAME[i];
        while (*s) mn_lb[i][p++] = *s++;
        if (best[i] > 0) {
            const char* r = "  -  Rekord ";
            while (*r) mn_lb[i][p++] = *r++;
            p += sp_zahl(mn_lb[i] + p, best[i]);
            mn_lb[i][p++] = i == 1 ? '%' : 'm';
        }
        mn_lb[i][p] = 0; mn_le[i] = mn_lb[i];
    }
    wg_liste_init(l, mn_le, F3_STRECKEN);
    l->ausgewaehlt = str_sel;
}
static void menue_ui(int yo) {
    gfx_fill_rect(win, 4, yo + 24, 304, VH - 28, COLOR_GREY);
    gfx_draw_bevel(win, 4, yo + 24, 304, VH - 28, 1);
    wg_gruppe(10, yo + MN_SG_Y, 292, 118, "Strecke");
    struct wg_liste l; menue_liste(&l);
    wg_liste_zeichnen(&l, MN_LIST_X, yo + MN_SG_Y + 18, MN_LIST_W, MN_LIST_H);
    wg_text(MN_LIST_X, yo + MN_SG_Y + 103, F3_STRECKE_TEXT[str_sel], 1);
    wg_gruppe(10, yo + MN_FZ_Y, 292, 70, "Fahrzeug");
    typ_l.anzahl = F3_TYPEN; typ_l.ausgewaehlt = typ_sel;
    wg_liste_zeichnen(&typ_l, 18, yo + MN_FZ_Y + 14, 120, 52);
    const f3_typ* ty = &F3_TYP[typ_sel];
    char b[48];
    num_text(b, "Masse ", (int)ty->masse, " kg");
    wg_text(148, yo + MN_FZ_Y + 16, b, 0);
    wg_text(148, yo + MN_FZ_Y + 32, ty->allrad ? "Antrieb: Allrad" : "Antrieb: Hinterrad", 0);
    num_text(b, "Spitze ", (int)(ty->vmax * 3.6f), " km/h");
    wg_text(148, yo + MN_FZ_Y + 48, b, 0);
    wg_gruppe(10, yo + MN_OP_Y, 292, 50, "Optionen");
    wg_haekchen(18, yo + MN_OP_Y + 16, "Zeitlimit (Rekorde zaehlen)", zl_an, 1);
    wg_haekchen(18, yo + MN_OP_Y + 32, "Maus lenken", maus_lenken, 1);
    wg_knopf(10, yo + MN_KN_Y, 90, WG_KNOPF_H, "Start", 0, 1);
    wg_knopf(106, yo + MN_KN_Y, 90, WG_KNOPF_H, "Hilfe", 0, 1);
}
/* y ohne Leiste */
static void menue_klick(int x, int y) {
    struct wg_liste l; menue_liste(&l);
    int i = wg_liste_klick(&l, MN_LIST_X, MN_SG_Y + 18, MN_LIST_W, MN_LIST_H, x, y);
    if (i >= 0 && i < F3_STRECKEN) { if (str_sel == i) spiel_starten(); else { str_sel = i; dirty = 1; } return; }
    { int t = wg_liste_klick(&typ_l, 18, MN_FZ_Y + 14, 120, 52, x, y);
      if (t >= 0 && t < F3_TYPEN) { typ_sel = t; dirty = 1; return; } }
    if (wg_haekchen_getroffen(18, MN_OP_Y + 16, "Zeitlimit (Rekorde zaehlen)", x, y)) { zl_an = !zl_an; dirty = 1; return; }
    if (wg_haekchen_getroffen(18, MN_OP_Y + 32, "Maus lenken", x, y)) { maus_lenken = !maus_lenken; dirty = 1; return; }
    if (wg_knopf_getroffen(10, MN_KN_Y, 90, WG_KNOPF_H, x, y)) { spiel_starten(); return; }
    if (wg_knopf_getroffen(106, MN_KN_Y, 90, WG_KNOPF_H, x, y)) { hilfe = 1; dirty = 1; return; }
}

static void menue_zeichnen(float t) {
    /* Vorschau: das gewaehlte Auto dreht sich auf ebenem Grund */
    if (typ_lauf != typ_sel || str_lauf != 1 || W.nk == 0) auto_neu(1, typ_sel);
    float cx, cy, cz, vx, vy, vz; f3_schwerpunkt(&W, &cx, &cy, &cz, &vx, &vy, &vz);
    float a = t * 0.5f;
    d3_bild g = { vp, zb, VW, VH };
    d3_kam k;
    {
        float px = cx + f3_cos(a) * 9.0f, pz = cz + f3_sin(a) * 9.0f;
        float fx = cx - px, fz = cz - pz, fl = f3_sqrt(fx * fx + fz * fz);
        fx /= fl; fz /= fl;
        d3_kam_setzen(&k, px, cy + 2.2f, pz, cx + fz * 2.4f, cy + 0.2f, cz - fx * 2.4f, 480.0f);     /* Auto erscheint rechts */
    }
    b3_szene(&g, &k, &W, 0, 0);
    gfx_blit(win, 0, LH, VW, VH, vp);
    gfx_fill_rect(win, 0, LH + VH, VW, INFO_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, LH + VH, VW, INFO_H, 1);
    /* Titel */
    gfx_fill_rect(win, 0, LH, VW, 22, rgb(20, 24, 40));
    sp_mitte(win, VW / 2, LH + 6, "F A H R Z E U G", rgb(255, 225, 120));
    menue_ui(LH);
    zeiger_bereich(MN_LIST_X, LH + MN_SG_Y + 18, MN_LIST_W, MN_LIST_H, ZG_HAND);   /* Strecken */
    zeiger_bereich(18, LH + MN_FZ_Y + 14, 120, 52, ZG_HAND);                       /* Fahrzeuge */
    wg_text(12, LH + VH + 8, "Pfeile: Strecke und Fahrzeug waehlen   Enter: Start", 0);
    wg_text(12, LH + VH + 26, "1-5: Strecke direkt starten   Z: Zeitlimit   O: Maus lenken", 1);
    if (hilfe) hilfe_zeichnen(LH);
}

static void zeichnen(float dt) {
    wg_fenster_setzen(win);
    int n; const lk_t* K = leiste_aktuell(&n);
    if (modus == M_MENU) {
        menue_zeichnen((float)(sys_get_ticks() - menue_t0) * 0.01f);
        leiste_zeichnen(win, K, n, KLIENT_B);
        return;
    }
    d3_bild g = { vp, zb, VW, VH };
    d3_kam k; kamera_bauen(&k, dt);
    b3_szene(&g, &k, &W, gitter, verkehr_an ? &V : 0);
    gfx_blit(win, 0, LH, VW, VH, vp);
    if (maus_lenken && modus == M_PLAY && !pause_an && !hilfe) zeiger_bereich(0, LH, VW, VH, ZG_FADENKREUZ);
    info_zeichnen();
    if (hilfe) hilfe_zeichnen(LH);
    if (modus == M_ENDE) ende_overlay();
    if (pause_an && modus == M_PLAY) sp_mitte(win, VW / 2, LH + 20, "PAUSE", rgb(255, 255, 255));
    leiste_zeichnen(win, K, n, KLIENT_B);
}

/* ───────── Maus ───────── */
static void klick(int x, int y) {
    if (y < LH) { int n; const lk_t* K = leiste_aktuell(&n); int c, m; if (leiste_klick(K, n, KLIENT_B, x, y, &c, &m)) taste(c, m); return; }
    y -= LH;
    if (hilfe) { if (hilfe_klick(x, y)) { hilfe = 0; dirty = 1; } return; }
    if (modus == M_MENU) { menue_klick(x, y); return; }
    if (modus == M_ENDE) { int c = ende_klick(x, y); if (c) taste(c, 0); return; }
}

/* ───────── Hauptprogramm ───────── */
void _start(void) {
    win = -1;
    {
        int n1 = LK_N(KP), n2 = LK_N(KM);
        int h1 = leiste_hoehe(KP, n1, KLIENT_B), h2 = leiste_hoehe(KM, n2, KLIENT_B);
        LH = h1 > h2 ? h1 : h2;
    }
    win = win_create("Fahrzeug", 40, 4, KLIENT_B + 6, LH + VH + INFO_H + 24);
    if (win < 0) sys_exit();
    win_capture_rightclick(win);
    vp = (uint32_t*)sys_alloc(((uint64_t)VW * VH * 4 + 4095) / 4096);
    zb = (float*)sys_alloc(((uint64_t)VW * VH * 4 + 4095) / 4096);
    if (!vp || !zb) sys_exit();
    sp_seed();
    mods_laden();
    if (mod_fehler) meld("Eine Mod-Datei war nicht lesbar (siehe LIESMICH.TXT)");
    for (int i = 0; i < F3_STRECKEN; i++) best[i] = sp_hi_laden(F3_STRECKE_HI[i]);
    menue_t0 = sys_get_ticks();
    auto_neu(1, 0);
    struct event e;
    int laeuft = 1;
    uint64_t t_bild = sys_get_ticks();
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) { laeuft = 0; break; }
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_RKLICK) { if (modus == M_PLAY && e.param2 >= LH) rechts_klick = 1; }
            else if (e.type == EVT_MOVE) mx = e.param1;
        }
        uint64_t jetzt = sys_get_ticks();
        float dt_real = (float)(jetzt - t_bild) * 0.01f;
        if (dt_real > 0.1f) dt_real = 0.1f;
        t_bild = jetzt;
        int gestept = 0;
        if (modus == M_MENU) { dirty = 1; }
        else if (modus == M_PLAY || modus == M_ENDE) {
            if (modus == M_PLAY && !pause_an) {
                float dts = (float)(jetzt - t_letzte) * 0.01f; t_letzte = jetzt;
                if (dts > 0.1f) dts = 0.1f;
                sim_acc += dts * (zeitlupe ? 0.25f : 1.0f);
                int n = 0;
                while (sim_acc >= 1.0f / 60.0f && n < 4) {
                    float h = 1.0f / 60.0f;
                    /* Steuerung */
                    if (maus_lenken) {
                        float l = ((float)mx - (float)VW * 0.5f) / ((float)VW * 0.30f);
                        if (l > -0.06f && l < 0.06f) l = 0;
                        lenk_ziel = f3_klemm(l, -1.0f, 1.0f);
                        if (mouse_left_held()) W.gas = 1.0f;
                        if (rechts_klick) { bremse_stoss(); rechts_klick = 0; }
                    } else {
                        float ab = 1.2f * h;
                        if (lenk_ziel > 0) lenk_ziel = f3_max(0.0f, lenk_ziel - ab); else if (lenk_ziel < 0) lenk_ziel = f3_min(0.0f, lenk_ziel + ab);
                    }
                    rechts_klick = 0;
                    W.lenk = lenk_ziel;
                    if (verkehr_an) vk_schritt(&V, &W, h); else f3_schritt(&W, h);
                    b3_teilchen_erzeugen(&W);
                    b3_teilchen_schritt(h);
                    sim_acc -= h; n++;
                    if (W.aufprall > 6.0f && W.aufprall > aufprall_anzeige * 0.5f) {
                        if (aufprall_halten < 2.0f) st_spielen(W.aufprall > 15.0f ? ST_EXPLOSION : ST_ABLEGEN);   /* hoechstens alle 0,5 s */
                        aufprall_anzeige = W.aufprall; aufprall_halten = 2.5f;
                    }
                    if (W.nan_reset) { reparatur(); W.nan_reset = 0; meld("Berechnung entgleist - Fahrzeug neu aufgebaut."); break; }
                }
                if (sim_acc > 0.2f) sim_acc = 0;
                if (n) gestept = 1;
                if (aufprall_halten > 0) aufprall_halten -= dts;
                if (meldung_t > 0) meldung_t -= (int)(dts * 100.0f) + 1;
                if (W.sturz) ende_setzen(1);
                else if (zeitlimit > 0 && W.zeit >= zeitlimit) ende_setzen(0);
            } else if (modus == M_ENDE) {
                /* Welt laeuft nach dem Ende leise weiter (Teile kommen zur Ruhe) */
                gestept = 0;
            }
            if (gestept || dirty || (modus == M_ENDE && 0)) dirty = 1;
        }
        if (dirty) { zeichnen(dt_real > 0.0f ? dt_real : 0.01f); dirty = 0; }
        sys_sleep(1);
    }
    win_destroy(win);
    sys_exit();
}
