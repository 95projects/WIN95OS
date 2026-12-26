/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "keyboard.h"
#include "energie.h"
#include "s3.h"
#include "acpi.h"
#include "akku.h"
#include "bildschirmschoner.h"
#include "config.h"
#include "cpuid.h"
#include "cpu_leistung.h"
#include "deckel.h"
#include "font.h"
#include "framebuffer.h"
#include "helligkeit.h"
#include "konten.h"
#include "profil.h"
#include "io.h"
#include "pci.h"
#include "programme.h"
#include "serial.h"
#include "string.h"
#include "timer.h"
#include "widgets.h"
#include "wm.h"
#include "watchdog.h"

/* Siehe energie.h fuer die Einordnung. */

#define ENERGIE_DAT_PFAD "C:\\WIN95OS\\SYSTEM\\ENERGIE.DAT"
#define TICKS_SEK 100                 /* PIT 100 Hz, siehe timer.c */
#define COUNTDOWN_SEKUNDEN 30

enum { NETZ = 0, AKKU = 1 };
enum netzschalter_aktion { NS_NICHTS = 0, NS_FRAGEN = 1, NS_HERUNTERFAHREN = 2, NS_STANDBY = 3 };

struct energie_werte {
    int bs_aus_min[2];            /* Bildschirm aus nach N Minuten, 0 = nie */
    int herunter_min[2];          /* Herunterfahren nach N Minuten, 0 = nie */
    int standby_min[2];           /* Standby nach N Minuten, 0 = nie (nur wenn s3_verfuegbar) */
    int akku_helligkeit;          /* 0 = unveraendert, sonst Prozent (nur Akkubetrieb) */
    int warn_prozent;             /* Hinweis bei <= */
    int krit_prozent;             /* kritisch bei <= */
    int krit_herunterfahren;      /* 0 = nur Hinweis, 1 = Countdown-Herunterfahren */
    int netzschalter;             /* enum netzschalter_aktion */
    int deckel;                   /* enum deckel_aktion */
    int prozessor[2];             /* enum cpu_stufe je Stromquelle */
};

static struct energie_werte g_w;
static int g_hat_akku = 0;
static int g_hat_deckel = 0;
static int g_hat_hell = 0;
static int g_hat_s3 = 0;          /* Plattform bietet Ruhezustand (S3) */

static void vorgaben(struct energie_werte* w) {
    memset(w, 0, sizeof(*w));
    w->warn_prozent = 15;
    w->krit_prozent = 5;
    w->netzschalter = NS_FRAGEN;
    w->deckel = DECKEL_AKTION_NICHTS;
    w->prozessor[NETZ] = CPU_HOECHST;
    w->prozessor[AKKU] = CPU_AUSGEWOGEN;
}

/* ───────── Kleine Textwerkzeuge ───────── */
static int t_an(char* b, int p, int max, const char* s) { while (*s && p < max - 1) b[p++] = *s++; b[p] = 0; return p; }
static int z_an(char* b, int p, int max, int v) {
    char t[12]; int n = 0;
    if (v < 0) { p = t_an(b, p, max, "-"); v = -v; }
    if (v == 0) t[n++] = '0';
    while (v > 0 && n < 11) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0 && p < max - 1) b[p++] = t[--n];
    b[p] = 0; return p;
}

