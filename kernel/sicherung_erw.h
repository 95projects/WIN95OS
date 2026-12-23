/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SICHERUNG_ERW_H
#define SICHERUNG_ERW_H

/*
 * Erweiterte Sicherung (Systemsteuerung > Wiederherstellung > "Erweiterte Sicherung...").
 *
 * GRUNDREGELN (Quadrat): "Der Nutzer hat das letzte Wort, immer." Nichts hier laeuft von selbst.
 * Die Texte sagen ehrlich, was passiert (Groesse, freier Platz, Ort der Sicherung) und empfehlen nichts.
 *
 * Drei Arten (sie liegen auf DERSELBEN Platte, C:):
 *   1. Nur Kernel + Bootloader   (\kernel.bin, \kernel.sum, \EFI\WIN95OS\BOOTX64.EFI, BOOTX64.SUM)
 *   2. Ganze Platte (C:)         (alles ausser den erweiterten Sicherungen selbst); vorher Groessenangabe
 *                                und "Trotzdem sichern"
 *   3. Manuell                   (der Nutzer haekelt Dateien/Ordner an; die Auswahl wird NICHT gemerkt)
 *
 * Ablage: C:\WIN95OS\SICHERUNGEN\<JJJJMMTT_HHMMSS>\DATEN\<Originalpfad>   (Spiegel der Ordnerstruktur)
 *         C:\WIN95OS\SICHERUNGEN\<JJJJMMTT_HHMMSS>\STAND.TXT              (ART=K|G|M, DATEIEN=, BYTES=)
 * STAND.TXT wird als LETZTES geschrieben: ohne sie gilt eine Sicherung als unvollstaendig und wird nie
 * angeboten. Es gibt keine Obergrenze fuer die Anzahl; geloescht wird nur auf ausdruecklichen Klick.
 * Zurueckgespielt wird im Bootmanager (Wiederherstellung > Erweiterte Sicherung zurueckspielen).
 */

void programm_sicherung_erw_open(void);

/* Aus der Hauptschleife: arbeitet in kleinen Zeitscheiben. */
void sicherung_erw_tick(void);

#endif
