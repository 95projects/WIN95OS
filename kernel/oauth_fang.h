/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef OAUTH_FANG_H
#define OAUTH_FANG_H
/* Anmelde-Abfang fuer OAuth2 (Email.elf): Der Browser oeffnet eine Anmeldeseite. Sobald eine Weiterleitung oder Navigation
 * zu einer Adresse fuehrt, die mit dem vereinbarten Anfang beginnt (z.B. http://127.0.0.1), wird sie NICHT geladen, sondern
 * hier abgelegt; das Programm holt sie ab. Es gibt keinen lauschenden Anschluss. */
void oauth_fang_start(const char* url, const char* anfang);          /* aus dem Systemaufruf: Auftrag vormerken */
int  oauth_fang_ergebnis(char* buf, int max);                         /* -1 wartet, -2 nichts aktiv, sonst Laenge */
void oauth_fang_ende(void);
int  oauth_fang_pruefen(const char* url);                             /* 1 = abgefangen (nicht laden) */
int  oauth_fang_auftrag(char* url, int max);                          /* Browser holt den vorgemerkten Auftrag: Laenge oder 0 */
int  oauth_fang_schliessen_noetig(void);                              /* 1 einmalig, nachdem abgefangen wurde */
#endif
