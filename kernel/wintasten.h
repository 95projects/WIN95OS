/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WINTASTEN_H
#define WINTASTEN_H
/* Tastenkuerzel mit der Windows-Taste und Strg+Alt+Entf, siehe wintasten.c */
enum {
    WT_EXPLORER = 1, WT_SUCHEN, WT_CMD, WT_DESKTOP, WT_MIN, WT_ZURUECK,
    WT_WECHSEL, WT_SYSTEM, WT_HILFE, WT_SPERREN, WT_TASKMGR
};
void wintaste_anfordern(int aktion);   /* aus keyboard.c */
void wintasten_tick(void);             /* Hauptschleife */
#endif
