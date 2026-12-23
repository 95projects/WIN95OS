/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AC97_H
#define AC97_H

/*
 * Win95OS — AC'97-Audiotreiber (Phase 10a)
 *
 * NICHT im urspruenglichen PHASE10_PLAN.md vorgesehen — der Plan
 * entscheidet sich dort explizit gegen AC'97 ("waere ein Umweg ohne
 * Ziel", da auf modernen Boards nicht mehr vorhanden). Auf
 * ausdruecklichen Nutzerwunsch trotzdem zusaetzlich gebaut, VOR dem
 * eigentlich geplanten HDA-Treiber: AC'97 ist in QEMU sehr gut
 * emulierbar (`-device ac97`) und liefert damit einen frueh
 * testbaren Weg durch die gemeinsame audio.c/wav.c-Schicht, bevor der
 * deutlich aufwendigere HDA-Codec-Graph (siehe hda.c) steht. Auf
 * echter, aktueller Hardware wird i.d.R. NICHT AC'97, sondern HDA
 * gefunden — audio.c bevorzugt HDA automatisch, falls beides da ist
 * (siehe audio_backend_registrieren()).
 *
 * Ehrlich offen: fester 16-Bit-Stereo/Mono-Pfad, kein Mikrofon-Pfad
 * (nur PCM-Out-Box angesprochen, nicht PCM-In/Mic-In), keine
 * Ueberpruefung mit echter AC'97-Hardware (nur in QEMU getestet).
 */

int ac97_init(void);

#endif /* AC97_H */
