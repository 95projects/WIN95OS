/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bildschirmschoner.h"
#include "config.h"
#include "framebuffer.h"
#include "timer.h"
#include "wm.h"
#include "serial.h"

/* Siehe bildschirmschoner.h fuer die Einordnung. */

#define BSCHIRM_DAT_PFAD "C:\\WIN95OS\\SYSTEM\\BSCHIRM.DAT"

#define BS_TICKS_PRO_SEKUNDE 100   /* siehe timer.c: PIT laeuft mit 100 Hz */
#define BS_FRAME_INTERVALL_TICKS 8 /* ~12 Bilder/s — reicht fuer Sternenfeld/
                                    * Logos voellig, ein Bildschirmschoner
                                    * muss nicht mit voller Taktrate laufen */

static enum bildschirmschoner_stil stil = BILDSCHIRMSCHONER_AUS;
static int timeout_minuten = 5;
static int geladen = 0;

static int aktiv = 0;
static uint64_t letzte_aktivitaet_ticks = 0;
static uint64_t naechster_frame_ticks = 0;

static const char* schluessel_stil = "STIL";
static const char* schluessel_minuten = "TIMEOUT_MINUTEN";

static const char* anzeigenamen[BILDSCHIRMSCHONER_STIL_ANZAHL] = {
    "Aus", "Leerer Bildschirm", "Sternenfeld", "Fliegende Logos",
};

/* ── Kleiner eigener Pseudozufallsgenerator ──
 * Kein Anspruch auf Qualitaet, nur "sieht auf den ersten Blick
 * zufaellig genug verteilt aus" fuer Startpositionen/-richtungen —
 * fuer einen Bildschirmschoner voellig ausreichend, ein echter
 * Entropie-Quellen-Aufwand (wie bei TLS, siehe mbedtls_anbindung.c)
 * waere hier Overkill. */
static uint32_t lcg_zustand = 2463534242u;
static uint32_t lcg_naechste(void) {
    /* Xorshift32 — simpel, schnell, keine Tabelle noetig */
    lcg_zustand ^= lcg_zustand << 13;
    lcg_zustand ^= lcg_zustand >> 17;
    lcg_zustand ^= lcg_zustand << 5;
    return lcg_zustand;
}

/* 16 feste Richtungen statt echter Sinus/Cosinus-Berechnung (kein
 * Fliesskomma/keine Trig-Tabelle im Kernel vorhanden) — fuer den
 * Sternenfeld-Effekt reicht das aus, um "strahlt aus der Mitte"
 * glaubwuerdig aussehen zu lassen. */
static const int8_t richtungen[16][2] = {
    { 2, 0}, { 2, 1}, { 1, 1}, { 1, 2},
    { 0, 2}, {-1, 2}, {-1, 1}, {-2, 1},
    {-2, 0}, {-2,-1}, {-1,-1}, {-1,-2},
    { 0,-2}, { 1,-2}, { 1,-1}, { 2,-1},
};

/* ═══ Sternenfeld ═══ */
#define STERNENFELD_ANZAHL 96
struct bs_stern { int32_t x, y; int32_t vx, vy; };
static struct bs_stern sterne[STERNENFELD_ANZAHL];

static void stern_neu_starten(struct bs_stern* s, int32_t cx, int32_t cy) {
    const int8_t* r = richtungen[lcg_naechste() % 16];
    int32_t speed = (int32_t)(lcg_naechste() % 3) + 1;
    s->x = cx + (int32_t)(lcg_naechste() % 17) - 8;
    s->y = cy + (int32_t)(lcg_naechste() % 17) - 8;
    s->vx = r[0] * speed;
    s->vy = r[1] * speed;
}

static void sternenfeld_init(void) {
    int32_t cx = (int32_t)fb_desk_width() / 2;
    int32_t cy = (int32_t)fb_desk_height() / 2;
    for (int i = 0; i < STERNENFELD_ANZAHL; i++) {
        stern_neu_starten(&sterne[i], cx, cy);
        /* Schon ein Stueck auf dem Weg starten, statt alle Sterne im
         * ersten Frame als Klumpen in der Mitte zu zeigen. */
        for (int schritt = 0; schritt < (int)(lcg_naechste() % 60); schritt++) {
            sterne[i].x += sterne[i].vx;
            sterne[i].y += sterne[i].vy;
        }
    }
}

