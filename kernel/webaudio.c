/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Web Audio -> Tonausgabe. JavaScript (qjs_prelude.js, Block "Web Audio") rechnet den Graphen und liefert fertige Stereo-Frames (int16).
 * Hier liegt nur der Weg zum Mischer: ein Ring (SPSC: Skript schreibt, die Aufgabe "webaudio" liest) und eine eigene Kernel-Aufgabe, die
 * mit audio_write() blockiert, damit das Skript nie wartet. Faellt der Strom 2 s lang leer, wird der Ausgang wieder freigegeben
 * (audio_open erlaubt nur einen Strom) - das Skript oeffnet beim naechsten Schreiben neu.
 */
#include "audio.h"
#include "task.h"
#include "timer.h"
#include "heap.h"
#include "js_dn.h"

#define WA_RING 32768u                  /* Frames (Zweierpotenz) = 128 KB */
static int16_t* wa_ring;
static volatile uint32_t wa_rd, wa_wr;
static volatile int wa_offen, wa_laeuft, wa_stop;
static uint32_t wa_rate;
static struct audio_stream wa_st;

static void wa_task(void) {
    uint64_t leer_seit = timer_get_ticks();
    while (!wa_stop) {
        uint32_t n = wa_wr - wa_rd;
        if (!n) {
            if (timer_get_ticks() - leer_seit > 200) break;           /* 2 s Stille (100 Hz) */
            task_yield(); __asm__ volatile("hlt"); continue;
        }
        leer_seit = timer_get_ticks();
        uint32_t i = wa_rd & (WA_RING - 1), c = WA_RING - i; if (c > n) c = n; if (c > 512) c = 512;
        if (audio_write(&wa_st, &wa_ring[2 * i], c * 4u) < 0) break;
        wa_rd += c;
    }
    audio_close(&wa_st);
    wa_offen = 0; wa_laeuft = 0;
    task_exit();
}

int dn_wa_oeffnen(unsigned rate) {
    if (wa_offen) return wa_rate == rate ? 0 : -2;
    if (wa_laeuft) return -2;                                          /* alte Aufgabe beendet sich noch */
    if (!audio_verfuegbar()) return -1;
    if (!wa_ring) { wa_ring = (int16_t*)kmalloc(WA_RING * 4u); if (!wa_ring) return -3; }
    int r = audio_open(&wa_st, rate, 2, 16);
    if (r != 0) return r == -1 ? -1 : -2;
    wa_rate = rate; wa_rd = wa_wr = 0; wa_stop = 0; wa_offen = 1; wa_laeuft = 1;
    if (task_create_kernel("webaudio", wa_task) < 0) { audio_close(&wa_st); wa_offen = 0; wa_laeuft = 0; return -3; }
    return 0;
}
unsigned dn_wa_schreiben(const short* frames, unsigned n) {            /* Rueckgabe: angenommene Frames, oder 0xFFFFFFFF wenn nicht offen */
    if (!wa_offen || wa_stop) return 0xFFFFFFFFu;
    uint32_t frei = WA_RING - (wa_wr - wa_rd); if (n > frei) n = frei;
    for (uint32_t k = 0; k < n; k++) { uint32_t i = (wa_wr + k) & (WA_RING - 1); wa_ring[2 * i] = frames[2 * k]; wa_ring[2 * i + 1] = frames[2 * k + 1]; }
    __asm__ volatile("" ::: "memory");
    wa_wr += n;
    return n;
}
unsigned dn_wa_gefuellt(void) { return wa_offen ? (wa_wr - wa_rd) : 0; }
void dn_wa_schliessen(void) { if (wa_offen) wa_stop = 1; }
