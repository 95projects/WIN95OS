/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ELF_H
#define ELF_H

#include <stdint.h>

/*
 * ELF64 Loader
 *
 * Lädt ELF-Binaries von der Festplatte in einen neuen
 * User-Space-Adressraum und startet sie als Prozess.
 *
 * Unterstützt:
 * - ELF64 statisch gelinkte Executables
 * - PT_LOAD Segmente (.text, .data, .bss)
 * - Korrektes Mapping mit Berechtigungen (R/W/X)
 */

/* ELF64 Header */
struct elf64_header {
    uint8_t  e_ident[16];     /* Magic: 0x7F 'E' 'L' 'F' */
    uint16_t e_type;           /* 2 = ET_EXEC */
    uint16_t e_machine;        /* 0x3E = EM_X86_64 */
    uint32_t e_version;
    uint64_t e_entry;          /* Entry Point */
    uint64_t e_phoff;          /* Program Header Offset */
    uint64_t e_shoff;          /* Section Header Offset */
    uint32_t e_flags;
    uint16_t e_ehsize;         /* ELF Header Size */
    uint16_t e_phentsize;      /* Program Header Entry Size */
    uint16_t e_phnum;          /* Anzahl Program Headers */
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} __attribute__((packed));

/* Program Header */
struct elf64_phdr {
    uint32_t p_type;           /* 1 = PT_LOAD */
    uint32_t p_flags;          /* PF_X=1, PF_W=2, PF_R=4 */
    uint64_t p_offset;         /* Offset in der Datei */
    uint64_t p_vaddr;          /* Virtuelle Adresse */
    uint64_t p_paddr;          /* Physische Adresse (ignoriert) */
    uint64_t p_filesz;         /* Größe in der Datei */
    uint64_t p_memsz;          /* Größe im Speicher (>= filesz, Rest = BSS) */
    uint64_t p_align;          /* Alignment */
} __attribute__((packed));

/* ELF Konstanten */
#define ELF_MAGIC       0x464C457F  /* "\x7FELF" */
#define ET_EXEC         2
#define EM_X86_64       0x3E
#define PT_LOAD         1
#define PF_X            1
#define PF_W            2
#define PF_R            4

/*
 * ELF-Datei laden und als User-Prozess starten.
 * Gibt die Task-ID zurück (-1 bei Fehler).
 *
 * path: Pfad zur ELF-Datei (z.B. "C:\PROGRAMME\HELLO.ELF")
 * name: Prozessname für den Task-Manager
 */
/* Fehlercodes von elf_load_and_run().
 * Damit kann der Aufrufer sagen, WAS schiefging — statt nur
 * "Fehler beim Starten". */
int elf_task_starten(const char* name, const char* path, uint64_t entry, uint64_t user_stack, uint64_t* pml4, void* linux_proz);   /* gemeinsamer Teil: Task + Rechte (auch Linux-Laufzeit) */
#define ELF_ERR_NOT_FOUND   -1   /* Datei existiert nicht */
#define ELF_ERR_TOO_SHORT   -2   /* Datei zu klein fuer einen Header */
#define ELF_ERR_INVALID     -3   /* kein gueltiges ELF64 */
#define ELF_ERR_NO_MEMORY   -4   /* kein Speicher fuer den Adressraum */
#define ELF_ERR_LOAD        -5   /* Segmente liessen sich nicht laden */
#define ELF_ERR_ABGESICHERT -6   /* Abgesicherter/Offline-Modus: keine ELFs erlaubt
                                  * (siehe programm_run_elf() in programme.c, Bootmanager-
                                  * Schritt 5, BOOTMANAGER_STATUS.md) */

#define ELF_ERR_RICHTLINIE  -8   /* durch eine Gruppenrichtlinie gesperrt (richtlinien.h) */
#define ELF_ERR_PE32        -9   /* 32-Bit-Windows-Programm (PE32): die Windows-Schicht fuehrt nur x64-Programme aus */
#define ELF_ERR_PE_ANDERS   -10  /* Windows-Datei, die sich nicht starten laesst (DLL, andere Architektur, Teilsystem) */
#define ELF_ERR_WINDOWS     -11  /* Windows-Programm (PE) liess sich nicht laden / ist beschaedigt */
#define ELF_ERR_ZU_GROSS    -13  /* Code und feste Daten passen nicht in das Programmfenster 0x400000..0x5FFFFF */
#define ELF_ERR_DOTNET      -12  /* .NET-Programm (apphost), die .NET-Laufzeit ist nicht installiert */
#define ELF_ERR_TASK        -7   /* Task-Erstellung fehlgeschlagen (kein freier Slot / kein Kernel-Speicher) */

int elf_load_and_run(const char* path, const char* name);
/* Wie elf_load_and_run(), aber das ELF liegt im Speicher (fest einkompiliertes Programm). path ist nur die
 * Bezeichnung (kein echter Pfad); Rechte wie bei einem Programm von C:\ (nicht eingeschraenkt). */
int elf_load_and_run_speicher(const void* daten, uint64_t laenge, const char* path, const char* name, const char* arg);

/* Startargument (z.B. der Pfad der Datei, die per Doppelklick geoeffnet wurde).
 * elf_load_and_run_arg() startet wie elf_load_and_run(), das Programm holt den
 * Text per start_arg() (SYS_GET_ARG). Ohne Argument ist er leer. */
int elf_load_and_run_arg(const char* path, const char* name, const char* arg);
int elf_start_arg_holen(int task_id, char* out, int max);

/* Klartext zum Fehlercode (Design-Regel 5: sagen, WAS passiert ist). */
const char* elf_fehlertext(int code);

/*
 * ELF-Header validieren.
 * Gibt 0 zurück wenn gültig.
 */
int elf_validate(const struct elf64_header* header);

#endif /* ELF_H */
