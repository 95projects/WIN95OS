/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "systemklaenge.h"
#include "config.h"
#include "audio.h"
#include "wav.h"
#include "string.h"
#include "task.h"
#include "serial.h"
#include "smp.h"
#include "timer.h"

/* Siehe systemklaenge.h fuer die Einordnung. */

#define TOENE_DAT_PFAD "C:\\WIN95OS\\SYSTEM\\TOENE.DAT"

static char pfade[SYSTEMKLANG_ANZAHL][SYSTEMKLANG_PFAD_MAX];
static int aktiviert = 1;
static int geladen = 0;   /* Design-Regel-5-Hilfsmittel: erkennt einen
                           * vergessenen systemklaenge_laden()-Aufruf
                           * (dann bleibt alles auf sicheren
                           * Standardwerten stehen statt mit Muell aus
                           * dem BSS zu arbeiten — bei globalen
                           * statischen Arrays zwar ohnehin nullinitial-
                           * isiert, dieser Merker macht die Annahme
                           * aber explizit statt stillschweigend). */

static const char* schluessel[SYSTEMKLANG_ANZAHL] = {
    "WAV_START", "WAV_HERUNTERFAHREN", "WAV_FEHLER", "WAV_WARNUNG",
    "WAV_PAPIERKORB", "WAV_MENUE",
};

static const char* anzeigenamen[SYSTEMKLANG_ANZAHL] = {
    "Systemstart", "Herunterfahren", "Fehlermeldung", "Warnung",
    "Papierkorb leeren", "Menue oeffnen",
};

/* Kleine gebundene Kopie — string.h hat kein strncpy() (siehe dort),
 * und strcpy() waere hier unsicher (Config-Werte koennten theoretisch
 * laenger als SYSTEMKLANG_PFAD_MAX sein, wenn TOENE.DAT von Hand
 * bearbeitet wurde). Schneidet lieber ab, statt zu ueberlaufen. */
static void pfad_kopieren(char* ziel, const char* quelle) {
    int i = 0;
    if (quelle) {
        while (quelle[i] && i < SYSTEMKLANG_PFAD_MAX - 1) { ziel[i] = quelle[i]; i++; }
    }
    ziel[i] = 0;
}

/* Mitgelieferte Standardklaenge (selbst synthetisiert, siehe
 * tools/klaenge_erzeugen.py — NICHT die Windows-Klaenge). Gelten nur,
 * solange TOENE.DAT den jeweiligen Schluessel noch gar nicht kennt
 * (Erststart). Hat der Nutzer im Applet bewusst "kein Klang" gewaehlt,
 * steht der Schluessel mit leerem Wert in TOENE.DAT und bleibt leer —
 * "Der Nutzer hat das letzte Wort". */
static const char* standard_pfade[SYSTEMKLANG_ANZAHL] = {
    "C:\\WIN95OS\\KLAENGE\\START.WAV",
    "C:\\WIN95OS\\KLAENGE\\ENDE.WAV",
    "C:\\WIN95OS\\KLAENGE\\FEHLER.WAV",
    "C:\\WIN95OS\\KLAENGE\\WARNUNG.WAV",
    "C:\\WIN95OS\\KLAENGE\\PAPIER.WAV",
    "",   /* Menue oeffnen: wie in Windows 95 standardmaessig stumm */
};

void systemklaenge_laden(void) {
    memset(pfade, 0, sizeof(pfade));
    aktiviert = 1;

    struct config_datei cfg;
    int cfg_ok = (config_laden(TOENE_DAT_PFAD, &cfg) == 0);
    /* Datei fehlt (Erststart) -> config_laden() liefert eine leere,
     * gueltige Struktur (siehe config.h): alle Schluessel unbekannt,
     * also greifen die Standardklaenge. */
    if (cfg_ok) {
        const char* a = config_wert(&cfg, "AKTIVIERT");
        if (a) aktiviert = (a[0] != '0');
    }
    for (int i = 0; i < SYSTEMKLANG_ANZAHL; i++) {
        const char* w = cfg_ok ? config_wert(&cfg, schluessel[i]) : 0;
        pfad_kopieren(pfade[i], w ? w : standard_pfade[i]);
    }
    if (cfg_ok) {
        int64_t lautstaerke = config_wert_zahl(&cfg, "LAUTSTAERKE", -1);
        if (lautstaerke >= 0 && lautstaerke <= 100) {
            audio_set_volume((uint8_t)lautstaerke);
        }
    }
    geladen = 1;
}

