/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CRC32_H
#define CRC32_H

#include <stdint.h>

/*
 * CRC32 (IEEE 802.3 / zlib-kompatibel, Polynom 0xEDB88320, reflektiert)
 *
 * Aus Phase 8.5 (Update & Integritaetspruefung) vorgezogen, weil
 * Phase 8.6 (eigene Treiber, siehe PHASE8_6_PLAN.md Abschnitt 4) sie
 * schon jetzt fuer die Treiberdatei-Pruefsumme braucht — Phase 8.5
 * selbst steht bisher nur als Plandokument, nicht als Code. Bewusst
 * EIN gemeinsames Prüfsummenformat statt zwei getrennter Erfindungen.
 */

uint32_t crc32_berechnen(const void* daten, uint32_t laenge);
/* Fortlaufend (zlib-crc32-Art): crc = crc32_weiter(0, ...) fuer den ersten Block, danach den Rueckgabewert weiterreichen; Ergebnis = crc32_berechnen ueber alles. */
uint32_t crc32_weiter(uint32_t crc, const void* daten, uint32_t laenge);

#endif /* CRC32_H */
