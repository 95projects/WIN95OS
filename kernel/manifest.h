/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MANIFEST_H
#define MANIFEST_H

#include <stdint.h>

/*
 * Win95OS — Manifest (Phase 8.5, Update & Integritaetspruefung)
 *
 * Siehe PHASE8_5_PLAN.md Abschnitt 3 fuer die volle Begruendung.
 * Kurzfassung: eine einzelne Datei mit einem Eintrag pro ueberwachter
 * Datei (Pfad, Groesse, CRC32, Versionsnummer) — der "Soll-Zustand",
 * gegen den die Systempruefung den tatsaechlichen Zustand vergleicht.
 *
 * Format bewusst als feste, in sich geschlossene Struktur statt
 * variabler Eintragsgroessen — passt zum Rest dieses Projekts
 * (SYSTEM.DAT ist genauso aufgebaut) und macht Laden/Speichern
 * trivial (ein einziger vfs_read()/vfs_write() ueber die ganze
 * Struktur).
 */

#define MANIFEST_PFAD "C:\\WIN95OS\\SYSTEM\\MANIFEST.DAT"
#define MANIFEST_MAX_EINTRAEGE 512
#define MANIFEST_PFAD_LAENGE 200   /* relativ zu C:\ — reicht fuer
                                    * jeden realistischen Pfad in
                                    * diesem Dateisystem, ohne die
                                    * vollen 260 Byte wie bei einem
                                    * kompletten Pfad zu brauchen */

struct manifest_eintrag {
    char     pfad[MANIFEST_PFAD_LAENGE];   /* z.B. "PROGRAMME\\NOTEPAD.ELF",
                                            * OHNE fuehrendes "C:\" */
    uint32_t groesse;
    uint32_t crc32;
    uint32_t version;   /* frei vergebene, einfach hochzaehlende
                         * Versionsnummer der Datei/Komponente —
                         * fuer den spaeteren Update-Vergleich
                         * (Abschnitt 6): "ist die Update-Version
                         * neuer als die installierte?" */
};

struct manifest {
    uint32_t eintrag_anzahl;
    uint32_t eigener_hash;   /* CRC32 ueber alle Eintraege (NICHT
                              * ueber sich selbst) — erkennt eine
                              * beschaedigte/manipulierte Manifest-
                              * Datei selbst, siehe Plan Abschnitt 3:
                              * "damit eine manipulierte oder
                              * beschaedigte Manifest-Datei nicht
                              * stillschweigend als 'alles gut'
                              * durchgeht" */
    struct manifest_eintrag eintraege[MANIFEST_MAX_EINTRAEGE];
};

/* Ergebnis eines einzelnen Eintrags-Vergleichs bei der
 * Integritaetspruefung — siehe Plan Abschnitt 5. */
enum manifest_zustand {
    MANIFEST_OK = 0,
    MANIFEST_FEHLT,        /* im Manifest, aber nicht auf der Platte */
    MANIFEST_VERAENDERT,   /* Groesse oder CRC32 weicht ab */
    MANIFEST_ZUSAETZLICH,  /* auf der Platte, aber NICHT im Manifest —
                            * informativ, kein Fehler (Plan Abschnitt 5,
                            * Punkt 3, z.B. selbst erstellte Dateien in
                            * Systemordnern). Wird NICHT von
                            * manifest_pruefen() geliefert (das prueft
                            * nur bekannte Eintraege), sondern eigens
                            * von manifest_zusaetzliche_suchen(), siehe
                            * dort. */
};

struct manifest_pruefergebnis {
    char     pfad[MANIFEST_PFAD_LAENGE];
    enum manifest_zustand zustand;
    uint32_t erwartete_groesse, tatsaechliche_groesse;
    uint32_t erwarteter_crc32, tatsaechlicher_crc32;
};

/* Laden/Speichern — 0 bei Erfolg. manifest_laden() prueft
 * eigener_hash automatisch mit und gibt -2 zurueck, wenn er nicht
 * stimmt (Manifest selbst beschaedigt/manipuliert) — Aufrufer sollte
 * das UNBEDINGT von einem gewoehnlichen "nicht gefunden" (-1)
 * unterscheiden und deutlich anders behandeln (siehe Plan). */
