/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef RTC_H
#define RTC_H

#include <stdint.h>

/*
 * RTC — Real Time Clock
 *
 * Liest die aktuelle Uhrzeit aus dem CMOS-Chip (MC146818).
 * Ports: 0x70 (Index), 0x71 (Data)
 */

struct rtc_time {
    uint8_t seconds;
    uint8_t minutes;
    uint8_t hours;
    uint8_t day;
    uint8_t month;
    uint16_t year;
};

void rtc_read(struct rtc_time* time);

/* Uhrzeit/Datum stellen (Phase 6, Schritt 15). Gibt 0 bei Erfolg
 * zurueck, -1 bei offensichtlich unsinnigen Werten. */
int rtc_write(const struct rtc_time* time);

#endif /* RTC_H */
