/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "rechte.h"
#include "syscall.h"
#include "task.h"
#include "vfs.h"
#include "timer.h"
#include "console.h"
#include "userspace.h"
#include "string.h"
#include "smp_lock.h"

/*
 * Syscall-Handler
 *
 * Wird von der syscall_entry ASM-Routine aufgerufen.
 * Dispatcht basierend auf der Syscall-Nummer an die
 * entsprechende Kernel-Funktion.
 */

/* MSR-Nummern für SYSCALL/SYSRET */
#define MSR_STAR    0xC0000081
#define MSR_LSTAR   0xC0000082
#define MSR_SFMASK  0xC0000084

/* MSR schreiben */
static inline void wrmsr(uint32_t msr, uint64_t value) {
    uint32_t low = value & 0xFFFFFFFF;
    uint32_t high = value >> 32;
    __asm__ volatile("wrmsr" : : "c"(msr), "a"(low), "d"(high));
}

/* Extern: ASM Syscall Entry Point */
extern void syscall_entry(void);

void syscall_init(void) {
    /*
     * STAR MSR (0xC0000081):
     *   Bits 47:32 = Kernel CS (für SYSCALL)
     *   Bits 63:48 = User CS (für SYSRET)
     *
     * Bei SYSCALL: CS = STAR[47:32], SS = STAR[47:32] + 8
     * Bei SYSRET:  CS = STAR[63:48] + 16, SS = STAR[63:48] + 8
     *
     * Unsere GDT:
     *   0x08 = Kernel Code
     *   0x10 = Kernel Data
     *   0x18 = User Code   (DPL 3)
     *   0x20 = User Data   (DPL 3)
     *
     * STAR = (User_CS_Base << 48) | (Kernel_CS << 32)
     * User_CS_Base = 0x18 - 16 = 0x08?
     * Nein: SYSRET setzt CS = STAR[63:48] + 16
     * Also: STAR[63:48] = 0x18 - 16 = 0x08 → CS = 0x18 ✓
     * Aber: SYSRET 64-Bit setzt CS = STAR[63:48] + 16 (in 64-Bit Modus)
     *
     * Vereinfacht: Kernel CS = 0x08, User Basis = 0x10
     * → SYSRET: CS = 0x10 + 16 = 0x20... nein.
     *
     * Korrekt für 64-Bit SYSRET:
     *   CS = STAR[63:48] + 16 | 3 (Ring 3)
     *   SS = STAR[63:48] + 8  | 3
     * Also STAR[63:48] muss so sein dass +16 = User Code Selector
     * User Code = 0x18 → STAR[63:48] = 0x18 - 16 = 0x08
     * Aber dann SS = 0x08 + 8 = 0x10 = Kernel Data... falsch.
     *
     * GDT-Reihenfolge für SYSRET anpassen:
     * Die GDT muss so aufgebaut sein:
     *   STAR[63:48] + 8  = User Data (SS)
     *   STAR[63:48] + 16 = User Code (CS)
     * Unsere GDT hat:
     *   0x18 = User Code
     *   0x20 = User Data
     * → Das passt nicht. Wir müssen User Data VOR User Code haben:
     *   0x18 = User Data
     *   0x20 = User Code
     * → STAR[63:48] = 0x10
     * → SS = 0x10 + 8 = 0x18 = User Data ✓
     * → CS = 0x10 + 16 = 0x20 = User Code ✓
     *
     * ACHTUNG: GDT muss angepasst werden! Für Phase 4 nutzen wir
     * vorerst INT 0x80 statt SYSCALL, weil das GDT-unabhängig ist.
     */

    /*
     * Phase 4 Lösung: Software-Interrupt (INT 0x80)
     * Einfacher und funktioniert mit jeder GDT-Reihenfolge.
     * SYSCALL/SYSRET kommt in Phase 5.
     */

    /* Wir registrieren ISR 0x80 als Syscall-Handler in der IDT.
     * Das passiert in idt.c — hier nur die Kennzeichnung. */
}

