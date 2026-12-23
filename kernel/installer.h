/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef INSTALLER_H
#define INSTALLER_H

#include <stdint.h>
#include "gpt.h"

/*
 * Installer — Phase 9, Schritt 2: Datentraeger-Erkennung.
 *
 * Baut auf der bestehenden blockdev.c-Registry auf (Phase 8c, extra
 * dafuer angelegt — siehe blockdev.h) und liest zusaetzlich pro
 * Platte die GPT-Tabelle (gpt.c, Schritt 1), um dem Installer-Assis-
 * tenten (Schritt 3) eine fertige Liste "das sind die Platten, das
 * ist schon drauf, das ist noch frei" zu liefern.
 *
 * Sicherheitsregel aus PHASE9_PLAN.md, Abschnitt 2: die Platte, von
 * der gerade gebootet wurde, wird dem Nutzer NIE als Installationsziel
 * angeboten. Erkannt wird sie ueber vfs_laufwerk_ata_drive('C') — C:
 * wird in kernel.c immer mit genau der ata_drive-Nummer der Boot-
 * Platte gemountet (siehe vfs.h), es braucht dafuer keine eigene
 * globale Variable.
 */

#define INSTALLER_MAX_PLATTEN 16

/* Marker-Datei, die nur auf dem ausgelieferten Live-Medium liegt (vom
 * Makefile-Image-Build mit hineinkopiert) — NIE vom Installer selbst
 * mitkopiert, sobald der in einem spaeteren Schritt Dateien kopiert.
 * Damit laesst sich das Live-Medium von einer frisch installierten
 * Platte unterscheiden, obwohl beide beim allerersten Boot noch
 * keine SYSTEM.DAT haben. Siehe PHASE9_STATUS.md. */
#define INSTALLER_LIVEMEDIUM_PFAD "C:\\WIN95OS\\LIVEMEDIUM.DAT"

struct installer_platte {
    char     name[16];       /* aus blockdev.c: "ata0", "ahci0", "nvme0n1", ... */
    uint64_t sektoren;
    uint32_t sektorgroesse;
    int      ata_drive;      /* zum Weiterreichen an ata_*_sectors() bzw.
                              * spaetere Schritte (mkfs_fat32.c, gpt.c-Schreiben) */
    int      ist_bootmedium; /* 1 = das hier ist gerade gebootet — NIEMALS
                              * als Ziel anbieten (Plan-Abschnitt 2) */

    struct gpt_platte gpt;   /* gueltig==0, wenn kein GPT gefunden wurde
                              * (z.B. leere Platte oder unbekanntes Format) —
                              * dann ist die ganze Platte "frei" fuer die
                              * Installer-Anzeige zu werten */
};

struct installer_uebersicht {
    int anzahl;
    struct installer_platte platten[INSTALLER_MAX_PLATTEN];
};

/* Fuellt "out" mit allen ueber blockdev.c bekannten Platten, inklusive
 * GPT-Auswertung (gpt_lesen()) und Bootmedium-Markierung. Reine
 * Leseoperation — schreibt nirgends etwas, kann jederzeit (auch
 * mehrfach) aufgerufen werden, um die Liste fuer die Installer-UI
 * (Schritt 3) neu aufzubauen. */
void installer_platten_ermitteln(struct installer_uebersicht* out);

#endif /* INSTALLER_H */
