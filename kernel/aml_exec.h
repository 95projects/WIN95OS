/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AML_EXEC_H
#define AML_EXEC_H

#include <stdint.h>

/*
 * AML-Bytecode-Auswerter — Stufe 2 (siehe Chat-Verlauf und
 * AML_STATUS.md fuer die Gesamteinordnung). Baut auf dem
 * Namespace-Katalog aus Stufe 1 auf (aml.h/aml.c) — braucht dessen
 * Methodentabelle (aml_methode_suchen()) und Namensvariablen
 * (aml_namensvariable_lesen()/_schreiben()).
 *
 * BEWUSSTER UMFANG: nur Ganzzahl-Ausdruecke und Kontrollfluss.
 * Abgedeckt: Konstanten, Local0-7/Arg0-6, Store, die gaengigen
 * Rechen-/Vergleichsausdruecke (Add/Subtract/.../LEqual/LGreater/...),
 * Increment/Decrement, If/Else/While/Break/Continue/Return, rekursive
 * Methodenaufrufe (auch verschachtelt), sowie (2026-09, Hardware-
 * kompatibilitaets-Nachtrag) CondRefOf (echte Existenzpruefung auf
 * Methode/Namensvariable/Feld — kein Rateversuch mehr, siehe aml_exec.c),
 * ObjectType und SizeOf (beide unter der Annahme, dass alles, was
 * dieser Interpreter kennt, eine Ganzzahl ist — siehe aml_exec.c fuer
 * die Einschraenkung), Notify (bewusstes No-Op — kein Konsument
 * vorhanden), Acquire/Release/Reset/Signal/Wait (bewusste No-Ops —
 * dieses Projekt hat keine echte Nebenlaeufigkeit/Kontention um
 * Mutexe/Events, siehe aml_exec.c).
 *
 * WEITERHIN NICHT abgedeckt (bewusst — braeuchten einen reicheren
 * Wertetyp als eine einzelne Ganzzahl fuer JEDEN Local/Arg/Namens-
 * variablen-Slot, also einen grundlegenden Umbau des Ausfuehrungs-
 * rahmens statt einer gezielten Ergaenzung): String, Buffer, Package
 * als eigenstaendige Werte, Index, echtes RefOf/DerefOf (Objekt-
 * referenzen), Concat/Mid/Match/ToBuffer/ToString/ToDecimalString/
 * ToHexString, echte Mutex-Semantik. Ein Feldzugriff funktioniert
 * (siehe aml_field.h), aber nur als Ganzzahl-Lese-/Schreibziel.
 *
 * Praktisch bedeutet das: Methoden, die nur mit Konstanten/anderen
 * Methoden/Namensvariablen/Feldern rechnen (die meisten einfachen
 * _STA/_INI-Implementierungen, inkl. der haeufigen
 * If(CondRefOf(...))-Abwaertskompatibilitaetspruefung), funktionieren
 * jetzt. Methoden, die echte String-/Buffer-/Package-Manipulation
 * brauchen, brechen weiterhin sauber mit einem Fehler ab statt
 * falsch/geraten weiterzumachen.
 */

/* Ruft eine per aml_katalog_aufbauen() (Stufe 1) katalogisierte
 * Methode auf. args/arg_anzahl: die Eingabewerte (nur so viele wie
 * die Methode selbst deklariert hat werden tatsaechlich genutzt,
 * ueberzaehlige werden ignoriert, fehlende bleiben 0).
 *
 * Gibt 1 zurueck, wenn die Methode ohne Fehler bis zu einem Return()
 * oder ihrem Ende durchgelaufen ist (*ergebnis_out gesetzt — 0, falls
 * kein Return() vorkam, wie im echten ACPI-Verhalten). Gibt 0 zurueck
 * bei einem Ausfuehrungsfehler (Methode nicht gefunden, nicht
 * unterstuetzter Opcode getroffen, Verschachtelungstiefe
 * ueberschritten) — in diesem Fall ist *ergebnis_out unveraendert,
 * der Aufrufer sollte auf die alte Notloesung zurueckfallen (siehe
 * Chat-Verlauf zum Fallback-Prinzip). */
int aml_methode_aufrufen(const char* pfad, const uint64_t* args, int arg_anzahl,
                         uint64_t* ergebnis_out);

/* Wie aml_methode_aufrufen(), aber fuer Methoden, die ein Package()
 * aus einfachen Ganzzahlkonstanten zurueckgeben (z.B. _BST mit 4,
 * _BIF mit 9 Elementen) — siehe aml_exec.c fuer den genauen Umfang
 * (nur flache Listen aus Konstanten, keine verschachtelten Pakete/
 * Strings/Buffer als Elemente). werte_out muss Platz fuer mindestens
 * max_werte Eintraege haben. *anzahl_out bekommt die tatsaechliche
 * Elementanzahl (auf max_werte gekappt, falls das Paket mehr
 * enthielt). Gibt 1 bei Erfolg zurueck, 0 bei einem Ausfuehrungsfehler
 * ODER wenn die Methode gar kein Package() zurueckgegeben hat
 * (Aufrufer sollte dann auf aml_methode_aufrufen() oder die alte
 * Notloesung zurueckfallen). */
int aml_methode_aufrufen_mehrfach(const char* pfad, const uint64_t* args, int arg_anzahl,
                                  uint64_t* werte_out, int max_werte, int* anzahl_out);

#endif /* AML_EXEC_H */
