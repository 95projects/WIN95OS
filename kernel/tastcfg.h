/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TASTCFG_H
#define TASTCFG_H
/* Systemweite Tastaturlayout-Einstellung: C:\WIN95OS\TASTATUR.CFG ("LAYOUT=DE").
 * Wird beim Start nach dem Mounten von C: geladen (vor der Anmeldung). */
void tastcfg_laden(void);                  /* setzt das gespeicherte Layout, falls vorhanden */
int  tastcfg_speichern(int layout_index);  /* 0 = ok */
/* Bildschirmtastatur (osk.h): "BILDSCHIRMTASTATUR=AUS" = komplett deaktiviert; ohne Eintrag = automatisch. */
int  tastcfg_osk_speichern(int deaktiviert);   /* 0 = ok */
#endif
