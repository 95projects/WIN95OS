/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Ersatz fuer task.h/smp.h/timer.h (nur was par.c braucht) */
#include <stdint.h>
int smp_kern_anzahl(void);
int task_create_kernel_auf_kern(const char* name, void (*entry)(void), int kern);
void task_warten_anmelden(const void* kanal, uint64_t limit_ticks);
void task_warten_abmelden(void);
int task_warten_schlafen(void);
void task_wecken(const void* kanal);
uint64_t timer_get_ticks(void);
