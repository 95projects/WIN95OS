/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SYSCALL_H
#define SYSCALL_H

#include <stdint.h>

/*
 * Syscall-Interface
 *
 * User-Mode-Programme kommunizieren mit dem Kernel über Syscalls.
 * Auf x86_64 nutzen wir die SYSCALL/SYSRET-Instruktionen
 * (schneller als INT 0x80).
 *
 * Konvention (System V ABI):
 *   RAX = Syscall-Nummer
 *   RDI = Argument 1
 *   RSI = Argument 2
 *   RDX = Argument 3
 *   R10 = Argument 4
 *   R8  = Argument 5
 *   R9  = Argument 6
 *   RAX = Rückgabewert
 */

/* Syscall-Nummern */
#define SYS_EXIT       0
#define SYS_WRITE      1   /* write(fd, buf, count) */
#define SYS_READ       2   /* read(fd, buf, count) */
#define SYS_OPEN       3   /* open(path) */
#define SYS_CLOSE      4   /* close(fd) */
#define SYS_YIELD      5   /* yield() — CPU abgeben */
#define SYS_GETPID     6   /* getpid() */
#define SYS_SLEEP      7   /* sleep(ms) */
#define SYS_MKDIR      8   /* mkdir(path) */
#define SYS_READDIR    9   /* readdir(path, buf, index) */
#define SYS_STAT      10   /* stat(path, buf) */
#define SYS_OPENDIR   11   /* opendir(path) */
#define SYS_CLOSEDIR  12   /* closedir(handle) */
#define SYS_SEEK      13   /* seek(fd, offset, whence) */
#define SYS_CREATE    14   /* create(path) — neue Datei anlegen */
#define SYS_UNLINK    15   /* unlink(path) — Datei loeschen (leeres Verzeichnis ebenso) */

/* Initialisierung: MSR für SYSCALL/SYSRET konfigurieren */
void syscall_init(void);

/* Syscall-Handler (wird aus ASM aufgerufen) */
uint64_t syscall_handler(uint64_t num, uint64_t arg1, uint64_t arg2,
                         uint64_t arg3, uint64_t arg4, uint64_t arg5);

/* Zeiger-Validierung fuer Ring-3-Syscall-Argumente (siehe syscall.c
 * fuer die volle Begruendung — echter Ring 3 existiert seit Phase 5,
 * diese Pruefung fehlte bisher trotz fertiger
 * userspace_validate_pointer()-Funktion). Von syscall.c UND
 * syscall_gui.c genutzt, deshalb hier statt in syscall.c allein
 * deklariert. schreibend=1, wenn der KERNEL in den Puffer schreibt
 * (z.B. ein Ausgabe-Parameter), 0 wenn der Kernel nur liest. */
int puffer_gueltig(const void* ptr, uint64_t len, int schreibend);

/* Fuer nullterminierte Strings (Titel, Pfade, Texte) — Laenge vorher
 * unbekannt, deshalb byteweise Pruefung bis zum Nullterminator oder
 * maximal max_len Byte. */
int string_gueltig(const char* text, uint64_t max_len);

#endif /* SYSCALL_H */