/*
 * Zeiger-Validierung fuer Syscall-Argumente aus Ring 3 (siehe
 * elf.c fuer den echten Ring-3-Uebergang — der existiert bereits
 * seit Phase 5, NUR diese Pruefung fehlte bisher trotz fertiger
 * userspace_validate_pointer()-Funktion). Ohne das koennte ein
 * fehlerhaftes oder boeswilliges Ring-3-Programm eine Kernel-Adresse
 * als Puffer angeben, und der Kernel wuerde anstandslos hindurch-
 * lesen/-schreiben — der Ring-Wechsel allein schuetzt davor nicht,
 * nur eine echte Pruefung der uebergebenen Adressen tut das.
 *
 * task_current()->cr3 ist bei Ring-0-Tasks (z.B. Task 0, der Kernel
 * selbst) das GETEILTE Kernel-PML4 — dort haben Kernel-Seiten nie
 * PAGE_USER gesetzt, die Pruefung schlaegt dann automatisch fehl.
 * Das ist beabsichtigt: dieser Syscall-Weg (INT 0x80) ist fuer
 * Ring-3-Programme gedacht, nicht fuer interne Kernel-Aufrufe (die * die eigentlichen vfs_-/console_-Funktionen direkt aufrufen
 * koennen, ohne den Umweg ueber Syscall-Nummern).
 */
int puffer_gueltig(const void* ptr, uint64_t len, int schreibend) {
    if (len == 0) return 1;
    struct task* t = task_current();
    if (!t || !t->cr3) return 0;
    uint64_t* pml4 = (uint64_t*)(uintptr_t)t->cr3;
    return userspace_validate_pointer(pml4, (uint64_t)(uintptr_t)ptr, len, schreibend);
}

/* Fuer nullterminierte Strings (Laenge vorher unbekannt) — prueft
 * byteweise bis zum Nullterminator, MAX max_len Byte weit, und
 * bricht sofort ab (statt vorab die volle Puffergroesse zu
 * verlangen), sobald ein nicht zugreifbares Byte auftaucht —
 * vermeidet, kuerzere, aber gueltige Strings faelschlich abzulehnen,
 * nur weil dahinter ungemappter Speicher folgt. */
int string_gueltig(const char* text, uint64_t max_len) {
    struct task* t = task_current();
    if (!t || !t->cr3) return 0;
    uint64_t* pml4 = (uint64_t*)(uintptr_t)t->cr3;

    for (uint64_t i = 0; i < max_len; i++) {
        if (!userspace_validate_pointer(pml4, (uint64_t)(uintptr_t)text + i, 1, 0)) return 0;
        if (text[i] == 0) return 1;
    }
    return 0;   /* kein Nullterminator innerhalb des zulaessigen Bereichs gefunden */
}

/*
 * Zentraler Syscall-Dispatcher — Minimal-SMP-Erweiterung (Schritt B,
 * siehe SMP_STATUS.md): der eigentliche Dispatch wurde in eine
 * interne Funktion mit EINEM einzigen Rueckgabepunkt verschoben, weil
 * die allgemeine Kernel-Sperre (smp_lock.h) sonst an 18 verstreuten
 * return-Stellen einzeln geloest werden muesste — jede vergessene
 * Stelle waere ein Deadlock. syscall_handler() selbst haelt die
 * Sperre fuer die GESAMTE Dauer des Syscalls.
 *
 * SYS_EXIT ist der Sonderfall: task_exit() kehrt nie hierher zurueck
 * (siehe Kommentar dort), der Aufruf "verschwindet" stattdessen in
 * einem Kontextwechsel. Das ist kein Problem fuer die Sperre —
 * task_entry_trampolin() in task.c loest sie fuer die NEU
 * gestartete Task, genau wie es schon fuer die scheduler-interne
 * schedule_laeuft-Sperre der Fall war. task_schedule() selbst wird
 * NICHT angefasst: es setzt voraus, dass der Aufrufer (hier oder der
 * Timer-IRQ in idt.c) die allgemeine Sperre bereits haelt.
 */
/* Rechte installierter Programme: Pfadzugriff (rechte.h) */
static int datei_erlaubt(const char* pfad) {
    struct task* t = task_current();
    return !t || elf_pfad_erlaubt(t->id, pfad);
}

#define SYS_DATEI_STUECK (16u * 1024)   /* Datei-Syscalls arbeiten hoechstens so viel am Stueck unter der Kernel-Sperre */

