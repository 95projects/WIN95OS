/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Wuerfelwerk — eine Welt aus Wuerfeln in 3D: erkunden, abbauen, bauen, herstellen, ueberleben.
 * Spielkern: userlib/wwkern.h, Zeichner: userlib/wwbild.h, Netzspiel: userlib/wwnetz.h (alle am PC geprueft:
 * tools/wuerfelwerk_test.c). Gastgeber: spielnetz() (Kernel), Gast: netz_klartext_start() und Verwandte. */
#include "../userlib/w95lib.h"
#include "../userlib/leiste.h"
#include "../userlib/spiel.h"
#include "../userlib/spielton.h"
#include "../userlib/braucht.h"
#include "../userlib/wwbild.h"
#include "../userlib/wwnetz.h"
#include "../kernel/spielnetz.h"

#define RW 320                    /* gerechnet, doppelt so gross angezeigt */
#define RH 200
#define VW 640
#define VH 400
#define KB VW

static int win, LH, dirty = 1;
static struct ww_welt W;
static uint32_t* klein;
static uint32_t* gross;
static uint8_t* datei;
static struct spiel_eingabe EIN;
enum { M_SPIEL, M_INVENTAR, M_HILFE, M_NEU, M_NETZ, M_TRUHE, M_OFEN };
static int modus = M_HILFE, pause_an, fangen, auto_lauf, ton_an = 1;
static int kiste_idx, schlaf, seite_rez, seite_inv, seite_truhe;   /* offene Truhe/Ofen (Feld), im Bett, Blaettern */
static float schlaf_x, schlaf_z;
static int hunger_gemeldet;
static int knopf_abbauen, knopf_springen;   /* Knoepfe: wirken eine kurze Zeit wie eine gehaltene Taste */
static int maus_frei_gesehen;
static int beim_ende_speichern = 1;  /* 0: die Datei war nicht lesbar - nicht ungefragt ueberschreiben */
static char meldung[80]; static uint64_t meldung_bis;     /* sys_get_ticks, 0 = keine */

static void meld(const char* s) { int i = 0; while (s[i] && i < 79) { meldung[i] = s[i]; i++; } meldung[i] = 0; meldung_bis = sys_get_ticks() + 400; dirty = 1; }
static void ton(int n) { if (ton_an) st_spielen(n); }
static void ereignisse(int ev) {
    if (ev & EV_KNALL) { meld("Ein Knaller ist explodiert."); ton(ST_VERLOREN); }
    if (ev & EV_SCHUSS) ton(ST_PRALL);
    if (ev & EV_TOT) { meld("Du bist gestorben und wieder am Startplatz. Deine Sachen hast du noch."); ton(ST_VERLOREN); }
    else if (ev & EV_WEH) ton(ST_FEHLER);
    if (ev & (EV_ABGEBAUT | EV_GESETZT)) ton(ST_ABLEGEN);
    if (ev & EV_TREFFER) ton(ST_PRALL);
    if (ev & EV_BESIEGT) ton(ST_PUNKT);
    if (ev & EV_ESSEN) ton(ST_PUNKT);
    if (ev & EV_AUFGEHOBEN) ton(ST_ABLEGEN);
    if (ev & EV_GESCHLAFEN) { schlaf = 0; meld("Guten Morgen."); }
}

/* ───────── Speichern und Laden ───────── */
static char arg_pfad[264];                            /* per Doppelklick geoeffnete Welt */
static void welt_pfad(char* p) {
    if (arg_pfad[0]) { int i = 0; while (arg_pfad[i]) { p[i] = arg_pfad[i]; i++; } p[i] = 0; return; }
    int n = programm_datenordner(p, 80);
    if (n > 0) p[n++] = '\\';
    else { const char* v = "C:\\WIN95OS\\SYSTEM\\"; for (n = 0; v[n]; n++) p[n] = v[n]; }
    const char* name = "WELT.WWF";
    for (int i = 0; name[i]; i++) p[n++] = name[i];
    p[n] = 0;
}
/* Netzspiel */
enum { NETZ_AUS, NETZ_GASTGEBER, NETZ_VERBINDET, NETZ_GAST };
static int netz = NETZ_AUS;
static int speichern(void) {
    if (netz == NETZ_GAST) { meld("Als Gast wird nicht gespeichert - die Welt ist beim Gastgeber."); return 0; }
    char p[264]; welt_pfad(p);
    unsigned len = ww_speichern(&W, datei);
    file_delete(p);                                   /* Schreiben kuerzt nicht: alte Datei weg */
    if (file_create(p) != 0) { meld("Speichern nicht moeglich."); return 0; }
    int fd = file_open(p);
    if (fd < 0) { meld("Speichern nicht moeglich."); return 0; }
    int n = file_write(fd, datei, len);
    file_close(fd);
    if (n != (int)len) { meld("Speichern unvollstaendig - ist der Datentraeger voll?"); return 0; }
    beim_ende_speichern = 1;
    meld("Welt gespeichert.");
    return 1;
}
static int laden(void) {
    char p[264]; welt_pfad(p);
    int fd = file_open(p);
    if (fd < 0) return 0;
    unsigned len = 0;
    while (len < WW_DATEI_MAX) {
        int n = file_read(fd, datei + len, WW_DATEI_MAX - len);
        if (n <= 0) break;
        len += (unsigned)n;
    }
    file_close(fd);
    if (ww_laden(&W, datei, len) == 0) return 1;
    return len > 4 && datei[0] == 'W' && datei[1] == 'W' && datei[2] == '0' && datei[3] == '1' ? -2 : -1;
}
static void neue_welt(void) {
    ww_neu(&W, sp_zufall());
    auto_lauf = 0; pause_an = 0; schlaf = 0;
}
static void zeichnen(void);
/* die eigene Welt: laden oder neu erzeugen (beim Start und nach dem Netzspiel) */
static void eigene_welt(void) {
    beim_ende_speichern = 1;
    int g = laden();
    if (g != 1) neue_welt();
    if (g < 0) {
        beim_ende_speichern = 0;
        meld(g == -2 ? "Alte, kleinere Welt: neue erzeugt. Strg+S ueberschreibt die alte."
                     : "Welt nicht lesbar - neue Welt. Strg+S ueberschreibt die alte Datei.");
    }
    auto_lauf = 0; pause_an = 0; schlaf = 0;
}

