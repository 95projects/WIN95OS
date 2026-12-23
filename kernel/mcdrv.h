/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MCDRV_H
#define MCDRV_H

#include <stdint.h>
#include <stddef.h>

/*
 * MiniC-Treiber: Ganzzahl-VM fuer den Kernel (Treiberklasse 3, siehe w95treiber.h).
 *
 * MiniC (userlib/minickern.h) uebersetzt in einen Bytecode, den der Kernel NICHT mit der
 * Benutzer-VM ausfuehren kann: die rechnet mit double, und im Kernel ist Fliesskomma
 * abgeschaltet (kein SSE, kein FPU-Zustand beim Taskwechsel). Diese VM fuehrt denselben
 * Bytecode aus, aber nur mit Ganzzahlen, ganzen Feldern und festen Texten; der
 * Treiber-Pruefer des Compilers (mc_treiber_pruefen) lehnt alles andere schon beim
 * Speichern ab, mcdrv_laden() prueft es beim Laden noch einmal.
 *
 * Dieser Teil ist absichtlich frei von Kernel-Abhaengigkeiten (nur stdint), damit er am PC
 * getestet werden kann (tools/mcdrv_test.c). Alles Hardware-nahe kommt ueber mcd_host.
 */

/* Treiber-Builtins (ids wie in userlib/minickern.h, B_INB ...) */
#define MCD_IO_INB     0
#define MCD_IO_INW     1
#define MCD_IO_INL     2
#define MCD_IO_OUTB    3
#define MCD_IO_OUTW    4
#define MCD_IO_OUTL    5
#define MCD_IO_PCIR    6   /* pci_lesen(bus, geraet, funktion, offset) -> 32 Bit */
#define MCD_IO_PCIW    7   /* pci_schreiben(bus, geraet, funktion, offset, wert) */
#define MCD_IO_MAUS    8   /* maus_senden(dx, dy, tasten) */
#define MCD_IO_TASTE   9   /* taste_senden(zeichen) */

struct mcd_host {
    /* Hardware-Zugriff; Rueckgabe = Ergebnis. Ein Fehlertext in *fehler bricht den Treiber ab. */
    int64_t  (*io)(int id, const int64_t* a, int na, const char** fehler);
    /* Eine fertige Ausgabezeile (print/write), ohne Zeilenende. */
    void     (*log)(const char* zeile, int n);
    uint64_t (*ms)(void);
    void*    (*alloc)(size_t n);          /* genullt */
};

struct mcd;

/* Bytecode (Format von mc_export(), "MCBC0001") laden. NULL bei Fehler, *fehler = Klartext. */
struct mcd* mcd_laden(const uint8_t* daten, uint32_t laenge, const struct mcd_host* host, const char** fehler);

/* Hauptprogramm (Anweisungen ausserhalb von Funktionen) einmal ausfuehren. 0 = ok, -1 = Fehler/Zeitlimit. */
int mcd_start(struct mcd* m, uint32_t budget);

/* Felder des Hauptprogramms bleiben nach mcd_start() automatisch erhalten; mit dieser Funktion (nach init())
 * auch die, die dort entstanden sind. Felder, die bis hierher entstanden sind (Hauptprogramm, init), bleiben dauerhaft erhalten; Felder, die
 * erst in spaeteren Aufrufen (poll, sektor_lesen ...) entstehen, werden nach jedem Aufruf wieder freigegeben. */
void mcd_festlegen(struct mcd* m);

/* Gibt es eine Funktion dieses Namens (mit dieser Parameterzahl)? Rueckgabe: Index oder -1. */
int mcd_funktion(const struct mcd* m, const char* name, int nparams);

/* Funktion aufrufen. Argumente: Ganzzahlen; ein Feldargument wird mit feld_n > 0 als zusaetzlicher
 * LETZTER Parameter (Feld mit feld_n Elementen) uebergeben, Inhalt rein/raus ueber feld (uint8_t).
 * budget = maximale Befehlszahl. Rueckgabe 0 = ok (Ergebnis in *ret), -1 = Fehler/Zeitlimit. */
int mcd_aufruf(struct mcd* m, int fn, const int64_t* args, int nargs, uint8_t* feld, int feld_n, int feld_aus, uint32_t budget, int64_t* ret);

const char* mcd_fehler(const struct mcd* m);        /* letzter Fehler oder "" */
int         mcd_fehler_zeile(const struct mcd* m);  /* Quelltextzeile des Fehlers (0 = unbekannt) */
const char* mcd_letzte_meldung(const struct mcd* m);/* letzte print()-Zeile */

#endif