/* ───────── Laden / Speichern ───────── */
static void laden(void) {
    vorgaben(&g_w);
    struct config_datei cfg;
    if (config_laden(ENERGIE_DAT_PFAD, &cfg) != 0) return;     /* Erststart: Vorgaben */
    int64_t v;
    v = config_wert_zahl(&cfg, "NETZ_BS_AUS", 0);       if (v >= 0 && v <= 999) g_w.bs_aus_min[NETZ] = (int)v;
    v = config_wert_zahl(&cfg, "NETZ_HERUNTER", 0);     if (v >= 0 && v <= 999) g_w.herunter_min[NETZ] = (int)v;
    v = config_wert_zahl(&cfg, "AKKU_BS_AUS", 0);       if (v >= 0 && v <= 999) g_w.bs_aus_min[AKKU] = (int)v;
    v = config_wert_zahl(&cfg, "AKKU_HERUNTER", 0);     if (v >= 0 && v <= 999) g_w.herunter_min[AKKU] = (int)v;
    v = config_wert_zahl(&cfg, "NETZ_STANDBY", 0);      if (v >= 0 && v <= 999) g_w.standby_min[NETZ] = (int)v;
    v = config_wert_zahl(&cfg, "AKKU_STANDBY", 0);      if (v >= 0 && v <= 999) g_w.standby_min[AKKU] = (int)v;
    v = config_wert_zahl(&cfg, "AKKU_HELLIGKEIT", 0);   if (v == 0 || (v >= 5 && v <= 100)) g_w.akku_helligkeit = (int)v;
    v = config_wert_zahl(&cfg, "WARN_PROZENT", 15);     if (v >= 1 && v <= 99) g_w.warn_prozent = (int)v;
    v = config_wert_zahl(&cfg, "KRIT_PROZENT", 5);      if (v >= 1 && v <= 99) g_w.krit_prozent = (int)v;
    v = config_wert_zahl(&cfg, "KRIT_AKTION", 0);       g_w.krit_herunterfahren = v == 1;
    v = config_wert_zahl(&cfg, "NETZSCHALTER", NS_FRAGEN); if (v >= 0 && v <= 3) g_w.netzschalter = (int)v;
    v = config_wert_zahl(&cfg, "DECKEL", DECKEL_AKTION_NICHTS); if (v >= 0 && v <= 2) g_w.deckel = (int)v;
    v = config_wert_zahl(&cfg, "NETZ_CPU", CPU_HOECHST);    if (v >= 0 && v <= 2) g_w.prozessor[NETZ] = (int)v;
    v = config_wert_zahl(&cfg, "AKKU_CPU", CPU_AUSGEWOGEN); if (v >= 0 && v <= 2) g_w.prozessor[AKKU] = (int)v;
}
static int speichern(void) {
    struct config_datei cfg;
    config_laden(ENERGIE_DAT_PFAD, &cfg);
    config_setzen_zahl(&cfg, "NETZ_BS_AUS", g_w.bs_aus_min[NETZ]);
    config_setzen_zahl(&cfg, "NETZ_HERUNTER", g_w.herunter_min[NETZ]);
    config_setzen_zahl(&cfg, "AKKU_BS_AUS", g_w.bs_aus_min[AKKU]);
    config_setzen_zahl(&cfg, "AKKU_HERUNTER", g_w.herunter_min[AKKU]);
    config_setzen_zahl(&cfg, "NETZ_STANDBY", g_w.standby_min[NETZ]);
    config_setzen_zahl(&cfg, "AKKU_STANDBY", g_w.standby_min[AKKU]);
    config_setzen_zahl(&cfg, "AKKU_HELLIGKEIT", g_w.akku_helligkeit);
    config_setzen_zahl(&cfg, "WARN_PROZENT", g_w.warn_prozent);
    config_setzen_zahl(&cfg, "KRIT_PROZENT", g_w.krit_prozent);
    config_setzen_zahl(&cfg, "KRIT_AKTION", g_w.krit_herunterfahren);
    config_setzen_zahl(&cfg, "NETZSCHALTER", g_w.netzschalter);
    config_setzen_zahl(&cfg, "DECKEL", g_w.deckel);
    config_setzen_zahl(&cfg, "NETZ_CPU", g_w.prozessor[NETZ]);
    config_setzen_zahl(&cfg, "AKKU_CPU", g_w.prozessor[AKKU]);
    return config_speichern(ENERGIE_DAT_PFAD, &cfg);
}

/* ═══════════ Temperatur ═══════════ */
static void cpuid_(uint32_t leaf, uint32_t sub, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}
static uint64_t rdmsr_(uint32_t m) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m));
    return ((uint64_t)hi << 32) | lo;
}
static const char* g_temp_quelle = "nicht geprueft";
static int g_temp_cache = -1000;
static uint64_t g_temp_zeit = 0;
static int g_temp_versucht = 0;

static int temperatur_lesen(void) {
    uint32_t a, b, c, d;
    cpuid_(0, 0, &a, &b, &c, &d);
    uint32_t max_leaf = a;
    int amd = (b == 0x68747541u && d == 0x69746e65u && c == 0x444d4163u);     /* "AuthenticAMD" */
    int intel = (b == 0x756e6547u && d == 0x49656e69u && c == 0x6c65746eu);   /* "GenuineIntel" */
    cpuid_(1, 0, &a, &b, &c, &d);
    if (c & (1u << 31)) { g_temp_quelle = "virtuelle Maschine, kein Sensor"; return -1000; }
    uint32_t fam = (a >> 8) & 0xF, mod = (a >> 4) & 0xF;
    if (fam == 0xF) fam += (a >> 20) & 0xFF;
    if (fam == 0xF || fam == 6) mod |= ((a >> 16) & 0xF) << 4;

    if (amd && fam >= 0x17 && fam <= 0x1A) {
        /* Zen: Temperaturregister THM_TCON_CUR_TMP (0x59800) ueber SMN (Index/Daten an der
         * Host-Bruecke 00:00.0, Offsets 0x60/0x64) -- derselbe Weg wie Linux k10temp. */
        if ((pci_read32(0, 0, 0, 0) & 0xFFFF) != 0x1022) { g_temp_quelle = "AMD-Host-Bruecke nicht gefunden"; return -1000; }
        pci_write32(0, 0, 0, 0x60, 0x00059800u);
        uint32_t v = pci_read32(0, 0, 0, 0x64);
        if (v == 0xFFFFFFFFu || v == 0) { g_temp_quelle = "AMD SMN: Register liest 0"; return -1000; }
        int t = (int)(v >> 21) * 125;                  /* Tausendstel Grad */
        if (v & (1u << 19)) t -= 49000;
        if (t < -40000 || t > 150000) { g_temp_quelle = "AMD SMN: unplausibler Wert"; return -1000; }
        g_temp_quelle = "AMD Zen, Tctl ueber SMN";
        return t / 100;
    }
    if (intel && max_leaf >= 6 && fam == 6 && mod >= 0x2A) {
        uint32_t a6, b6, c6, d6;
        cpuid_(6, 0, &a6, &b6, &c6, &d6);
        if (!(a6 & 1u)) { g_temp_quelle = "Intel: kein digitaler Sensor"; return -1000; }
        uint64_t st = rdmsr_(0x19C);
        if (!(st & (1ull << 31))) { g_temp_quelle = "Intel: Messwert ungueltig"; return -1000; }
        int unter = (int)((st >> 16) & 0x7F);
        int tj = (int)((rdmsr_(0x1A2) >> 16) & 0xFF);
        if (tj < 70 || tj > 125) tj = 100;
        g_temp_quelle = "Intel, digitaler Sensor (Kern)";
        return (tj - unter) * 10;
    }
    g_temp_quelle = amd || intel ? "dieses Prozessormodell nicht unterstuetzt" : "unbekannter Prozessor";
    return -1000;
}
int energie_cpu_temperatur_zehntel(void) {
    uint64_t jetzt = timer_get_ticks();
    if (g_temp_versucht && jetzt - g_temp_zeit < TICKS_SEK) return g_temp_cache;
    g_temp_versucht = 1; g_temp_zeit = jetzt;
    g_temp_cache = temperatur_lesen();
    return g_temp_cache;
}

