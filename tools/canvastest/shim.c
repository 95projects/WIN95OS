/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Schein-Kernel fuer den Host-Test (siehe lauf.sh): Zeit, Cookies, Speicher, Videoplayer, QuickJS-Glue */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "qjs_glue.h"
uint64_t fake_ticks = 0;
uint64_t timer_get_ticks(void) { return fake_ticks; }
struct rtc_time { uint8_t seconds, minutes, hours, day, month; uint16_t year; };
void rtc_read(struct rtc_time* t) { memset(t, 0, sizeof *t); t->day = 1; t->month = 1; t->year = 2026; }
static char kjar[64][160]; /* Testattrappe: name=wert, Ablaufdatum 1970 loescht */
int cookies_js_lesen(const char* u, char* o, int m) { int n = 0; o[0] = 0; for (int i = 0; i < 64; i++) if (kjar[i][0]) { int l = (int)strlen(kjar[i]); if (n + l + 3 >= m) break; if (n) { o[n++] = ';'; o[n++] = ' '; } memcpy(o + n, kjar[i], l); n += l; o[n] = 0; } return n; }
void cookies_js_setzen(const char* u, const char* z) {
  char nv[160]; int l = 0; while (z[l] && z[l] != ';' && l < 150) { nv[l] = z[l]; l++; } nv[l] = 0;
  char nm[80]; int k = 0; while (nv[k] && nv[k] != '=' && k < 79) { nm[k] = nv[k]; k++; } nm[k] = 0;
  int del = strstr(z, "1970") != 0;
  for (int i = 0; i < 64; i++) if (kjar[i][0] && !strncmp(kjar[i], nm, k) && kjar[i][k] == '=') { if (del) kjar[i][0] = 0; else strcpy(kjar[i], nv); return; }
  if (del) return;
  for (int i = 0; i < 64; i++) if (!kjar[i][0]) { strcpy(kjar[i], nv); return; }
}
int ws_lesen(int d, const char* h, char* o, int m) { return -1; }
int ws_schreiben(int d, const char* h, const char* j) { return 1; }
int ws_laenge(int d, const char* h) { return -1; }
void mse_neu_sitzung(void) {} int mse_puffer_neu(int a) { return -1; } int mse_anhaengen(int i, const void* d, unsigned n) { return -1; }
int mse_bereich(int i, unsigned* a, unsigned* b) { return 0; } int mse_entfernen(int i, unsigned a, unsigned b) { return 0; } void mse_ende_setzen(int e) {} void mse_dauer_setzen(unsigned m) {} const char* mse_fehlertext(void) { return ""; }
int programm_videoplayer_mse_start(void) { return 0; } unsigned programm_videoplayer_pos_ms(void) { return 0; } int programm_videoplayer_zustand(void) { return 0; }
void programm_videoplayer_pause_setzen(int p) {} void programm_videoplayer_springen(unsigned m) {} const char* programm_videoplayer_fehler(void) { return ""; }
void qg_init(void) {}
int qg_aufruf(void (*fn)(void*), void* a) { fn(a); return 1; }
void qg_alles_freigeben(void) {}
size_t qg_stack_groesse(void) { return 8u << 20; }