static void sternenfeld_frame(void) {
    uint32_t w = fb_desk_width(), h = fb_desk_height();
    int32_t cx = (int32_t)w / 2, cy = (int32_t)h / 2;
    fb_fill_rect(0, 0, w, h, COLOR_BLACK);
    for (int i = 0; i < STERNENFELD_ANZAHL; i++) {
        struct bs_stern* s = &sterne[i];
        s->x += s->vx;
        s->y += s->vy;
        if (s->x < -50 || s->x > (int32_t)w + 50 || s->y < -50 || s->y > (int32_t)h + 50) {
            stern_neu_starten(s, cx, cy);
            continue;
        }
        if (s->x >= 0 && s->x < (int32_t)w && s->y >= 0 && s->y < (int32_t)h) {
            fb_put_pixel((uint32_t)s->x, (uint32_t)s->y, COLOR_WHITE);
        }
    }
}

/* ═══ Fliegende Logos (DVD-Logo-Prinzip: Rechtecke, die von den
 * Bildschirmraendern abprallen und dabei die Farbe wechseln) ═══ */
#define LOGOS_ANZAHL 3
#define LOGO_BREITE 64
#define LOGO_HOEHE  32
struct bs_logo { int32_t x, y; int32_t vx, vy; uint32_t farbe; };
static struct bs_logo logos[LOGOS_ANZAHL];

static const uint32_t logo_farben[] = {
    COLOR_RED, COLOR_GREEN, COLOR_BLUE, COLOR_YELLOW,
    COLOR_WHITE, 0x00FF00FFu /* Magenta */, 0x0000FFFFu /* Cyan */,
};
#define LOGO_FARBEN_ANZAHL (int)(sizeof(logo_farben) / sizeof(logo_farben[0]))

static uint32_t logo_zufallsfarbe(void) {
    return logo_farben[lcg_naechste() % LOGO_FARBEN_ANZAHL];
}

static void logos_init(void) {
    uint32_t w = fb_desk_width(), h = fb_desk_height();
    uint32_t breiten_bereich = (w > LOGO_BREITE) ? (w - LOGO_BREITE) : 1;
    uint32_t hoehen_bereich  = (h > LOGO_HOEHE)  ? (h - LOGO_HOEHE)  : 1;
    for (int i = 0; i < LOGOS_ANZAHL; i++) {
        logos[i].x = (int32_t)(lcg_naechste() % breiten_bereich);
        logos[i].y = (int32_t)(lcg_naechste() % hoehen_bereich);
        logos[i].vx = (lcg_naechste() & 1) ? 3 : -3;
        logos[i].vy = (lcg_naechste() & 1) ? 3 : -3;
        logos[i].farbe = logo_zufallsfarbe();
    }
}

static void logos_frame(void) {
    uint32_t w = fb_desk_width(), h = fb_desk_height();
    fb_fill_rect(0, 0, w, h, COLOR_BLACK);
    for (int i = 0; i < LOGOS_ANZAHL; i++) {
        struct bs_logo* l = &logos[i];
        l->x += l->vx;
        l->y += l->vy;
        if (l->x <= 0) { l->x = 0; l->vx = -l->vx; l->farbe = logo_zufallsfarbe(); }
        if (l->x + LOGO_BREITE >= (int32_t)w) { l->x = (int32_t)w - LOGO_BREITE; l->vx = -l->vx; l->farbe = logo_zufallsfarbe(); }
        if (l->y <= 0) { l->y = 0; l->vy = -l->vy; l->farbe = logo_zufallsfarbe(); }
        if (l->y + LOGO_HOEHE >= (int32_t)h) { l->y = (int32_t)h - LOGO_HOEHE; l->vy = -l->vy; l->farbe = logo_zufallsfarbe(); }
        fb_fill_rect((uint32_t)l->x, (uint32_t)l->y, LOGO_BREITE, LOGO_HOEHE, l->farbe);
    }
}

/* ═══ Laden/Speichern ═══ */
void bildschirmschoner_laden(void) {
    stil = BILDSCHIRMSCHONER_AUS;
    timeout_minuten = 5;

    struct config_datei cfg;
    if (config_laden(BSCHIRM_DAT_PFAD, &cfg) == 0) {
        int64_t s = config_wert_zahl(&cfg, schluessel_stil, BILDSCHIRMSCHONER_AUS);
        if (s >= 0 && s < BILDSCHIRMSCHONER_STIL_ANZAHL) stil = (enum bildschirmschoner_stil)s;
        int64_t m = config_wert_zahl(&cfg, schluessel_minuten, 5);
        if (m >= 1 && m <= 60) timeout_minuten = (int)m;
    }
    /* Datei fehlt (Erststart) -> Vorgaben oben bleiben stehen (Aus,
     * 5 Minuten) — kein Sonderfall noetig, siehe config.h. */

    letzte_aktivitaet_ticks = timer_get_ticks();
    aktiv = 0;
    geladen = 1;
}

