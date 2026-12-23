/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "timer.h"
#include "watchdog.h"
#include "pic.h"
#include "io.h"
#include "task.h"
#include "smp_lock.h"

/*
 * PIT — Programmable Interval Timer
 *
 * Kanal 0, Mode 3 (Square Wave Generator)
 * Basisfrequenz: 1.193.182 Hz
 * Divisor = Basisfrequenz / gewünschte_Frequenz
 */

#define PIT_CHANNEL0  0x40
#define PIT_CMD       0x43
#define PIT_BASE_FREQ 1193182

static volatile uint64_t tick_count = 0;
static uint32_t tick_frequency = 0;

void timer_init(uint32_t frequency_hz) {
    tick_frequency = frequency_hz;

    uint32_t divisor = PIT_BASE_FREQ / frequency_hz;

    /* Clamp: Divisor muss in 16 Bit passen */
    if (divisor > 0xFFFF) divisor = 0xFFFF;
    if (divisor < 1) divisor = 1;

    /* Kanal 0, Access Mode: Low/High Byte, Mode 2 (Rate Generator: ein kurzer Impuls je Periode).
     * Vorher Mode 3 (Rechteckwelle, 0x36): In QEMU (q35, -smp 1 UND -smp 4) lieferte das zwei Interrupts je Periode -- der Systemzaehler lief mit 200 statt
     * 100 Hz (gemessen: "-d int" zaehlt Vektor 0x20 mit 199/s, mit Mode 2 mit 100/s). Mode 2 benutzt auch Linux; auf echter Hardware gleiche Frequenz. */
    outb(PIT_CMD, 0x34);

    /* Divisor senden (Low Byte zuerst, dann High Byte) */
    outb(PIT_CHANNEL0, (uint8_t)(divisor & 0xFF));
    io_wait();
    outb(PIT_CHANNEL0, (uint8_t)((divisor >> 8) & 0xFF));

    /* IRQ0 freischalten */
    pic_unmask(0);
}

/*
 * ── PS/2-Sonde ─────────────────────────────────────────────
 *
 * Der Timer-IRQ feuert nachweislich. Wir nutzen ihn, um 100x je
 * Sekunde nachzusehen, ob im PS/2-Ausgabepuffer ein Byte liegt.
 *
 * Damit laesst sich zweifelsfrei trennen:
 *   - Bytes tauchen auf, aber IRQ1 feuert nicht
 *     -> Problem bei der Interrupt-Zustellung
 *   - Gar keine Bytes
 *     -> die Tastatur sendet nichts
 *
 * Ausgabe auf COM1: "P" gefolgt vom Statusbyte und dem Datenbyte.
 * Grossbuchstabe K = vom Tastaturport, M = vom Mausport.
 *
 * WICHTIG: Die Sonde LIEST das Byte nicht weg — sie schaut nur,
 * ob das Statusbit gesetzt ist. Sonst wuerde sie dem echten
 * Handler die Daten stehlen.
 */
static int ps2_probe_on = 0;   /* Diagnosewerkzeug, standardmaessig aus */
static uint32_t ps2_probe_seen = 0;
static uint32_t heartbeat = 0;
static int preemption_on = 0;   /* Vorgabewert nur bis kernel.c ihn beim Boot auf 1 setzt — siehe timer_irq_handler() */

void timer_set_preemption(int on) { preemption_on = on ? 1 : 0; }
int  timer_get_preemption(void)   { return preemption_on; }

void timer_set_ps2_probe(int on) { ps2_probe_on = on ? 1 : 0; }
uint32_t timer_ps2_probe_count(void) { return ps2_probe_seen; }
int timer_ps2_probe_an(void) { return ps2_probe_on; }

/*
 * ── PS/2-Sonde mit Herzschlag ──────────────────────────────
 *
 * Zwei Aufgaben:
 *
 * 1. Herzschlag: jede Sekunde ein Punkt auf COM1. Damit ist
 *    sichtbar, ob der Timer-Interrupt ueberhaupt noch laeuft.
 *    Bleiben die Punkte aus, haengt der Kernel — und dann ist
 *    die Tastatur nicht das eigentliche Problem.
 *
 * 2. Byte-Sonde: Diese Fassung LIEST das Byte weg und meldet es.
 *    IRQ1 ist waehrenddessen maskiert, damit sich Handler und
 *    Sonde nicht in die Quere kommen. Taucht hier etwas auf,
 *    sendet die Tastatur sehr wohl — dann klemmt die
 *    Interrupt-Zustellung. Bleibt es leer, kommt gar nichts an.
 */