/* ═══════════ Netzschalter (fester ACPI-Baustein, abgefragt) ═══════════ */
static uint32_t g_pb_port = 0;
static int g_pb_aktiv = 0;
static const char* g_pb_text = "nicht geprueft";
static uint64_t g_pb_letzte = 0;
static int g_pb_haeufung = 0;
static uint32_t g_pb_zaehler = 0;

static void netzschalter_init(void) {
    uint32_t port, flags, smi; int len; uint8_t en;
    acpi_get_pm1_ereignis(&port, &len, &flags, &smi, &en);
    if (!port || len < 4) { g_pb_text = "kein PM1-Ereignisblock"; return; }
    if (flags & (1u << 4)) { g_pb_text = "ueber ACPI-Methode, nicht abfragbar"; return; }
    uint32_t ctrl = acpi_get_pm1a_ctrl();
    if (ctrl && !(inw((uint16_t)ctrl) & 1u)) {                      /* SCI_EN: ACPI-Modus an? */
        if (smi && en) {
            outb((uint16_t)smi, en);
            for (int t = 0; t < 300 && !(inw((uint16_t)ctrl) & 1u); t++) timer_busy_delay_ms(1);
        }
        if (!(inw((uint16_t)ctrl) & 1u)) { g_pb_text = "ACPI-Modus laesst sich nicht einschalten"; return; }
    }
    /* PWRBTN_EN setzen: manche Chipsaetze (und QEMU) melden den Tastendruck im Statusbit nur,
     * wenn die Freigabe an ist. Der Interrupt (SCI) bleibt unbeachtet, wir lesen nur das Statusbit. */
    uint16_t en_port = (uint16_t)(port + (uint32_t)len / 2);
    outw(en_port, (uint16_t)(inw(en_port) | 0x0100));
    outw((uint16_t)port, 0x0100);                                   /* altes PWRBTN_STS loeschen */
    g_pb_port = port; g_pb_aktiv = 1;
    g_pb_text = "fester ACPI-Baustein, wird abgefragt";
}

/* ═══════════ Countdown-Fenster (Herunterfahren) ═══════════ */
static int g_cd_win = -1;
WM_ID_REG(g_cd_win)
static uint64_t g_cd_ende = 0;
static int g_cd_grund = 0;           /* 1 Leerlauf, 2 Akku kritisch */
static int g_cd_wert = 0;            /* Minuten bzw. Prozent fuer den Text */

static void cd_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    char z[96]; int p = 0;
    if (g_cd_grund == 1) { p = t_an(z, p, sizeof z, "Der Rechner war "); p = z_an(z, p, sizeof z, g_cd_wert); p = t_an(z, p, sizeof z, " Minuten unbenutzt."); }
    else { p = t_an(z, p, sizeof z, "Der Akku ist auf "); p = z_an(z, p, sizeof z, g_cd_wert); p = t_an(z, p, sizeof z, " % gefallen."); }
    wg_text(x + 12, y + 10, z, 0);
    uint64_t jetzt = timer_get_ticks();
    int rest = jetzt >= g_cd_ende ? 0 : (int)((g_cd_ende - jetzt + TICKS_SEK - 1) / TICKS_SEK);
    p = 0; p = t_an(z, p, sizeof z, "Herunterfahren in "); p = z_an(z, p, sizeof z, rest); p = t_an(z, p, sizeof z, " Sekunden.");
    wg_text(x + 12, y + 32, z, 0);
    if (g_cd_grund == 1) wg_text(x + 12, y + 52, "Bewegung der Maus oder ein Tastendruck bricht ab.", 1);
    wg_knopf(x + 12, y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}
static void cd_schliessen(void) {
    if (g_cd_win >= 0) { wm_destroy_window(g_cd_win); g_cd_win = -1; }
    wm_mark_dirty();
}
static void cd_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { cd_schliessen(); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    if (wg_knopf_getroffen(12, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, p1 - ox, p2 - oy)) cd_schliessen();
}
static void countdown_starten(int grund, int wert) {
    if (g_cd_win >= 0) return;
    g_cd_grund = grund; g_cd_wert = wert;
    g_cd_ende = timer_get_ticks() + (uint64_t)COUNTDOWN_SEKUNDEN * TICKS_SEK;
    if (wm_bildschirm_ist_aus()) wm_bildschirm_aus_setzen(0);
    g_cd_win = wm_create_window("Herunterfahren", 260, 200, 330, 150, 0);
    if (g_cd_win >= 0) { wm_set_paint_callback(g_cd_win, cd_paint); wm_set_event_callback(g_cd_win, cd_event); }
    wm_mark_dirty();
    serial_debug_print("[energie] Herunterfahren-Countdown gestartet.\n");
}