/* ───────── Netzspiel ───────── */
static struct wwn_gast GAST[WW_SPIELER];          /* Plaetze 1..3, Kernel-Platz = Platz - 1 */
static struct wwn_klient KL;
static uint8_t* netz_puffer;                      /* 4 x WWN_AUS */
static uint8_t netz_ein[4096], netz_fp[32];
static int netz_h = -1, gaeste;
static uint64_t netz_t_lage, netz_t_alt;
static char ip_text[20], netz_status[96];
static void netz_melde(const char* s) { int i = 0; while (s[i] && i < 95) { netz_status[i] = s[i]; i++; } netz_status[i] = 0; meld(s); }
static void gaeste_zaehlen(void) { gaeste = 0; for (int i = 1; i < WW_SPIELER; i++) gaeste += GAST[i].da && GAST[i].hallo; dirty = 1; }
/* Kennung dieses Rechners fuer fremde Welten: einmal ausgewuerfelt, liegt im eigenen Datenordner */
static int kennung_holen(uint8_t* id) {
    char p[120];
    int n = programm_datenordner(p, 80);
    if (n > 0) p[n++] = '\\';
    else { const char* v = "C:\\WIN95OS\\SYSTEM\\"; for (n = 0; v[n]; n++) p[n] = v[n]; }
    const char* name = "SPIELER.ID";
    for (int i = 0; name[i]; i++) p[n++] = name[i];
    p[n] = 0;
    int fd = file_open(p);
    if (fd >= 0) {
        int r = file_read(fd, id, 8);
        file_close(fd);
        if (r == 8) return 1;
        file_delete(p);
    }
    uint8_t ip[4] = { 0 };
    uint32_t utc = 0; int versatz = 0;
    zeit_utc(&utc, &versatz);
    spielnetz(SPN_EIGENE_IP, 0, ip, 4);
    uint64_t h = 1469598103934665603ull;               /* Uhrzeit, Laufzeit, Zufall und Adresse vermischen */
    uint32_t teil[4] = { utc, (uint32_t)sys_get_ticks(), sp_zufall(), (uint32_t)ip[0] | (uint32_t)ip[1] << 8 | (uint32_t)ip[2] << 16 | (uint32_t)ip[3] << 24 };
    for (int i = 0; i < 16; i++) h = (h ^ ((const uint8_t*)teil)[i]) * 1099511628211ull;
    for (int i = 0; i < 8; i++) id[i] = (uint8_t)(h >> (8 * i));
    if (file_create(p) != 0 || (fd = file_open(p)) < 0) return 0;
    int r = file_write(fd, id, 8);
    file_close(fd);
    return r == 8;
}
static int kennung_fest;                          /* 0: liess sich nicht speichern, gilt nur bis zum Beenden */
/* Verbindung als Gast ordentlich beenden: letzten Stand noch melden */
static void gast_abmelden(void) {
    wwn_rucksack(&KL, &W);
    while (KL.l.n) {
        const uint8_t* p; unsigned n = wwn_stueck(&KL.l, &p);
        if (netz_senden(netz_h, p, (int)n) != (int)n) break;
        wwn_verschickt(&KL.l, n);
    }
    netz_schliessen(netz_h);
}
static void netz_beenden(void) {
    if (netz == NETZ_GASTGEBER) {
        spielnetz(SPN_ENDE, 0, 0, 0);
        for (int i = 1; i < WW_SPIELER; i++) { GAST[i].da = 0; W.mit[i].da = 0; }
    } else if (netz == NETZ_VERBINDET) netz_verbinden_status(netz_fp, 1);
    else if (netz == NETZ_GAST) gast_abmelden();
    int war_gast = netz == NETZ_GAST && KL.platz;
    netz = NETZ_AUS; netz_h = -1; gaeste = 0; dirty = 1;
    if (war_gast) eigene_welt();
}
static void netz_gastgeber(void) {
    int r = spielnetz(SPN_OEFFNEN, WWN_PORT, 0, 0);
    if (r == -2) netz_melde("Geht nicht: Bildschirm- oder Dateifreigabe benutzt den Netzwerk-Eingang.");
    else if (r == -3) netz_melde("Kein Netzwerk gefunden.");
    else if (r == -4) netz_melde("Ein anderes Programm ist schon Gastgeber.");
    else if (r < 0) netz_melde("Braucht Win95OS v0.3.5 oder neuer und das Recht Netzwerk.");
    else {
        netz = NETZ_GASTGEBER; W.naender = 0; netz_status[0] = 0; gaeste = 0;
        for (int i = 0; i < WW_SPIELER; i++) { GAST[i].da = 0; W.mit[i].da = 0; }
        netz_t_lage = sys_get_ticks();
    }
    dirty = 1;
}
/* "a.b.c.d" -> Adresse (erstes Oktett im niedrigsten Byte), 0 = unbrauchbar */
static uint32_t ip_lesen(const char* t) {
    uint32_t ip = 0;
    for (int teil = 0; teil < 4; teil++) {
        int v = 0, n = 0;
        while (*t >= '0' && *t <= '9' && n < 3) { v = v * 10 + *t++ - '0'; n++; }
        if (!n || v > 255 || (teil < 3 && *t++ != '.')) return 0;
        ip |= (uint32_t)v << (8 * teil);
    }
    return *t ? 0 : ip;
}
static void netz_beitreten(void) {
    uint32_t ip = ip_lesen(ip_text);
    if (!ip) { netz_melde("Bitte eine Adresse wie 192.168.1.20 eingeben."); return; }
    if (netz_klartext_start(ip, WWN_PORT, 0) != 0) { netz_melde("Verbinden gerade nicht moeglich (Netzwerk belegt oder Recht fehlt)."); return; }
    netz = NETZ_VERBINDET; netz_status[0] = 0; dirty = 1;
}
static void gast_weg(int i) {
    int war = GAST[i].hallo;
    spielnetz(SPN_TRENNEN, i - 1, 0, 0);
    wwn_gast_weg(&W, &GAST[i], i);
    gaeste_zaehlen();
    if (!war) return;
    /* gleich sichern, was die Welt ueber den Gast weiss */
    if (beim_ende_speichern && speichern()) meld("Ein Mitspieler ist gegangen. Welt gespeichert.");
    else meld("Ein Mitspieler ist gegangen.");
}
/* bei jedem Durchlauf, unabhaengig davon, ob gerade gespielt wird */
static void netz_bedienen(void) {
    uint64_t jetzt = sys_get_ticks();
    float vergangen = (float)(jetzt - netz_t_alt) * 0.01f; netz_t_alt = jetzt;
    if (vergangen > 1) vergangen = 1;
    if (netz == NETZ_VERBINDET) {
        int r = netz_verbinden_status(netz_fp, 0);
        if (r == -9) return;
        if (r < 0) { netz = NETZ_AUS; netz_melde("Keine Verbindung. Ist das Spiel dort geoeffnet?"); return; }
        netz_h = r;
        if (beim_ende_speichern && !speichern()) {        /* die eigene Welt sichern, bevor die fremde kommt */
            netz_schliessen(netz_h); netz = NETZ_AUS;
            netz_melde("Nicht beigetreten: die eigene Welt liess sich nicht speichern.");
            return;
        }
        netz = NETZ_GAST;
        static uint8_t id[8]; static int id_da;
        if (!id_da) { kennung_fest = kennung_holen(id); id_da = 1; }
        for (int i = 0; i < 8; i++) KL.id[i] = id[i];
        wwn_klient_neu(&KL, netz_puffer);
        netz_t_lage = jetzt;
    }
    if (netz == NETZ_GAST) {
        int war_bereit = KL.bereit, ev = 0, ende = 0;
        for (int k = 0; k < 64; k++) {
            int n = netz_lesen(netz_h, netz_ein, sizeof netz_ein);
            if (n == 0) break;
            if (n < 0) { ende = 1; break; }
            int e = wwn_klient_empfang(&W, &KL, netz_ein, (unsigned)n);
            if (e < 0) { ende = 1; break; }
            ev |= e; KL.stille = 0; dirty = 1;
        }
        KL.stille += vergangen;
        static uint64_t t_schau;
        if (KL.bereit && jetzt - netz_t_lage >= 5) { netz_t_lage = jetzt; wwn_ich(&KL, &W, schlaf); wwn_rucksack(&KL, &W); }
        if (KL.bereit && (modus == M_TRUHE || modus == M_OFEN) && jetzt - t_schau >= 50) { t_schau = jetzt; wwn_schau(&KL, kiste_idx); }
        while (!ende && KL.l.n) {
            const uint8_t* p; unsigned n = wwn_stueck(&KL.l, &p);
            if (netz_senden(netz_h, p, (int)n) != (int)n) { ende = 1; break; }
            wwn_verschickt(&KL.l, n);
        }
        if (KL.voll) { netz_beenden(); netz_melde("Das Spiel ist voll."); return; }
        if (ende || KL.l.kaputt || KL.stille > 15) { netz_beenden(); netz_melde("Verbindung zum Gastgeber beendet."); return; }
        ereignisse(ev);
        if (!war_bereit && KL.bereit) { modus = M_SPIEL; meld(KL.nicht_gemerkt ? "Diese Kennung spielt schon mit: deine Sachen werden nicht gemerkt." :
                       !kennung_fest ? "Du bist dabei. Deine Sachen gelten nur bis zum Beenden." :
                       KL.zurueck ? "Du bist wieder da, mit deinen Sachen von zuletzt." : "Du bist dabei.");
        }
        return;
    }
    if (netz != NETZ_GASTGEBER) return;
    int s = spielnetz(SPN_ANNEHMEN, 0, 0, 0);
    if (s == -2) { netz_beenden(); netz_melde("Netzwerk-Eingang von einem anderen Programm uebernommen - Spiel geschlossen."); return; }
    if (s >= 0 && s < SPN_PLAETZE) wwn_gast_neu(&GAST[s + 1], netz_puffer + (s + 1) * WWN_AUS);
    int lage = jetzt - netz_t_lage >= 5;
    if (lage) netz_t_lage = jetzt;
    for (int i = 1; i < WW_SPIELER; i++) {
        struct wwn_gast* g = &GAST[i];
        if (!g->da) continue;
        int weg = 0, war = g->hallo;
        for (int k = 0; k < 16; k++) {
            int n = spielnetz(SPN_LESEN, i - 1, netz_ein, sizeof netz_ein);
            if (n == 0) break;
            if (n < 0 || wwn_gast_empfang(&W, g, i, netz_ein, (unsigned)n)) { weg = 1; break; }
        }
        g->stille += vergangen;
        if (!war && g->hallo) { gaeste_zaehlen(); meld("Ein Mitspieler ist da."); }
        if (!weg) wwn_welt_pumpen(&W, g);
        if (weg || g->l.kaputt || g->stille > (g->welt_fertig ? 15 : 30)) gast_weg(i);
    }
    wwn_bloecke_verteilen(&W, GAST);
    if (lage) wwn_lage_verteilen(&W, GAST);
    for (int i = 1; i < WW_SPIELER; i++) {
        struct wwn_gast* g = &GAST[i];
        for (int k = 0; k < 8 && g->da && g->l.n; k++) {
            const uint8_t* p; unsigned n = wwn_stueck(&g->l, &p);
            if (n > 16384) n = 16384;
            int weg = spielnetz(SPN_SENDEN, i - 1, (void*)p, (int)n);
            if (weg < 0) { gast_weg(i); break; }
            if (!weg) break;
            wwn_verschickt(&g->l, (unsigned)weg);
        }
    }
}
/* eine Tat: allein und beim Gastgeber sofort, als Gast ueber den Gastgeber */
static int tun(const struct ww_tat* t) {
    if (netz == NETZ_GAST) { wwn_tat(&KL, t); return -1; }
    int ev = ww_selbst_tun(&W, t);
    ereignisse(ev);
    return ev;
}
static void angreifen_oder(int* abbauen_knopf) {
    struct ww_tat t;
    if (ww_angriff_plan(&W, &t)) { tun(&t); ton(t.art == T_SCHUSS ? ST_PRALL : ST_ABLEGEN); dirty = 1; return; }
    if (abbauen_knopf) *abbauen_knopf = 800;          /* bis der Block weg ist (auch harte), hoechstens 16 s */
}
static void ins_bett(int idx) {
    if (ww_unruhe(&W, W.s.x, W.s.y, W.s.z)) { meld("Mit Ungeheuern in der Naehe kann man nicht schlafen."); return; }
    W.bett = idx + 1;
    if (!ww_nacht(&W)) { meld("Hier wachst du ab jetzt auf. Schlafen geht nur nachts."); return; }
    if (netz == NETZ_AUS) {
        W.zeit = 0.03f; W.tage++;
        for (int i = 0; i < WW_WESEN; i++) W.w[i].art = 0;
        meld("Guten Morgen.");
    } else { schlaf = 1; schlaf_x = W.s.x; schlaf_z = W.s.z; meld("Du liegst im Bett. Morgen wird es, wenn alle schlafen."); }
}
static void benutzen(void) {
    struct ww_tat t;
    int g = W.leiste[W.wahl];
    int r = ww_benutzen_plan(&W, &t);
    if (r == BN_TAT) {
        int ev = tun(&t);
        if (!ev && (t.art == T_FUETTERN || t.art == T_MELKEN || t.art == T_SCHEREN)) meld("Gerade nicht: das Tier braucht noch Zeit.");
        if (t.art == T_SCHUSS) ton(ST_PRALL);
    } else if (r == BN_TRUHE || r == BN_OFEN) {
        kiste_idx = (int)t.idx; seite_truhe = 0; modus = r == BN_TRUHE ? M_TRUHE : M_OFEN; fangen = 0;
        if (netz == NETZ_GAST) { W.truhe[0].idx = 0; W.ofen[0].idx = 0; wwn_schau(&KL, kiste_idx); }
    } else if (r == BN_BETT) ins_bett((int)t.idx);
    else if (r == BN_GEGESSEN) ton(ST_PUNKT);
    else if (r == BN_ANGEZOGEN) { ton(ST_ABLEGEN); meld("Angezogen."); }
    else if (g == I_BOGEN && !W.inv[I_PFEIL]) meld("Kein Pfeil mehr.");
    else if (ww_naehrwert(g) && W.inv[g] && W.s.hunger >= 20) meld("Du bist satt.");
    dirty = 1;
}

