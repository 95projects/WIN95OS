/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

/*
 * PIT (Programmable Interval Timer)
 *
 * Kanal 0 erzeugt periodische Interrupts auf IRQ0.
 * Basisfrequenz: 1.193.182 Hz
 */

void     timer_init(uint32_t frequency_hz);
void     timer_irq_handler(void);
uint64_t timer_get_ticks(void);

/* PS/2-Sonde im Timer-Handler ein-/ausschalten.
 * Meldet auf COM1, wenn im PS/2-Puffer ein Byte liegt. */
/* Verdraengendes Umschalten aus dem Timer-Interrupt.
 * Standard: AUS — der Kontextwechsel aus einem Interrupt heraus
 * ist erst sicher, wenn alle Task-Stacks passend aufgebaut sind. */
void     timer_set_preemption(int on);

/* Notbremse: Die Hauptschleife meldet sich mit
 * timer_lebenszeichen(). Bleibt die Meldung drei Sekunden aus,
 * obwohl der Timer laeuft, wird die Verdraengung abgeschaltet —
 * sonst waere das System unbedienbar. */
void     timer_lebenszeichen(void);
void     timer_set_notbremse(int on);
int      timer_notbremse_ausgeloest(void);

/* Siehe timer.c fuer die volle Erklaerung -- rein diagnostisch, zeigt
 * beim Ausloesen der Notbremse, wo im Netzwerk-Code wir feststecken. */
void     netzwerk_wegpunkt_setzen(const char* wegpunkt);
int      timer_get_preemption(void);

void     timer_set_ps2_probe(int on);
uint32_t timer_ps2_probe_count(void);
void     timer_sleep_ms(uint64_t ms);

/* Echte, taktunabhaengige Wartezeit OHNE Interrupts (Kanal 2, reines
 * Polling ueber Port 0x61 statt IRQ0) — nutzbar VOR sti(), anders als
 * timer_sleep_ms() (das braucht hlt+IRQ0). Anlass: eine reine
 * Zaehlschleife (volatile x++ in einer for-Schleife) haengt komplett
 * von der CPU-Taktrate ab — auf einem sehr schnellen Prozessor
 * (Ryzen 9700X) verstreicht eine "grosse" Zahl an Iterationen real in
 * einem Bruchteil einer Sekunde, viel zu kurz zum Ablesen/Fotografieren
 * eines Bootbildschirms. Der PIT-Chip laeuft dagegen mit einer festen,
 * kristallgetakteten Frequenz (1.193.182 Hz) unabhaengig von der CPU —
 * damit ist die Wartezeit auf jeder Hardware gleich lang. */
void     timer_busy_delay_ms(uint32_t ms);

void timer_s3_wiederherstellen(void);

/* 1, wenn die PS/2-Sonde laeuft (dann braucht timer_irq_handler() die Kernel-Sperre wegen der Port-Zugriffe). */
int timer_ps2_probe_an(void);

#endif /* TIMER_H */
