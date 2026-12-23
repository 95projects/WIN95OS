/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * telefon_einbau.c — das Programm Telefon liegt fest in KERNEL.BIN (kernel/telefon_blob.asm bindet build/telefon.elf ein).
 * Es steht damit nicht unter C:\Programme oder C:\Pakete, taucht nicht unter "Portable" / "Installierte Programme" auf
 * und laeuft wie ein Programm von C:\ (nicht eingeschraenkt, darf die Mobilfunk-Syscalls benutzen).
 * Der ELF-Lader ist derselbe wie fuer Dateien (kernel/elf.c, elf_load_and_run_speicher): nur die Quelle ist ein Speicherbereich.
 */
#include <stdint.h>
#include "telefon_einbau.h"
#include "elf.h"
#include "task.h"
#include "wm.h"

extern const uint8_t telefon_elf_start[];
extern const uint8_t telefon_elf_ende[];

static int telefon_task = -1;

static int telefon_lauf(const char* arg) {
    if (telefon_task >= 0) {
        struct task* t = task_get_by_index(telefon_task);
        if (t && t->state != TASK_STATE_FREE && t->state != TASK_STATE_ZOMBIE) {
            int w = wm_fenster_der_task(telefon_task);
            if (w >= 0) { wm_focus_window(w); return arg ? 1 : 0; }   /* 1: laeuft schon, die Datei konnte nicht uebergeben werden */
        }
        telefon_task = -1;
    }
    int r = elf_load_and_run_speicher(telefon_elf_start, (uint64_t)(telefon_elf_ende - telefon_elf_start), "C:\\TELEFON.ELF", "Telefon", arg);
    if (r < 0) return r;
    telefon_task = r;
    return 0;
}

int telefon_starten(void) { return telefon_lauf(0); }
int telefon_starten_datei(const char* pfad) { return telefon_lauf(pfad); }