/* ───────── Leiste (jede Taste auch als Knopf) ───────── */
static int an_fang(void) { return fangen; }
static int an_lauf(void) { return auto_lauf; }
static int an_pause(void) { return pause_an; }
static int an_inv(void) { return modus == M_INVENTAR; }
static int an_hilfe(void) { return modus == M_HILFE; }
static int an_ton(void) { return ton_an; }
static int an_netz(void) { return netz != NETZ_AUS; }
static int ohne_netz(void) { return netz == NETZ_AUS; }
static int im_spiel(void) { return modus == M_SPIEL && !pause_an; }
static const lk_t KN[] = {
    { "Maus fangen", 'm', 0, an_fang, im_spiel }, { "Inventar", 'e', 0, an_inv, 0 }, { "Speichern", 's', MOD_STRG, 0, 0 },
    { "Neue Welt", 'n', 0, 0, ohne_netz }, { "Mehrspieler", 'g', 0, an_netz, 0 }, { "Pause", 'p', 0, an_pause, 0 },
    { "Ton", 't', 0, an_ton, 0 }, { "Hilfe", 'h', 0, an_hilfe, 0 },
    LK_TRENNER,
    { "Laufen", 'l', 0, an_lauf, im_spiel }, { "Drehen <", KEY_LINKS, 0, 0, im_spiel }, { "Drehen >", KEY_RECHTS, 0, 0, im_spiel },
    { "Blick auf", KEY_HOCH, 0, 0, im_spiel }, { "Blick ab", KEY_RUNTER, 0, 0, im_spiel }, { "Springen", ' ', 0, 0, im_spiel },
    { "Abbauen", 'f', 0, 0, im_spiel }, { "Benutzen", 'r', 0, 0, im_spiel } };

