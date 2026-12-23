/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Platzhalter fuer Kernel-Symbole, die der Host-Test nicht braucht */
#include <stdint.h>
long ns_fehler(){return 0;} long ns_freigeben(){return 0;} long ns_holen(){return 0;} long ns_info(){return 0;} long ns_kopf(){return 0;}
long ns_protokoll(){return 0;} long ns_schliessen(){return 0;} long ns_senden(){return 0;} long ns_url(){return 0;}
long qg_arena_freigeben(){return 0;} long qg_aufruf_arena(){return 0;} long qg_war_abbruch(){return 0;}
long qjs_cache_op(){return 0;} long qjs_wasm_ctx_frei(){return 0;} long qjs_wasm_op(){return 0;} long qjs_wasm_reset(){return 0;}
long heap_total_bytes(){return 0;} long serial_debug_print(){return 0;} 
const uint32_t* browserbild_argb(){return 0;}
char qjs_sw_prelude_start[1], qjs_sw_prelude_ende[1], qjs_worker_prelude_start[1], qjs_worker_prelude_ende[1];
void* bg_abbruch_haken; void* bg_hoeflich_haken; volatile uint32_t g_kernel_lock_dran, g_kernel_lock_naechste;
/* Zwischenablage (Host): ein Textpuffer */
static char zw_puffer[4096]; static int zw_text;
void clipboard_text_setzen(const char* t) { strncpy(zw_puffer, t, sizeof zw_puffer - 1); zw_text = 1; }
const char* clipboard_text_lesen(void) { return zw_text ? zw_puffer : 0; }
int clipboard_ist_text(void) { return zw_text; }
/* Web Audio (Host): Ausgabe laeuft in Echtzeit ab (48 kHz), damit der Fuellstand glaubwuerdig ist */
#include <time.h>
unsigned long wa_test_frames; static int wa_test_offen; static unsigned long wa_t0ms, wa_geschrieben;
extern unsigned long long dn_ms(void);
static unsigned long wa_ms(void) { return (unsigned long)dn_ms(); }   /* gleiche Uhr wie die Zeitgeber des Skripts */
int dn_wa_oeffnen(unsigned r) { if (!wa_test_offen) { wa_test_offen = 1; wa_t0ms = wa_ms(); wa_geschrieben = 0; } return 0; }
unsigned dn_wa_gefuellt(void) { if (!wa_test_offen) return 0; unsigned long gespielt = (wa_ms() - wa_t0ms) * 48UL; return wa_geschrieben > gespielt ? (unsigned)(wa_geschrieben - gespielt) : 0; }
unsigned dn_wa_schreiben(const short* f, unsigned n) { if (!wa_test_offen) return 0xFFFFFFFFu; wa_test_frames += n; unsigned long gespielt = (wa_ms() - wa_t0ms) * 48UL; if (wa_geschrieben < gespielt) wa_geschrieben = gespielt; wa_geschrieben += n; return n; }
void dn_wa_schliessen(void) { wa_test_offen = 0; }

/* audiodec (Host-Stub): Daten, die mit "STUB" beginnen, ergeben 1 s Sinus 24 kHz Stereo */
#include "audiodec.h"
#include <stdlib.h>
#include <math.h>
int audiodec_dekodieren(const uint8_t* d, size_t n, int16_t** pcm, uint32_t* frames, int* kan, int* rate, const char** fehler) {
    if (n < 4 || d[0] != 'S' || d[1] != 'T' || d[2] != 'U' || d[3] != 'B') { *fehler = "Format wird nicht erkannt"; return -1; }
    int16_t* p = malloc(24000 * 2 * 2); for (int i = 0; i < 24000; i++) { int16_t v = (int16_t)(sin(i * 2 * 3.14159265 * 440 / 24000) * 16384); p[2 * i] = v; p[2 * i + 1] = (int16_t)(v / 2); }
    *pcm = p; *frames = 24000; *kan = 2; *rate = 24000; return 0;
}
void audiodec_frei(int16_t* p) { free(p); }

/* Kamera/Mikrofon (Host): Bild 32x24 mit laufendem Farbverlauf, Mikrofon = Sinus; Rueckfrage wird sofort mit "Erlauben" beantwortet, solange MZ_NEIN nicht gesetzt ist */
#include "medienzugriff.h"
#include <stdlib.h>
#include <math.h>
static int mz_e, mz_d, mz_ko, mz_mo; static unsigned mz_n; static unsigned long mz_ph;
int mz_verfuegbar(void) { return getenv("MZ_NICHTS") ? 0 : 3; }
const char* mz_kamera_name(void) { return getenv("MZ_NICHTS") ? "" : "Testkamera"; }
const char* mz_mikro_name(void) { return getenv("MZ_NICHTS") ? "" : "Testmikrofon"; }
int mz_fragen(int m, const char* h) { if (mz_d == 1) return -1; mz_d = getenv("MZ_NEIN") ? 3 : 2; if (mz_d == 2) mz_e |= m; return 0; }
int mz_stand(void) { int s = mz_d; mz_d = 0; return s == 2 ? 1 : 0; }
int mz_erlaubt(void) { return mz_e; }
int mz_kam_oeffnen(int w, int h) { if (!(mz_e & 1)) return -1; mz_ko = 1; mz_n = 0; return (32 << 16) | 24; }
int mz_kam_bild(uint8_t* z, uint32_t max, int* w, int* h) { if (!mz_ko) return -1; if (max < 32 * 24) return 0; mz_n++; for (int y = 0; y < 24; y++) for (int x = 0; x < 32; x++) { uint8_t* o = z + (y * 32 + x) * 4; o[0] = (uint8_t)(x * 8 + mz_n); o[1] = (uint8_t)(y * 10); o[2] = (uint8_t)mz_n; o[3] = 255; } *w = 32; *h = 24; return 1; }
void mz_kam_schliessen(void) { mz_ko = 0; }
int mz_mik_oeffnen(uint32_t r) { if (!(mz_e & 2)) return -1; mz_mo = 1; return 0; }
int mz_mik_lesen(void* z, uint32_t max) { if (!mz_mo) return -1; short* s = z; uint32_t n = max / 2 > 441 ? 441 : max / 2; for (uint32_t i = 0; i < n; i++) s[i] = (short)(8000 * sin(2 * 3.14159 * 440 * (mz_ph++) / 44100.0)); return (int)(n * 2); }
void mz_mik_schliessen(void) { mz_mo = 0; }
void mz_seitenende(void) { mz_ko = mz_mo = 0; mz_e = 0; mz_d = 0; }

/* Tastatur-/Zwischenablage-Stubs fuer formular.c (Textauswahl) */
int g_test_ctrl, g_test_shift; static char g_test_zw[4096];
int keyboard_ctrl_gehalten(void) { return g_test_ctrl; }
int keyboard_shift_gehalten(void) { return g_test_shift; }
void wg_hook_zw_setzen(const char* t) { int i = 0; while (t[i] && i < 4095) { g_test_zw[i] = t[i]; i++; } g_test_zw[i] = 0; }
const char* wg_hook_zw_lesen(void) { return g_test_zw[0] ? g_test_zw : 0; }

/* serielle Ausgabe: mit SERIELL=1 auf stdout (WPT-Laeufer liest so alle Konsolenzeilen, ohne die 6-KB-Grenze von "Details") */
#include <stdio.h>
#include <stdlib.h>
static int ser_an = -1;
long serial_print(int port, const char* t) { if (ser_an < 0) ser_an = getenv("SERIELL") != 0; if (ser_an && t) fputs(t, stdout); return 0; }
