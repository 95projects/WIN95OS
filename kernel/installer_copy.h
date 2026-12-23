/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef INSTALLER_COPY_H
#define INSTALLER_COPY_H

#include <stdint.h>
#include "vfs.h"

/*
 * Installer — Phase 9, Schritt 6: Dateikopie mit Fortschritt.
 *
 * PHASE9_PLAN.md Abschnitt 8 verlangt zwei Dinge, die vfs_kopieren_baum()
 * (vfs.c, gebaut fuer Explorer-Kopieren/Ausschneiden) bewusst NICHT
 * bietet: (1) eine laufende Fortschrittsanzeige mit Dateiname und
 * Prozentwert waehrend des Kopierens, (2) bei einem Fehler sofort
 * abbrechen und genau melden, welche Datei betroffen war (statt wie
 * vfs_kopieren_baum() nur -1 zurueckzugeben). Deshalb ein eigenes,
 * kleines Kopiermodul hier statt vfs_kopieren_baum() zu erweitern —
 * dessen einfache Explorer-Nutzung (kein Fortschritts-Callback noetig)
 * soll nicht mit installer-spezifischem Zustand belastet werden.
 *
 * Wiederverwendet werden aber bewusst dieselben, bereits erprobten
 * VFS-Grundfunktionen (vfs_open/vfs_create/vfs_read/vfs_write/
 * vfs_mkdir/vfs_opendir/vfs_readdir) — kein neuer, eigener FAT32-
 * Schreibpfad. Das Mounten des frisch mit mkfs_fat32.c formatierten
 * Ziels als gewoehnliches VFS-Laufwerk (vfs_laufwerk_mounten()) ist
 * ebenfalls bereits vorhandene, im Mehrfach-Laufwerk-Feature seit
 * Phase 8a/8c erprobte Funktionalitaet.
 *
 * Die Live-Medium-Markerdatei (INSTALLER_LIVEMEDIUM_PFAD, installer.h)
 * wird beim Kopieren automatisch uebersprungen — sowohl bei der
 * Groessenermittlung als auch beim eigentlichen Kopieren — damit eine
 * frisch installierte Platte nicht wieder faelschlich als Live-Medium
 * erkannt wird (siehe kernel.c Schritt 19 / PHASE9_STATUS.md).
 *
 * Bewusst NICHT Teil dieses Schritts: das Kopieren von BOOTX64.EFI auf
 * die ESP (PHASE9_PLAN.md Abschnitt 8, erste Zeile) — das haengt am
 * Boot-Eintrag-Mechanismus (SETBOOT.REQ) und wird zusammen mit Schritt 7
 * gebaut, wo die ESP ohnehin gemountet werden muss.
 */

#define INSTALLER_KOPIE_MAX_ENTRIES 8

struct installer_kopier_status {
    char     datei[VFS_MAX_PATH];   /* Pfad der Datei, die GERADE (oder
                                     * zuletzt) kopiert wird/wurde */
    uint64_t bytes_kopiert;
    uint64_t bytes_gesamt;
    int      dateien_kopiert;
    int      dateien_gesamt;
    int      fehler;                /* 1 = abgebrochen wegen Fehler */
    char     fehler_datei[VFS_MAX_PATH];  /* nur gueltig wenn fehler == 1 */
};

/* Fortschritts-Callback: wird nach jedem kopierten Block (Datei-
 * Fortschritt) und nach jeder abgeschlossenen Datei aufgerufen. Darf
 * NULL sein (kein Zwischenstand gewuenscht, nur das Endergebnis in
 * status zaehlt). */
typedef void (*installer_kopie_callback)(const struct installer_kopier_status* status);

/* Ermittelt Gesamtgroesse (Bytes) und Gesamtzahl Dateien fuer eine
 * Liste von Quell-Pfaden (Datei ODER Ordner, rekursiv) — vorab
 * gebraucht, um in installer_kopie_ausfuehren() echte Prozentwerte
 * berechnen zu koennen (sonst kaeme der erste Prozentwert erst nach
 * dem letzten Byte). Gibt 0 bei Erfolg zurueck, -1 wenn einer der
 * Quellpfade nicht existiert. */
int installer_kopie_groesse_ermitteln(const char* quellen[], int anzahl,
                                       uint64_t* bytes_gesamt_out,
                                       int* dateien_gesamt_out);

/* Kopiert jede der "anzahl" Quellen (Datei ODER Ordner, rekursiv) auf
 * den jeweils gleichnamigen Pfad unter "ziel_laufwerk" (z.B. Quelle
 * "C:\WIN95OS" mit ziel_laufwerk 'Z' -> "Z:\WIN95OS"). status muss
 * bereits mit bytes_gesamt/dateien_gesamt aus
 * installer_kopie_groesse_ermitteln() initialisiert sein (alle
 * anderen Felder werden hier auf 0 gesetzt).
 *
 * Bricht bei der ERSTEN fehlgeschlagenen Datei sofort ab (kein
 * Weiterkopieren "so gut es geht") — status->fehler wird 1,
 * status->fehler_datei nennt die betroffene Datei, Rueckgabewert -1.
 * Bereits kopierte Dateien bleiben auf dem Ziel liegen (kein Rollback
 * — bei einem echten Installationsabbruch entscheidet ohnehin der
 * Nutzer im naechsten Schritt, ob er es erneut versucht oder abbricht,
 * siehe PHASE9_PLAN.md Abschnitt 9 "Der Nutzer hat das letzte Wort").
 * 0 = alle Dateien erfolgreich kopiert. */
int installer_kopie_ausfuehren(const char* quellen[], int anzahl, char ziel_laufwerk,
                                struct installer_kopier_status* status,
                                installer_kopie_callback fortschritt);

/* Legt BENUTZER\ und TEMP\ LEER auf "ziel_laufwerk" an — beide werden
 * laut PHASE9_PLAN.md Abschnitt 8 bewusst NICHT vom Live-Medium
 * kopiert: BENUTZER\ sonst wuerden die Benutzerkonten des laufenden
 * Live-Systems auf die frisch installierte Platte uebernommen (genau
 * das Gegenteil einer sauberen Neuinstallation — auf dem Live-Medium
 * kann laengst ein Konto ueber die Ersteinrichtung angelegt worden
 * sein, siehe kernel.c), TEMP\ ist reiner Arbeitsordner ohne
 * Entsprechung auf dem Live-Medium. Deshalb bewusst NICHT Teil der
 * Quellenliste fuer installer_kopie_ausfuehren() — dieser eine
 * mkdir-Schritt braucht keinen Fortschritts-Callback.
 * 0 = beide angelegt (oder existierten schon), -1 = ein vfs_mkdir()
 * ist fehlgeschlagen. */
int installer_leere_ordner_anlegen(char ziel_laufwerk);

#endif /* INSTALLER_COPY_H */
