/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DRUCKER_UI_H
#define DRUCKER_UI_H
#include "druckauftrag.h"

/* Druckerverwaltung (Systemsteuerung > Drucker), Druckdialog, Warteschlange (Nov 2026) */
void programm_drucker_open(void);                 /* Systemsteuerung > Drucker */
void drucker_warteschlange_open(void);            /* Auftragsliste des Standarddruckers */
/* Druckdialog mit Optionen und Vorschau. Der Dialog uebernimmt den Auftrag (ruft am Ende job->frei(ctx)). */
void druckdialog_oeffnen(const struct druck_job* job);
/* Text drucken (Editor, WordPad): oeffnet den Druckdialog. proportional: Sans statt Mono */
void druckdialog_text_fmt(const char* titel, const char* text, int len, const uint8_t* attrib, const uint8_t* groesse, const uint8_t* ausricht, int nabs);
void druckdialog_text(const char* titel, const char* text, int len, int proportional);
void drucker_ui_tick(void);                       /* aus der Hauptschleife */
#endif
