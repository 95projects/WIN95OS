/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - Tastenkuerzel mit der Windows-Taste und Strg+Alt+Entf
 *
 * keyboard.c erkennt die Kombination (im Interrupt bzw. beim USB-Abfragen) und meldet sie hier nur an;
 * ausgefuehrt wird in der Hauptschleife (wintasten_tick), wo Fenster angelegt werden duerfen.
 * Alles nutzt vorhandene Wege:
 *   Win+E Explorer, Win+F Dateisuche, Win+C Eingabeaufforderung, Win+R Ausfuehren (ausfuehren.c),
 *   Win+D "Desktop anzeigen" (wie der Schnellstart-Knopf), Win+M alle minimieren, Win+Shift+M zurueckholen,
 *   Win+Tab naechstes Fenster der Taskleiste, Win+Pause System, Win+F1 Hilfe,
 *   Win+L Abmelden (programm_abmelden_jetzt, wie Start > Beenden > Abmelden),
 *   Strg+Alt+Entf Task-Manager (wie Windows 95 und wie Strg+Alt+Entf ueber die Bildschirmfreigabe).
 * Waehrend eines modalen Fensters (Anmeldung, Ersteinrichtung) tun die Kuerzel nichts. */
#include "wintasten.h"
#include "wm.h"
#include "programme.h"

extern int wm_eingebaut_starten(const char* name);
extern void wm_naechstes_fenster(void);
extern int wm_desktop_ist_frei(void);
extern void programm_taskmgr_open(void);
extern void programm_abmelden_jetzt(void);
extern void programm_system_open(void);
extern void programm_hilfe_open(void);
extern void programm_explorer_open(void);
extern void programm_dateisuche_open(void);

#define WT_PLAETZE 8
static volatile uint8_t wt_ring[WT_PLAETZE];
static volatile unsigned wt_kopf, wt_schwanz;

void wintaste_anfordern(int aktion) {
    unsigned n = (wt_kopf + 1) % WT_PLAETZE;
    if (n == wt_schwanz) return;   /* voll: Taste verwerfen */
    wt_ring[wt_kopf] = (uint8_t)aktion;
    wt_kopf = n;
}

static void ausfuehren_eine(int a) {
    switch (a) {
    case WT_EXPLORER:   programm_explorer_open(); break;
    case WT_SUCHEN:     programm_dateisuche_open(); break;
    case WT_CMD:        wm_eingebaut_starten("cmd"); break;
    case WT_DESKTOP:    wm_desktop_anzeigen(); break;
    case WT_MIN:        if (!wm_desktop_ist_frei()) wm_desktop_anzeigen(); break;
    case WT_ZURUECK:    if (wm_desktop_ist_frei()) wm_desktop_anzeigen(); break;
    case WT_WECHSEL:    wm_naechstes_fenster(); break;
    case WT_SYSTEM:     programm_system_open(); break;
    case WT_HILFE:      programm_hilfe_open(); break;
    case WT_SPERREN:    programm_abmelden_jetzt(); break;   /* wie Start > Beenden > Abmelden */
    case WT_TASKMGR:    programm_taskmgr_open(); break;
    }
    wm_mark_dirty();
}

void wintasten_tick(void) {
    while (wt_schwanz != wt_kopf) {
        int a = wt_ring[wt_schwanz];
        wt_schwanz = (wt_schwanz + 1) % WT_PLAETZE;
        if (wm_modal_aktiv() >= 0) continue;
        ausfuehren_eine(a);
    }
}