/* ───────── Befehle ───────── */
static void taste(int c, int mod) {
    if (c >= 'A' && c <= 'Z') c += 32;
    if ((mod & MOD_STRG) || c == 19) { if (c == 's' || c == 19) speichern(); dirty = 1; return; }
    if (modus == M_NETZ) {
        int n = 0; while (ip_text[n]) n++;
        if (c == 27 || c == 'g') modus = M_SPIEL;
        else if (netz == NETZ_AUS && ((c >= '0' && c <= '9') || c == '.' || c == ',') && n < 15) { ip_text[n] = c == ',' ? '.' : (char)c; ip_text[n + 1] = 0; }
        else if (netz == NETZ_AUS && c == 8 && n) ip_text[n - 1] = 0;
        else if (netz == NETZ_AUS && c == '\n') netz_beitreten();
        dirty = 1; return;
    }
    if (c == 'g') modus = M_NETZ;
    else if (c == 'h') modus = modus == M_HILFE ? M_SPIEL : M_HILFE;
    else if (c == 'n') { if (netz == NETZ_AUS) modus = modus == M_NEU ? M_SPIEL : M_NEU; else if (modus != M_NEU) meld("Neue Welt erst nach dem Netzspiel."); }
    else if (c == 'e') modus = modus == M_INVENTAR ? M_SPIEL : M_INVENTAR;
    else if (c == 27) { if (fangen) fangen = 0; else modus = M_SPIEL; }
    else if (c == 't') ton_an = !ton_an;
    else if (c == 'p') pause_an = !pause_an;
    else if (modus == M_NEU) { if (c == 'j' || c == '\n') { neue_welt(); modus = M_SPIEL; meld("Neue Welt. Gespeichert wird sie mit Strg+S oder beim Beenden."); } }
    else if (modus == M_INVENTAR) {
        if (c >= '1' && c <= '9') W.wahl = c - '1';
        else if (c == KEY_RECHTS) seite_rez++;
        else if (c == KEY_LINKS) seite_rez--;
        else if (c == KEY_RUNTER) seite_inv++;
        else if (c == KEY_HOCH) seite_inv--;
    }
    else if (modus == M_TRUHE) { if (c == KEY_RECHTS || c == KEY_RUNTER) seite_truhe++; else if (c == KEY_LINKS || c == KEY_HOCH) seite_truhe--; else if (c == 'r') modus = M_SPIEL; }
    else if (modus == M_OFEN) { if (c == 'r') modus = M_SPIEL; }
    else if (modus == M_HILFE) { if (c == '\n' || c == ' ') modus = M_SPIEL; }
    else if (!pause_an) {
        if (c == 'm') { fangen = !fangen; maus_frei_gesehen = 0; }
        else if (c == 'l') auto_lauf = !auto_lauf;
        else if (c >= '1' && c <= '9') W.wahl = c - '1';
        else if (c == KEY_LINKS) W.s.gier -= 0.12f;
        else if (c == KEY_RECHTS) W.s.gier += 0.12f;
        else if (c == KEY_HOCH) W.s.neigung += 0.1f;
        else if (c == KEY_RUNTER) W.s.neigung -= 0.1f;
        else if (c == ' ') knopf_springen = 12;
        else if (c == 'f') angreifen_oder(&knopf_abbauen);
        else if (c == 'r') benutzen();
    }
    if (modus != M_SPIEL || pause_an) fangen = 0;
    dirty = 1;
}

/* ───────── Zeichnen ───────── */
#define PX 10
#define PW 620
static void tafel(const char* titel, int h) {
    int y = LH + (VH - h) / 2;
    gfx_fill_rect(win, PX, y, PW, h, COLOR_GREY);
    gfx_draw_bevel(win, PX, y, PW, h, 1);
    wg_gruppe(PX + 8, y + 8, PW - 16, h - 16, titel);
}
#define HILFE_N 17
#define TAFEL_H 392
static void hilfe_zeichnen(void) {
    static const char* const z[HILFE_N] = {
        "W A S D: gehen      Leertaste: springen      Umschalt: rennen",
        "Ins Bild klicken (oder M): Maus fangen. Esc gibt sie frei.",
        "Links / F: abbauen, schlagen, mit dem Bogen schiessen.",
        "Rechts / R: benutzen - setzen, essen, anziehen, Tuer, Truhe, Ofen, Bett.",
        "Ohne Maus: Pfeile = umsehen.   1-9 oder Rad: Platz in der Leiste.",
        "E: Inventar und Herstellen. Werkzeuge brauchen eine Werkbank nahebei.",
        "Erze nur mit Hacke: Eisen ab Stein, Gold und Diamant ab Eisen.",
        "Ofen: schmilzt Erz, Sand und Bruchstein, braet Fleisch - mit Kohle.",
        "Acker: Feldhacke auf Gras, dann Samen. Reifes Korn ergibt Brot.",
        "Huehner legen Eier, Schafe lassen Wolle fallen, Schweine finden Samen.",
        "Kuehe melkt man mit einem Eimer, Schafe schert man mit einer Schere.",
        "Nachwuchs: zwei Tiere fuettern (Huhn: Samen, sonst Korn).",
        "Bett (Wolle, Bretter): nachts schlafen und dort wieder aufwachen.",
        "Hunger: wer satt ist, heilt. Ruestung aus Leder, Eisen oder Diamant.",
        "Nachts: Zombies, Skelette, Knaller. Lampen halten sie fern.",
        "Mehrspieler: G.   Gespeichert wird mit Strg+S und beim Schliessen.",
        "Jede Taste gibt es auch als Knopf.",
    };
    tafel("Wuerfelwerk", TAFEL_H);
    int y = LH + (VH - TAFEL_H) / 2;
    for (int i = 0; i < HILFE_N; i++) wg_text(PX + 18, y + 24 + i * 18, z[i], 0);
    wg_knopf(PX + PW / 2 - 50, y + TAFEL_H - 46, 100, WG_KNOPF_H, "Spielen", 0, 1);
}
#define IH 392
#define RZ 20                      /* Zeilenhoehe Rezeptliste */
#define REZ_SEITE 13
#define INV_SEITE 15
static void text_dazu(char* b, int* n, const char* s) { while (*s && *n < 95) b[(*n)++] = *s++; b[*n] = 0; }
static void zahl_dazu(char* b, int* n, int v) { char z[12]; sp_zahl(z, v); text_dazu(b, n, z); }
static void stueck_text(int g, int zahl, char* b) { int n = 0; b[0] = 0; zahl_dazu(b, &n, zahl); text_dazu(b, &n, " "); text_dazu(b, &n, tr_schwach(ww_name(g))); }
static void rezept_text(int i, char* b) {
    const struct ww_rezept* r = &ww_rezepte[i]; int n = 0;
    zahl_dazu(b, &n, r->n); text_dazu(b, &n, " "); text_dazu(b, &n, tr_schwach(ww_name(r->raus)));
    while (n < 17) text_dazu(b, &n, " ");
    text_dazu(b, &n, tr_schwach("aus ")); zahl_dazu(b, &n, r->an); text_dazu(b, &n, " "); text_dazu(b, &n, tr_schwach(ww_name(r->a)));
    if (r->bn) { text_dazu(b, &n, ", "); zahl_dazu(b, &n, r->bn); text_dazu(b, &n, " "); text_dazu(b, &n, tr_schwach(ww_name(r->b))); }
    if (r->cn) { text_dazu(b, &n, ", "); zahl_dazu(b, &n, r->cn); text_dazu(b, &n, " "); text_dazu(b, &n, tr_schwach(ww_name(r->c))); }
}
/* eine Liste der vorhandenen Gegenstaende */
static int inv_liste[I_ANZ];
static int inv_sammeln(const uint16_t* inv) { int n = 0; for (int i = 1; i < I_ANZ; i++) if (inv[i]) inv_liste[n++] = i; return n; }
static int seiten(int n, int je) { return n ? (n + je - 1) / je : 1; }
static int seite_ok(int* s, int n, int je) { int m = seiten(n, je); if (*s >= m) *s = m - 1; if (*s < 0) *s = 0; return m; }
static void blaettern(int x, int y, int seite, int von) {
    char b[24]; int n = 0; b[0] = 0;
    zahl_dazu(b, &n, seite + 1); text_dazu(b, &n, " / "); zahl_dazu(b, &n, von);
    wg_knopf(x, y, 26, WG_KNOPF_H, "<", 0, seite > 0);
    wg_text(x + 34, y + 4, b, 0);
    wg_knopf(x + 90, y, 26, WG_KNOPF_H, ">", 0, seite < von - 1);
}
static int blaetter_klick(int bx, int by, int x, int y, int* seite) {
    if (wg_knopf_getroffen(bx, by, 26, WG_KNOPF_H, x, y)) { (*seite)--; return 1; }
    if (wg_knopf_getroffen(bx + 90, by, 26, WG_KNOPF_H, x, y)) { (*seite)++; return 1; }
    return 0;
}
static void inventar_zeichnen(void) {
    tafel("Inventar und Herstellen", IH);
    int y = LH + (VH - IH) / 2, n = inv_sammeln(W.inv), m = seite_ok(&seite_inv, n, INV_SEITE);
    wg_text(PX + 18, y + 22, "Zum Nehmen klicken", 1);
    for (int i = 0; i < INV_SEITE && seite_inv * INV_SEITE + i < n; i++) {
        int g = inv_liste[seite_inv * INV_SEITE + i]; char b[96];
        stueck_text(g, W.inv[g], b);
        wg_text(PX + 18, y + 40 + i * 16, b, W.leiste[W.wahl] == g);
    }
    if (!n) wg_text(PX + 18, y + 40, "(leer)", 1);
    blaettern(PX + 18, y + 40 + INV_SEITE * 16 + 2, seite_inv, m);
    int mr = seite_ok(&seite_rez, WW_REZEPTE, REZ_SEITE);
    for (int i = 0; i < REZ_SEITE && seite_rez * REZ_SEITE + i < WW_REZEPTE; i++) {
        int r = seite_rez * REZ_SEITE + i; char b[96]; rezept_text(r, b);
        int k = ww_kann(&W, r);
        wg_text(PX + 180, y + 26 + i * RZ, b, k != 0);
        wg_knopf(PX + PW - 68, y + 22 + i * RZ, 54, RZ - 1, "Bauen", 0, k == 0);
    }
    blaettern(PX + 180, y + 24 + REZ_SEITE * RZ, seite_rez, mr);
    wg_text(PX + 312, y + 28 + REZ_SEITE * RZ, ww_bank_nah(&W) ? "Werkbank ist in der Naehe." : "Keine Werkbank in der Naehe.", 1);
    /* Ruestung: Klick zieht aus */
    wg_text(PX + 18, y + IH - 68, "Angezogen:", 0);
    for (int i = 0; i < 4; i++)
        wg_knopf(PX + 110 + i * 124, y + IH - 72, 120, WG_KNOPF_H, W.ruest[i] ? ww_name(W.ruest[i]) : "-", 0, W.ruest[i] != 0);
    wg_knopf(PX + PW / 2 - 50, y + IH - 40, 100, WG_KNOPF_H, "Schliessen", 0, 1);
}
static void inventar_klick(int x, int y) {
    int ty = LH + (VH - IH) / 2, n = inv_sammeln(W.inv);
    for (int i = 0; i < REZ_SEITE && seite_rez * REZ_SEITE + i < WW_REZEPTE; i++)
        if (wg_knopf_getroffen(PX + PW - 68, ty + 22 + i * RZ, 54, RZ - 1, x, y)) {
            int r = seite_rez * REZ_SEITE + i;
            if (ww_herstellen(&W, r)) ton(ST_PUNKT);
            else meld(ww_kann(&W, r) == 2 ? "Dafuer braucht es eine Werkbank in der Naehe." : "Dafuer fehlt Material.");
            return;
        }
    if (blaetter_klick(PX + 180, ty + 24 + REZ_SEITE * RZ, x, y, &seite_rez)) return;
    if (blaetter_klick(PX + 18, ty + 40 + INV_SEITE * 16 + 2, x, y, &seite_inv)) return;
    for (int i = 0; i < 4; i++) if (wg_knopf_getroffen(PX + 110 + i * 124, ty + IH - 72, 120, WG_KNOPF_H, x, y)) { ww_ausziehen(&W, i); return; }
    int z = (y - ty - 40) / 16, nr = seite_inv * INV_SEITE + z;
    if (x >= PX + 14 && x < PX + 176 && y >= ty + 40 && z < INV_SEITE && nr < n) {
        int g = inv_liste[nr];
        if (ww_ruest_platz(g) >= 0) { if (ww_anziehen(&W, g)) ton(ST_ABLEGEN); return; }
        for (int i = 0; i < 9; i++) if (W.leiste[i] == g) W.leiste[i] = W.leiste[W.wahl];
        W.leiste[W.wahl] = (uint8_t)g; return;
    }
    if (wg_knopf_getroffen(PX + PW / 2 - 50, ty + IH - 40, 100, WG_KNOPF_H, x, y)) taste('e', 0);
}

