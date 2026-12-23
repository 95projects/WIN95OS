/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef FRAMEBUFFER_USER_H
#define FRAMEBUFFER_USER_H

/*
 * Framebuffer-Kompatibilitätsschicht für Userspace (Ring 3)
 *
 * Stellt dieselben Funktionsnamen bereit wie kernel/framebuffer.h —
 * intern aber ueber die gfx_*-Syscalls umgesetzt, statt direkt in
 * den Framebuffer zu schreiben (der ist im Adressraum eines Ring-3-
 * Prozesses gar nicht gemappt).
 *
 * Zweck: kernel/widgets.c und kernel/font.c koennen dadurch UNVER-
 * AENDERT auch in Userspace-Programme (.ELF, z.B. Minesweeper,
 * Solitaire) mitkompiliert werden — dieselben wg_knopf()/wg_liste()/
 * usw. wie im Kernel, ganz ohne Handzeichnen wie in rechner.c.
 *
 * Vorher muss EINMAL bekannt sein, in welches Fenster gezeichnet
 * wird — anders als im Kernel (ein globaler Framebuffer) braucht
 * jeder gfx_*-Syscall eine win_id. wg_fenster_setzen() setzt das;
 * typischerweise einmal zu Beginn der eigenen Paint-Funktion.
 */

void wg_fenster_setzen(int win_id);

#endif /* FRAMEBUFFER_USER_H */
