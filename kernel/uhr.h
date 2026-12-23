/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef UHR_H
#define UHR_H

#include <stdint.h>

/*
 * Retro Watch (Dez 2026): Verbindung ueber Bluetooth LE, Protokoll Version 1 (uhr_protokoll.h; verbindlich: docs/protokoll-v1.md im Uhr-Repo).
 * Win95OS ist die Zentrale. Aufbau: Verbinden (bt_core) -> Sicherheit/Kopplung (bt_smp) -> GATT-Entdeckung (bt_gc) ->
 * Benachrichtigungen abonnieren -> bereit. Gekoppelt wird nur, wenn der Nutzer es in Systemsteuerung > Bluetooth anstoesst.
 * Alles nicht blockierend; Anfragen werden gestartet und die Antwort steht spaeter in uhr_status().
 * Die Geraeteadresse der Uhr steht nirgends im Protokoll, in keinem Log und nicht im Quellbaum (nur hinter "Details >>").
 */
enum { UHR_AUS = 0, UHR_VERBINDE, UHR_SICHER, UHR_ENTDECKEN, UHR_BEREIT, UHR_FEHLER };

struct uhr_wecker_st { uint8_t id, stunde, minute, tage, flags; };

/* Wird 1:1 an Programme gegeben (SYS_UHR_STATUS); userlib/w95lib.h hat dieselbe Struktur. Keine Geraeteadresse. */
struct uhr_status {
    int32_t groesse;          /* sizeof(struct uhr_status) des Aufrufers */
    int32_t zustand;          /* UHR_* */
    int32_t bereit;           /* 1 = Verbindung steht, Dienst gefunden, Benachrichtigungen an */
    int32_t gekoppelt;        /* 1 = eine Uhr ist gekoppelt gespeichert */
    int32_t beschaeftigt;     /* 1 = eine Anfrage laeuft noch */
    int32_t zeit_gueltig;     /* 1 = zeit_* stammt aus einer Antwort der Uhr */
    uint8_t zeit[8];          /* Ortszeit laut Uhr: Jahr ab 2000, Monat, Tag, Stunde, Minute, Sekunde, 0, 0 */
    int32_t letzte_typ;       /* Typ der letzten Antwort der Uhr (0 = keine) */
    int32_t letzte_status;    /* 0 = ok, >0 = Fehlercode der Uhr, -1 = keine Antwort in der Frist, -2 = Schreiben fehlgeschlagen */
    uint32_t antwort_zaehler; /* steigt mit jeder gueltigen Antwort/Meldung der Uhr */
    int32_t wecker_gueltig;   /* 1 = wecker[] stammt aus einer Antwort */
    int32_t wecker_n;
    struct uhr_wecker_st wecker[8];
    int32_t stopp_gueltig;
    int32_t stopp_zustand;    /* 0 aus, 1 laeuft, 2 pausiert */
    uint32_t stopp_ms;
    char name[24];
    char fehler[48];          /* leer, wenn kein Fehler */
};

/* Gespraechston ueber Freisprechen (bt_hfp.c, anrufton.c); wie in userlib/w95lib.h. Keine Geraeteadresse. */
struct anrufton_status {
    int32_t zustand;          /* HFP_*: 0 aus, 1 verbindet, 2 verbunden, 3 Fehler */
    int32_t gemerkt;          /* 1 = ein Geraet ist fuer Anrufe ausgewaehlt */
    int32_t sprachkanal;      /* 0 aus, 1 Aufbau, 2 steht */
    int32_t modem_ton;        /* 1 = das Modem liefert/bekommt gerade Ton */
    uint32_t vom_modem, zum_modem;   /* Byte im laufenden bzw. letzten Gespraech */
    char name[24];
    char fehler[96];
};

/* Verbindung. addr: Adresse wie im HCI (niedrigstes Byte zuerst). 1 = gestartet, 0 = nicht moeglich */
int  uhr_verbinden(const uint8_t* addr, int addr_typ, const char* name);
int  uhr_verbinden_gekoppelt(void);             /* 0 = gestartet, -1 = keine gekoppelte Uhr / nicht moeglich */
void uhr_trennen(void);                         /* vom Nutzer: bleibt getrennt, bis er wieder verbindet */
int  uhr_zustand(void);
int  uhr_ist_adresse(const uint8_t* addr);      /* 1 = ist die Uhr dieser Sitzung (verbindet oder verbunden) */
int  uhr_status(struct uhr_status* s);
int  uhr_gekoppelt_adresse(uint8_t* addr, int* addr_typ, char* name24);   /* 1 = gekoppelte Uhr vorhanden */
void uhr_automatisch_erlauben(int an);          /* Wiederverbinden nach dem Start (Standard: an) */

/* Anfragen, nicht blockierend. 0 = angenommen, -1 = nicht bereit/beschaeftigt/ungueltig */
int  uhr_zeit_setzen(uint32_t unix_s, int versatz_min);
int  uhr_zeit_abgleichen(void);                 /* Zeit dieses Systems (RTC, lokale Zeit) an die Uhr */
int  uhr_zeit_anfragen(void);
int  uhr_meldung_senden(int prio, const char* text_utf8);
int  uhr_wecker_setzen(int n, const struct uhr_wecker_st* w);
int  uhr_wecker_anfragen(void);
int  uhr_stoppuhr_anfragen(void);

/* Diagnose fuer "Details >>": Zeile i (0 = Ende) */
int  uhr_details_zeile(int i, char* buf, int max);

/* Haken aus bt_core */
struct bt_verb;
void uhr_sicher(struct bt_verb* v, uint8_t status);
void uhr_verbindung_neu(struct bt_verb* v, uint8_t status);
void uhr_weg(struct bt_verb* v);
void uhr_tick(void);

#endif
