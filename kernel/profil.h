/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PROFIL_H
#define PROFIL_H

/*
 * Benutzerprofile (Phase 6, Schritt 9)
 *
 * Siehe PHASE6_PLAN-3.md Abschnitt 4 und 8. Alles unter
 * C:\BENUTZER\<NAME>\ — DESKTOP.DAT (Icon-Positionen), FARBEN.DAT
 * (Hintergrundfarbe), WARNUNG.DAT (Warnstufen), EIGENE\ (eigene
 * Dateien, bislang nur als leerer Ordner angelegt).
 *
 * Bewusst KEINE Dateirechte zwischen Profilen — siehe Plan
 * Abschnitt 4 ("Keine Dateirechte"): FAT32 kennt keine Besitzer,
 * eine Rechteprüfung wäre eine Fassade.
 */

#define WARNSTUFEN_ANZAHL 6

/* Warnstufen des aktuell geladenen Profils. Vorgabe (bevor ueberhaupt
 * ein Profil geladen wurde, oder wenn WARNUNG.DAT fehlt): alle sechs
 * aktiv — die sicherste Grundeinstellung. Das Sicherheit-Applet
 * (Runde 3) wird das direkt lesen/schreiben; bis es existiert, hat
 * dieser Zustand noch keine erzwingende Wirkung irgendwo im System —
 * die Datenstruktur steht aber schon bereit. */
struct warnstufen {
    int stufe[WARNSTUFEN_ANZAHL];   /* 1 = aktiv, 0 = abgeschaltet */
};

struct warnstufen* profil_warnstufen(void);

/* Farbdarstellung — Umschalter fuer fb_set_swap_rb() (Plan
 * Abschnitt 7.4). AUTO ist kein "Wert" im Sinne von BGRA/RGB,
 * sondern "die beim Boot automatisch erkannte Einstellung nicht
 * anfassen". Eigener Zustand noetig, weil fb_get_swap_rb() nur 0/1
 * liefert und AUTO sonst beim Speichern stillschweigend in eine
 * feste Wahl verwandelt wuerde, die niemand getroffen hat. */
enum farbdarstellung {
    FARBDARSTELLUNG_AUTO = 0,
    FARBDARSTELLUNG_BGRA,
    FARBDARSTELLUNG_RGB,
};

void profil_farbdarstellung_setzen(enum farbdarstellung modus);
enum farbdarstellung profil_farbdarstellung_lesen(void);

/* Baut "C:\BENUTZER\<NAME>\" (MIT abschliessendem Backslash) in out.
 * out_max ist die Puffergroesse in Bytes. */
void profil_ordner_pfad(const char* name, char* out, int out_max);

/* Legt C:\BENUTZER, C:\BENUTZER\<NAME> und C:\BENUTZER\<NAME>\EIGENE
 * an, falls sie noch nicht existieren. Fehler beim Anlegen werden
 * bewusst nicht escaliert — ein Profilordner, der schon existiert,
 * ist der Normalfall ab dem zweiten Login, kein Fehler. */
void profil_ordner_sicherstellen(const char* name);

/* Laedt DESKTOP.DAT/FARBEN.DAT/WARNUNG.DAT fuer den angegebenen
 * Benutzer und wendet sie an (Icon-Positionen, Hintergrundfarbe,
 * profil_warnstufen()). Existiert eine der Dateien noch nicht
 * (erstes Login), bleiben die jeweiligen Werte bei ihren aktuellen
 * Vorgaben — kein Fehler. */
void profil_laden(const char* name);

/* Schreibt den aktuellen Stand (Icon-Positionen, Hintergrundfarbe,
 * profil_warnstufen()) in die drei Dateien des angegebenen Profils.
 * Legt den Profilordner bei Bedarf selbst an. */
void profil_speichern(const char* name);

#endif /* PROFIL_H */