void systemklaenge_speichern(void) {
    struct config_datei cfg;
    config_laden(TOENE_DAT_PFAD, &cfg);   /* -1 bei fehlender Datei ist hier egal, siehe config.h */

    config_setzen(&cfg, "AKTIVIERT", aktiviert ? "1" : "0");
    config_setzen_zahl(&cfg, "LAUTSTAERKE", audio_get_volume());
    for (int i = 0; i < SYSTEMKLANG_ANZAHL; i++) {
        config_setzen(&cfg, schluessel[i], pfade[i]);
    }
    config_speichern(TOENE_DAT_PFAD, &cfg);
}

int systemklaenge_aktiviert(void) {
    return aktiviert;
}

void systemklaenge_aktiviert_setzen(int an) {
    aktiviert = an ? 1 : 0;
}

const char* systemklang_pfad(enum systemklang_ereignis e) {
    if (e < 0 || e >= SYSTEMKLANG_ANZAHL) return "";
    return pfade[e];
}

void systemklang_pfad_setzen(enum systemklang_ereignis e, const char* pfad) {
    if (e < 0 || e >= SYSTEMKLANG_ANZAHL) return;
    pfad_kopieren(pfade[e], pfad);
}

const char* systemklang_anzeigename(enum systemklang_ereignis e) {
    if (e < 0 || e >= SYSTEMKLANG_ANZAHL) return "?";
    return anzeigenamen[e];
}

void systemklang_abspielen(enum systemklang_ereignis e) {
    if (!geladen) return;
    if (!aktiviert) return;
    if (e < 0 || e >= SYSTEMKLANG_ANZAHL) return;
    if (pfade[e][0] == 0) return;           /* kein Klang zugeordnet */
    if (!audio_verfuegbar()) return;        /* siehe Kommentar in systemklaenge.h */

    wav_abspielen(pfade[e]);   /* Fehler (Datei fehlt/kaputt) wird
                                * bewusst verschluckt — siehe
                                * systemklaenge.h fuer die Begruendung */
}

/* Nicht blockierende Variante: spielt in einer kurzen Hintergrund-Task
 * ab, damit z.B. der 2,6 s lange Startklang den Boot/Desktop nicht
 * aufhaelt. Seit dem Mischer (audio.c) duerfen bis zu KLANG_SLOTS Klaenge
 * gleichzeitig laufen (z.B. Fehlerton waehrend des Startklangs); sind alle
 * Plaetze belegt, wird der neue verworfen. Fuer "Herunterfahren" gilt
 * weiter die blockierende Variante oben — dort darf power_off() erst
 * NACH dem Klang kommen. */
#define KLANG_SLOTS 4
struct klang_slot { char pfad[SYSTEMKLANG_PFAD_MAX]; volatile int zustand; volatile int ergebnis; };   /* 0 frei, 1 gestartet, 2 laeuft */
static struct klang_slot klang_slots[KLANG_SLOTS];
static volatile int letzter_slot = -1;       /* zuletzt gestarteter Klang (fuer systemklang_letztes_ergebnis) */

static int slot_laeuft(int i) { return i >= 0 && klang_slots[i].zustand != 0; }

/* Die Task laeuft ABSICHTLICH auf Kern 0 (wie GUI-Hauptschleife und hda_tick):
 * HDA-Treiber und VFS sind nicht fuer echt parallelen Zugriff von mehreren
 * Kernen gebaut. */