/* ═══════════ Hauptschleife ═══════════ */
static int g_quelle = NETZ;
static int g_hell_gemerkt = -1;
static int g_warn_gezeigt = 0, g_krit_gezeigt = 0;
static uint64_t g_naechste_sek = 0;

static int quelle_jetzt(void) { return (g_hat_akku && akku_entlaedt()) ? AKKU : NETZ; }

static void helligkeit_anwenden(void) {
    if (!g_hat_hell) return;
    if (g_quelle == AKKU && g_w.akku_helligkeit > 0) {
        int h = helligkeit_prozent();
        if (h > g_w.akku_helligkeit) { g_hell_gemerkt = h; helligkeit_setzen(g_w.akku_helligkeit); }
    } else if (g_hell_gemerkt >= 0) {
        helligkeit_setzen(g_hell_gemerkt);
        g_hell_gemerkt = -1;
    }
}

static void takt_anwenden(void) { cpu_leistung_stufe_setzen((enum cpu_stufe)g_w.prozessor[g_quelle]); }

void energie_tick(void) {
    uint64_t jetzt = timer_get_ticks();

    /* Netzschalter: alle 100 ms nachsehen */
    if (g_pb_aktiv && jetzt - g_pb_letzte >= 10) {
        g_pb_letzte = jetzt;
        uint16_t st = inw((uint16_t)g_pb_port);
        if (st & 0x0200) outw((uint16_t)g_pb_port, 0x0200);        /* Ruhetaste: keine Funktion, nur quittieren */
        if (st & 0x0100) {
            outw((uint16_t)g_pb_port, 0x0100);
            g_pb_zaehler++;
            serial_debug_print("[energie] Netzschalter gedrueckt.\n");
            if (jetzt - g_pb_haeufung < TICKS_SEK) {
                static int schnell = 0;
                if (++schnell >= 5) { g_pb_aktiv = 0; g_pb_text = "aus: Statusbit nicht loeschbar"; serial_debug_print("[energie] Netzschalter-Abfrage abgeschaltet (Dauersignal).\n"); }
            }
            g_pb_haeufung = (int)jetzt;
            if (wm_bildschirm_ist_aus()) wm_bildschirm_aus_setzen(0);
            bildschirmschoner_aktivitaet_melden();
            if (g_w.netzschalter == NS_FRAGEN) programm_shutdown_open();
            else if (g_w.netzschalter == NS_HERUNTERFAHREN) programm_herunterfahren_jetzt();
            else if (g_w.netzschalter == NS_STANDBY && g_hat_s3) programm_standby_jetzt();
            else if (g_w.netzschalter == NS_STANDBY) programm_shutdown_open();
        }
    }

    /* Countdown: Fenster auffrischen, bei Ablauf herunterfahren, bei Leerlauf-Grund durch Aktivitaet abbrechen */
    if (g_cd_win >= 0) {
        if (g_cd_grund == 1 && bildschirmschoner_leerlauf_sekunden() < 5) { cd_schliessen(); }
        else if (jetzt >= g_cd_ende) { cd_schliessen(); programm_herunterfahren_jetzt(); }
        else { static uint64_t letzte = 0; if (jetzt - letzte >= TICKS_SEK) { letzte = jetzt; wm_mark_dirty(); } }
    }

    if (jetzt < g_naechste_sek) return;
    g_naechste_sek = jetzt + TICKS_SEK;

    g_hat_akku = akku_vorhanden();   /* der RP2040-Akku (Stufe 4) erscheint erst nach dem Start per USB */
    int q = quelle_jetzt();
    if (q != g_quelle) { g_quelle = q; helligkeit_anwenden(); takt_anwenden(); g_warn_gezeigt = g_krit_gezeigt = 0; }

    /* Leerlauf-Regeln */
    uint32_t leer = bildschirmschoner_leerlauf_sekunden();
    int bs = g_w.bs_aus_min[g_quelle], hf = g_w.herunter_min[g_quelle];
    if (bs > 0 && leer >= (uint32_t)bs * 60 && !wm_bildschirm_ist_aus() && g_cd_win < 0) wm_bildschirm_aus_setzen(1);
    if (hf > 0 && leer >= (uint32_t)hf * 60 && g_cd_win < 0) countdown_starten(1, hf);
    { int sb = g_hat_s3 ? g_w.standby_min[g_quelle] : 0;
      if (sb > 0 && (hf == 0 || sb < hf) && leer >= (uint32_t)sb * 60 && g_cd_win < 0) programm_standby_jetzt(); }

    /* Akku-Schwellen */
    if (g_hat_akku && g_quelle == AKKU) {
        int pr = akku_prozent();
        if (pr >= 0) {
            if (pr <= g_w.krit_prozent && !g_krit_gezeigt) {
                g_krit_gezeigt = 1;
                if (g_w.krit_herunterfahren && !akku_ist_schaetzung()) countdown_starten(2, pr);   /* nach einer Schaetzung schaltet Win95OS nie selbst aus */
                else {
                    char z[48]; int p = t_an(z, 0, sizeof z, "Der Akku ist auf "); p = z_an(z, p, sizeof z, pr); t_an(z, p, sizeof z, " % gefallen.");
                    programm_hinweis_open("Akku kritisch", z, "Der Rechner wird nicht automatisch ausgeschaltet.", "");
                }
            } else if (pr <= g_w.warn_prozent && pr > g_w.krit_prozent && !g_warn_gezeigt) {
                g_warn_gezeigt = 1;
                char z[48]; int p = t_an(z, 0, sizeof z, "Der Akku ist auf "); p = z_an(z, p, sizeof z, pr); t_an(z, p, sizeof z, " % gefallen.");
                programm_hinweis_open("Akku niedrig", z, "", "");
            }
        }
    }
}

