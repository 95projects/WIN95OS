/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MODEM_H
#define MODEM_H
/*
 * Mobilfunkmodem ueber USB (Dez 2026): AT-Schnittstelle, Befehlswarteschlange, Zustand von SIM, Signal und Netz.
 * Transport: usb_seriell.c (CDC-ACM und Hersteller-Schnittstellen mit Bulk-Paar). Die AT-Schnittstelle wird durch
 * Ausprobieren gefunden ("AT" senden, "OK" erwarten), nicht ueber die Produktnummer.
 */
#include <stdint.h>
#include "modem_at.h"

struct modem_zustand {
    int vorhanden;          /* 1 = AT-Schnittstelle antwortet */
    int sim;                /* SIM_* aus modem_at.h */
    int rssi;               /* 0..31, 99 = unbekannt */
    int balken;             /* 0..5 */
    int reg;                /* +CREG stat (GSM/UMTS), -1 = unbekannt */
    int ereg;               /* +CEREG stat (LTE), -1 = unbekannt */
    int funk;               /* Funktechnik aus +COPS (0..), -1 = unbekannt */
    char netz[32];          /* Netzname aus +COPS */
    char modell[32];        /* Modellname aus AT+CGMM */
};

enum { MEV_KEIN = 0, MEV_RING, MEV_CLIP, MEV_CMTI, MEV_ENDE /* NO CARRIER/BUSY/NO ANSWER/NO DIALTONE */, MEV_BELEGT, MEV_KEINE_ANTWORT };

void modem_tick(void);                                   /* aus der Hauptschleife */
int  modem_vorhanden(void);
const struct modem_zustand* modem_zustand_lesen(void);
int  modem_registriert(void);                            /* 1 = im Netz (Heimnetz oder Roaming) */

/* Befehle: anfrage() stellt einen Befehl in die Warteschlange (daten: Text nach der Eingabeaufforderung "> ", z. B. SMS-PDU,
 * oder 0). Rueckgabe Kennung (> 0), 0 = Warteschlange voll. ergebnis(): 0 = laeuft noch, 1 = fertig (der Platz ist danach frei).
 * *klasse: MAT_OK, MAT_ERROR, MAT_CME, MAT_CMS, MAT_NO_CARRIER ...; *code: Fehlernummer (-2 = Zeitueberschreitung).
 * antw: Informationszeilen, durch '\n' getrennt, ohne das Endergebnis. */
int  modem_anfrage(const char* befehl, const char* daten);
int  modem_ergebnis(int kennung, int* klasse, int* code, char* antw, int max);
void modem_vergessen(int kennung);            /* Ergebnis wird nicht abgeholt: Platz beim Abschluss selbst freigeben */
int  modem_pcm_besetzt(void);                 /* Modul meldete "+QPCMV: 0": kurz keinen Ton schicken */

/* Unaufgeforderte Meldungen (RING, +CLIP, +CMTI, Gespraechsende). 1 = Ereignis geholt, 0 = keins */
int  modem_ereignis_holen(int* art, char* text, int max);

/* Fuer den Test mit dem Simulator: Anschluss-Nummer des AT-Platzes, -1 = keiner */
int  modem_platz(void);

#endif
