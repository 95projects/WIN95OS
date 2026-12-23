/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SHELL_H
#define SHELL_H

/*
 * Eingabeaufforderung (CMD)
 *
 * Win95-style Kommandozeile mit Befehlen:
 *   dir    — Verzeichnis auflisten
 *   cd     — Verzeichnis wechseln
 *   type   — Dateiinhalt anzeigen
 *   mkdir  — Verzeichnis erstellen
 *   del    — Datei löschen
 *   cls    — Bildschirm löschen
 *   help   — Hilfe anzeigen
 *   ver    — Version anzeigen
 *   exit   — Shell schließen
 */

void shell_open(void);
void shell_open_neu(void);   /* neues Fenster (bis 4), sonst aktives nach vorn */
int  shell_fenster_id(void);   /* -1 = kein Fenster offen */

/* Schnittstelle fuer Batchdateien (batch.c) */
extern int shell_errorlevel;
int  shell_async_offen(void);
void shell_zeile_ausfuehren(const char* zeile);
int  shell_skript_finden(const char* name, char* out);
const char* shell_aktueller_pfad(void);
void shell_pfad_aufloesen(const char* name, char* out);
void shell_verzeichnis_setzen(const char* pfad);
void shell_ausgabe(const char* t);
void shell_ausgabe_zeile(const char* t);
void shell_ausgabe_prompt_zeile(const char* t);
void shell_prompt_zeigen(void);

#endif /* SHELL_H */
