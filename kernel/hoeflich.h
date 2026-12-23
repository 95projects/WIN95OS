/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HOEFLICH_H
#define HOEFLICH_H

/*
 * Hoeflichkeits-Haken fuer lange Rechenarbeit in einer Hintergrund-Task.
 *
 * Der Kern hat EINE grosse Sperre: solange eine Task rechnet und sie nicht abgibt, steht die Oberflaeche still. Der
 * Browser baut grosse Seiten (HTML, CSS, Skripte, Layout) deshalb in einer eigenen Task auf, die ueber diesen Haken
 * regelmaessig die Sperre freigibt (netdev_bg_schritt in browser.c), damit Maus, Fenster und Bildschirm weiterlaufen.
 * Der Haken ist nur gesetzt, solange genau diese Task laeuft - sonst ist bg_hoeflich() ein leerer Aufruf.
 * bg_abbruch_haken: 1 = der Nutzer (oder eine neue Navigation) will die Arbeit beenden; Skripte werden dann angehalten.
 */
extern void (*bg_hoeflich_haken)(void);
extern int  (*bg_abbruch_haken)(void);

/* 1 = ein anderer Kern wartet auf die Kernel-Sperre (Ticket-Sperre: naechste - dran > 1). Wichtig: die Hauptschleife wartet mit
 * gesperrten Interrupts, die Zeitgeber-Ticks stehen dann still - eine rein zeitgesteuerte Abgabe wuerde nie ausloesen. */
extern volatile unsigned int g_kernel_lock_naechste, g_kernel_lock_dran;
static inline int bg_lock_wartet(void) { return (unsigned)(g_kernel_lock_naechste - g_kernel_lock_dran) > 1u; }

/* Ohne Haken (Arbeit in der Hauptschleife): wenigstens die Netzwerkkarten zwischendurch leeren (netdev.c, alle 10 ms). */
void netdev_poll_zwischendurch(void);
static inline void bg_hoeflich(void) { void (*h)(void) = bg_hoeflich_haken; if (h) h(); else netdev_poll_zwischendurch(); }

#endif