static void ps2_probe(void) {
    if (!ps2_probe_on) return;

    const char* hex = "0123456789ABCDEF";

    /* Herzschlag: alle 100 Ticks = 1 Sekunde */
    heartbeat++;
    if (heartbeat >= 100) {
        heartbeat = 0;
        outb(0x3F8, '.');
    }

    uint8_t status = inb(0x64);
    if (!(status & 0x01)) return;          /* nichts da */

    uint8_t data = inb(0x60);              /* Byte wegnehmen */
    ps2_probe_seen++;

    if (ps2_probe_seen > 60) return;       /* Konsole nicht fluten */

    outb(0x3F8, '[');
    outb(0x3F8, (status & 0x20) ? 'M' : 'K');
    outb(0x3F8, hex[(data >> 4) & 0xF]);
    outb(0x3F8, hex[data & 0xF]);
    outb(0x3F8, ']');
}

/* 0 = Notbremse aus (Vorgabe seit 08.10.2026), 1 = wie frueher: 3 s ohne Lebenszeichen -> Verdraengung aus. */
#define NOTBREMSE_AKTIV 0

static void notbremse_pruefen(void);

/* Hoechster je von timer_get_ticks() gemeldeter Stand (siehe dort). */
static volatile uint64_t tick_hw = 0;

void timer_irq_handler(void) {
    tick_count++;
    if (tick_count < tick_hw) tick_count = tick_hw;   /* nach einem Stau aufholen, nie zurueckspringen */
    { extern void w_kuser_tick(uint64_t); w_kuser_tick(tick_count); }   /* Uhr in KUSER_SHARED_DATA (Windows-Programme) */

    /* PS/2-Sonde (nur wenn eingeschaltet) */
    ps2_probe();

    /* Notbremse: laeuft die Hauptschleife noch?
     * AUSKOMMENTIERT (08.10.2026, Quadrat: "wird nicht mehr gebraucht"): ueber NOTBREMSE_AKTIV = 1
     * wieder einschaltbar. Die Lebenszeichen-Aufrufe im restlichen Code bleiben harmlos stehen. */
    if (NOTBREMSE_AKTIV) notbremse_pruefen();

    /* ── Verdraengendes Umschalten — ENTFERNT ("mittleres SMP",
     * siehe Chat-Verlauf/SMP_STATUS.md) ───────────────────────
     *
     * Hier stand frueher ein direkter task_schedule()-Aufruf,
     * gesteuert ueber preemption_on. context_switch() (context_
     * switch.asm) ist aber ein einfacher, NICHT interrupt-rahmen-
     * bewusster Wechsel (push/pop + ret, kein iretq) — faende ein
     * ECHTER Wechsel zwischen zwei laufenden Tasks DIREKT hier im
     * Interrupt-Handler statt, wuerde dessen Rest fuer diesen
     * Aufruf nie erreicht, und liefe stattdessen verzoegert nochmal,
     * sobald die gewechselte Task spaeter beendet wird und der
     * Kontext hierher zurueckspringt — mit doppeltem kernel_unlock()
     * und verfaelschter Tiefenzaehlung in smp_lock.h als Folge (am
     * AP-Verdraengungs-Vektor konkret gefunden, siehe idt.c).
     *
     * Kein Verlust an Reaktionsfaehigkeit: Die Hauptschleife
     * (kernel.c) ruft bei JEDEM Durchlauf unbedingt task_yield()
     * auf — ein voellig normaler, kooperativer C-Funktionsaufruf,
     * kein Kontextwechsel mitten in einem Interrupt. Genau darueber
     * bekommen andere bereite Tasks ihre Rechenzeit, ohne das
     * beschriebene Risiko.
     *
     * timer_set_preemption()/"preempt on|off" bleiben als Schalter
     * bestehen (siehe timer.h) — sie wirken sich nur nicht mehr auf
     * einen echten Kontextwechsel aus, da keiner mehr von hier aus
     * ausgeloest wird. */
}

/*
 * ── Notbremse fuer verdraengendes Umschalten ────────────────
 *
 * Geht dabei etwas schief, steht das System — und dann kommt man
 * auch nicht mehr an die Eingabeaufforderung, um es abzuschalten.
 *
 * Deshalb meldet sich die Hauptschleife hier regelmaessig. Bleibt
 * die Meldung aus, obwohl der Timer weiterlaeuft, ist die
 * Hauptschleife haengengeblieben — dann wird die Verdraengung
 * selbsttaetig abgeschaltet.
 *
 * Das ist kein Bevormunden: Der Nutzer kann sie jederzeit mit
 * "preempt on" wieder einschalten. Es verhindert nur, dass ein
 * Fehler das System unbedienbar macht.
 */