/* Wie manifest_laden(), aber von einem BELIEBIGEN Pfad statt fest
 * MANIFEST_PFAD — genutzt von manifest_laden() selbst UND von
 * update_quelle.c (eine Update-Quelle liefert ja ihr eigenes
 * Manifest, im selben Format, nur an einem anderen Ort). */
int manifest_laden_von(const char* pfad, struct manifest* out);
int manifest_laden(struct manifest* out);
int manifest_speichern(struct manifest* m);

/* Baut ein frisches Manifest durch rekursives Durchsuchen von
 * `wurzel` (z.B. "C:\\") — jede gefundene Datei bekommt
 * version=1 (Aufrufer kann das danach fuer bestimmte Eintraege
 * anpassen, z.B. beim Erzeugen eines Update-Manifests mit hoeheren
 * Versionsnummern fuer geaenderte Komponenten). Ueberschreibt
 * out komplett. Gibt die Anzahl gefundener Dateien zurueck, oder -1
 * bei einem Fehler (z.B. mehr als MANIFEST_MAX_EINTRAEGE Dateien
 * gefunden — bewusst ein harter Fehler statt stillschweigend
 * abzuschneiden). */
int manifest_erzeugen_aus_ordner(struct manifest* out, const char* wurzel);

/* Einen geladenen Manifest gegen den TATSAECHLICHEN Zustand auf der
 * Platte pruefen. out_ergebnisse muss Platz fuer mindestens
 * m->eintrag_anzahl Eintraege haben. Gibt die Anzahl der Eintraege
 * MIT Abweichung zurueck (0 = alles in Ordnung), oder -1 bei einem
 * Fehler. Enthaelt bewusst NUR Abweichungen (MANIFEST_OK wird nicht
 * mit ausgegeben) — der Aufrufer will typischerweise nur wissen, was
 * nicht stimmt. */
int manifest_pruefen(const struct manifest* m, struct manifest_pruefergebnis* out_ergebnisse,
                     int max_ergebnisse);

/* Durchsucht `wurzel` (z.B. "C:\\") rekursiv nach Dateien, die NICHT im
 * uebergebenen Manifest stehen (siehe MANIFEST_ZUSAETZLICH oben) —
 * eine eigene Funktion statt ein dritter Fall in manifest_pruefen(),
 * weil dafuer die Platte durchsucht werden muss statt nur die
 * Manifest-Eintraege durchzugehen, also ein grundlegend anderer
 * Vorgang. Traegt bei jedem Treffer zustand=MANIFEST_ZUSAETZLICH ein,
 * erwartete_groesse/erwarteter_crc32 bleiben 0 (es gibt ja keinen
 * Soll-Wert dafuer), tatsaechliche_groesse ist die reale Groesse. Die
 * Manifest-Datei selbst und der Sicherungs-Ordner (C:\WIN95OS\SYSTEM\DATEISICHERUNG,
 * siehe unten) werden bewusst ausgeklammert — beides interne
 * Systemverwaltung, kein Nutzerinhalt, sonst wuerde jede Sicherung die
 * Liste unnoetig aufblaehen. Gibt die Gesamtanzahl gefundener
 * zusaetzlicher Dateien zurueck (kann out_ergebnisse/max_ergebnisse
 * ueberschreiten, wie bei manifest_pruefen()), oder -1 bei einem
 * Fehler (z.B. zu tiefer/zirkulaerer Baum). */
int manifest_zusaetzliche_suchen(const struct manifest* m, const char* wurzel,
                                 struct manifest_pruefergebnis* out_ergebnisse,
                                 int max_ergebnisse);

/* ─── Sicherung/Reparatur (Plan Abschnitt 7 + Abschnitt 5, Schritt 6) ───
 *
 * Eine Sicherung ist ein Schnappschuss ALLER im uebergebenen Manifest
 * gelisteten Dateien, in einem neuen, datumsbasierten Unterordner von
 * C:\WIN95OS\SYSTEM\DATEISICHERUNG\ — flach abgelegt (Pfadtrenner "\" wird zu "_"),
 * nicht mit der Original-Ordnerstruktur gespiegelt. Das reicht fuer den
 * Zweck (Wiederherstellen einer bestimmten Datei anhand ihres
 * Manifest-Pfads) und ist deutlich simpler als die komplette
 * Verzeichnisstruktur nachzubauen. */