void bildschirmschoner_speichern(void) {
    struct config_datei cfg;
    config_laden(BSCHIRM_DAT_PFAD, &cfg);   /* -1 bei fehlender Datei ist hier egal, siehe config.h */
    config_setzen_zahl(&cfg, schluessel_stil, stil);
    config_setzen_zahl(&cfg, schluessel_minuten, timeout_minuten);
    config_speichern(BSCHIRM_DAT_PFAD, &cfg);
}

enum bildschirmschoner_stil bildschirmschoner_stil_lesen(void) { return stil; }

void bildschirmschoner_stil_setzen(enum bildschirmschoner_stil s) {
    if (s < 0 || s >= BILDSCHIRMSCHONER_STIL_ANZAHL) return;
    stil = s;
}

int bildschirmschoner_timeout_minuten_lesen(void) { return timeout_minuten; }

void bildschirmschoner_timeout_minuten_setzen(int minuten) {
    if (minuten < 1) minuten = 1;
    if (minuten > 60) minuten = 60;
    timeout_minuten = minuten;
}

const char* bildschirmschoner_anzeigename(enum bildschirmschoner_stil s) {
    if (s < 0 || s >= BILDSCHIRMSCHONER_STIL_ANZAHL) return "?";
    return anzeigenamen[s];
}

void bildschirmschoner_aktivitaet_melden(void) {
    letzte_aktivitaet_ticks = timer_get_ticks();
    if (aktiv) {
        aktiv = 0;
        /* Wir haben direkt in den Framebuffer gezeichnet, am
         * Fenstermanager vorbei (siehe bildschirmschoner.h) — der
         * echte Desktop muss jetzt komplett neu aufgebaut werden. */
        wm_mark_dirty();
        serial_debug_print("[bildschirmschoner] beendet (Aktivitaet erkannt).\n");
    }
}

int bildschirmschoner_ist_aktiv(void) { return aktiv; }

uint32_t bildschirmschoner_leerlauf_sekunden(void) {
    uint64_t d = timer_get_ticks() - letzte_aktivitaet_ticks;
    return (uint32_t)(d / BS_TICKS_PRO_SEKUNDE);
}

int bildschirmschoner_tick(void) {
    if (!geladen) return 0;
    /* Bildschirm ist (durch Energieoptionen/Deckel) ausgeschaltet: nichts zeichnen */
    if (wm_bildschirm_ist_aus()) { aktiv = 0; return 0; }

    if (!aktiv) {
        if (stil == BILDSCHIRMSCHONER_AUS) return 0;

        uint64_t jetzt = timer_get_ticks();
        uint64_t timeout_ticks = (uint64_t)timeout_minuten * 60 * BS_TICKS_PRO_SEKUNDE;
        if (jetzt - letzte_aktivitaet_ticks < timeout_ticks) return 0;

        /* Leerlauf-Timeout ueberschritten — Schoner aktivieren. */
        aktiv = 1;
        naechster_frame_ticks = 0;
        fb_fill_rect(0, 0, fb_desk_width(), fb_desk_height(), COLOR_BLACK);
        if (stil == BILDSCHIRMSCHONER_STERNENFELD) sternenfeld_init();
        else if (stil == BILDSCHIRMSCHONER_LOGOS) logos_init();
        fb_present();
        serial_debug_print("[bildschirmschoner] aktiviert (Leerlauf-Timeout erreicht).\n");
        return 1;
    }

    uint64_t jetzt = timer_get_ticks();
    if (jetzt < naechster_frame_ticks) return 1;   /* noch nicht Zeit fuer den naechsten Frame */
    naechster_frame_ticks = jetzt + BS_FRAME_INTERVALL_TICKS;

    switch (stil) {
        case BILDSCHIRMSCHONER_STERNENFELD: sternenfeld_frame(); fb_present(); break;
        case BILDSCHIRMSCHONER_LOGOS:       logos_frame();       fb_present(); break;
        default: break;   /* Leerer Bildschirm: einmal geschwaerzt (oben), bleibt so */
    }
    return 1;
}
