/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PE_ICON_H
#define PE_ICON_H

#include <stdint.h>

/*
 * Symbole aus Windows-Programmen (.EXE / .DLL): liest aus dem PE-Ressourcenverzeichnis das erste Symbol
 * (RT_GROUP_ICON -> RT_ICON, Bitmap-Format mit 1/4/8/24/32 Bit) und liefert es als 32x32- und 16x16-Bild.
 * Pixel: 0xAARRGGBB, Alpha 0 = durchsichtig. Ergebnisse (auch "kein Symbol") werden je Pfad gemerkt.
 * Auch PNG-Symbole (neuere 256x256-Symbole) und die Bilddatei aus Symbol= eines Pakets (PNG/BMP/JPEG/GIF, Dekoder des Browsers).
 * Reihenfolge: Symbol= im Paket, sonst Symbol in der .EXE; sonst bleibt das allgemeine Symbol.
 */
const uint32_t* pe_icon_32(const char* pfad);      /* 1024 Pixel oder 0 */
const uint32_t* pe_icon_16(const char* pfad);      /* 256 Pixel oder 0 */
int  pe_icon_ist_exe(const char* pfad);            /* kann ein eigenes Symbol haben: .EXE oder Programm eines installierten Pakets (nur Namenspruefung) */
void pe_icon_zeichnen(const uint32_t* px, int groesse, int32_t x, int32_t y);

#endif
