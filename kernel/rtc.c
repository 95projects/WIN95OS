/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "rtc.h"
#include "io.h"

/*
 * CMOS RTC Register:
 *   0x00 = Sekunden
 *   0x02 = Minuten
 *   0x04 = Stunden
 *   0x07 = Tag
 *   0x08 = Monat
 *   0x09 = Jahr (2-stellig)
 *   0x0A = Status Register A (Update in Progress)
 *   0x0B = Status Register B (Datenformat)
 *   0x32 = Jahrhundert (falls vorhanden)
 */

#define CMOS_INDEX 0x70
#define CMOS_DATA  0x71

static uint8_t cmos_read(uint8_t reg) {
    outb(CMOS_INDEX, reg);
    return inb(CMOS_DATA);
}

static void cmos_write(uint8_t reg, uint8_t value) {
    outb(CMOS_INDEX, reg);
    outb(CMOS_DATA, value);
}

/* BCD → Binär konvertieren */
static uint8_t bcd_to_bin(uint8_t bcd) {
    return (bcd >> 4) * 10 + (bcd & 0x0F);
}

/* Binär → BCD konvertieren (Umkehrung von bcd_to_bin) */
static uint8_t bin_to_bcd(uint8_t bin) {
    return (uint8_t)(((bin / 10) << 4) | (bin % 10));
}

/* Warten bis kein Update läuft */
static void rtc_wait_ready(void) {
    /* Bewusst NICHT unbegrenzt warten: auf manchen (v.a. virtuellen)
     * Maschinen bleibt das "Update in Progress"-Bit unter bestimmten
     * Bedingungen haengen, statt zuverlaessig zu wechseln — eine
     * unbegrenzte Schleife wuerde dann fuer immer haengen bleiben
     * (aufgefallen erst, als der neue TLS-Ersatz-Zufallsgenerator in
     * mbedtls_anbindung.c rtc_read() ploetzlich viel haeufiger als
     * bisher aufrief, siehe Chat-Verlauf). Nach einer grosszuegigen,
     * aber endlichen Anzahl Versuche einfach weitermachen — eine
     * eventuell inkonsistente Zeitablesung ist immer noch besser als
     * ein eingefrorenes System. */
    for (int versuch = 0; versuch < 100000; versuch++) {
        if (!(cmos_read(0x0A) & 0x80)) return;
    }
}

void rtc_read(struct rtc_time* time) {
    rtc_wait_ready();

    uint8_t seconds = cmos_read(0x00);
    uint8_t minutes = cmos_read(0x02);
    uint8_t hours   = cmos_read(0x04);
    uint8_t day     = cmos_read(0x07);
    uint8_t month   = cmos_read(0x08);
    uint8_t year    = cmos_read(0x09);

    /* Nochmal lesen und vergleichen (Konsistenz) */
    rtc_wait_ready();
    uint8_t seconds2 = cmos_read(0x00);

    if (seconds != seconds2) {
        /* Update passiert gerade — nochmal lesen */
        rtc_wait_ready();
        seconds = cmos_read(0x00);
        minutes = cmos_read(0x02);
        hours   = cmos_read(0x04);
        day     = cmos_read(0x07);
        month   = cmos_read(0x08);
        year    = cmos_read(0x09);
    }

    /* Status Register B: Bit 2 = Binär/BCD, Bit 1 = 24h/12h */
    uint8_t status_b = cmos_read(0x0B);

    if (!(status_b & 0x04)) {
        /* BCD-Format → konvertieren */
        seconds = bcd_to_bin(seconds);
        minutes = bcd_to_bin(minutes);
        hours   = bcd_to_bin(hours & 0x7F);  /* Bit 7 = PM bei 12h */
        day     = bcd_to_bin(day);
        month   = bcd_to_bin(month);
        year    = bcd_to_bin(year);
    }

    /* 12-Stunden-Format → 24-Stunden */
    if (!(status_b & 0x02)) {
        if (hours & 0x80) {
            hours = (hours & 0x7F) + 12;
            if (hours == 24) hours = 12;
        } else if (hours == 12) {
            hours = 0;
        }
    }

    /* Jahrhundert: versuche Register 0x32, fallback auf 20xx */
    uint8_t century = cmos_read(0x32);
    if (century == 0 || century == 0xFF) {
        century = 20;  /* Fallback */
    } else if (!(status_b & 0x04)) {
        century = bcd_to_bin(century);
    }

    time->seconds = seconds;
    time->minutes = minutes;
    time->hours   = hours;
    time->day     = day;
    time->month   = month;
    time->year    = (uint16_t)century * 100 + year;
}

