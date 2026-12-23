/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DIALOG_H
#define DIALOG_H

/*
 * Dateidialog (Phase 7, Schritt 1)
 *
 * Siehe PHASE7_PLAN-1.md Abschnitt 1. Wird von Notepad, Paint und
 * kuenftigen Programmen gemeinsam benutzt — einmal sauber bauen,
 * mehrfach nutzen.
 *
 * WICHTIG, Abweichung von der im Plan vorgeschlagenen API: der Plan
 * schlaegt eine SYNCHRONE Funktion vor ("Rueckgabe: 1 wenn
 * bestaetigt, 0 bei Abbruch"), die also blockieren wuerde, bis der
 * Nutzer fertig ist. Das passt nicht zur tatsaechlichen Architektur
 * dieses Kernels: Maus-/Tastatur-Events kommen direkt aus Interrupt-
 * Handlern, es gibt keine Moeglichkeit, "auf eine Nutzerentscheidung
 * zu warten" ohne den Rest des Systems einzufrieren. Genau wie schon
 * bei eingabe_open()/warnung_pruefen()/rechteanfrage_pruefen() (Phase
 * 6) daher: Fenster oeffnen, sofort zurueckkehren, Antwort kommt
 * spaeter per Callback.
 *
 * Ueberschreiben einer bestehenden Datei beim Speichern loest
 * automatisch Warnstufe 1 aus (warnung_pruefen(), Phase 6) — das
 * Callback wird erst gerufen, NACHDEM eine noetige Warnung bestaetigt
 * wurde (oder sofort, wenn Stufe 1 abgeschaltet ist / die Datei noch
 * nicht existiert).
 */

/* filter: z.B. "*.TXT" fuer nur Textdateien, oder NULL fuer alle.
 * callback: bestaetigt=1 und pfad gefuellt bei Erfolg;
 *           bestaetigt=0 (pfad leer) bei Abbruch. */
void dialog_datei_oeffnen(const char* filter,
                          void (*callback)(int bestaetigt, const char* pfad));

/* vorschlag: Dateiname, mit dem das Namensfeld vorausgefuellt wird
 * (z.B. "UNBENANNT.TXT"), oder NULL/"" fuer leer. */
void dialog_datei_speichern(const char* filter, const char* vorschlag,
                            void (*callback)(int bestaetigt, const char* pfad));

/* Ordner waehlen (Browser: showDirectoryPicker). pfad ohne abschliessenden Backslash, ausser Laufwerkswurzel. */
void dialog_ordner_waehlen(void (*callback)(int bestaetigt, const char* pfad));

#endif /* DIALOG_H */
