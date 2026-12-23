/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WEBSPEICHER_H
#define WEBSPEICHER_H
/*
 * localStorage / sessionStorage des Browsers. Je Herkunft (Schema://Host[:Port]) liegt ein JSON-Text (vom Skript erzeugt).
 * localStorage steht in C:\WIN95OS\LSTORE.DAT (ueberlebt Neustart), sessionStorage nur im Arbeitsspeicher (bis zum Abschalten;
 * ueber Seitenwechsel hinweg erhalten). Grenzen: 64 Herkuenfte (auch Namensraeume wie webauthn:v1), je 512 KB, Datei hoechstens 2 MB.
 */
#define WS_MAX_HERKUNFT 64
#define WS_MAX_BYTES (512 * 1024)
/* Rueckgabe: Laenge des Textes (malloc-frei: out gehoert dem Aufrufer), -1 = nichts gespeichert */
int ws_lesen(int dauerhaft, const char* herkunft, char* out, int max);
/* Rueckgabe: 1 = gespeichert, 0 = zu gross / kein Platz */
int ws_schreiben(int dauerhaft, const char* herkunft, const char* json);
int ws_laenge(int dauerhaft, const char* herkunft);
int ws_aufzaehlen(int dauerhaft, int i, char* herkunft, int max, int* bytes);   /* i-ter Eintrag (0-basiert); 0 = keiner mehr */
int ws_loeschen(int dauerhaft, const char* herkunft);                          /* 1 = geloescht */
void ws_alle_loeschen(void);   /* localStorage und sessionStorage aller Herkuenfte */
#endif
