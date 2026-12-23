/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: KUSER_SHARED_DATA bei 0x7FFE0000 (Nov 2026).
 *
 * Windows blendet in jeden Prozess eine schreibgeschuetzte Seite mit Uhr und Systemdaten ein. Programme lesen sie direkt,
 * ohne Systemaufruf: die Go-Laufzeit (nanotime: InterruptTime @0x08), GetTickCount-Inline-Fassungen (TickCount @0x320),
 * MSVC-Code fuer die Windows-Version (@0x26C/0x270). Ohne die Seite stuerzte jedes Go-Programm beim Start ab
 * (Zugriffsverletzung bei 0x7FFE0008).
 *
 * Eine physische Seite fuer alle Windows-Prozesse (PAGE_GEMEINSAM: wird mit dem Adressraum nicht freigegeben), der
 * Zeitgeber-Interrupt (timer.c, 100 Hz) schreibt die Zeiten. KSYSTEM_TIME wird in der Reihenfolge High2, Low, High1
 * geschrieben, wie Windows es tut; Leser vergleichen High1 und High2.
 */
#include <stdint.h>
#include "windows_abi.h"
#include "pmm.h"
#include "string.h"
#include "timer.h"
#include "userspace.h"

#define KUSER_VA 0x7FFE0000ULL
extern uint64_t rtc_epoch(void);

static volatile uint8_t* g_ku = 0;
static uint64_t g_ku_basis = 0;   /* FILETIME beim Tick 0 */

static void ksystem_time(volatile uint8_t* p, uint64_t v) {
    *(volatile uint32_t*)(p + 8) = (uint32_t)(v >> 32);   /* High2Time */
    *(volatile uint32_t*)(p + 0) = (uint32_t)v;           /* LowPart */
    *(volatile uint32_t*)(p + 4) = (uint32_t)(v >> 32);   /* High1Time */
}

void w_kuser_tick(uint64_t ticks) {
    volatile uint8_t* k = g_ku;
    if (!k) return;
    uint64_t t100 = ticks * 100000ULL;                    /* 10 ms je Tick in 100-ns-Einheiten */
    ksystem_time(k + 0x08, t100);                          /* InterruptTime */
    ksystem_time(k + 0x14, g_ku_basis + t100);             /* SystemTime (UTC) */
    *(volatile uint32_t*)(k + 0x00) = (uint32_t)ticks;     /* TickCountLowDeprecated */
    ksystem_time(k + 0x320, ticks);                        /* TickCount (TickCountQuad) */
}

static uint64_t kuser_seite(void) {
    if (g_ku) return (uint64_t)(uintptr_t)g_ku;
    uint8_t* s = (uint8_t*)pmm_alloc_page();
    if (!s) return 0;
    memset(s, 0, 4096);
    *(uint32_t*)(s + 0x04) = 10u << 24;                    /* TickCountMultiplier: TickCount * 10 = ms */
    { static const char wurzel[] = "C:\\Windows"; for (int i = 0; wurzel[i]; i++) ((uint16_t*)(s + 0x30))[i] = (uint8_t)wurzel[i]; }   /* NtSystemRoot */
    *(uint32_t*)(s + 0x260) = 19045;                       /* NtBuildNumber */
    *(uint32_t*)(s + 0x264) = 1;                           /* NtProductType: Arbeitsplatz */
    *(uint8_t*)(s + 0x268) = 1;                            /* ProductTypeIsValid */
    *(uint32_t*)(s + 0x26C) = 10;                          /* NtMajorVersion */
    *(uint32_t*)(s + 0x270) = 0;                           /* NtMinorVersion */
    { static const uint8_t pf[] = { 6, 10, 12, 13, 14 };   /* ProcessorFeatures @0x274: SSE, SSE2, NX, SSE3, CMPXCHG16B */
      for (unsigned i = 0; i < sizeof pf; i++) s[0x274 + pf[i]] = 1; }
    g_ku_basis = (rtc_epoch() + 11644473600ULL) * 10000000ULL - timer_get_ticks() * 100000ULL;
    g_ku = s;
    w_kuser_tick(timer_get_ticks());
    return (uint64_t)(uintptr_t)s;
}

/* Beim Anlegen eines Windows-Prozesses: Seite schreibgeschuetzt einblenden (0 = ok) */
int w_kuser_einblenden(struct w_proz* w) {
    uint64_t ph = kuser_seite();
    if (!ph) return -1;
    if (userspace_virt_to_phys(w->pml4, KUSER_VA)) return 0;
    userspace_map_page(w->pml4, KUSER_VA, ph, PAGE_USER | PAGE_NX | PAGE_GEMEINSAM);
    return 0;
}
