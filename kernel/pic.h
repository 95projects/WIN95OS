/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PIC_H
#define PIC_H

#include <stdint.h>

void pic_init(void);
void pic_unmask(uint8_t irq);
void pic_mask(uint8_t irq);
void pic_send_eoi(uint8_t irq);

void pic_s3_sichern(void);
void pic_s3_wiederherstellen(void);

#endif /* PIC_H */
