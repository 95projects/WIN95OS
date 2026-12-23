/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef EXFAT_H
#define EXFAT_H
/*
 * exFAT (Nov 2026) - Lesen, Schreiben, Formatieren. Umgesetzt nach der von Microsoft 2019 veroeffentlichten
 * Spezifikation ("exFAT file system specification"). Rechtlicher Hinweis: in einigen Laendern (z. B. USA bis etwa 2028)
 * bestehen Patente von Microsoft auf Teile von exFAT; das europaeische Patent EP 1 677 214 ist abgelaufen.
 *
 * Unterstuetzt (Nov 2026): Sektorgroessen 512..4096 Byte, eine oder zwei FATs (TexFAT: die aktive wird benutzt),
 * ValidDataLength (dahinter Nullen; Vergroessern ohne Beschreiben), die Grossschreib-Tabelle des Datentraegers,
 * beim Formatieren die empfohlene Tabelle der Spezifikation, 64-Bit-Positionen und -LBAs.
 * Namen: das System arbeitet mit Latin-1 (Zeichen 0..255). Zeichen ab 256 erscheinen wie bei FAT32-Langnamen als '_';
 * beim Suchen passt '_' auch auf solche Zeichen, die Datei laesst sich also oeffnen, umbenennen und loeschen.
 * Datentraeger-Ein-/Ausgabe ueber ex_lesen()/ex_schreiben() (Kern: ata_*_sectors, Test am Rechner: Abbilddatei).
 */
#include <stdint.h>

struct exfat_vol;

/* Lage eines Verzeichnisses bzw. einer Datei */
struct exfat_obj {
    uint32_t erster;        /* erster Cluster, 0 = leer */
    int      ohne_fat;      /* 1 = Cluster liegen am Stueck (NoFatChain), FAT unbenutzt */
    uint64_t laenge;        /* Datenlaenge (DataLength) in Byte; Stammordner: 0 = ueber die FAT-Kette */
    uint64_t gueltig;       /* ValidDataLength: dahinter liest man Nullen (Ordner: = laenge) */
    int      ist_wurzel;
    /* Ort des eigenen Eintragssatzes im Elternordner (nicht beim Stammordner) */
    uint32_t p_erster; int p_ohne_fat; uint64_t p_laenge; int p_wurzel;
    uint32_t index;         /* Eintragsnummer des File-Eintrags im Elternordner */
    uint8_t  attr;
    uint16_t datum, zeit;   /* letzte Aenderung (FAT-Format) */
};

int  exfat_ist_exfat(const uint8_t* sektor0);   /* Bootsektor mit "EXFAT   " */
int  exfat_mounten(int drive, uint64_t lba, struct exfat_vol** out);
/* Schreibschutz je Datentraeger (Startschutz: C: ist nicht sicher das Startmedium). Alle Schreibfunktionen liefern dann -1. */
void exfat_nur_lesen_setzen(struct exfat_vol* v, int an);
int  exfat_nur_lesen(const struct exfat_vol* v);
void exfat_freigeben(struct exfat_vol* v);
int  exfat_stammordner(struct exfat_vol* v, struct exfat_obj* o);
/* Pfad ohne Laufwerk ("\A\B.TXT" bzw. "A\B.TXT"). 0 = gefunden. Leerer Pfad = Stammordner. */
int  exfat_suchen(struct exfat_vol* v, const char* pfad, struct exfat_obj* o);
/* Name in einem Ordner suchen */
int  exfat_im_ordner(struct exfat_vol* v, const struct exfat_obj* ordner, const char* name, struct exfat_obj* o);
int  exfat_lesen(struct exfat_vol* v, const struct exfat_obj* o, uint64_t pos, void* buf, uint32_t n);          /* Byte, -1 Fehler */
int  exfat_schreiben(struct exfat_vol* v, struct exfat_obj* o, uint64_t pos, const void* buf, uint32_t n);   /* Byte, -1 Fehler */
/* Ordner durchlaufen: *zustand bei 0 beginnen; 0 = Eintrag, -1 = Ende */
int  exfat_naechster(struct exfat_vol* v, const struct exfat_obj* ordner, uint32_t* zustand, char* name, int max, struct exfat_obj* o);
int  exfat_anlegen(struct exfat_vol* v, const struct exfat_obj* ordner, const char* name, int ist_ordner, struct exfat_obj* neu);
int  exfat_loeschen(struct exfat_vol* v, const struct exfat_obj* o);              /* -2 = Ordner nicht leer */
/* eltern = Ordner, in dem o liegt (von exfat_suchen); 0 = Ordner darf nicht wachsen */
int  exfat_umbenennen(struct exfat_vol* v, const struct exfat_obj* eltern, struct exfat_obj* o, const char* neuer_name);
int  exfat_kuerzen(struct exfat_vol* v, struct exfat_obj* o, uint64_t neue_laenge);
/* kuerzer oder laenger (laenger: Cluster werden belegt, nicht beschrieben; dort liest man Nullen) */
int  exfat_laenge_setzen(struct exfat_vol* v, struct exfat_obj* o, uint64_t neue_laenge);
/* Nov 2026: in einen anderen Ordner verschieben, Attribute und Zeitstempel (FAT-Format Datum << 16 | Zeit, 0 = bleibt) */
int  exfat_verschieben(struct exfat_vol* v, struct exfat_obj* o, const struct exfat_obj* ziel, const char* neuer_name);
int  exfat_attribute_setzen(struct exfat_vol* v, struct exfat_obj* o, uint8_t attr);
int  exfat_zeiten_setzen(struct exfat_vol* v, struct exfat_obj* o, uint32_t schreib, uint32_t erstellt, uint32_t zugriff);
int  exfat_zeiten_lesen(struct exfat_vol* v, const struct exfat_obj* o, uint32_t* erstellt, uint32_t* zugriff);
int  exfat_platz(struct exfat_vol* v, uint64_t* gesamt, uint64_t* frei);
uint32_t exfat_cluster_bytes(struct exfat_vol* v);
int  exfat_bezeichnung(struct exfat_vol* v, char* out, int max);
int  exfat_trim(struct exfat_vol* v, uint64_t* gemeldet);   /* freie Cluster als unbelegt melden (SSD), 0 / -1 / -2 = kein TRIM */
int  exfat_sync(struct exfat_vol* v);   /* Zwischenspeicher (FAT/Bitmap) schreiben */

