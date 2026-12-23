/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DATEISUCHE_H
#define DATEISUCHE_H

/*
 * Dateisuche — Win95-Stil
 *
 * Ersetzt den bisherigen "Die Dateisuche gibt es noch nicht"-Hinweis
 * im Startmenue (siehe wm.c, Suchen-Eintrag).
 *
 * Sucht rekursiv unter C:\ nach Datei-/Ordnernamen, die den
 * eingegebenen Suchbegriff (klein/gross-unabhaengig) als Teilstring
 * enthalten — kein Platzhalter-/Wildcard-Muster, bewusst einfach
 * gehalten wie das restliche Projekt. Ein Treffer wird per Doppelklick
 * genauso geoeffnet wie im Explorer (explorer_datei_oeffnen() fuer
 * Dateien, explorer_open_bei() fuer Ordner) — keine eigene, zweite
 * Oeffnen-Logik.
 *
 * EHRLICH BEGRENZT:
 *  - Durchsucht nur Laufwerk C:, keine weiteren gemounteten Laufwerke
 *    (D:, Netzlaufwerke, ...) — waere ein einfacher Ausbau (ueber
 *    vfs_laufwerke_auflisten()), aber fuer den Regelfall (ein
 *    Bootlaufwerk) bisher nicht noetig.
 *  - Synchron/blockierend waehrend der Suche laeuft (kein eigener
 *    Hintergrund-Task wie ScanDisk/Defrag) — bei der ueblichen
 *    FAT32-Groessenordnung dieses Projekts (einige Tausend Eintraege)
 *    im Rahmen, koennte auf einer sehr grossen/tief verschachtelten
 *    Platte spuerbar dauern.
 *  - Maximal DATEISUCHE_MAX_TREFFER Treffer, maximal
 *    DATEISUCHE_MAX_TIEFE Verzeichnisebenen tief (Sicherheitsgrenze
 *    gegen sehr tiefe Baeume, gleiche Konvention wie
 *    TREIBER_MAX_TIEFE in treiber_laden.c) — kein Fehlerfall, einfach
 *    eine Grenze, weitere Treffer/Ebenen werden schlicht nicht mehr
 *    verfolgt.
 */

void dateisuche_open(void);

#endif /* DATEISUCHE_H */