/* Truhe: links der Rucksack, rechts die Truhe. Ein Knopf verschiebt alles von einer Sache. */
#define TR_SEITE 12
static const uint16_t leer_inv[I_ANZ];
static const uint16_t* truhe_inv(void) { struct ww_truhe* t = ww_truhe_bei(&W, kiste_idx, 0); return t ? t->inv : leer_inv; }
static void truhe_zeichnen(void) {
    tafel("Truhe", IH);
    int y = LH + (VH - IH) / 2;
    static int links[I_ANZ], rechts[I_ANZ];
    int nl = inv_sammeln(W.inv); for (int i = 0; i < nl; i++) links[i] = inv_liste[i];
    int nr = inv_sammeln(truhe_inv()); for (int i = 0; i < nr; i++) rechts[i] = inv_liste[i];
    int m = seite_ok(&seite_truhe, nl > nr ? nl : nr, TR_SEITE);
    wg_text(PX + 18, y + 24, "Rucksack (Klick: in die Truhe)", 0);
    wg_text(PX + 318, y + 24, "Truhe (Klick: nehmen)", 0);
    for (int i = 0; i < TR_SEITE; i++) {
        int k = seite_truhe * TR_SEITE + i; char b[96];
        if (k < nl) { stueck_text(links[k], W.inv[links[k]], b); wg_knopf(PX + 18, y + 44 + i * 23, 280, 22, b, 0, 1); }
        if (k < nr) { stueck_text(rechts[k], truhe_inv()[rechts[k]], b); wg_knopf(PX + 318, y + 44 + i * 23, 280, 22, b, 0, 1); }
    }
    if (!nr) wg_text(PX + 318, y + 48, "(leer)", 1);
    blaettern(PX + 18, y + IH - 40, seite_truhe, m);
    wg_knopf(PX + PW / 2 - 50, y + IH - 40, 100, WG_KNOPF_H, "Schliessen", 0, 1);
}
static void truhe_klick(int x, int y) {
    int ty = LH + (VH - IH) / 2;
    if (wg_knopf_getroffen(PX + PW / 2 - 50, ty + IH - 40, 100, WG_KNOPF_H, x, y)) { modus = M_SPIEL; return; }
    if (blaetter_klick(PX + 18, ty + IH - 40, x, y, &seite_truhe)) return;
    for (int i = 0; i < TR_SEITE; i++) {
        int k = seite_truhe * TR_SEITE + i;
        if (wg_knopf_getroffen(PX + 18, ty + 44 + i * 23, 280, 22, x, y) && k < inv_sammeln(W.inv)) {
            int g = inv_liste[k];
            struct ww_tat t = { T_TRUHE_REIN, (uint8_t)g, W.inv[g], (uint32_t)kiste_idx, 0, 0 };
            if (truhe_inv()[g] + t.n > 999) { meld("So viel passt nicht in die Truhe."); return; }
            ww_nimm(&W, g, t.n); tun(&t); ton(ST_ABLEGEN); return;
        }
        if (wg_knopf_getroffen(PX + 318, ty + 44 + i * 23, 280, 22, x, y) && k < inv_sammeln(truhe_inv())) {
            struct ww_tat t = { T_TRUHE_RAUS, (uint8_t)inv_liste[k], 1, (uint32_t)kiste_idx, 0, 0 };
            tun(&t); ton(ST_ABLEGEN); return;
        }
    }
}
/* Ofen: was hinein kann, steht als Knopf da */
static int ofen_wahl[8];
static int ofen_sammeln(void) {
    static const uint8_t geht[] = { B_EISENERZ, B_GOLDERZ, I_FLEISCH, B_SAND, B_BRUCH, I_KOHLE };
    int n = 0; for (unsigned i = 0; i < sizeof geht; i++) if (W.inv[geht[i]]) ofen_wahl[n++] = geht[i];
    return n;
}
static void ofen_zeichnen(void) {
    tafel("Ofen", IH);
    int y = LH + (VH - IH) / 2, x = PX + 24;
    const struct ww_ofen* o = ww_ofen_bei(&W, kiste_idx, 0);
    static const struct ww_ofen kalt;
    if (!o) o = &kalt;
    char b[96]; int n;
    n = 0; b[0] = 0; text_dazu(b, &n, tr_schwach("Darin:")); text_dazu(b, &n, " ");
    if (o->n_ein) { zahl_dazu(b, &n, o->n_ein); text_dazu(b, &n, " "); text_dazu(b, &n, tr_schwach(ww_name(o->ein))); } else text_dazu(b, &n, "-");
    wg_text(x, y + 30, b, 0);
    n = 0; b[0] = 0; text_dazu(b, &n, tr_schwach("Kohle:")); text_dazu(b, &n, " "); zahl_dazu(b, &n, o->kohle);
    wg_text(x, y + 50, b, 0);
    n = 0; b[0] = 0; text_dazu(b, &n, tr_schwach("Fertig:")); text_dazu(b, &n, " ");
    if (o->n_aus) { zahl_dazu(b, &n, o->n_aus); text_dazu(b, &n, " "); text_dazu(b, &n, tr_schwach(ww_name(o->aus))); } else text_dazu(b, &n, "-");
    wg_text(x, y + 70, b, 0);
    gfx_fill_rect(win, x + 280, y + 46, 200, 14, rgb(64, 64, 64));
    gfx_fill_rect(win, x + 280, y + 46, (int)(o->fort * 200), 14, rgb(240, 140, 30));
    if (o->n_ein && !o->kohle && o->glut < 1 && o->fort == 0) wg_text(x + 280, y + 70, "Ohne Kohle bleibt er kalt.", 1);
    wg_text(x, y + 100, "Hineinlegen (alles davon):", 0);
    int m = ofen_sammeln();
    for (int i = 0; i < m; i++) { stueck_text(ofen_wahl[i], W.inv[ofen_wahl[i]], b); wg_knopf(x, y + 120 + i * 25, 280, 23, b, 0, 1); }
    if (!m) wg_text(x, y + 124, "Nichts Passendes dabei.", 1);
    wg_knopf(x + 300, y + 120, 220, 23, "Herausnehmen", 0, o->n_aus || o->n_ein || o->kohle);
    wg_knopf(PX + PW / 2 - 50, y + IH - 40, 100, WG_KNOPF_H, "Schliessen", 0, 1);
}
static void ofen_klick(int x, int y) {
    int ty = LH + (VH - IH) / 2, lx = PX + 24;
    if (wg_knopf_getroffen(PX + PW / 2 - 50, ty + IH - 40, 100, WG_KNOPF_H, x, y)) { modus = M_SPIEL; return; }
    if (wg_knopf_getroffen(lx + 300, ty + 120, 220, 23, x, y)) { struct ww_tat t = { T_OFEN_RAUS, 0, 1, (uint32_t)kiste_idx, 0, 0 }; tun(&t); ton(ST_ABLEGEN); return; }
    int m = ofen_sammeln();
    for (int i = 0; i < m; i++)
        if (wg_knopf_getroffen(lx, ty + 120 + i * 25, 280, 23, x, y)) {
            int g = ofen_wahl[i];
            const struct ww_ofen* o = ww_ofen_bei(&W, kiste_idx, 0);
            if (o && g != I_KOHLE && o->n_ein && o->ein != g) { meld("Im Ofen liegt noch etwas anderes."); return; }
            struct ww_tat t = { T_OFEN_REIN, (uint8_t)g, W.inv[g], (uint32_t)kiste_idx, 0, 0 };
            ww_nimm(&W, g, t.n); tun(&t); ton(ST_ABLEGEN); return;
        }
}
static void neu_zeichnen(void) {
    tafel("Neue Welt", 130);
    int y = LH + (VH - 130) / 2;
    wg_text(PX + 24, y + 36, "Eine neue Welt ersetzt die jetzige, auch den gespeicherten Stand", 0);
    wg_text(PX + 24, y + 54, "beim naechsten Speichern.", 0);
    wg_knopf(PX + PW / 2 - 130, y + 86, 120, WG_KNOPF_H, "Neue Welt", 0, 1);
    wg_knopf(PX + PW / 2 + 10, y + 86, 120, WG_KNOPF_H, "Abbrechen", 0, 1);
}