static uint64_t letztes_lebenszeichen = 0;
static int      notbremse_aktiv = 1;
static int      notbremse_ausgeloest = 0;

/* "Letzter Wegpunkt" -- ein einfacher, beschreibender Text, den
 * Netzwerk-Code (dns.c, tcp.c, eth.c, http.c, tls.c, ...) an jeder
 * wichtigen Stelle setzt, BEVOR eine potenziell laengere Wartephase
 * beginnt. Rein diagnostisch: zeigt beim Ausloesen der Notbremse
 * genau, wo im Ablauf wir tatsaechlich feststecken, statt nur "die
 * Hauptschleife haengt" zu wissen. Bewusst ein simpler C-String-
 * Zeiger (auf ein statisches Literal, z.B. "[wegpunkt] dns_aufloesen")
 * -- keine dynamische Speicherverwaltung noetig, kein Locking noetig
 * (ein Zeiger ist auf x86-64 atomar genug fuer diesen rein
 * informativen Zweck). */
static const char* letzter_wegpunkt = "(noch keiner gesetzt)";

void netzwerk_wegpunkt_setzen(const char* wegpunkt) {
    letzter_wegpunkt = wegpunkt;
}

void timer_lebenszeichen(void) {
    letztes_lebenszeichen = tick_count;
}

void timer_set_notbremse(int on) { notbremse_aktiv = on ? 1 : 0; }
int  timer_notbremse_ausgeloest(void) { return notbremse_ausgeloest; }

/* Wird vom Timer-Handler geprueft */
static void notbremse_pruefen(void) {
    if (!notbremse_aktiv)  return;
    if (!preemption_on)    return;
    if (letztes_lebenszeichen == 0) return;   /* noch nie gemeldet */

    /* Drei Sekunden ohne Lebenszeichen? Dann haengt es. */
    if (tick_count - letztes_lebenszeichen > 300) {
        notbremse_ausgeloest = 1;

        /*
         * Verdraengung abschalten reicht nicht immer.
         *
         * Beim ersten Anlauf hing die Hauptschleife in einer
         * anderen Task fest — dann half das Abschalten nichts,
         * weil der Wechsel ja schon passiert war.
         *
         * Deshalb zusaetzlich: zurueck zur Hauptschleife
         * schalten. task_notbremse() setzt Task 0 wieder auf
         * "laeuft" und holt sie zurueck.
         */
        preemption_on = 0;

        const char* t = "\n[NOTBREMSE] Hauptschleife haengt seit "
                        "3 Sekunden.\n"
                        "[NOTBREMSE] Verdraengung aus, hole "
                        "Hauptschleife zurueck.\n"
                        "[NOTBREMSE] Letzter Wegpunkt: ";
        while (*t) outb(0x3F8, *t++);
        t = letzter_wegpunkt;
        while (*t) outb(0x3F8, *t++);
        outb(0x3F8, '\n');

        /* Nur einmal versuchen — sonst dreht es sich im Kreis */
        static int schon_versucht = 0;
        if (!schon_versucht) {
            schon_versucht = 1;
            task_notbremse();
        }
    }
}

/* Zeit darf nicht von einem Interrupt abhaengen, der gar nicht ankommen kann.
 * ECHTER FEHLER (Foto vom 25.10., AMD): Kern 1 hielt die Kernel-Sperre und wartete in rtl8125_send() auf "20 ms = 2 Ticks"; die
 * anderen Kerne, darunter der BSP (der als einziger den Timer-Interrupt bekommt), warteten in kernel_lock() MIT GESPERRTEN
 * Interrupts. Kein Tick kam mehr, die Wartezeit lief nie ab: Dauer-Stillstand. Jede Schleife "while (ticks - start < N)" unter der
 * Sperre (alle Netzwerkkarten, USB, Laufwerke) konnte so einfrieren.
 * Jetzt: bleibt der Tick laenger als 3 Perioden aus (Zeitstempel des letzten Timer-Interrupts, bereits in g_lock_stat), wird die
 * Zeit aus dem TSC weitergerechnet. Der Wert springt nie zurueck (tick_hw); kommt der Interrupt wieder, holt tick_count auf. */