/* Formatieren: Partition ab lba mit sektoren Sektoren. cluster_bytes 0 = wie Windows nach Groesse (4 KB bis 256 MB,
 * 32 KB bis 32 GB, sonst 128 KB). 0 = ok. */
extern uint32_t exfat_format_sektor;   /* echte Sektorgroesse fuer das naechste exfat_formatieren(), danach wieder 512 */
int  exfat_formatieren(int drive, uint64_t lba, uint64_t sektoren, const char* bezeichnung, uint32_t cluster_bytes);

/* ───── ScanDisk und Defragmentierung (exfat_werkzeuge.inc) ───── */
uint32_t exfat_schreibzaehler(void);   /* zaehlt jeden Schreibzugriff auf irgendeinen exFAT-Datentraeger */

enum exfat_problem_typ {
    EXP_VERLOREN = 1,       /* in der Bitmap belegt, von keiner Datei/keinem Ordner benutzt - Reparatur: freigeben */
    EXP_BELEGT_ALS_FREI,    /* von einer Datei benutzt, in der Bitmap aber frei (wuerde ueberschrieben) - Reparatur: belegen */
    EXP_QUERVERWEIS,        /* Cluster gehoert schon einer anderen Datei - Reparatur kuerzt DIESE Datei davor (Datenverlust) */
    EXP_UNGUELTIG,          /* Kette zeigt auf einen Cluster ausserhalb des Datentraegers - Reparatur kuerzt davor */
    EXP_KETTE_ZU_KURZ,      /* FAT-Kette endet vor der Dateilaenge - Reparatur: Laenge auf die vorhandenen Cluster */
    EXP_KETTE_ZU_LANG,      /* FAT-Kette geht ueber die Dateilaenge hinaus - Reparatur: Ende setzen (Rest wird "verloren") */
    EXP_SATZ_PRUEFSUMME,    /* Pruefsumme des Eintragssatzes falsch - Reparatur: neu berechnen */
    EXP_SATZ_KAPUTT,        /* Eintragssatz unvollstaendig/unlesbar - Reparatur: Eintrag entfernen (Datenverlust) */
    EXP_EINTRAG_VERWAIST,   /* Folgeeintrag ohne zugehoerigen Dateieintrag - Reparatur: als unbenutzt markieren */
    EXP_GUELTIG_ZU_GROSS,   /* ValidDataLength > DataLength - Reparatur: angleichen */
    EXP_BOOT_PRUEFSUMME,    /* Pruefsumme des Bootbereichs falsch - Reparatur: neu berechnen */
    EXP_BOOT_SICHERUNG,     /* Sicherungskopie des Bootbereichs weicht ab/ist kaputt - Reparatur: aus dem Hauptbereich kopieren */
};
struct exfat_problem {
    int typ;
    uint32_t cluster, anzahl;          /* betroffener (erster) Cluster, Anzahl (Laeufe bei VERLOREN/BELEGT_ALS_FREI) */
    /* Eintragssatz (nicht bei VERLOREN/BELEGT_ALS_FREI/BOOT_*): Ort im Elternordner */
    uint32_t o_erster; int o_ohne_fat; uint64_t o_laenge; int o_wurzel; uint32_t index;
    uint32_t gueltige_cl;              /* Cluster vor der Problemstelle (Kuerzen) */
    uint32_t vorgaenger;               /* letzter gueltiger Cluster der FAT-Kette (0 = keiner / zusammenhaengend) */
    int ist_ordner;
    char name[48];                     /* Dateiname (gekuerzt), leer wenn unbekannt */
};
/* Prueft den Datentraeger (liest nur). melde() bekommt jedes Problem; pause() (darf 0 sein) wird regelmaessig gerufen.
 * Rueckgabe: Anzahl Probleme, -1 = nicht moeglich (Speicher/Lesefehler), -2 = waehrend der Pruefung beschrieben. */
int exfat_pruefen(struct exfat_vol* v, void (*pause)(void), void (*melde)(void* ctx, const struct exfat_problem* p), void* ctx);
/* Repariert EIN Problem; prueft vorher, dass es noch besteht. 0 = ok, -1 = Fehler/nicht (mehr) moeglich. */
int exfat_reparieren(struct exfat_vol* v, const struct exfat_problem* p);
/* 1 = Reparatur verliert Daten (dem Nutzer vorher sagen) */
int exfat_problem_verlust(int typ);

struct exfat_defrag_status { uint32_t dateien_geprueft, dateien_verschoben, cluster_verschoben, fehlgeschlagen, uebersprungen, abgebrochen_fremd; };
/* Fragmentierte Dateien zusammenhaengend machen und nach vorn packen. ist_offen(): 1 = Datei gerade geoeffnet (nicht
 * verschieben). Ordner werden nicht verschoben. 0 = ok (Details im Status), -1 = nicht moeglich. */
int exfat_defrag(struct exfat_vol* v, struct exfat_defrag_status* st, int (*ist_offen)(struct exfat_vol* v, uint32_t p_erster, uint32_t index),
                 void (*pause)(void));

#endif
