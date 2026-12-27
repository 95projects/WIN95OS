/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer userlib/zeitmesser_kern.h gegen die Zeitzonendaten des Bau-Rechners:
 *   gcc -O2 -Iuserlib tools/zeitmesser_test.c -o /tmp/zt && /tmp/zt */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "zeitmesser_kern.h"
int main(void) {
    static const char* tz[] = { "UTC", "Europe/London", "Europe/Berlin", "Europe/Athens", "Europe/Istanbul", "Europe/Moscow",
        "Asia/Dubai", "Asia/Kolkata", "Asia/Bangkok", "Asia/Shanghai", "Asia/Tokyo", "Australia/Sydney", "Pacific/Auckland",
        "Africa/Johannesburg", "America/Argentina/Buenos_Aires", "America/Sao_Paulo", "America/New_York", "America/Chicago",
        "America/Denver", "America/Los_Angeles", "Pacific/Honolulu" };
    _Static_assert(sizeof tz / sizeof *tz == sizeof zm_orte / sizeof *zm_orte, "Liste");
    long fehler = 0, n = 0;
    for (int i = 0; i < ZM_ORTE; i++) {
        setenv("TZ", tz[i], 1); tzset();
        for (time_t t = zm_tage(2026, 1, 1) * 86400LL; t < zm_tage(2032, 1, 1) * 86400LL; t += 1800, n++) {
            struct tm tm; localtime_r(&t, &tm);
            if (tm.tm_gmtoff / 60 != zm_versatz(&zm_orte[i], t)) { if (!fehler++) printf("erster Fehler: %s bei %ld\n", tz[i], (long)t); }
        }
    }
    const struct { const char* s; long r; } d[] = { {"5",300}, {"2:30",150}, {"1:00:00",3600}, {"0",0}, {"1:60",0}, {"a",0}, {"",0}, {":5",0}, {"5:",0} };
    for (unsigned i = 0; i < sizeof d / sizeof *d; i++) if (zm_dauer(d[i].s) != d[i].r) { printf("Dauer '%s'\n", d[i].s); fehler++; }
    if (zm_uhrzeit("7:05") != 425 || zm_uhrzeit("23:59") != 1439 || zm_uhrzeit("24:00") != -1 || zm_uhrzeit("7:5") != -1) { printf("Uhrzeit\n"); fehler++; }
    printf("%ld Zeitpunkte geprueft, %ld Fehler\n", n, fehler);
    return fehler != 0;
}
