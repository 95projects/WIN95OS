/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef INSTALLER_BOOT_H
#define INSTALLER_BOOT_H

/*
 * Macht ein frisch installiertes Zielsystem bootfaehig
 * (PHASE9_PLAN.md Abschnitt 7 "Bootfaehig machen", Schritt 7 in der
 * Reihenfolge aus Abschnitt 10).
 *
 * Was hier passiert:
 *   1. BOOTX64.EFI wird vom Live-Medium (C:\EFI\BOOT\BOOTX64.EFI) nach
 *      EFI\WIN95OS\BOOTX64.EFI auf der Ziel-ESP kopiert.
 *   1b. (Bootmanager-Schritt 6) BOOTMGR.EFI wird vom Live-Medium
 *      (C:\EFI\BOOT\BOOTMGR.EFI) nach EFI\WIN95OS\BOOTMGR.EFI auf der
 *      Ziel-ESP kopiert. Der eigentliche Kernel-Bootloader bleibt
 *      BOOTX64.EFI — der Bootmanager chainlaedt ihn nur (siehe
 *      boot/bootmgr.c). Scheitert diese Kopie, gilt das als Fehler des
 *      Gesamtschritts (Rueckgabe -1), genau wie bei BOOTX64.EFI selbst —
 *      ohne Bootmanager wuerde der spaeter angelegte NVRAM-Eintrag
 *      (siehe Punkt 2) ins Leere zeigen.
 *   2. Eine leere Auftragsdatei EFI\WIN95OS\SETBOOT.REQ wird auf der
 *      Ziel-ESP angelegt.
 *
 * Was hier ABSICHTLICH NICHT passiert: der eigentliche NVRAM-Eintrag
 * (UEFI SetVariable() fuer Boot#### + BootOrder). Der laufende Kernel
 * kann das nicht selbst erledigen — SetVariable() gehoert zu den
 * Boot-Services, und die sind laengst per ExitBootServices() beendet,
 * wenn der Installer laeuft (siehe PHASE9_PLAN.md Abschnitt 7). Deshalb
 * die Auftragsdatei: der Bootloader (boot/bootx64.c,
 * process_setboot_request()) liest sie beim naechsten Start DIESER
 * Platte, legt dann — noch vor seinem eigenen ExitBootServices() — den
 * NVRAM-Eintrag an (seit Bootmanager-Schritt 6: zeigt auf
 * EFI\WIN95OS\BOOTMGR.EFI statt direkt auf BOOTX64.EFI) und loescht die
 * Datei wieder. Ein Neustart nach der Installation ist ohnehin noetig.
 *
 * Rueckfallebene (ebenfalls Abschnitt 7): zusaetzlich wird versucht, den
 * firmware-weiten Standardpfad EFI\BOOT\BOOTX64.EFI auf der Ziel-ESP zu
 * belegen — aber NUR, wenn dort noch nichts liegt. Seit
 * Bootmanager-Schritt 6 landet dort der INHALT von BOOTMGR.EFI (der
 * Dateiname EFI\BOOT\BOOTX64.EFI selbst ist ein UEFI-Firmware-Standard
 * und bleibt deshalb erzwungenermassen so benannt, auch wenn dort jetzt
 * der Bootmanager statt des Kernel-Bootloaders liegt) — so faellt eine
 * Firmware ohne funktionierendes NVRAM ebenfalls zuerst auf das
 * Bootmanager-Menue zurueck, nicht direkt auf den Kernel. Liegt dort
 * bereits etwas (z.B. eine vorhandene Windows-Installation im
 * Dual-Boot), wird NICHTS ueberschrieben; dieses Modul meldet den
 * Konflikt nur zurueck (out_fallback_konflikt). Die Abwaegung "sichern
 * und den Nutzer fragen" aus dem Plan gehoert nicht in dieses
 * Low-Level-Modul, sondern in den interaktiven Assistenten (Schritt 3) —
 * der kennt den Nutzerkontext, dieses Modul kennt nur die beteiligten
 * Dateien.
 *
 * Ein voellig eigenes Boot-Menu ist laut Plan explizit ausserhalb von
 * Phase 9 — inzwischen aber als eigenstaendiges BOOTMGR.EFI entstanden
 * (siehe boot/bootmgr.c, BOOTMANAGER_STATUS.md); dieser Installer-Schritt
 * bindet es hier lediglich an.
 */

/* Rueckgabe 0 = Erfolg (primaerer Weg — Kopie + SETBOOT.REQ — hat
 * geklappt), -1 = Fehler.
 *
 * out_fallback_kopiert: wird auf 1 gesetzt, wenn die Rueckfallkopie nach
 * EFI\BOOT\BOOTX64.EFI tatsaechlich erfolgt ist (Pfad war frei).
 * out_fallback_konflikt: wird auf 1 gesetzt, wenn EFI\BOOT\BOOTX64.EFI
 * auf dem Ziel bereits existiert und deshalb NICHT ueberschrieben wurde.
 * Beide Zeiger duerfen NULL sein, wenn der Aufrufer sie nicht braucht.
 * Ein fehlgeschlagener Rueckfall (weder kopiert noch Konflikt, z.B. weil
 * EFI\BOOT\ nicht angelegt werden konnte) laesst den Rueckgabewert
 * trotzdem auf 0 — der primaere Weg ist schon geglueckt, das ist kein
 * Grund, den ganzen Schritt als gescheitert zu melden. */
int installer_bootfaehig_machen(char ziel_laufwerk, int* out_fallback_kopiert,
                                 int* out_fallback_konflikt);

/*
 * Prueft NACH dem Kopieren auf der Zielplatte, ob Kernel und Loader zu ihren
 * Pruefsummen (boot/pruefsumme.h) passen: <L>:\\KERNEL.BIN gegen KERNEL.SUM und
 * <L>:\\EFI\\WIN95OS\\BOOTX64.EFI gegen BOOTX64.SUM. Die Dateien werden dabei von der
 * Platte zurueckgelesen (nicht aus dem Speicher). Das Ergebnis aendert nichts am
 * Installationsergebnis: der Installer meldet es nur (der Nutzer entscheidet, ob er
 * neu installiert).
 *
 *   geprueft:   Anzahl der Dateien, die tatsaechlich geprueft werden konnten (0 = gar keine
 *               Summe auf dem Live-Medium vorhanden -> nichts zu pruefen, kein Fehler)
 *   abweichung: 1 = mindestens eine Datei passt nicht zur Summe, oder eine Summe, die es auf
 *               dem Live-Medium gab, fehlt/ist unlesbar auf dem Ziel
 *   datei:      Name der ersten betroffenen Datei (nur sinnvoll bei abweichung)
 */
struct installer_pruefung {
    int  geprueft;
    int  abweichung;
    char datei[40];
};

void installer_kopie_pruefen(char ziel_laufwerk, struct installer_pruefung* out);
void installer_kopie_pruefen_getrennt(char ziel_laufwerk, char efi_laufwerk, struct installer_pruefung* out);   /* "EFI + exFAT" */

#endif /* INSTALLER_BOOT_H */
