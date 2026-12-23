/* SPDX-License-Identifier: MPL-2.0 */
/* Copyright (c) 2026 Quadrat */
#ifndef WATCHDOG_H
#define WATCHDOG_H
#include <stdint.h>
/*
 * Hardware-Watchdog (Dez 2026): setzt den Rechner zurueck, wenn die Hauptschleife laenger als WATCHDOG_SEKUNDEN nicht mehr
 * "lebt" (Software haengt, Interrupts laufen aber noch). Standardmaessig AN; abschaltbar unter Energieoptionen.
 * Unterstuetzt: AMD-Chipsaetze mit "EFCH"-Watchdog (Ryzen-Plattformen, z.B. AM4/AM5). Intel iTCO: noch nicht.
 * Sicherheitsnetz gegen Neustartschleifen: hat der Watchdog beim letzten Lauf zurueckgesetzt, bleibt er in DIESER Sitzung aus.
 * Aufgezogen wird er erst am Ende des Starts; gefuettert wird aus der Hauptschleife und bei jedem Plattenzugriff (lange Kopiervorgaenge).
 * Ausgeschaltet wird er vor Standby, Herunterfahren, Neustart und bei einem Systemabsturz-Bildschirm.
 */
#define WATCHDOG_SEKUNDEN 90
void watchdog_init(void);            /* nach pci_init() und config; startet ihn, falls erlaubt */
void watchdog_kick(void);            /* guenstig: hoechstens 1x je Sekunde wird wirklich geschrieben */
void watchdog_aus(void);             /* vor Standby/Herunterfahren/Neustart/Absturzbild anhalten */
void watchdog_wieder_an(void);       /* nach dem Aufwachen: wieder starten, falls vorher aktiv */
int  watchdog_vorhanden(void);       /* Hardware gefunden und nutzbar */
int  watchdog_laeuft(void);
int  watchdog_ausgeloest(void);      /* 1 = hat beim letzten Lauf einen Neustart ausgeloest */
int  watchdog_einstellung(void);     /* Wunsch des Benutzers (Vorgabe 1) */
void watchdog_einstellung_setzen(int an);   /* speichert und startet/stoppt sofort */
const char* watchdog_status_text(void);
#endif