static void klang_task_entry(void) {
    int me = -1;
    for (int i = 0; i < KLANG_SLOTS; i++)
        if (klang_slots[i].zustand == 1 && __sync_bool_compare_and_swap(&klang_slots[i].zustand, 1, 2)) { me = i; break; }
    if (me < 0) task_exit();
    serial_print(COM1, "[klang] Task startet auf Kern ");
    serial_put_hex(COM1, (uint64_t)smp_eigener_kern_index(), 1);
    serial_print(COM1, ": ");
    serial_print(COM1, klang_slots[me].pfad);
    serial_print(COM1, "\n");
    enum wav_fehler f = wav_abspielen(klang_slots[me].pfad);
    serial_print(COM1, "[klang] fertig, Ergebnis ");
    serial_put_hex(COM1, (uint64_t)(uint32_t)f, 1);
    serial_print(COM1, "\n");
    klang_slots[me].ergebnis = (int)f;
    __sync_synchronize();
    klang_slots[me].zustand = 0;
    task_exit();
}

/* Spielt eine beliebige WAV-Datei im Hintergrund (Testen-Knopf im
 * Klaenge-Dialog: sonst steht die Oberflaeche waehrend des ganzen Klangs).
 * 0 = gestartet, -1 = alle Plaetze belegt / nicht moeglich. */
static int klang_starten(const char* pfad, int* slot_out) {
    if (!pfad || !pfad[0]) return -1;
    if (!audio_verfuegbar()) return -1;
    for (int i = 0; i < KLANG_SLOTS; i++) {
        if (klang_slots[i].zustand != 0) continue;
        if (!__sync_bool_compare_and_swap(&klang_slots[i].zustand, 0, 3)) continue;   /* 3 = wird gefuellt */
        pfad_kopieren(klang_slots[i].pfad, pfad);
        klang_slots[i].ergebnis = -1;
        __sync_synchronize();
        klang_slots[i].zustand = 1;
        int tid = task_create_kernel_auf_kern("klang", klang_task_entry, 0);
        if (tid < 0) { klang_slots[i].zustand = 0; return -1; }   /* keine Task moeglich -> still bleiben, kein Absturz */
        letzter_slot = i; if (slot_out) *slot_out = i;
        return 0;
    }
    return -1;
}

int systemklang_datei_async(const char* pfad) { return klang_starten(pfad, 0); }

void systemklang_abspielen_async(enum systemklang_ereignis e) {
    if (!geladen || !aktiviert) return;
    if (e < 0 || e >= SYSTEMKLANG_ANZAHL) return;
    if (pfade[e][0] == 0) return;
    systemklang_datei_async(pfade[e]);
}

/* -1 = laeuft noch / noch keiner, sonst enum wav_fehler (0 = OK). */
int systemklang_letztes_ergebnis(void) { int i = letzter_slot; if (i < 0) return -1; return slot_laeuft(i) ? -1 : klang_slots[i].ergebnis; }

/* Herunterfahren: Klang in der Hintergrund-Task abspielen (derselbe, bewaehrte
 * Weg wie "Testen"/Start) und HART BEGRENZT darauf warten, danach geht der
 * Aufrufer sofort weiter zu power_off() — egal was der Klang tut.
 * Der blockierende Weg (wav_abspielen im GUI-Thread) konnte auf echter
 * Hardware endlos haengen bleiben: der Klang lief, power_off() kam nie.
 * Die Wartezeit nutzt timer_busy_delay_ms() (PIT-Kanal 2, Polling, braucht
 * KEINE Timer-Interrupts) statt timer_get_ticks(): auch bei abgeschalteten
 * Interrupts oder eingefrorenem Tick-Zaehler ist die Obergrenze (~7 s)
 * garantiert. */
void systemklang_abspielen_und_warten(enum systemklang_ereignis e) {
    if (!geladen || !aktiviert) return;
    if (e < 0 || e >= SYSTEMKLANG_ANZAHL) return;
    if (pfade[e][0] == 0) return;
    int slot = -1;
    if (klang_starten(pfade[e], &slot) != 0) return;   /* alle Plaetze belegt / nicht moeglich */

    for (int i = 0; i < 3500 && slot_laeuft(slot); i++) {
        task_yield();
        timer_busy_delay_ms(2);
    }
}
