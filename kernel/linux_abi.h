/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef LINUX_ABI_H
#define LINUX_ABI_H
#include <stdint.h>
#include "idt.h"

/* Linux-Laufzeit, Stufe 1: statisch gelinkte Linux-x86-64-ELF-Programme.
 * Siehe LINUX_STATUS.md. Der Kern faengt die Anweisung "syscall" (die hier nicht freigeschaltet ist -> #UD) ab
 * und uebersetzt die Linux-Systemaufrufe auf Win95OS-Dienste. */

/* Startet ein Linux-Programm. 'args' = Argumente durch Leerzeichen getrennt (oder 0). 'wurzel' = Ordner, der fuer das Programm "/" ist
 * (0 = \LINUX). Rueckgabe: Task-Nummer >= 0 oder ELF_ERR_*. */
int linux_starten(const char* pfad, const char* args, const char* wurzel);

/* Aus idt.c bei #UD aus Ring 3: 1 = war ein Linux-"syscall" und wurde bearbeitet. */
int linux_syscall_emulieren(struct interrupt_frame* f);

void linux_proz_freigeben(void* p);
extern int linux_seriell_spiegeln;   /* 1: stdout/stderr zusaetzlich auf die serielle Schnittstelle (Tests) */
#endif
