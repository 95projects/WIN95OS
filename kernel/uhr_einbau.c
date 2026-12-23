/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* uhr_einbau.c — das Programm Uhr liegt fest in KERNEL.BIN (wie Telefon, siehe telefon_einbau.c). */
#include <stdint.h>
#include "uhr_einbau.h"
#include "elf.h"
#include "task.h"
#include "wm.h"

extern const uint8_t uhr_elf_start[];
extern const uint8_t uhr_elf_ende[];
extern void programm_hinweis_open(const char*, const char*, const char*, const char*);

static int uhr_task = -1;

int uhr_programm_starten(void) {
    if (uhr_task >= 0) {
        struct task* t = task_get_by_index(uhr_task);
        if (t && t->state != TASK_STATE_FREE && t->state != TASK_STATE_ZOMBIE) {
            int w = wm_fenster_der_task(uhr_task);
            if (w >= 0) { wm_focus_window(w); return 0; }
        }
        uhr_task = -1;
    }
    int r = elf_load_and_run_speicher(uhr_elf_start, (uint64_t)(uhr_elf_ende - uhr_elf_start), "C:\\UHR.ELF", "Uhr", 0);
    if (r < 0) return r;
    uhr_task = r;
    return 0;
}

void programm_uhr_open(void) {
    int r = uhr_programm_starten();
    if (r < 0) programm_hinweis_open("Uhr", "Das Programm liess sich nicht starten.", elf_fehlertext(r), "");
}