void energie_init(void) {
    laden();
    g_hat_akku = akku_vorhanden();
    g_hat_deckel = deckel_vorhanden();
    g_hat_hell = helligkeit_vorhanden();
    g_hat_s3 = s3_verfuegbar();
    if (g_hat_s3) { serial_debug_print("[energie] Ruhezustand (S3) verfuegbar\n"); }
    else { serial_debug_print("[energie] kein Ruhezustand: "); serial_debug_print(s3_status_text()); serial_debug_print("\n"); }
    if (g_hat_deckel) deckel_aktion_setzen((enum deckel_aktion)g_w.deckel);
    netzschalter_init();
    g_quelle = quelle_jetzt();
    helligkeit_anwenden();
    cpu_leistung_kern_init();   /* Startkern; die weiteren Kerne beim Hochfahren (smp.c) */
    takt_anwenden();
    g_naechste_sek = timer_get_ticks() + TICKS_SEK;
    serial_debug_print("[energie] bereit: ");
    serial_debug_print(g_pb_text);
    serial_debug_print("\n");
}

/* ═══════════ Fenster "Energieoptionen" ═══════════ */
#define EW_W 470
#define SPALTE_NETZ 250
#define SPALTE_AKKU 352
#define FELD_B 52

static int g_win = -1;
WM_ID_REG(g_win)
static int g_details = 0;
static struct energie_werte g_ed;                 /* Arbeitskopie, erst bei OK uebernommen */
#define NTF 9
static struct wg_textfeld g_tf[NTF];              /* 0/1 Netz bs/herunter, 2/3 Akku, 4 warn, 5 krit, 6 Schoner-Minuten, 7/8 Standby Netz/Akku */
static int g_ed_schoner;                           /* Arbeitskopie: enum bildschirmschoner_stil */
static char g_meldung[80];

static void tf_aus_werten(void) {
    char t[8];
    int v[NTF] = { g_ed.bs_aus_min[NETZ], g_ed.herunter_min[NETZ], g_ed.bs_aus_min[AKKU], g_ed.herunter_min[AKKU], g_ed.warn_prozent, g_ed.krit_prozent, bildschirmschoner_timeout_minuten_lesen(), g_ed.standby_min[NETZ], g_ed.standby_min[AKKU] };
    for (int i = 0; i < NTF; i++) { z_an(t, 0, sizeof t, v[i]); wg_textfeld_init(&g_tf[i], t); g_tf[i].aktiv = 0; }
}
static int tf_zahl(const struct wg_textfeld* f, int* out) {
    if (f->laenge == 0 || f->laenge > 3) return 0;
    int v = 0;
    for (uint32_t i = 0; i < f->laenge; i++) { char c = f->text[i]; if (c < '0' || c > '9') return 0; v = v * 10 + (c - '0'); }
    *out = v; return 1;
}

/* Ein Durchlauf ueber alle Bedienelemente. modus: 0 messen, 1 zeichnen, 2 Klick bei (mx,my).
 * Rueckgabe bei Modus 2: 1 = Klick wurde behandelt. *ende = y-Koordinate unter dem letzten Element. */
#define PUNKT(px, py, text, gesetzt, aktion) do { \
    if (modus == 1) wg_punkt((px), (py), (text), (gesetzt), 1); \
    else if (modus == 2 && wg_punkt_getroffen((px), (py), (text), mx, my)) { aktion; return 1; } } while (0)
#define FELD(i, px, py) do { \
    if (modus == 1) wg_textfeld_zeichnen(&g_tf[i], (px), (py), FELD_B); \
    else if (modus == 2 && wg_textfeld_getroffen((px), (py), FELD_B, mx, my)) { for (int k_ = 0; k_ < NTF; k_++) g_tf[k_].aktiv = (k_ == (i)); return 1; } } while (0)

