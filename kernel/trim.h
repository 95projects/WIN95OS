/* SPDX-License-Identifier: MPL-2.0 */
/* Copyright (c) 2026 Quadrat */
#ifndef TRIM_H
#define TRIM_H
#include <stdint.h>
/* Ein Bereich, der dem Laufwerk als "nicht mehr belegt" gemeldet wird (TRIM / Deallocate).
 * Einheiten je nach Schicht: ata_trim() = 512-Byte-Sektoren, ahci_trim()/nvme_trim() = echte Sektoren des Geraets. */
struct trim_bereich { uint64_t lba; uint64_t anzahl; };
#endif