/* Netz-Tafel */
#define NH 260
static void netz_zeichnen(void) {
    tafel("Mehrspieler im eigenen Netzwerk", NH);
    int y = LH + (VH - NH) / 2, x = PX + 24;
    char b[96]; int n = 0; uint8_t ip[4];
    if (netz == NETZ_AUS) {
        wg_text(x, y + 34, "Mein Spiel oeffnen: andere im Netzwerk koennen dann beitreten,", 0);
        wg_text(x, y + 50, "ohne Kennwort, bis du es schliesst oder das Programm beendest.", 0);
        wg_knopf(x, y + 72, 180, WG_KNOPF_H, "Mein Spiel oeffnen", 0, 1);
        wg_text(x, y + 116, "Oder beitreten: Adresse des Gastgebers eintippen.", 0);
        gfx_fill_rect(win, x, y + 138, 180, 22, rgb(255, 255, 255));
        gfx_draw_bevel(win, x, y + 138, 180, 22, 0);
        text_dazu(b, &n, ip_text); text_dazu(b, &n, "_");
        gfx_draw_text(win, x + 6, y + 141, b, rgb(0, 0, 0));
        wg_knopf(x + 196, y + 137, 110, WG_KNOPF_H, "Beitreten", 0, 1);
    } else if (netz == NETZ_GASTGEBER) {
        wg_text(x, y + 34, "Dein Spiel ist offen. Die anderen geben diese Adresse ein:", 0);
        if (spielnetz(SPN_EIGENE_IP, 0, ip, 4) == 0) { for (int i = 0; i < 4; i++) { if (i) text_dazu(b, &n, "."); zahl_dazu(b, &n, ip[i]); } }
        else text_dazu(b, &n, tr_schwach("noch keine Adresse vom Netzwerk"));
        wg_text(x + 20, y + 58, b, 0);
        n = 0; text_dazu(b, &n, tr_schwach("Mitspieler:")); text_dazu(b, &n, " "); zahl_dazu(b, &n, gaeste); text_dazu(b, &n, " / 3");
        wg_text(x, y + 90, b, 0);
        wg_text(x, y + 114, "Die Welt laeuft weiter, auch wenn du pausierst.", 0);
        wg_knopf(x, y + 140, 180, WG_KNOPF_H, "Spiel schliessen", 0, 1);
        if (!beim_ende_speichern) wg_text(x, y + 168, "Die Welt ist noch nicht gespeichert (Strg+S), auch nicht fuer Gaeste.", 0);
    } else {
        if (netz == NETZ_VERBINDET) wg_text(x, y + 34, "Verbinde ...", 0);
        else wg_text(x, y + 34, KL.bereit ? "Du spielst als Gast mit." : "Die Welt wird uebertragen ...", 0);
        text_dazu(b, &n, ip_text); wg_text(x + 20, y + 58, b, 0);
        wg_text(x, y + 90, "Deine Sachen und dein Standort bleiben beim Gastgeber gespeichert.", 0);
        wg_text(x, y + 108, "Deine eigene Welt bleibt, wie sie gespeichert wurde.", 0);
        wg_knopf(x, y + 140, 180, WG_KNOPF_H, netz == NETZ_VERBINDET ? "Abbrechen" : "Verlassen", 0, 1);
    }
    if (netz_status[0]) wg_text(x, y + 184, tr_schwach(netz_status), 0);
    wg_knopf(PX + PW / 2 - 50, y + NH - 40, 100, WG_KNOPF_H, "Schliessen", 0, 1);
}
static int netz_klick(int x, int y) {
    int ty = LH + (VH - NH) / 2, lx = PX + 24;
    if (wg_knopf_getroffen(PX + PW / 2 - 50, ty + NH - 40, 100, WG_KNOPF_H, x, y)) return 1;
    if (netz == NETZ_AUS) {
        if (wg_knopf_getroffen(lx, ty + 72, 180, WG_KNOPF_H, x, y)) netz_gastgeber();
        else if (wg_knopf_getroffen(lx + 196, ty + 137, 110, WG_KNOPF_H, x, y)) netz_beitreten();
    } else if (wg_knopf_getroffen(lx, ty + 140, 180, WG_KNOPF_H, x, y)) { netz_beenden(); netz_status[0] = 0; }
    dirty = 1;
    return 0;
}

