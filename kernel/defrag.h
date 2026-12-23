/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DEFRAG_H
#define DEFRAG_H

#include <stdint.h>

/*
 * Win95OS — Defragmentierung (Systemwerkzeuge)
 *
 * Volle Umsetzung: macht jede Datei/jedes Verzeichnis zusammenhaengend
 * UND packt alles luekenlos Richtung Anfang der Platte — in EINEM
 * Durchlauf (jede verschobene Datei landet direkt an der naechsten
 * wirklich freien Stelle, das defragmentiert sie automatisch UND
 * schliesst die Luecke zur vorherigen Datei gleichzeitig).
 *
 * Sicherheitsprinzip (siehe Ruecksprache — gilt fuer JEDE einzelne
 * verschobene Datei fuer sich): neue Cluster reservieren, Daten
 * cluster-weise kopieren UND sofort zurueck lesen und vergleichen,
 * ERST DANACH den Verzeichniseintrag auf die neue Stelle umbiegen
 * (der Punkt, an dem "die Wahrheit wechselt"), ERST DANACH die alten
 * Cluster freigeben. Ein Abbruch/Stromausfall vor dem Umbiegen kostet
 * hoechstens etwas verschwendeten Platz (per ScanDisk als "verlorene
 * Kette" erkennbar und reparierbar) — NIE echte Daten.
 *
 * Ehrliche Grenze: die Wurzelverzeichnis-Cluster selbst werden NICHT
 * verschoben (die stehen in der Boot-Sektor-BPB, nicht in einem
 * Verzeichniseintrag — sie umzubiegen waere ein ganz anderes,
 * riskanteres Unterfangen). Alles andere (Dateien, Unterverzeichnisse
 * beliebiger Tiefe) wird erfasst. Und: die Packung ist SEHR GUT, aber
 * nicht mathematisch perfekt luekenlos in einem einzigen Durchlauf
 * garantiert (siehe defrag.c-Kommentar) — ein zweiter Lauf direkt
 * danach kompaktiert ggf. noch uebrig gebliebene kleine Luecken weiter.
 */

struct defrag_status {
    uint32_t dateien_geprueft;
    uint32_t dateien_verschoben;
    uint32_t cluster_verschoben;
    uint32_t fehlgeschlagen;   /* Dateien, bei denen der Kopiervorgang
                               * abgebrochen wurde (z.B. Lese-/
                               * Schreibfehler) — Original blieb dabei
                               * garantiert unveraendert, siehe oben */
    uint32_t uebersprungen;       /* exFAT: geoeffnete Dateien und der Tresor-Container bleiben liegen */
    uint32_t abgebrochen_fremd;   /* 1 = abgebrochen, weil waehrend einer Pause (Kernel-Sperre frei) ein anderer Task auf den Datentraeger
                               * geschrieben hat. Bis dahin verschobene Dateien sind vollstaendig verschoben, der Rest unveraendert. */
};

/* Haken: Hintergrund-Task gibt dort kurz die Kernel-Sperre frei (nach jeder verschobenen Datei, sonst alle 64 Eintraege). 0 = keine Pause. */
extern void (*defrag_zwischenhalt)(void);

/* Fuehrt die Defragmentierung/Kompaktierung durch. Gibt 0 bei Erfolg
 * zurueck (siehe status fuer Details, auch bei 0 gemeldeten
 * Verschiebungen — das heisst dann "war schon optimal"), -1 bei
 * einem harten Fehler (z.B. kein gueltiges Dateisystem gemountet). */
int defrag_ausfuehren(struct defrag_status* status);

/* Nov 2026: exFAT-Laufwerk defragmentieren (exfat_werkzeuge.inc): fragmentierte Dateien zusammenhaengend machen und nach
 * vorn packen, gleiches Sicherheitsprinzip wie oben. Ordner, geoeffnete Dateien und der Tresor bleiben liegen. */
int defrag_ausfuehren_exfat(char laufwerk, struct defrag_status* status);

#endif /* DEFRAG_H */
