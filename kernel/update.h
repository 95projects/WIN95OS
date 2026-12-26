/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef UPDATE_H
#define UPDATE_H

#include "manifest.h"
#include "update_quelle.h"

/*
 * Win95OS — Update-Ablauf (Phase 8.5, Abschnitt 6)
 *
 * Siehe update_quelle.h fuer die Quelle-Abstraktion. Dieser Teil ist
 * QUELLE-UNABHAENGIG — derselbe Ablauf funktioniert unveraendert mit
 * der lokalen Quelle heute und der Netzwerk-Quelle spaeter (Phase 8b),
 * da beide nur dasselbe struct update_quelle liefern.
 */

struct update_eintrag {
    char     pfad[MANIFEST_PFAD_LAENGE];
    uint32_t installierte_version;   /* 0 = Datei/Komponente ist noch
                                      * gar nicht im aktuellen System-
                                      * Manifest vorhanden */
    uint32_t update_version;
    uint32_t neue_groesse;
};

/* ─── Aktuell oder neuer? Eine Regel fuer das Update-Programm und 95get ───
 * 1. Gleiche Groesse und CRC32 wie die installierte Datei: aktuell, wird nicht angeboten.
 * 2. Sonst nur "neuer", wenn die Version (Bauzeitpunkt) groesser ist als die der installierten Datei: aus dem System-Manifest
 *    oder aus STAND.DAT. Version 1 im Manifest ist kein Datum. Ohne beides zaehlt die Aenderungszeit der Datei auf dem
 *    Laufwerk: sie liegt nie vor dem Bau der Datei, eine aeltere Fassung wird so nie als neuer angeboten. */
/* Der Loader am Firmware-Standardpfad (installer_boot.c). Vor v0.3.3 lag dort der Bootmanager. Die Datei wird nur
 * angefasst, wenn sie nachweislich von Win95OS stammt. In struct update_eintrag: update_version 0 = Zeile fuer
 * diese Datei, installierte_version 1 = dort liegt noch der Bootmanager. */
#define UPDATE_BOOTKOPIE "EFI\\BOOT\\BOOTX64.EFI"
#define UPDATE_LADER     "EFI\\WIN95OS\\BOOTX64.EFI"

#define UPDATE_STAND_PFAD "C:\\WIN95OS\\STAND.DAT"   /* tools/erstelle_stand.py, gleiches Format wie das Manifest */
#define UPDATE_NUR_IM_RELEASE "NUR_IM_RELEASE\\"       /* Eintrag ohne Datei: diese Fassung gibt es nur im Release */
#define UPDATE_RELEASE_URL "github.com/95projects/WIN95OS/releases"
enum { UPDATE_DATEI_FEHLT = 0, UPDATE_DATEI_AKTUELL = 1, UPDATE_DATEI_NEUER = 2 };
void update_stand_laden(struct manifest* out);   /* ohne STAND.DAT: leer */
uint32_t update_installierte_version(const struct manifest* sm, const struct manifest* stand, const char* pfad, const char* ziel);
int update_datei_zustand(const struct manifest* sm, const struct manifest* stand, const struct manifest_eintrag* u, const char* ziel);
int update_nur_im_release(void);
void update_version_text(uint32_t version, char* aus /* >= 16 */);   /* Ergebnis des letzten update_vergleichen(): neuere Dateien, die nur im Release liegen */

/* Vergleicht aktuell (System-Manifest) gegen update (von der Quelle
 * geladenes Update-Manifest) und gibt NUR die Eintraege zurueck, bei
 * denen update_datei_zustand() nicht "aktuell" ergibt — siehe Plan Abschnitt
 * 6, Schritt 2: "nur wirklich neuere Komponenten werden
 * vorgeschlagen". Gibt die Anzahl gefundener Eintraege zurueck. */
int update_vergleichen(const struct manifest* aktuell, const struct manifest* update,
                       struct update_eintrag* out_eintraege, int max_eintraege);

/* Wendet die in ausgewaehlte_pfade genannten Eintraege an (Teilmenge
 * dessen, was update_vergleichen() zurueckgegeben hat — siehe Plan
 * Schritt 4: "Nutzer bestaetigt oder waehlt einzelne Komponenten ab"):
 *   1. Datei von der Quelle nach C:\<pfad> kopieren
 *   2. Sofort gegen das Update-Manifest verifizieren (Groesse+CRC32) —
 *      siehe Plan Schritt 5: "verhindert, dass ein Kopierfehler
 *      unbemerkt bleibt"
 *   3. Bei Erfolg: system_manifest_inout fuer diesen Pfad aktualisieren
 *      (oder neu anlegen, falls die Komponente vorher nicht existierte)
 *
 * system_manifest_inout wird NICHT selbst gespeichert (siehe
 * manifest_speichern()) — das bleibt Aufgabe des Aufrufers, nachdem er
 * das Ergebnis gesehen hat.
 *
 * Gibt die Anzahl ERFOLGREICH angewendeter Eintraege zurueck. Bricht
 * NICHT beim ersten Fehler ab — ein Kopierfehler bei einer Datei soll
 * nicht verhindern, dass die uebrigen ausgewaehlten trotzdem
 * angewendet werden. */
