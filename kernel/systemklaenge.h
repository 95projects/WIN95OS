/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SYSTEMKLAENGE_H
#define SYSTEMKLAENGE_H

/*
 * Win95OS — Systemklaenge (Phase 10a, PHASE10_PLAN.md Abschnitt 5)
 *
 * Ereignis -> zugeordnete WAV-Datei, in C:\WIN95OS\TOENE.DAT
 * gespeichert (SCHLUESSEL=WERT ueber config.c, wie WARNUNG.DAT/
 * FARBEN.DAT). Vom Toene-Systemsteuerung-Applet (programme.c)
 * bearbeitet, von einzelnen Stellen im Kernel per
 * systemklang_abspielen() ausgeloest.
 *
 * WICHTIG (Leitregel "Der Nutzer hat das letzte Wort — immer" /
 * Design-Regel 5, eingeschraenkt): systemklang_abspielen() zeigt
 * BEWUSST keinen Fehlerdialog, wenn kein Klang zugeordnet ist, die
 * Datei fehlt, oder keine Audio-Hardware da ist — ein ausbleibender
 * Hintergrundklang ist kein Nutzerfehler wie ein fehlgeschlagenes
 * Speichern, sondern ein normaler, erwarteter Zustand (z.B. frisch
 * installiertes System ohne zugeordnete Klaenge, siehe unten). Wer
 * wissen will, ob ein Klang wirklich abspielt, benutzt den
 * "Testen"-Knopf im Toene-Applet (der spielt synchron ab und der
 * Nutzer hoert das Ergebnis direkt).
 *
 * EHRLICH OFFEN: diese Umgebung kann keine Audio-Assets erzeugen
 * (kein Ton-Autoring moeglich) — es werden KEINE mitgelieferten
 * Standard-WAV-Dateien ausgeliefert. Alle Zuordnungen sind nach
 * Installation leer (= kein Klang), bis der Nutzer eigene WAV-
 * Dateien nach C:\WIN95OS\KLAENGE\ legt und sie im Toene-Applet
 * zuordnet. Systemklaenge sind unabhaengig davon jederzeit komplett
 * abschaltbar (aktiviert-Flag) — siehe Leitregel oben im Kommentar.
 *
 * Standardklaenge (seit 03.10.2026): mitgeliefert unter
 * C:\WIN95OS\KLAENGE\ (START, ENDE, FEHLER, WARNUNG, PAPIER .WAV),
 * selbst synthetisiert (tools/klaenge_erzeugen.py) — NICHT die
 * urheberrechtlich geschuetzten Windows-Klaenge. Sie gelten nur, solange
 * TOENE.DAT den Schluessel noch nicht kennt (Erststart); "kein Klang" im
 * Applet bleibt dauerhaft leer. "Menue oeffnen" ist wie in Windows 95
 * standardmaessig stumm.
 *
 * Anschluss an echte Ereignisse: START (kernel.c, nach dem Boot),
 * HERUNTERFAHREN (blockierend, vor power_off()), WARNUNG
 * (warnung_pruefen()), FEHLER (programm_hinweis_open() — die zentrale
 * Hinweis-/Fehlerbox), PAPIERKORB (explorer.c, endgueltiges Loeschen im
 * Papierkorb = Leeren), MENUE (wm_start_menu_toggle(), Start-Knopf
 * und Windows-Taste).
 */

enum systemklang_ereignis {
    SYSTEMKLANG_START = 0,
    SYSTEMKLANG_HERUNTERFAHREN,
    SYSTEMKLANG_FEHLER,
    SYSTEMKLANG_WARNUNG,
    SYSTEMKLANG_PAPIERKORB,
    SYSTEMKLANG_MENUE,
    SYSTEMKLANG_ANZAHL
};

#define SYSTEMKLANG_PFAD_MAX 192   /* = CONFIG_MAX_WERT, siehe config.h */

/* Muss vor der ersten Benutzung (Boot) einmal aufgerufen werden —
 * laedt C:\WIN95OS\TOENE.DAT, oder setzt bei fehlender Datei alle
 * Zuordnungen auf leer und "aktiviert" auf 1 (Standard: an, aber
 * ohne zugeordnete Klaenge, siehe oben). */
void systemklaenge_laden(void);

/* Schreibt den aktuellen Stand zurueck nach TOENE.DAT. Vom
 * Toene-Applet bei OK aufgerufen. */
void systemklaenge_speichern(void);

int  systemklaenge_aktiviert(void);
void systemklaenge_aktiviert_setzen(int an);

/* "" (leerer String), niemals NULL — kein zugeordneter Klang wird
 * immer als leerer String dargestellt, nie als Nullzeiger, damit
 * Aufrufer nicht zusaetzlich auf NULL pruefen muessen. */
const char* systemklang_pfad(enum systemklang_ereignis e);
void systemklang_pfad_setzen(enum systemklang_ereignis e, const char* pfad);

/* Anzeigename fuer die Liste im Toene-Applet, z.B. "Systemstart". */
const char* systemklang_anzeigename(enum systemklang_ereignis e);

/* Spielt den Klang zu `e` ab, wenn Systemklaenge aktiviert sind UND
 * ein Klang zugeordnet ist UND Audio-Hardware verfuegbar ist — sonst
 * ohne jede Wirkung (siehe Kommentar oben, kein Fehlerdialog).
 * Blockiert kurz wie wav_abspielen() (kooperatives task_yield()),
 * siehe dort. */
void systemklang_abspielen(enum systemklang_ereignis e);

/* Wie systemklang_abspielen(), aber nicht blockierend (eigene kurze
 * Hintergrund-Task); ein gerade laufender Klang wird nicht unterbrochen,
 * der neue dann verworfen. Siehe systemklaenge.c. */
void systemklang_abspielen_async(enum systemklang_ereignis e);

/* Beliebige WAV-Datei im Hintergrund abspielen (Testen-Knopf). 0 = gestartet,
 * -1 = laeuft schon ein Klang / keine Audio-Hardware / keine Task. */
int systemklang_datei_async(const char* pfad);
void systemklang_abspielen_und_warten(enum systemklang_ereignis e);   /* Herunterfahren: Hintergrund-Task + begrenztes Warten (max. ~7 s) */
int systemklang_letztes_ergebnis(void);   /* -1 = laeuft/noch keiner, sonst enum wav_fehler */

#endif /* SYSTEMKLAENGE_H */
