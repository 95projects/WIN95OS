/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef FB_WC_H
#define FB_WC_H

#include <stdint.h>

/*
 * Framebuffer als Write-Combining (WC) einrichten -- auf jedem x86-64-PC mit PAT,
 * ohne Grafiktreiber. Siehe fb_wc.c fuer Ablauf, Grenzen und Rueckfaelle.
 */

/* Einmal auf dem Startkern, NACH heap_init() und VOR dem Start weiterer Kerne. */
void fb_wc_einrichten(uint64_t base, uint64_t groesse);

/* Auf jedem weiteren Kern direkt nach dem Start: dieselben MSR-Werte setzen. */
void fb_wc_kern_anwenden(void);

/* Einmal nach sti(): misst die Schreibgeschwindigkeit zum Framebuffer. */
void fb_wc_messen(void);

/* Kurzer Text fuer den Geraete-Manager / "Details". Rueckgabe: statischer Puffer. */
const char* fb_wc_text(void);

void fb_wc_zusatz(uint64_t base, uint64_t groesse);   /* weitere Bildschirme, nach fb_wc_einrichten() */

#endif