/* Uhrzeit/Datum stellen (Phase 6, Schritt 15 — CMOS-Schreibzugriff,
 * gab es vorher nicht, nur rtc_read()).
 *
 * Respektiert das aktuell eingestellte BCD/Binaer-Format (Status
 * Register B, Bit 2) statt es zu erzwingen — genau wie rtc_read()
 * es beim Lesen tut. Waehrend des Schreibens wird das SET-Bit
 * (Bit 7 von Register B) gesetzt: das haelt die Uhr kurz an, damit
 * kein Update mitten in unserem Schreibvorgang inkonsistente Werte
 * erzeugt. Nach dem Schreiben wird es wieder geloescht.
 *
 * Vereinfachung, bewusst nicht geloest: schreibt Stunden immer im
 * 24h-Format. Ist das Register tatsaechlich auf 12h-Modus gestellt
 * (Status Register B, Bit 1 = 0 — auf den allermeisten Systemen
 * heutzutage nicht der Fall), koennte das zu einer falsch
 * interpretierten Stunde fuehren. Fuer den ueblichen 24h-Fall
 * korrekt.
 *
 * Gibt 0 bei Erfolg zurueck, -1 bei offensichtlich unsinnigen
 * Werten (keine vollstaendige Kalenderpruefung — nur grobe
 * Plausibilitaet, damit ein Tippfehler nicht z.B. "Sekunde 99"
 * ins CMOS schreibt). */
int rtc_write(const struct rtc_time* time) {
    if (time->seconds > 59 || time->minutes > 59 || time->hours > 23 ||
        time->day < 1 || time->day > 31 ||
        time->month < 1 || time->month > 12) {
        return -1;
    }

    rtc_wait_ready();

    uint8_t status_b = cmos_read(0x0B);
    int bcd_modus = !(status_b & 0x04);   /* Bit 2 = 0 -> BCD-Format */

    /* SET-Bit: Uhr anhalten waehrend wir schreiben */
    cmos_write(0x0B, status_b | 0x80);

    uint8_t sekunden    = time->seconds;
    uint8_t minuten     = time->minutes;
    uint8_t stunden     = time->hours;
    uint8_t tag         = time->day;
    uint8_t monat       = time->month;
    uint8_t jahr_kurz   = (uint8_t)(time->year % 100);
    uint8_t jahrhundert = (uint8_t)(time->year / 100);

    if (bcd_modus) {
        sekunden    = bin_to_bcd(sekunden);
        minuten     = bin_to_bcd(minuten);
        stunden     = bin_to_bcd(stunden);
        tag         = bin_to_bcd(tag);
        monat       = bin_to_bcd(monat);
        jahr_kurz   = bin_to_bcd(jahr_kurz);
        jahrhundert = bin_to_bcd(jahrhundert);
    }

    cmos_write(0x00, sekunden);
    cmos_write(0x02, minuten);
    cmos_write(0x04, stunden);
    cmos_write(0x07, tag);
    cmos_write(0x08, monat);
    cmos_write(0x09, jahr_kurz);
    cmos_write(0x32, jahrhundert);

    /* SET-Bit wieder loeschen — Uhr laeuft normal weiter */
    cmos_write(0x0B, status_b);

    return 0;
}