static int g_ed_wdt = 1;   /* Watchdog-Schalter im geoeffneten Fenster */
static int ui_lauf(int modus, int32_t x, int32_t y, int32_t mx, int32_t my, int32_t* ende) {
    int32_t cy = y + 6;
    char z[96]; int p;

    wg_text(x + SPALTE_NETZ, cy, "Netzbetrieb", 0);
    if (g_hat_akku) wg_text(x + SPALTE_AKKU, cy, "Akkubetrieb", 0);
    cy += 20;
    if (modus == 1) wg_text(x + 12, cy + 3, "Bildschirm aus nach (Min.)", 0);
    FELD(0, x + SPALTE_NETZ, cy); if (g_hat_akku) FELD(2, x + SPALTE_AKKU, cy);
    cy += 28;
    if (modus == 1) wg_text(x + 12, cy + 3, "Herunterfahren nach (Min.)", 0);
    FELD(1, x + SPALTE_NETZ, cy); if (g_hat_akku) FELD(3, x + SPALTE_AKKU, cy);
    cy += 28;
    if (g_hat_s3) {
        if (modus == 1) wg_text(x + 12, cy + 3, "Standby nach (Min.)", 0);
        FELD(7, x + SPALTE_NETZ, cy); if (g_hat_akku) FELD(8, x + SPALTE_AKKU, cy);
        cy += 28;
    }
    if (modus == 1) wg_text(x + 12, cy, "0 = nie. Maus oder Taste zaehlt als Aktivitaet.", 1);
    cy += 24;

    if (g_hat_akku) {
        if (modus == 1) wg_text(x + 12, cy, "Nur im Akkubetrieb:", 0);
        cy += 20;
        if (g_hat_hell) {
            if (modus == 1) wg_text(x + 12, cy, "Helligkeit", 0);
            PUNKT(x + 100, cy, "wie sie ist", g_ed.akku_helligkeit == 0, g_ed.akku_helligkeit = 0);
            PUNKT(x + 215, cy, "75 %", g_ed.akku_helligkeit == 75, g_ed.akku_helligkeit = 75);
            PUNKT(x + 285, cy, "50 %", g_ed.akku_helligkeit == 50, g_ed.akku_helligkeit = 50);
            PUNKT(x + 355, cy, "25 %", g_ed.akku_helligkeit == 25, g_ed.akku_helligkeit = 25);
        } else if (modus == 1) wg_text(x + 12, cy, "Helligkeit: Bildschirm nicht steuerbar", 1);
        cy += 26;
        if (modus == 1) wg_text(x + 12, cy + 3, "Hinweis bei Akkustand (%)", 0);
        FELD(4, x + SPALTE_NETZ, cy);
        cy += 28;
        if (modus == 1) wg_text(x + 12, cy + 3, "Kritisch bei Akkustand (%)", 0);
        FELD(5, x + SPALTE_NETZ, cy);
        cy += 26;
        PUNKT(x + 24, cy, "Bei kritisch: nur Hinweis", !g_ed.krit_herunterfahren, g_ed.krit_herunterfahren = 0);
        cy += 20;
        PUNKT(x + 24, cy, "Bei kritisch: herunterfahren (30 s Countdown)", g_ed.krit_herunterfahren, g_ed.krit_herunterfahren = 1);
        cy += 30;
    }

    if (cpu_leistung_steuerbar()) {
        if (modus == 1) wg_text(x + 12, cy, "Prozessorleistung:", 0);
        cy += 20;
        for (int q = 0; q < (g_hat_akku ? 2 : 1); q++) {
            if (g_hat_akku && modus == 1) wg_text(x + 24, cy, q == NETZ ? "Netz" : "Akku", 0);
            int32_t px = x + (g_hat_akku ? 70 : 24);
            PUNKT(px, cy, "Hoechstleistung", g_ed.prozessor[q] == CPU_HOECHST, g_ed.prozessor[q] = CPU_HOECHST);
            PUNKT(px + 140, cy, "Ausbalanciert", g_ed.prozessor[q] == CPU_AUSGEWOGEN, g_ed.prozessor[q] = CPU_AUSGEWOGEN);
            PUNKT(px + 270, cy, "Energiesparen", g_ed.prozessor[q] == CPU_SPAREN, g_ed.prozessor[q] = CPU_SPAREN);
            cy += 20;
        }
        cy += 10;
    }

    if (modus == 1) wg_text(x + 12, cy, "Bildschirmschoner (wie unter Anzeige):", 0);
    cy += 20;
    PUNKT(x + 24, cy, "Aus", g_ed_schoner == BILDSCHIRMSCHONER_AUS, g_ed_schoner = BILDSCHIRMSCHONER_AUS);
    PUNKT(x + 150, cy, "Leerer Bildschirm", g_ed_schoner == BILDSCHIRMSCHONER_LEER, g_ed_schoner = BILDSCHIRMSCHONER_LEER);
    cy += 20;
    PUNKT(x + 24, cy, "Sternenfeld", g_ed_schoner == BILDSCHIRMSCHONER_STERNENFELD, g_ed_schoner = BILDSCHIRMSCHONER_STERNENFELD);
    PUNKT(x + 150, cy, "Fliegende Logos", g_ed_schoner == BILDSCHIRMSCHONER_LOGOS, g_ed_schoner = BILDSCHIRMSCHONER_LOGOS);
    cy += 24;
    if (modus == 1) wg_text(x + 24, cy + 3, "Warten (1-60 Min.)", 0);
    FELD(6, x + SPALTE_NETZ, cy);
    cy += 32;

    if (modus == 1) wg_text(x + 12, cy, "Netzschalter am Rechner:", 0);
    cy += 20;
    PUNKT(x + 24, cy, "Nichts tun", g_ed.netzschalter == NS_NICHTS, g_ed.netzschalter = NS_NICHTS);
    cy += 20;
    PUNKT(x + 24, cy, "Beenden-Fenster oeffnen", g_ed.netzschalter == NS_FRAGEN, g_ed.netzschalter = NS_FRAGEN);
    cy += 20;
    PUNKT(x + 24, cy, "Sofort herunterfahren", g_ed.netzschalter == NS_HERUNTERFAHREN, g_ed.netzschalter = NS_HERUNTERFAHREN);
    if (g_hat_s3) {
        cy += 20;
        PUNKT(x + 24, cy, "Standby (Ruhezustand)", g_ed.netzschalter == NS_STANDBY, g_ed.netzschalter = NS_STANDBY);
    }
    cy += 30;

    if (g_hat_deckel) {
        if (modus == 1) wg_text(x + 12, cy, "Beim Zuklappen des Deckels:", 0);
        cy += 20;
        PUNKT(x + 24, cy, "Nichts tun", g_ed.deckel == DECKEL_AKTION_NICHTS, g_ed.deckel = DECKEL_AKTION_NICHTS);
        cy += 20;
        PUNKT(x + 24, cy, "Bildschirm ausschalten", g_ed.deckel == DECKEL_AKTION_BILDSCHIRM_AUS, g_ed.deckel = DECKEL_AKTION_BILDSCHIRM_AUS);
        if (g_hat_s3) {
            cy += 20;
            PUNKT(x + 24, cy, "Standby (Ruhezustand)", g_ed.deckel == DECKEL_AKTION_STANDBY, g_ed.deckel = DECKEL_AKTION_STANDBY);
        }
        cy += 30;
    }

    if (watchdog_vorhanden()) {
        static const char* wt = "Bei Systemstillstand neu starten (Watchdog)";
        if (modus == 1) wg_haekchen(x + 12, cy, wt, g_ed_wdt, 1);
        else if (modus == 2 && wg_haekchen_getroffen(x + 12, cy, wt, mx, my)) { g_ed_wdt = !g_ed_wdt; return 1; }
        cy += 24;
    }

    if (modus == 1) {
        int t = energie_cpu_temperatur_zehntel();
        p = t_an(z, 0, sizeof z, "Prozessor-Temperatur: ");
        if (t > -1000) { p = z_an(z, p, sizeof z, t / 10); p = t_an(z, p, sizeof z, ","); p = z_an(z, p, sizeof z, (t < 0 ? -t : t) % 10); t_an(z, p, sizeof z, " Grad C"); }
        else t_an(z, p, sizeof z, "nicht lesbar");
        wg_text(x + 12, cy, z, 0);
    }
    cy += 22;

    if (g_details) {
        if (modus == 1) {
            p = t_an(z, 0, sizeof z, "Temperatur: "); t_an(z, p, sizeof z, g_temp_quelle); wg_text(x + 12, cy, z, 1);
        }
        cy += 16;
        if (modus == 1) { p = t_an(z, 0, sizeof z, "Netzschalter: "); t_an(z, p, sizeof z, g_pb_text); wg_text(x + 12, cy, z, 1); }
        cy += 16;
        if (modus == 1) {
            p = t_an(z, 0, sizeof z, "Netzschalter-Ereignisse bisher: "); z_an(z, p, sizeof z, (int)g_pb_zaehler); wg_text(x + 12, cy, z, 1);
        }
        cy += 16;
        if (modus == 1) {
            p = t_an(z, 0, sizeof z, "Stromquelle: "); p = t_an(z, p, sizeof z, g_quelle == AKKU ? "Akku" : "Netz");
            p = t_an(z, p, sizeof z, "   Leerlauf: "); p = z_an(z, p, sizeof z, (int)bildschirmschoner_leerlauf_sekunden()); t_an(z, p, sizeof z, " s");
            wg_text(x + 12, cy, z, 1);
        }
        cy += 16;
        if (modus == 1) {
            p = t_an(z, 0, sizeof z, "Standby (S3): "); t_an(z, p, sizeof z, g_hat_s3 ? "von der Plattform angeboten" : s3_status_text());
            wg_text(x + 12, cy, z, 1);
        }
        cy += 16;
        if (modus == 1 && g_hat_s3) wg_text(x + 12, cy, "Aufwachen per Netzschalter; bei Anruf nur, wenn unter Mobilfunk eingeschaltet. Auf echter Hardware noch wenig erprobt.", 1);
        if (g_hat_s3) cy += 16;
        if (modus == 1) { char t[120]; cpu_leistung_details(t, sizeof t); wg_text(x + 12, cy, t, 1); }
        cy += 16;
        if (modus == 1) wg_text(x + 12, cy, watchdog_status_text(), 1);
        cy += 16;
        if (modus == 1) wg_text(x + 12, cy, "Luefterdrehzahl gibt es nicht (nur ueber herstellerspezifische ACPI/EC).", 1);
        cy += 20;
    }
    if (modus == 1 && g_meldung[0]) wg_text(x + 12, cy, g_meldung, 0);
    cy += 20;
    if (ende) *ende = cy;
    return 0;
}

