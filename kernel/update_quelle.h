/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef UPDATE_QUELLE_H
#define UPDATE_QUELLE_H

#include "manifest.h"

/*
 * Win95OS — Update-Quelle (Phase 8.5, Abschnitt 6)
 *
 * Eine Update-Quelle liefert zwei Dinge: ein Update-Manifest (SELBE
 * Struktur wie das System-Manifest, siehe manifest.h — nur an einem
 * anderen Ort und mit den NEUEN Versionsnummern/Pruefsummen) und die
 * Dateien selbst.
 *
 * Bewusst als Funktionspaar statt einer komplizierteren Abstraktion —
 * austauschbar, damit die spaetere Netzwerk-Quelle (erst nach Phase
 * 8b moeglich) nur eine zweite Implementierung dieser zwei Funktionen
 * braucht, ohne den Rest des Update-Mechanismus (update.h) anzufassen.
 */

struct update_quelle {
    int (*manifest_laden)(void* kontext, struct manifest* out);
    int (*datei_kopieren)(void* kontext, const char* relativer_pfad, const char* ziel_voller_pfad, uint32_t groesse);
                                /* groesse = Soll-Groesse laut Manifest (Netzwerk: ueber UPDATE_QUELLE_TEIL_SCHWELLE kommt die Datei in Teilen) */
    int (*signatur_laden)(void* kontext, char* puffer, uint32_t max);
                                /* UPDATE.SIG (update_signatur.h) in puffer laden; Laenge oder -1 = keine da */
    void* kontext;              /* quellenspezifische Daten, siehe
                                 * update_quelle_lokal_kontext unten */
    char beschreibung[80];      /* fuer die Anzeige, z.B. "Lokaler Ordner: D:\UPDATE\" */
};

/* Lokale Quelle: ein beliebiger Ordner (Festplatte oder USB-Stick),
 * der eine "UPDATE.DAT" (gleiches Format wie MANIFEST.DAT) sowie die
 * eigentlichen Dateien enthaelt — mit DERSELBEN relativen Struktur,
 * die sie spaeter unter C:\ haben sollen (z.B.
 * "D:\UPDATE\PROGRAMME\NOTEPAD.ELF" fuer eine neue Version von
 * "C:\PROGRAMME\NOTEPAD.ELF").
 *
 * ordner_pfad OHNE abschliessenden Backslash, z.B. "D:\UPDATE".
 * Gibt 0 bei Erfolg zurueck (der Ordner muss zumindest existieren —
 * ob eine gueltige UPDATE.DAT drin liegt, zeigt sich erst beim
 * spaeteren manifest_laden()-Aufruf). */
int update_quelle_lokal_einrichten(struct update_quelle* out, const char* ordner_pfad);

/* Netzwerk-Quelle (Phase 8.5 Abschnitt 6 + Phase 8b) — genau die
 * "spaetere Netzwerk-Quelle" aus dem Kommentar oben, jetzt moeglich,
 * weil Phase 8b (Netzwerk-Stack, HTTP-Client) inzwischen fertig ist.
 *
 * Erwartet einen HTTP-Server, der unter <basis_url> dieselbe Struktur
 * wie ein lokaler Update-Ordner bereitstellt: <basis_url>/UPDATE.DAT
 * (gleiches Binaerformat wie MANIFEST.DAT) sowie die einzelnen
 * Dateien darunter, mit "/" statt "\" als Trenner (HTTP-ueblich —
 * die Manifest-Pfade selbst bleiben intern mit "\", wie ueberall
 * sonst in diesem Projekt; die Umwandlung passiert nur beim
 * Zusammenbauen der URL, siehe update_quelle.c).
 *
 * basis_url z.B. "http://10.0.2.2:8000/update" (OHNE abschliessenden
 * Schraegstrich). "http://" oder "https://" (TLS wie im Browser, siehe http.h). Anders als
 * bei der lokalen Quelle wird hier NICHT sofort geprueft, ob unter
 * der URL wirklich etwas erreichbar ist (das wuerde eine Netzwerk-
 * anfrage schon beim blossen Einrichten bedeuten) — das zeigt sich
 * erst beim ersten manifest_laden()-Aufruf.
 *
 * Einzelne Dateien sind auf UPDATE_QUELLE_NETZWERK_DATEI_MAX (siehe
 * update_quelle.c) begrenzt — eine bewusste, dokumentierte Grenze,
 * keine stillschweigende Abschneidung: eine zu grosse Datei fuehrt
 * zu einem klaren Fehlschlag statt einer unbemerkt unvollstaendigen
 * Kopie (Design-Regel 5/7, siehe PHASE8_5_PLAN.md). */
int update_quelle_netzwerk_einrichten(struct update_quelle* out, const char* basis_url);

/* Nach *_einrichten(): Verzeichnis und Signatur heissen KATALOG.DAT / KATALOG.SIG statt UPDATE.DAT / UPDATE.SIG (95get, get95.c).
 * Der Katalog nennt ALLE Programme der Quelle (Pakete\*.PKG, Programme\*.ELF), nicht nur die geaenderten; erzeugt von
 * tools/erstelle_update.py. Gleiches Format und dieselbe Signatur wie das Update. */
void update_quelle_katalog(void);

/* Grosse Dateien (z. B. das Linux-Abbild, je 256 MB): liegen auf dem Server NUR als Teile "<pfad>.TEIL0000", "<pfad>.TEIL0001" ...
 * (je UPDATE_QUELLE_TEIL_GROESSE Byte, der letzte kuerzer). Gilt fuer jede Datei mit Manifest-Groesse > UPDATE_QUELLE_TEIL_SCHWELLE.
 * tools/erstelle_update.py nutzt dieselben Zahlen. */
#define UPDATE_QUELLE_TEIL_SCHWELLE (32u * 1024u * 1024u)
#define UPDATE_QUELLE_TEIL_GROESSE  (4u * 1024u * 1024u)   /* ein http_get darf hoechstens 30 s dauern (http.c): kleine Teile + Wiederholung */

#endif /* UPDATE_QUELLE_H */