/* Systemzeiger je nach dem, was unter der Maus liegt */
static void zeiger_melden(void) {
    if (modus == M_SPIEL && !pause_an && !fangen) {
        zeiger_bereich(0, LH, VW, VH, ZG_HAND);
        zeiger_bereich((VW - 9 * WW_PLATZ) / 2, LH + VH - WW_PLATZ - 4, 9 * WW_PLATZ, WW_PLATZ + 4, ZG_HAND);
    } else if (modus == M_INVENTAR) {
        int n = inv_sammeln(W.inv) - seite_inv * INV_SEITE, y = LH + (VH - IH) / 2;
        if (n > INV_SEITE) n = INV_SEITE;
        if (n > 0) zeiger_bereich(PX + 14, y + 40, 162, n * 16, ZG_HAND);
    } else if (modus == M_NETZ && netz == NETZ_AUS) {
        zeiger_bereich(PX + 24, LH + (VH - NH) / 2 + 138, 180, 22, ZG_TEXT);
    }
}

static void zeichnen(void) {
    wg_fenster_setzen(win);
    ww_zeichnen(&W, klein, RW, RH);
    for (int y = 0; y < RH; y++) {
        uint32_t* a = gross + y * 2 * VW;
        for (int x = 0; x < RW; x++) a[2 * x] = a[2 * x + 1] = klein[y * RW + x];
        for (int x = 0; x < VW; x++) a[VW + x] = a[x];
    }
    ww_anzeige(&W, gross, VW, VH);
    /* Tafeln und Meldungen werden ueber das Bild gezeichnet */
    gfx_blit(win, 0, LH, VW, VH, gross);
    int g = W.leiste[W.wahl];
    {
        char b[96]; int n = 0;
        text_dazu(b, &n, tr_schwach(ww_nacht(&W) ? "Nacht" : "Tag")); text_dazu(b, &n, " "); zahl_dazu(b, &n, W.tage + 1);
        if (g) { text_dazu(b, &n, "   "); text_dazu(b, &n, tr_schwach(ww_name(g))); text_dazu(b, &n, " x "); zahl_dazu(b, &n, W.inv[g]); }
        gfx_draw_text(win, 9, LH + 7, b, rgb(0, 0, 0)); gfx_draw_text(win, 8, LH + 6, b, rgb(255, 255, 255));
    }
    if (meldung_bis) { gfx_fill_rect(win, 0, LH + 24, VW, 20, rgb(20, 20, 20)); sp_mitte(win, VW / 2, LH + 26, tr_schwach(meldung), rgb(255, 225, 120)); }
    if (pause_an && modus == M_SPIEL) sp_mitte(win, VW / 2, LH + 80, "PAUSE", rgb(255, 255, 255));
    if (modus == M_HILFE) hilfe_zeichnen();
    else if (modus == M_INVENTAR) inventar_zeichnen();
    else if (modus == M_NEU) neu_zeichnen();
    else if (modus == M_NETZ) netz_zeichnen();
    else if (modus == M_TRUHE) truhe_zeichnen();
    else if (modus == M_OFEN) ofen_zeichnen();
    zeiger_melden();
    leiste_zeichnen(win, KN, LK_N(KN), KB);
}

static void klick(int x, int y) {
    if (y < LH) { int c, m; if (leiste_klick(KN, LK_N(KN), KB, x, y, &c, &m)) taste(c, m); return; }
    if (modus == M_HILFE) {
        int ty = LH + (VH - TAFEL_H) / 2;
        if (wg_knopf_getroffen(PX + PW / 2 - 50, ty + TAFEL_H - 46, 100, WG_KNOPF_H, x, y)) taste('h', 0);
    } else if (modus == M_NETZ) {
        if (netz_klick(x, y)) taste('g', 0);
    } else if (modus == M_NEU) {
        int ty = LH + (VH - 130) / 2;
        if (wg_knopf_getroffen(PX + PW / 2 - 130, ty + 86, 120, WG_KNOPF_H, x, y)) taste('j', 0);
        else if (wg_knopf_getroffen(PX + PW / 2 + 10, ty + 86, 120, WG_KNOPF_H, x, y)) taste('n', 0);
    } else if (modus == M_INVENTAR) { inventar_klick(x, y); dirty = 1;
    } else if (modus == M_TRUHE) { truhe_klick(x, y); dirty = 1;
    } else if (modus == M_OFEN) { ofen_klick(x, y); dirty = 1;
    } else if (!pause_an && !fangen) {
        /* Klick in die Leiste unten waehlt den Platz, sonst wird die Maus gefangen */
        int px = x - (VW - 9 * WW_PLATZ) / 2;
        if (y >= LH + VH - WW_PLATZ - 4 && px >= 0 && px < 9 * WW_PLATZ) W.wahl = px / WW_PLATZ;
        else taste('m', 0);
        dirty = 1;
    }
}

/* allein vor Truhe oder Ofen: Tiere, Felder und Oefen laufen, Ungeheuer warten */
static void ww_welt_nebenbei(struct ww_welt* w, float dt) {
    w->mit[0].da = 1; w->mit[0].x = w->s.x; w->mit[0].y = w->s.y; w->mit[0].z = w->s.z;
    ww_leben_schritt(w, dt);
    w->naender = 0;
}
/* ein Schritt von 1/50 s */
static void schritt(int mitmachen) {
    const float dt = 0.02f;
    int ev = 0;
    #define T(sc) ((EIN.tasten[(sc) >> 3] >> ((sc) & 7)) & 1)
    float vor = (float)(T(0x11) - T(0x1F)), seit = (float)(T(0x20) - T(0x1E));
    if (vor < 0) auto_lauf = 0;
    if (auto_lauf && vor == 0) vor = 1;
    int springen = T(0x39) || knopf_springen > 0, rennen = T(0x2A) || T(0x36);
    int abbauen = T(0x21) || knopf_abbauen > 0;
    if (knopf_springen > 0) knopf_springen--;
    if (knopf_abbauen > 0) knopf_abbauen--;
    if (EIN.gefangen) {
        if (!(EIN.maus & 1)) maus_frei_gesehen = 1;
        else if (maus_frei_gesehen) abbauen = 1;       /* der fangende Klick baut nicht ab */
    }
    if (mitmachen && (netz != NETZ_GAST || KL.bereit)) {
        ev |= ww_spieler_schritt(&W, dt, vor, seit, springen, rennen);
        if (!abbauen) W.ab_p = 0;
        else if (netz == NETZ_GAST) {
            struct ww_treffer t;
            if (ww_abbau_fortschritt(&W, dt, &t)) { struct ww_tat a = { T_ABBAU, W.leiste[W.wahl], 1, (uint32_t)ww_idx(t.x, t.y, t.z), 0, 0 }; wwn_tat(&KL, &a); ev |= EV_ABGEBAUT; }
        } else ev |= ww_abbauen(&W, dt);
        struct ww_treffer z;                             /* ein Knopfdruck baut genau einen Block ab */
        if (knopf_abbauen > 0 && ((ev & EV_ABGEBAUT) || !ww_ziel(&W, &z) || z.block == B_GRUND)) knopf_abbauen = 0;
    }
    if (netz == NETZ_GASTGEBER) {
        W.mit[0].da = 1; W.mit[0].x = W.s.x; W.mit[0].y = W.s.y; W.mit[0].z = W.s.z; W.mit[0].gier = W.s.gier;
        W.mit[0].hand = W.inv[W.leiste[W.wahl]] ? W.leiste[W.wahl] : 0; W.mit[0].schlaf = schlaf;
        for (int i = 0; i < WW_SPIELER; i++) W.mit[i].schaden = 0;
        int e = ww_welt_schritt(&W, dt);
        if (ww_alle_schlafen(&W)) e |= EV_GESCHLAFEN;
        ev |= e | ww_post_holen(&W);                  /* Aufgehobenes: eigenes gleich, das der Gaeste verschicken */
        if (W.mit[0].schaden && mitmachen) ev |= ww_angriff(&W, W.mit[0].schaden);     /* in Pause/Tafeln kein Schaden */
        for (int i = 1; i < WW_SPIELER; i++) {
            if (!GAST[i].da || !GAST[i].welt_fertig) continue;
            uint8_t v = (uint8_t)(W.mit[i].schaden > 100 ? 100 : W.mit[i].schaden);
            if (v) wwn_senden(&GAST[i].l, N_SCHADEN, &v, 1);
            v = (uint8_t)((e & (EV_KNALL | EV_SCHUSS | EV_GESCHLAFEN)) >> 7);
            if (v) wwn_senden(&GAST[i].l, N_EREIGNIS, &v, 1);
            wwn_gaben(&GAST[i], W.post[i]);
            for (int k = 0; k < I_ANZ; k++) W.post[i][k] = 0;
        }
    } else if (netz != NETZ_GAST && mitmachen) ev |= ww_allein_schritt(&W, dt);
    ereignisse(ev);
    if (schlaf && (ww_abs(W.s.x - schlaf_x) > 0.6f || ww_abs(W.s.z - schlaf_z) > 0.6f || !ww_nacht(&W))) schlaf = 0;   /* aufgestanden */
    if (W.s.hunger <= 4 && !hunger_gemeldet) { hunger_gemeldet = 1; meld("Du hast grossen Hunger."); }
    if (W.s.hunger > 6) hunger_gemeldet = 0;
}
/* Truhe oder Ofen zu, wenn sie weg oder zu weit sind */
static void kiste_pruefen(void) {
    if (modus != M_TRUHE && modus != M_OFEN) return;
    float dx = kiste_idx % WW_B + 0.5f - W.s.x, dz = (kiste_idx / WW_B) % WW_T + 0.5f - W.s.z;
    if (W.b[kiste_idx] != (modus == M_TRUHE ? B_TRUHE : B_OFEN) || dx * dx + dz * dz > 49) { modus = M_SPIEL; dirty = 1; }
}

