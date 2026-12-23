/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MOBILFUNK_H
#define MOBILFUNK_H
/*
 * Mobilfunk-Dienst (Dez 2026): Zustand, PIN, SMS und Anrufe ueber das Modem (modem.c). Stellt die Systemaufrufe bereit
 * (SYS_MOBIL_*, syscall_gui.h) und die Oberflaeche (mobilfunk_ui.c: Systemsteuerung "Mobilfunk", Tray-Symbol, Fenster fuer
 * eingehende Anrufe und SMS). Nichts wird still gesendet: SMS und Anrufe gehen nur auf Befehl eines Programms, das sie auf
 * Knopfdruck des Benutzers ausloest. Nur gegen den Simulator getestet, nicht an echter Hardware (siehe MOBILFUNK_STATUS.md).
 */
#include <stdint.h>

/* Anrufzustand */
enum { ANRUF_KEINER = 0, ANRUF_WAEHLT, ANRUF_KLINGELT_GEGEN, ANRUF_EINGEHEND, ANRUF_VERBUNDEN };
/* Grund des letzten Anrufendes */
enum { GRUND_KEIN = 0, GRUND_ENDE, GRUND_BELEGT, GRUND_KEINE_ANTWORT, GRUND_FEHLER };
/* Antwort auf die letzte PIN-Eingabe */
enum { PINANT_KEINE = 0, PINANT_ANGENOMMEN, PINANT_FALSCH, PINANT_FEHLER };

/* Wird 1:1 an Programme gegeben (SYS_MOBIL_STATUS); userlib/w95lib.h hat dieselbe Struktur. Nur Zahlen und Texte, keine
 * IMEI/IMSI/ICCID/Nummer des eigenen Anschlusses. */
struct mobil_status {
    int32_t groesse;          /* sizeof(struct mobil_status) des Aufrufers */
    int32_t vorhanden;        /* 1 = Modem antwortet */
    int32_t sim;              /* SIM_* (modem_at.h) */
    int32_t rssi;             /* 0..31, 99 unbekannt */
    int32_t balken;           /* 0..5 */
    int32_t reg;              /* +CREG, -1 unbekannt */
    int32_t ereg;             /* +CEREG, -1 unbekannt */
    int32_t funk;             /* Funktechnik aus +COPS, -1 unbekannt */
    int32_t im_netz;          /* 1 = im Netz registriert */
    int32_t anruf;            /* ANRUF_* */
    int32_t anruf_eingehend;  /* 1 = der laufende/letzte Anruf kam herein */
    int32_t anruf_dauer_s;    /* Sekunden seit Verbindung */
    int32_t anruf_grund;      /* GRUND_* des letzten Endes */
    int32_t anruf_zaehler;    /* steigt mit jedem neuen Anruf */
    int32_t sms_zaehler;      /* steigt mit jeder neu eingegangenen SMS */
    int32_t sms_wartend;      /* Anzahl abholbarer SMS im Kern */
    int32_t sms_senden_frei;  /* 1 = SMS-Dienst bereit (SIM bereit und im Netz) */
    int32_t daten_ein;        /* 1 = Datenverbindung angefordert */
    int32_t pin_antwort;      /* PINANT_* */
    int32_t pin_versuche;     /* verbleibende Versuche, -1 unbekannt */
    int32_t pin_gespeichert;  /* 1 = PIN liegt in MOBIL.CFG */
    char netz[32];
    char modell[32];
    char anruf_nr[40];        /* Nummer des Gegenuebers (eingehend), sonst die gewaehlte; nur zum Anzeigen */
    char apn[48];
};

void mobilfunk_tick(void);                                   /* aus der Hauptschleife, nach modem_tick() */
int  mobilfunk_status(struct mobil_status* s);               /* fuellt ein */
int  mobilfunk_pin_senden(const char* pin, int speichern);   /* 0 = abgeschickt, -1 = ungueltig/kein Modem */
int  mobilfunk_pin_vergessen(void);                          /* loescht die gespeicherte PIN, 0 = ok */
int  mobilfunk_sms_senden(const char* pdu_hex, int tpdu_laenge);   /* Kennung > 0, sonst -1 */
int  mobilfunk_sms_ergebnis(int kennung, int* code);         /* 0 laeuft, 1 gesendet, 2 Fehler (code: CMS-Nummer, -2 Zeit, 0 sonst) */
int  mobilfunk_sms_holen(char* pdu_hex, int max, int* index);      /* Laenge des Hex-Textes, 0 = keine */
int  mobilfunk_sms_loeschen(int index);                      /* 0 = abgeschickt */
int  mobilfunk_anruf(int aktion, const char* nummer);        /* 0 waehlen, 1 annehmen, 2 auflegen/abweisen; 0 = abgeschickt */
int  mobilfunk_apn_setzen(const char* apn);                  /* 0 = ok (wird gespeichert) */
int  mobilfunk_daten(int ein);
int  mobilfunk_wecken_lesen(void);                           /* Standby aufwecken: Bit 0 = bei Anruf, Bit 1 = auch bei SMS (Bit 1 nur mit Bit 0) */
void mobilfunk_wecken_setzen(int w);                               /* 0 = ok */
void mobilfunk_details_anfordern(void);                      /* IMEI, IMSI, ICCID, eigene Nummer abfragen (nur fuer "Details >>") */
void mobilfunk_details_lesen(char* imei, char* imsi, char* iccid, char* nummer, int max);
void mobilfunk_details_vergessen(void);                      /* loescht die Kopien im Speicher */
const char* mobilfunk_fehlertext(int klasse, int code);      /* Klartext oder "" */

/* Oberflaeche (mobilfunk_ui.c) */
void programm_mobilfunk_open(void);                          /* Systemsteuerung > Mobilfunk */
void mobilfunk_ui_tick(void);
int  mobilfunk_symbol_da(void);                              /* 1 = Tray-Symbol zeigen (Modem vorhanden) */
void mobilfunk_symbol_zeichnen(uint32_t x, uint32_t y);      /* 14 Pixel hoch, 20 breit */

#endif
