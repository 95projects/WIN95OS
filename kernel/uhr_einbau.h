/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef UHR_EINBAU_H
#define UHR_EINBAU_H
int  uhr_programm_starten(void);   /* 0 = gestartet oder nach vorn geholt, < 0 = ELF-Fehler */
void programm_uhr_open(void);      /* dasselbe mit Meldung bei Fehler (Systemsteuerung, Startmenue) */
#endif