void _start(void) {
    LH = leiste_hoehe(KN, LK_N(KN), KB);
    win = win_create("Wuerfelwerk", 60, 4, 640 + 6, 400 + LH + 30);
    if (win < 0) sys_exit();
    if (spiel_eingabe(win, 0, &EIN) < 0) { win_destroy(win); braucht_version("Wuerfelwerk", "v0.3.5"); }
    win_capture_rightclick(win);
    klein = (uint32_t*)sys_alloc(((uint64_t)RW * RH * 4 + 4095) / 4096);
    gross = (uint32_t*)sys_alloc(((uint64_t)VW * VH * 4 + 4095) / 4096);
    datei = (uint8_t*)sys_alloc(((uint64_t)WW_DATEI_MAX + 4095) / 4096);
    W.b = (uint8_t*)sys_alloc(((uint64_t)WW_B_SPEICHER + 4095) / 4096);
    netz_puffer = (uint8_t*)sys_alloc(((uint64_t)WW_SPIELER * WWN_AUS + 4095) / 4096);
    if (!klein || !gross || !datei || !W.b || !netz_puffer) { win_destroy(win); sys_exit(); }
    ww_texturen();
    sp_seed();
    if (start_arg(arg_pfad, sizeof arg_pfad) <= 0) arg_pfad[0] = 0;
    /* die Welt entsteht in einem Augenblick; bis dahin zeigt das Fenster, was passiert */
    wg_fenster_setzen(win);
    gfx_fill_rect(win, 0, 0, 640, 400 + LH, COLOR_GREY);
    wg_text(250, LH + 190, "Die Welt wird geladen ...", 0);
    eigene_welt();
    netz_t_alt = sys_get_ticks();
    struct event e;
    uint64_t t_alt = sys_get_ticks(), t_bild = 0;
    int rest = 0, maus_alt = 0, laeuft = 1;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) { laeuft = 0; break; }
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) {
                /* gehaltene Spieltasten nicht zusaetzlich als Befehl auswerten */
                int c = e.param1 | 32;
                if (!(modus == M_SPIEL && !(e.param2 & MOD_STRG) && (c == 'w' || c == 'a' || c == 's' || c == 'd'))) taste(e.param1, e.param2);
            }
            else if (e.type == EVT_CLICK) { if (!EIN.gefangen) klick(e.param1, e.param2); }
            else if (e.type == EVT_SCROLL && modus == M_SPIEL) { W.wahl = (W.wahl + (e.param1 > 0 ? 1 : 8)) % 9; dirty = 1; }
        }
        if (!laeuft) break;
        spiel_eingabe(win, fangen && modus == M_SPIEL && !pause_an, &EIN);
        if (fangen && !EIN.gefangen) { fangen = 0; dirty = 1; }          /* Esc, anderes Fenster */
        if (EIN.gefangen && (EIN.dx || EIN.dy)) { W.s.gier += EIN.dx * 0.004f; W.s.neigung -= EIN.dy * 0.004f; dirty = 1; }
        while (W.s.gier > 6.2831853f) W.s.gier -= 6.2831853f;     /* sonst lehnt die Gegenseite die Zahl irgendwann ab */
        while (W.s.gier < -6.2831853f) W.s.gier += 6.2831853f;
        if (W.s.neigung > 1.5f) W.s.neigung = 1.5f;
        if (W.s.neigung < -1.5f) W.s.neigung = -1.5f;
        int maus = EIN.gefangen ? EIN.maus : 0;
        if (modus == M_SPIEL && !pause_an && EIN.gefangen && maus_frei_gesehen) {
            if ((maus & 1) && !(maus_alt & 1)) angreifen_oder(0);
            if ((maus & 2) && !(maus_alt & 2)) benutzen();
        }
        maus_alt = maus;
        uint64_t jetzt = sys_get_ticks();
        rest += (int)(jetzt - t_alt); t_alt = jetzt;
        /* allein steht die Welt bei Pause, Tafeln und wenn das Fenster nicht vorn ist; als Gastgeber laeuft sie weiter */
        int mitmachen = modus == M_SPIEL && !pause_an && EIN.fokus;
        int ofen_offen = (modus == M_OFEN || modus == M_TRUHE) && !pause_an && EIN.fokus && netz == NETZ_AUS;
        { int grenze = ofen_offen ? 100 : 10; if (rest > grenze) rest = grenze; }   /* nach Haengern nicht nachrennen; am Ofen zaehlt jede Sekunde */
        if (mitmachen || netz == NETZ_GASTGEBER) {
            while (rest >= 2) { schritt(mitmachen); rest -= 2; if (mitmachen) dirty = 1; }
        } else if (ofen_offen) {                            /* am Ofen vergeht die Zeit, sonst wuerde er nie fertig */
            while (rest >= 2) { ww_welt_nebenbei(&W, 0.02f); rest -= 2; }
        } else rest = 0;
        KL.geschuetzt = !mitmachen;
        netz_bedienen();
        kiste_pruefen();
        { static uint64_t t_ofen; if (modus == M_OFEN && jetzt - t_ofen >= 25) { t_ofen = jetzt; dirty = 1; } }
        if (meldung_bis && jetzt >= meldung_bis) { meldung_bis = 0; dirty = 1; }
        if (dirty && jetzt - t_bild >= 3) { t_bild = jetzt; dirty = 0; zeichnen(); }
        sys_sleep(1);
    }
    if (netz == NETZ_GAST) gast_abmelden();              /* die eigene Welt ist schon gesichert */
    else {
        if (netz == NETZ_GASTGEBER) spielnetz(SPN_ENDE, 0, 0, 0);
        if (beim_ende_speichern) speichern();
    }
    win_destroy(win);
    sys_exit();
}