uint64_t timer_get_ticks(void) {
    uint64_t t = tick_count;
    unsigned long long us = g_lock_stat.tsc_pro_us, letzter = g_lock_stat.irq0_letzter;
    if (us && letzter && tick_frequency) {
        unsigned long long jetzt = smp_rdtsc();
        if (jetzt > letzter) {
            unsigned long long pro_tick = us * (1000000ULL / tick_frequency);
            unsigned long long extra = pro_tick ? (jetzt - letzter) / pro_tick : 0;
            if (extra >= 3) t += extra;
        }
    }
    uint64_t hw = tick_hw;
    if (t < hw) t = hw; else tick_hw = t;
    return t;
}

/* ─── Interruptfreie Wartezeit ueber PIT-Kanal 2 (Polling) ───
 *
 * Kanal 2 ist historisch der PC-Lautsprecher-Kanal — hier zweckentfremdet
 * als reine Stoppuhr, komplett unabhaengig von IRQ0/sti(). Modus 0
 * (Interrupt on Terminal Count): der Ausgang (an Port 0x61, Bit 5
 * ablesbar) startet LOW, sobald ein neuer Zaehlwert geladen wird, und
 * wird HIGH, sobald der Zaehler bei 0 ankommt — genau das laesst sich
 * pollen, ganz ohne Interrupts.
 *
 * Ein 16-Bit-Zaehler schafft bei 1.193.182 Hz maximal ~54,9 ms pro
 * Ladung — fuer laengere Wartezeiten wird in 50-ms-Haeppchen
 * nachgeladen. */
#define PIT_CHANNEL2 0x42
#define PIT_GATE_PORT 0x61

void timer_busy_delay_ms(uint32_t ms) {
    uint32_t rest_ms = ms;

    while (rest_ms > 0) {
        watchdog_kick();
        uint32_t haeppchen_ms = (rest_ms > 50) ? 50 : rest_ms;
        uint32_t divisor = (uint32_t)(((uint64_t)PIT_BASE_FREQ * haeppchen_ms) / 1000);
        if (divisor == 0) divisor = 1;
        if (divisor > 0xFFFF) divisor = 0xFFFF;

        /* Kanal 2, Access Mode Low/High Byte, Mode 0, kein BCD. */
        outb(PIT_CMD, 0xB0);
        outb(PIT_CHANNEL2, (uint8_t)(divisor & 0xFF));
        io_wait();
        outb(PIT_CHANNEL2, (uint8_t)((divisor >> 8) & 0xFF));

        /* Gate an (Bit 0) — Zaehler startet erst dadurch — Lautsprecher
         * stumm halten (Bit 1 = 0), sonst piept das Board waehrend
         * jedes Haeppchens kurz. */
        uint8_t steuerung = inb(PIT_GATE_PORT);
        steuerung &= ~0x02;
        steuerung |= 0x01;
        outb(PIT_GATE_PORT, steuerung);

        while (!(inb(PIT_GATE_PORT) & 0x20)) { }   /* auf Terminal Count warten */

        /* Gate wieder aus — sonst zaehlt Kanal 2 mit dem letzten
         * geladenen Wert einfach weiter, statt beim naechsten
         * Haeppchen sauber neu zu starten. */
        steuerung = inb(PIT_GATE_PORT);
        steuerung &= ~0x01;
        outb(PIT_GATE_PORT, steuerung);

        rest_ms -= haeppchen_ms;
    }
}

/* Blockierendes Warten — für Phase 1 ausreichend */
void timer_sleep_ms(uint64_t ms) {
    if (tick_frequency == 0) return;

    uint64_t ticks_needed = (ms * tick_frequency) / 1000;
    uint64_t start = tick_count;

    while ((tick_count - start) < ticks_needed) {
        __asm__ volatile("hlt");  /* CPU schlafen bis zum nächsten Interrupt */
    }
}

/* Ruhezustand (S3): der PIT verliert beim Aufwachen seine Programmierung. */
void timer_s3_wiederherstellen(void) {
    if (tick_frequency == 0) return;
    uint32_t divisor = PIT_BASE_FREQ / tick_frequency;
    if (divisor > 0xFFFF) divisor = 0xFFFF;
    if (divisor < 1) divisor = 1;
    outb(PIT_CMD, 0x34);   /* Mode 2, siehe timer_init() */
    outb(PIT_CHANNEL0, (uint8_t)(divisor & 0xFF));
    io_wait();
    outb(PIT_CHANNEL0, (uint8_t)((divisor >> 8) & 0xFF));
}
