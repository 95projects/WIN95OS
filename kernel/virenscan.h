/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VIRENSCAN_H
#define VIRENSCAN_H

#include <stdint.h>
#include "vfs.h"

/*
 * Win95OS — Virenscanner (Systemsteuerung > "Win95OS Sicherheit").
 *
 * Was er ist, ehrlich: ein Musterabgleich. Er vergleicht Dateiinhalte mit einer Liste bekannter Muster
 * (Bytefolgen oder Groesse+CRC-32 ganzer Dateien). Eingebaut ist nur der EICAR-Testsatz (die weltweit
 * uebliche harmlose Testdatei fuer Virenscanner). Alles andere steht in C:\WIN95OS\VIRENSIG.TXT und
 * gehoert dem Nutzer. Ein Scan ohne Treffer sagt NICHT, dass eine Datei harmlos ist: nur, dass keines der
 * bekannten Muster darin vorkommt. Er erkennt kein Verhalten und keine unbekannte Schadsoftware.
 *
 * Er veraendert nie etwas von selbst. Treffer werden nur angezeigt; Quarantaene und Loeschen
 * passieren ausschliesslich auf ausdruecklichen Wunsch fuer die vom Nutzer angekreuzten Treffer.
 *
 * Format von VIRENSIG.TXT (Textdatei, eine Zeile je Eintrag, '#' beginnt einen Kommentar):
 *   Name  muster  4D5A9000...        Bytefolge in Hex (bis 48 Byte); Treffer, wenn sie irgendwo vorkommt
 *   Name  datei   <Groesse> <CRC32>  ganze Datei: Groesse in Byte (dezimal) und CRC-32 (hex)
 * Name: ohne Leerzeichen, bis 31 Zeichen.
 */

#define VS_MAX_FUNDE 64
#define VS_MAX_QUAR  64

#define VS_FUND_OFFEN       0
#define VS_FUND_QUARANTAENE 1
#define VS_FUND_GELOESCHT   2

struct vs_fund {
    char     pfad[VFS_MAX_PATH];
    char     name[32];      /* Name des Musters, das getroffen hat */
    uint32_t pos;           /* Byteposition des Treffers (bei "datei"-Mustern 0) */
    int      status;
};

struct vs_quar {
    char qname[16];                /* Dateiname im Quarantaene-Ordner (Qnnnn.QUA) */
    char orig[VFS_MAX_PATH];       /* wo die Datei vorher lag */
};

/* Musterliste (neu) einlesen. Aufruf vor vs_start() ist nicht noetig, vs_start() macht es selbst. */
void vs_signaturen_laden(void);
int  vs_sig_eingebaut(void);
int  vs_sig_benutzer(void);          /* gueltige Eintraege aus VIRENSIG.TXT */
int  vs_sig_ungueltig(void);         /* Zeilen aus VIRENSIG.TXT, die nicht lesbar waren (uebersprungen) */

/* Scan: vs_start(Wurzelordner), danach vs_schritt() wiederholt aufrufen (kurze Zeitscheiben),
 * bis 0 zurueckkommt. */
void vs_start(const char* wurzel);
int  vs_schritt(void);
void vs_abbrechen(void);
int  vs_laeuft(void);
int  vs_wurde_abgebrochen(void);
const char* vs_aktuell(void);        /* Ordner/Datei, die gerade geprueft wird */
uint32_t vs_dateien(void);           /* geprueft (geoeffnet) */
uint32_t vs_unlesbar(void);          /* Dateien/Ordner, die sich nicht lesen liessen */
uint32_t vs_uebersprungen(void);     /* Ordner, die wegen Tiefe/Zahl nicht besucht wurden */
int  vs_fund_anzahl(void);
struct vs_fund* vs_fund(int i);
uint32_t vs_funde_verworfen(void);   /* weitere Treffer ueber VS_MAX_FUNDE hinaus (nur gezaehlt) */

/* Aktionen auf ausdruecklichen Wunsch. 0 = ok, sonst -1 und *fehler zeigt (statischer) Text. */
int  vs_quarantaene(struct vs_fund* f, const char** fehler);
int  vs_fund_loeschen(struct vs_fund* f, const char** fehler);

int  vs_quar_laden(void);            /* Anzahl der Eintraege */
struct vs_quar* vs_quar_eintrag(int i);
int  vs_quar_zurueck(int i, const char** fehler);
int  vs_quar_loeschen(int i, const char** fehler);

#endif
