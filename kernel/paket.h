/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PAKET_H
#define PAKET_H

/*
 * Installierte Programme (Pakete).
 *
 * Portable Programme bleiben einzelne .ELF-Dateien in \Programme. Ein Paket (.PKG, Format siehe paketfmt.h) kann mehrere
 * .ELF-Dateien, Ressourcen, Dateiendungen und einen eigenen Datenordner mitbringen und wird mit einem Doppelklick im Explorer
 * installiert:
 *   Programmdateien   C:\PROGRAMME(Ix64)\<Name>\     (inkl. PROGRAMM.INF = Beschreibung; diese Datei IST die Verzeichnisliste)
 *   Daten des Programms C:\DATEN\<Name>\             (bleiben beim Entfernen auf Wunsch erhalten)
 * Programme finden ihre Ordner ueber programm_ordner()/programm_datenordner() (userlib/w95lib.h).
 */

#include "vfs.h"

#define PAKET_ORDNER "\\PROGRAMME(Ix64)"     /* EINE Stelle fuer den Ordnernamen */
#define PAKET_DATEN  "\\DATEN"
#define PAKET_MARKE  " (Ix64)"               /* Kennzeichnung in Programmlisten */
/* Programme nur fuer den aktuellen Benutzer: C:\BENUTZER\<NAME>\I_Bx64\<Name>\ (Programme), C:\BENUTZER\<NAME>\Be\<Name>\ (Daten) */
#define PAKET_ORDNER_B "Programme(I_Bx64)"
#define PAKET_DATEN_B  "Daten(Be)"
#define PAKET_MARKE_B  " (I_Bx64)"
#define PAKET_BEREICH_ALLE     0             /* fuer alle Benutzer (C:\PROGRAMME(Ix64)) */
#define PAKET_BEREICH_BENUTZER 1             /* nur fuer den aktuellen Benutzer */
#define PAKET_MAX    24                      /* Programme, die Listen zeigen */

typedef struct {
    char titel[56];                          /* Anzeigename ohne Marke */
    char pfad[VFS_MAX_PATH];                 /* volle .ELF-Datei */
    char paket[32];                          /* Paketname (= Ordnername) */
    char version[16];
    char rechte[48];                         /* Rechte laut Paket (Text) */
    uint32_t haupt;                          /* 1 = Hauptprogramm des Pakets */
    uint32_t bereich;                        /* PAKET_BEREICH_* */
} paket_prog;

/* Paketdatei pruefen und das Installationsfenster zeigen (Doppelklick auf .PKG) */
void paket_dialog_oeffnen(const char* pfad);

/* Alle Programme aller installierten Pakete (je "Programm="-Zeile ein Eintrag). Rueckgabe: Anzahl. */
int  paket_programme(paket_prog* out, int max);

/* Dateiendung -> Startprogramm eines installierten Pakets. 1 = gefunden (startpfad gefuellt). */
int  paket_endung_start(const char* dateiname, char* startpfad, int max);

/* Name (Anzeigename, mit oder ohne Marke, oder Dateiname) -> .ELF-Pfad eines installierten Programms. 1 = gefunden. */
int  paket_name_start(const char* name, char* pfad, int max);

/* Endungen aller installierten Programme als Text (z. B. ".F3S .TST"); leer wenn keine. */
void paket_endungen_text(char* out, int max);

/* Fenster "Programm entfernen" (fragt, ob die Daten bleiben). Ruft danach programm_software_aktualisieren(). */
void paket_entfernen_dialog(const char* paketname);
void paket_entfernen_dialog_b(const char* paketname, int bereich);
/* 1 = es ist ein Benutzer angemeldet, Programme "nur fuer den aktuellen Benutzer" sind moeglich */
int  paket_benutzer_verfuegbar(void);

/* Rechte eines gestarteten Programms (elf.c): liegt elfpfad in C:\PROGRAMME(Ix64)\<Name>\ , dann 1 und
 * maske = PKG_R_* aus PROGRAMM.INF (nicht lesbar = 0, also nichts erlaubt); ordner/daten = "\\PROGRAMME(Ix64)\\Name" und
 * "\\DATEN\\Name" (ohne Laufwerk). Sonst 0 (portables Programm: keine Einschraenkung). */
int  paket_rechte_fuer_pfad(const char* elfpfad, uint32_t* maske, char* ordner, int omax, char* daten, int dmax);

/* 1 = elfpfad gehoert zu einem Linux-Paket (wurzel = Host-Pfad von "/"), 2 = Windows-Paket, 0 = normal. */
int  paket_laufzeit_fuer_pfad(const char* elfpfad, char* wurzel, int wmax);

/* Symbol eines Paketprogramms: 1 = Symboldatei (voller Pfad in out), 2 = kein Symbol=, aber Windows-Paket (Symbol steckt in der Programmdatei),
 * 0 = kein Paketprogramm oder nichts. */
int  paket_symbol_fuer_pfad(const char* elfpfad, char* out, int max);

/* Selbsttest (Boot/Debug): Format-Pruefsumme. 0 = ok. */
int  paket_selbsttest(void);

#endif