static void energie_ew_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void energie_ew_event(int id, int type, int p1, int p2);

static int fenster_hoehe(void) {
    int32_t e = 0;
    ui_lauf(0, 0, 0, 0, 0, &e);
    return (int)e + WG_KNOPF_H + 40;
}

static void fenster_neu(void) {
    if (g_win >= 0) wm_destroy_window(g_win);
    g_win = wm_create_window("Energieoptionen", 150, 20, EW_W, (uint32_t)fenster_hoehe(), 0);
    if (g_win >= 0) { wm_set_paint_callback(g_win, energie_ew_paint); wm_set_event_callback(g_win, energie_ew_event); }
    wm_mark_dirty();
}

static void energie_ew_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    ui_lauf(1, (int32_t)x, (int32_t)y, 0, 0, 0);
    wg_knopf(x + 12, y + h - 8 - WG_KNOPF_H, 110, WG_KNOPF_H, g_details ? "<< Details" : "Details >>", 0, 1);
    wg_knopf(x + w - 12 - 90 - 100, y + h - 8 - WG_KNOPF_H, 90, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf(x + w - 12 - 90, y + h - 8 - WG_KNOPF_H, 90, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void uebernehmen(void) {
    int v[NTF];
    static const char* name[NTF] = { "Bildschirm aus (Netz)", "Herunterfahren (Netz)", "Bildschirm aus (Akku)", "Herunterfahren (Akku)", "Hinweis-Akkustand", "Kritischer Akkustand", "Bildschirmschoner-Minuten", "Standby (Netz)", "Standby (Akku)" };
    for (int i = 0; i < NTF; i++) {
        v[i] = 0;
        if (i >= 2 && i <= 5 && !g_hat_akku) continue;                    /* Akku-Felder gibt es ohne Akku nicht */
        if ((i == 7 && !g_hat_s3) || (i == 8 && (!g_hat_s3 || !g_hat_akku))) continue;   /* Standby-Felder nur mit S3 */
        if (!tf_zahl(&g_tf[i], &v[i]) || ((i == 4 || i == 5) && (v[i] < 1 || v[i] > 99)) || (i == 6 && (v[i] < 1 || v[i] > 60))) {
            int p = t_an(g_meldung, 0, sizeof g_meldung, "Ungueltiger Wert bei: ");
            t_an(g_meldung, p, sizeof g_meldung, name[i]);
            wm_mark_dirty(); return;
        }
    }
    if (g_hat_akku && v[5] >= v[4]) {
        t_an(g_meldung, 0, sizeof g_meldung, "Kritisch muss unter dem Hinweis-Akkustand liegen.");
        wm_mark_dirty(); return;
    }
    g_ed.bs_aus_min[NETZ] = v[0]; g_ed.herunter_min[NETZ] = v[1];
    if (g_hat_s3) { g_ed.standby_min[NETZ] = v[7]; if (g_hat_akku) g_ed.standby_min[AKKU] = v[8]; }
    if (g_hat_akku) { g_ed.bs_aus_min[AKKU] = v[2]; g_ed.herunter_min[AKKU] = v[3]; g_ed.warn_prozent = v[4]; g_ed.krit_prozent = v[5]; }
    g_w = g_ed;
    if (watchdog_einstellung() != g_ed_wdt) watchdog_einstellung_setzen(g_ed_wdt);
    bildschirmschoner_stil_setzen((enum bildschirmschoner_stil)g_ed_schoner);
    bildschirmschoner_timeout_minuten_setzen(v[6]);
    bildschirmschoner_speichern();
    { const char* wer = konten_aktueller_benutzer(); if (wer[0]) profil_speichern(wer); }
    if (g_hat_deckel) deckel_aktion_setzen((enum deckel_aktion)g_w.deckel);
    g_warn_gezeigt = g_krit_gezeigt = 0;
    helligkeit_anwenden();
    takt_anwenden();
    if (speichern() != 0) {
        t_an(g_meldung, 0, sizeof g_meldung, "Einstellungen gelten jetzt, konnten aber nicht gespeichert werden.");
        wm_mark_dirty(); return;
    }
    wm_destroy_window(g_win); g_win = -1;
}

static void energie_ew_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); g_win = -1; return; }
    if (type == WM_EVENT_KEY) {
        char c = (char)p1;
        for (int i = 0; i < NTF; i++) {
            if (!g_tf[i].aktiv) continue;
            if (c >= ' ' && c != KEY_CODE_ENTF && (c < '0' || c > '9')) return;              /* nur Ziffern */
            if (c >= ' ' && c != KEY_CODE_ENTF && g_tf[i].laenge >= 3) return;
            wg_textfeld_taste(&g_tf[i], c);
            g_meldung[0] = 0;
            wm_mark_dirty();
            return;
        }
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    int32_t ky = (int32_t)ch - 8 - WG_KNOPF_H;
    if (wg_knopf_getroffen(12, ky, 110, WG_KNOPF_H, rx, ry)) { g_details = !g_details; fenster_neu(); return; }
    if (wg_knopf_getroffen((int32_t)cw - 12 - 90 - 100, ky, 90, WG_KNOPF_H, rx, ry)) { uebernehmen(); return; }
    if (wg_knopf_getroffen((int32_t)cw - 12 - 90, ky, 90, WG_KNOPF_H, rx, ry)) { wm_destroy_window(id); g_win = -1; return; }
    if (ui_lauf(2, 0, 0, rx, ry, 0)) { g_meldung[0] = 0; wm_mark_dirty(); return; }
    for (int i = 0; i < NTF; i++) g_tf[i].aktiv = 0;
    wm_mark_dirty();
}

void programm_energie_open(void) {
    if (g_win >= 0) { wm_focus_window(g_win); return; }
    g_ed = g_w;
    g_ed_schoner = (int)bildschirmschoner_stil_lesen();
    g_ed_wdt = watchdog_einstellung();
    g_meldung[0] = 0;
    g_details = 0;
    tf_aus_werten();
    fenster_neu();
}
