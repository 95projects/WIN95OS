/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SPRACHE_H
#define SPRACHE_H
/* Systemsprache: Deutsch (Vorgabe) oder English (International).
 * tr() uebersetzt einen deutschen Text beim ZEICHNEN ueber die Tabelle sprache_tab.c;
 * fehlt ein Eintrag (oder ist die Sprache Deutsch), kommt derselbe Zeiger zurueck. */
const char* tr(const char* de);
int  sprache_englisch(void);
void sprache_setzen(int englisch);
void sprache_laden(void);               /* C:\WIN95OS\SPRACHE.CFG, nach dem Mounten von C: */
int  sprache_speichern(void);
#endif