/* sig: Ergebnis von update_signatur_pruefen() (update_signatur.h) oder 0. Ist es gueltig
 * (USIG_OK), muss jede Datei zusaetzlich ihre signierte SHA-256 haben, sonst wird sie
 * nicht eingespielt. Seit Nov 2026 wird jede Datei zuerst als ~UPDNEU.TMP im Zielordner
 * abgelegt und geprueft; erst danach ersetzt sie die alte Datei (die alte bleibt bis
 * dahin unberuehrt - ein abgebrochener oder verfaelschter Download zerstoert nichts). */
struct update_signatur;
int update_anwenden(struct update_quelle* quelle, const struct manifest* update,
                    const char* const* ausgewaehlte_pfade, int ausgewaehlte_anzahl,
                    struct manifest* system_manifest_inout, const struct update_signatur* sig);

/* ─── Einstellungen (Plan Abschnitt 8: Systemsteuerung-Applet "Updates") ───
 *
 * Bewusst eine eigene, kleine Datei statt in SYSTEM.DAT (das ist
 * PRO-BENUTZER, siehe konten.h) — die Update-Quelle und der
 * Auto-Suche-Schalter sind SYSTEMWEITE Einstellungen, unabhaengig
 * davon, wer gerade angemeldet ist. */
#define UPDATE_EINSTELLUNGEN_PFAD "C:\\WIN95OS\\SYSTEM\\UPDATE.CFG"
#define UPDATE_EINSTELLUNGEN_PFAD_ALT "C:\\SYSTEM\\UPDATE.CFG"   /* bis 23.10.2026 */
#define UPDATE_QUELLORDNER_LAENGE 96
#define UPDATE_QUELLORDNER_LAENGE_ALT 64   /* bis v0.3.0; alte UPDATE.CFG werden uebernommen */
/* Vorgabe, solange der Nutzer keine eigene Quelle eingetragen hat (quellordner leer). Gesucht wird nur auf Anstoss. */
#define UPDATE_STANDARD_URL "https://raw.githubusercontent.com/95projects/WIN95OS-Updates/main"

/* Quelle-Art — vorher gab es nur den lokalen Ordner. Ein neues Feld
 * aendert die Groesse von struct update_einstellungen; das ist
 * unproblematisch, weil update_einstellungen_laden() schon immer die
 * gelesene Groesse gegen sizeof(*out) prueft und bei Abweichung
 * (z.B. eine VOR diesem Feld gespeicherte UPDATE.CFG) sauber auf die
 * Standardwerte zurueckfaellt, statt das neue Feld mit Muell zu
 * fuellen — keine gesonderte Migration noetig. */
enum update_quelle_typ {
    UPDATE_QUELLE_LOKAL = 0,
    UPDATE_QUELLE_NETZWERK
};

struct update_einstellungen {
    char quellordner[UPDATE_QUELLORDNER_LAENGE];   /* leer = noch nicht eingerichtet.
                                                     * Je nach quelle_typ ein lokaler
                                                     * Ordnerpfad ODER eine
                                                     * "http://..." / "https://..."-Basis-URL — trotz
                                                     * des Namens (aus der Zeit vor der
                                                     * Netzwerk-Quelle) fuer beides
                                                     * wiederverwendet, um die
                                                     * Dateigroesse nicht nochmal zu
                                                     * aendern. */
    enum update_quelle_typ quelle_typ;
    int  automatisch_pruefen;                      /* siehe Plan Abschnitt 2:
                                                     * Standard AN, aber jederzeit
                                                     * mit einem Klick abschaltbar —
                                                     * auch die reine Suche, nicht
                                                     * nur die Installation */
    int  updates_deaktiviert;   /* "Der Nutzer hat das letzte Wort, immer" — anders
                                 * als automatisch_pruefen (nur die AUTOMATISCHE
                                 * Suche) blockiert dieser Schalter JEDE Suche,
                                 * auch die manuelle ueber "Update-Programm
                                 * oeffnen" > Jetzt suchen. Standard AUS (0) —
                                 * ein Nutzer muss dem Deaktivieren aktiv
                                 * zustimmen, nicht dem Suchen. Absichtlich
                                 * jederzeit im selben Fenster wieder umkehrbar,
                                 * nie ein Einbahnstrassen-Schalter. */
};

/* Laedt die Einstellungen, oder setzt sinnvolle Vorgaben (leerer
 * Quellordner, automatisch_pruefen=1), falls noch keine Datei
 * existiert — das ist AUSDRUECKLICH kein Fehler, sondern der ganz
 * normale Zustand vor der ersten Einrichtung. Gibt trotzdem 0
 * zurueck (nicht -1), damit der Aufrufer nicht extra zwischen "Datei
 * fehlt" und "geladen" unterscheiden muss. */
/* Aus der Hauptschleife: nach einem abgebrochenen Update (Strom weg) einmal nach dem Start fragen, ob die alte Fassung
 * zurueckgeholt und die Reste (~UPDNEU.TMP/~UPDALT.TMP im Ordner der Datei) geloescht werden. */
void update_reste_tick(void);

/* Eingetragene Quelle oder die Vorgabe. Rueckgabe 1 = Netzwerk, 0 = lokaler Ordner. */
int update_quelle_wirksam(const struct update_einstellungen* e, const char** adresse);
int update_einstellungen_laden(struct update_einstellungen* out);
int update_einstellungen_speichern(const struct update_einstellungen* e);

#endif /* UPDATE_H */
