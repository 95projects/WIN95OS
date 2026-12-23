/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test des DOM-Teils: ersetzt Kernel-Header (per -include und -D...H) */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#define kmalloc(n) malloc(n)
#define kfree(p) free(p)
static inline void console_print(const char* s) { (void)s; }
struct rtc_time { uint8_t seconds, minutes, hours, day, month; uint16_t year; };
static inline void rtc_read(struct rtc_time* t) { t->seconds = 5; t->minutes = 4; t->hours = 3; t->day = 12; t->month = 10; t->year = 2026; }
extern unsigned long long g_ticks;
static inline uint64_t timer_get_ticks(void) { return g_ticks; }
struct browser_bild;
static inline void browserbild_freigeben(struct browser_bild* b) { (void)b; }
#define FONT_WIDTH 8
#define FONT_HEIGHT 16
struct dom_node;
extern struct dom_node* form_fokus;
void form_fokus_setzen(struct dom_node* n);
int form_ist_feld(struct dom_node* n);
int form_ist_steuerelement(struct dom_node* n);
int form_ist_absenden(struct dom_node* n);
const char* form_wert_lesen(struct dom_node* n);
int form_wert_schreiben(struct dom_node* n, const char* v);
int form_haken_lesen(struct dom_node* n);
void form_haken_schreiben(struct dom_node* n, int v);
int form_auswahl_lesen(struct dom_node* n);
void form_auswahl_schreiben(struct dom_node* n, int i);
