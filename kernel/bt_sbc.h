/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_SBC_H
#define BT_SBC_H

#include <stdint.h>

/*
 * SBC-Kodierer (Bluetooth-Standardcodec fuer A2DP), nur ganzzahlig (der Kern rechnet ohne Gleitkomma).
 * Feste Form: 16 Bloecke, 8 Teilbaender, Zuteilung "Loudness", Stereo oder Joint-Stereo, 44,1 oder 48 kHz.
 */
#define BT_SBC_BLOECKE   16
#define BT_SBC_BAENDER   8
#define BT_SBC_FRAME_PCM (BT_SBC_BLOECKE * BT_SBC_BAENDER)    /* Abtastwerte je Kanal pro Frame (128) */

struct bt_sbc {
    uint8_t  freq;          /* 0 = 16, 1 = 32, 2 = 44,1, 3 = 48 kHz (wie im SBC-Kopf) */
    uint8_t  joint;         /* 1 = Joint-Stereo, 0 = Stereo */
    uint8_t  bitpool;
    int32_t  x[2][80];      /* Analyse-Verlauf je Kanal */
};

void bt_sbc_init(struct bt_sbc* e, int freq, int joint, int bitpool);
int  bt_sbc_frame_laenge(const struct bt_sbc* e);
/* Kodiert 128 Stereo-Abtastwerte (L,R verschraenkt, 256 int16) zu einem Frame; liefert die Laenge in Bytes. */
int  bt_sbc_kodieren(struct bt_sbc* e, const int16_t* pcm, uint8_t* aus);

#endif