static uint64_t syscall_handler_intern(uint64_t num, uint64_t arg1, uint64_t arg2,
                                       uint64_t arg3, uint64_t arg4, uint64_t arg5) {
    switch (num) {

        case SYS_EXIT:
            task_exit();
            return 0;  /* Wird nie erreicht */

        case SYS_WRITE: {
            int fd = (int)arg1;
            const void* buf = (const void*)arg2;
            uint64_t count = arg3;

            if (!puffer_gueltig(buf, count, 0)) return (uint64_t)-1;

            if (fd == 1) {
                /* stdout → Konsole */
                const char* str = (const char*)buf;
                for (uint64_t i = 0; i < count; i++) {
                    console_putchar(str[i]);
                }
                return count;
            }

            /* Grosse Schreibvorgaenge in Stuecken: die globale Kernel-Sperre wird zwischen den Stuecken freigegeben,
             * sonst steht die GUI (Hauptschleife auf dem BSP) waehrend des ganzen Schreibens still -- auf echter Hardware
             * (USB-Stick, jeder Sektor einzeln) viele Sekunden, z.B. beim MiniC-Kompilieren (110-KB-ELF). */
            {
                const uint8_t* q = (const uint8_t*)buf;
                uint64_t fertig = 0;
                while (fertig < count) {
                    uint64_t n = count - fertig;
                    if (n > SYS_DATEI_STUECK) n = SYS_DATEI_STUECK;
                    int r = vfs_write(fd, q + fertig, (size_t)n);
                    if (r < 0) return fertig ? fertig : (uint64_t)-1;
                    fertig += (uint64_t)r;
                    if ((uint64_t)r < n) break;
                    if (fertig < count) {
                        int lt = kernel_lock_ganz_freigeben();
                        task_yield();
                        kernel_lock_wieder_holen(lt);
                    }
                }
                return fertig;
            }
        }

        case SYS_READ: {
            int fd = (int)arg1;
            void* buf = (void*)arg2;
            uint64_t count = arg3;
            if (!puffer_gueltig(buf, count, 1)) return (uint64_t)-1;
            /* Siehe SYS_WRITE: grosse Lesevorgaenge in Stuecken, Sperre dazwischen freigeben. */
            {
                uint8_t* q = (uint8_t*)buf;
                uint64_t fertig = 0;
                while (fertig < count) {
                    uint64_t n = count - fertig;
                    if (n > SYS_DATEI_STUECK) n = SYS_DATEI_STUECK;
                    int r = vfs_read(fd, q + fertig, (size_t)n);
                    if (r < 0) return fertig ? fertig : (uint64_t)-1;
                    fertig += (uint64_t)r;
                    if ((uint64_t)r < n) break;
                    if (fertig < count) {
                        int lt = kernel_lock_ganz_freigeben();
                        task_yield();
                        kernel_lock_wieder_holen(lt);
                    }
                }
                return fertig;
            }
        }

        case SYS_OPEN: {
            const char* path = (const char*)arg1;
            if (!string_gueltig(path, VFS_MAX_PATH)) return (uint64_t)-1;
            if (!datei_erlaubt(path)) return (uint64_t)-1;
            return (uint64_t)vfs_open(path);
        }

        case SYS_CLOSE: {
            int fd = (int)arg1;
            vfs_close(fd);
            return 0;
        }

        case SYS_YIELD: {
            int lt = kernel_lock_ganz_freigeben();
            task_yield();
            kernel_lock_wieder_holen(lt);
            return 0;
        }

        case SYS_GETPID:
            return (uint64_t)task_current_id();

        case SYS_SLEEP: {
            /* Nicht timer_sleep_ms(): das schlaeft per hlt, aber im Syscall
             * sind Interrupts aus -> der Kern wachte nie wieder auf (kein
             * Programm hatte sys_sleep bisher benutzt). Stattdessen die
             * CPU abgeben, bis die Zeit um ist (10 ms = 1 Tick, 100 Hz). */
            uint64_t ms = arg1;
            uint64_t ticks = (ms + 9) / 10;
            uint64_t start = timer_get_ticks();
            /* SMP-Phase 3: schlafen mit Zeitlimit statt zu pollen (Kanal = die eigene Task, es weckt sie niemand ausser dem Ablauf der Zeit). */
            for (;;) {
                uint64_t jetzt = timer_get_ticks();
                if (jetzt - start >= ticks) break;
                task_warten_anmelden(task_current(), ticks - (jetzt - start));
                task_warten_schlafen();
            }
            return 0;
        }

        case SYS_MKDIR: {
            const char* path = (const char*)arg1;
            if (!string_gueltig(path, VFS_MAX_PATH)) return (uint64_t)-1;
            if (!datei_erlaubt(path)) return (uint64_t)-1;
            return (uint64_t)vfs_mkdir(path);
        }

        case SYS_OPENDIR: {
            const char* path = (const char*)arg1;
            if (!string_gueltig(path, VFS_MAX_PATH)) return (uint64_t)-1;
            if (!datei_erlaubt(path)) return (uint64_t)-1;
            return (uint64_t)vfs_opendir(path);
        }

        case SYS_READDIR: {
            int dh = (int)arg1;
            void* entry = (void*)arg2;
            if (!puffer_gueltig(entry, VFS_DIRENT_BENUTZER, 1)) return (uint64_t)-1;
            struct vfs_dirent k;
            int r = vfs_readdir(dh, &k);
            if (r == 0) memcpy(entry, &k, VFS_DIRENT_BENUTZER);   /* fester Aufbau fuer Programme */
            return (uint64_t)r;
        }

        case SYS_CLOSEDIR: {
            int dh = (int)arg1;
            vfs_closedir(dh);
            return 0;
        }

        case SYS_STAT: {
            const char* path = (const char*)arg1;
            void* entry = (void*)arg2;
            if (!string_gueltig(path, VFS_MAX_PATH)) return (uint64_t)-1;
            if (!puffer_gueltig(entry, VFS_DIRENT_BENUTZER, 1)) return (uint64_t)-1;
            if (!datei_erlaubt(path)) return (uint64_t)-1;
            struct vfs_dirent k;
            int r = vfs_stat(path, &k);
            if (r == 0) memcpy(entry, &k, VFS_DIRENT_BENUTZER);
            return (uint64_t)r;
        }

        case SYS_SEEK: {
            int fd = (int)arg1;
            int whence = (int)arg3;
            if (whence & 0x100) {   /* Nov 2026 (file_seek64): 64-Bit-Position, Rueckgabe = neue Position oder -1 */
                if (vfs_seek(fd, (int64_t)arg2, whence & 0xFF) < 0) return (uint64_t)-1;
                return (uint64_t)vfs_tell(fd);
            }
            int64_t offset = (int64_t)(int32_t)arg2;   /* Programm-ABI: 32 Bit mit Vorzeichen */
            return (uint64_t)vfs_seek(fd, offset, whence);
        }

        case SYS_UNLINK: {
            const char* path = (const char*)arg1;
            if (!string_gueltig(path, VFS_MAX_PATH)) return (uint64_t)-1;
            if (!datei_erlaubt(path)) return (uint64_t)-1;
            return (uint64_t)vfs_delete(path);
        }

        case SYS_CREATE: {
            const char* path = (const char*)arg1;
            if (!string_gueltig(path, VFS_MAX_PATH)) return (uint64_t)-1;
            if (!datei_erlaubt(path)) return (uint64_t)-1;
            return (uint64_t)vfs_create(path);
        }

        default:
            /* GUI-Syscalls (100+) an den GUI-Handler weiterleiten */
            if (num >= 100) {
                extern uint64_t syscall_gui_handler(uint64_t, uint64_t,
                    uint64_t, uint64_t, uint64_t, uint64_t);
                return syscall_gui_handler(num, arg1, arg2, arg3, arg4, arg5);
            }
            return (uint64_t)-1;
    }
}

volatile uint64_t g_letzter_syscall[16];

uint64_t syscall_handler(uint64_t num, uint64_t arg1, uint64_t arg2,
                         uint64_t arg3, uint64_t arg4, uint64_t arg5) {
    g_letzter_syscall[smp_eigener_kern_index() & 15] = num;
    kernel_lock();
    uint64_t ergebnis = syscall_handler_intern(num, arg1, arg2, arg3, arg4, arg5);
    /* Wird bei SYS_EXIT NICHT erreicht (siehe Kommentar oben an
     * syscall_handler_intern) — das ist korrekt so, kein Fehler. */
    kernel_unlock();
    return ergebnis;
}