#define MANIFEST_SICHERUNG_ORDNER "C:\\WIN95OS\\SYSTEM\\DATEISICHERUNG"

/* Bis v0.3.1 lag die Systemverwaltung unter C:\SYSTEM. Beim Start einmalig nach C:\WIN95OS\SYSTEM bzw.
 * C:\WIN95OS umziehen; unbekannte Dateien bleiben liegen. */
void system_ordner_umziehen(void);

/* Legt eine neue Sicherung an (eigener, datumsbasierter Unterordner).
 * Gibt 0 bei Erfolg zurueck, -1 bei einem Fehler. Absichtlich
 * "alles oder nichts": bricht beim ersten Schreibfehler ab, statt
 * eine halbe/unvollstaendige Sicherung als vermeintlich gueltig
 * stehen zu lassen. */
int manifest_sicherung_erstellen(const struct manifest* m);

/* Versucht, GENAU EINE Datei (relativer_pfad, z.B. "PROGRAMME\NOTEPAD.ELF")
 * aus der JUENGSTEN vorhandenen Sicherung wiederherzustellen — schreibt
 * sie an ihren eigentlichen Platz unter C:\. Gibt 0 bei Erfolg zurueck,
 * -1 wenn keine Sicherung existiert oder diese Datei darin nicht
 * enthalten ist. */
int manifest_datei_wiederherstellen(const char* relativer_pfad);

/* ─── Mehrere Sicherungen verwalten (fuer ein eigenstaendiges
 * Sicherungs-Programm, nicht nur die automatische "juengste
 * Sicherung"-Reparatur oben) ───
 *
 * Jede Sicherung legt eine kleine Index-Datei (SICHERUNG_INDEX.DAT)
 * in ihrem eigenen Ordner ab: die ORIGINALEN relativen Pfade jeder
 * gesicherten Datei, in der Reihenfolge, wie sie gesichert wurden.
 * Noetig, weil der abgeflachte Dateiname innerhalb einer Sicherung
 * (Pfadtrenner "\" wird zu "_", siehe oben) sich NICHT immer eindeutig
 * zurueckuebersetzen laesst — ein echter Dateiname mit Unterstrich
 * waere sonst mehrdeutig. */
#define MANIFEST_SICHERUNG_NAME_LAENGE 32
#define MANIFEST_SICHERUNGEN_MAX 64

/* Listet alle vorhandenen Sicherungsordner auf, NEUESTE ZUERST
 * (funktioniert, weil das Namensformat JJJJMMTT_HHMMSS von selbst
 * chronologisch sortiert). Gibt die Anzahl zurueck. */
int manifest_sicherungen_auflisten(char namen[][MANIFEST_SICHERUNG_NAME_LAENGE], int max_anzahl);

/* Listet die urspruenglichen relativen Pfade der Dateien INNERHALB
 * einer bestimmten Sicherung auf (liest deren Index). Gibt die
 * Anzahl zurueck, oder -1 wenn die Sicherung/ihr Index nicht
 * existiert. */
int manifest_sicherung_dateien_auflisten(const char* sicherungs_name,
                                         char pfade[][MANIFEST_PFAD_LAENGE], int max_anzahl);

/* Wie manifest_datei_wiederherstellen(), aber aus einer BESTIMMTEN,
 * per Namen ausgewaehlten Sicherung statt automatisch der juengsten. */
int manifest_datei_wiederherstellen_aus(const char* sicherungs_name, const char* relativer_pfad);

/* Generische Datei-Kopierfunktion — oeffentlich, weil update_quelle.c
 * (Klasse "lokale Update-Quelle") sie genauso braucht wie
 * manifest_datei_wiederherstellen() hier. Liest quelle komplett in
 * den Heap, schreibt nach ziel (legt ziel neu an, falls es schon
 * existiert). */
int manifest_datei_kopieren(const char* quelle, const char* ziel);

#endif /* MANIFEST_H */
