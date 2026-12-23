/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DATEIZUGRIFF_H
#define DATEIZUGRIFF_H
#include <stdint.h>
#include <stddef.h>
/*
 * Dateizugriff fuer Webseiten (File System Access API, <input type=file>).
 * Eine Seite sieht nie einen echten Pfad: der Nutzer waehlt Datei/Ordner im Systemdialog, die Seite bekommt eine Nummer
 * ("Wurzel") und kann nur darunter lesen/schreiben (relative Namen ohne "..", ohne Laufwerks-/Pfadtrenner-Tricks).
 * Alle Wurzeln verfallen, wenn die Seite beendet wird.
 */
/* Dialog starten. modus 0 = Datei oeffnen, 1 = Speichern unter, 2 = Ordner. ext = ".txt" oder NULL. 0 = gestartet, -1 = es laeuft schon einer. */
int  dn_fsa_dialog(int modus, const char* ext, const char* vorschlag);
/* Stand: -1 offen, 0 abgebrochen, 1 gewaehlt (*id = Wurzel, name = Datei-/Ordnername). Nach 0/1 ist der Dialog frei. */
int  dn_fsa_stand(int* id, char* name, int max);
void dn_fsa_frei(void);                                           /* Seitenende: alle Wurzeln vergessen */
/* Alle folgenden: id = Wurzel, rel = "" (die Wurzel selbst) oder "a/b" (nur bei Ordner-Wurzeln). Rueckgabe <0 = Fehler (-1 ungueltig, -2 nicht gefunden, -3 existiert, -4 nicht leer, -5 Speicher/IO, -6 zu gross). */
int  dn_fsa_stat(int id, const char* rel, uint32_t* groesse, int* ordner, unsigned long long* mtime_ms);
char* dn_fsa_liste(int id, const char* rel);                      /* "name\tD|F\tgroesse\n..." (mit dn_frei freigeben) oder NULL */
int  dn_fsa_lesen(int id, const char* rel, uint8_t** daten, uint32_t* n);   /* kmalloc'ter Puffer, Obergrenze 64 MB */
int  dn_fsa_schreiben(int id, const char* rel, const uint8_t* daten, uint32_t n);   /* ganze Datei ersetzen (legt sie an) */
int  dn_fsa_neu(int id, const char* rel, int ordner);             /* leere Datei bzw. Ordner anlegen (existiert er schon: 0) */
int  dn_fsa_loeschen(int id, const char* rel, int rekursiv);
#endif
