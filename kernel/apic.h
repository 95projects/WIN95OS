/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef APIC_H
#define APIC_H

#include <stdint.h>

/*
 * APIC — Local APIC + I/O APIC statt des alten PIC (Phase 8c,
 * Plan-Abschnitt 18, optional aber "sauberer" — Voraussetzung fuer
 * echtes SMP).
 *
 * Findet die noetigen Adressen ueber die MADT (ACPI-Tabelle "APIC"),
 * siehe acpi_find_table(). Faellt sauber auf den bisherigen PIC
 * zurueck, wenn irgendein Schritt fehlschlaegt (keine MADT, kein
 * I/O-APIC-Eintrag, ...) — apic_aktiv() sagt idt.c, welcher der
 * beiden Wege gerade gilt, kein Verhaltensunterschied fuer alles
 * andere im Kernel.
 *
 * Bewusste Vereinfachung: nur EIN I/O-APIC wird ausgewertet (der
 * erste MADT-Eintrag) — Consumer-Boards haben praktisch immer genau
 * einen. Nur klassischer (MMIO-)xAPIC-Modus, kein x2APIC (waere
 * ohnehin erst ab einer zweistelligen Kernanzahl noetig).
 */

/* MADT lesen, Local APIC + I/O APIC einrichten, alte PIC-Leitungen
 * maskieren, die bisher genutzten ISA-IRQs (Timer, Tastatur, Maus,
 * serielle Maus) im I/O APIC auf dieselben Vektoren wie bisher
 * (32+IRQ) umleiten. Gibt 1 zurueck, wenn APIC aktiv ist, sonst 0
 * (dann bleibt der PIC unveraendert die aktive Quelle). */
int apic_init(void);

/* Ist APIC gerade die aktive Quelle? Fuer idt.c, um zwischen
 * apic_send_eoi() und pic_send_eoi(irq) zu entscheiden. */
int apic_aktiv(void);

/* End-of-Interrupt an den Local APIC — anders als beim PIC braucht
 * das keine IRQ-Nummer (immer derselbe Registerschreibzugriff). */
void apic_send_eoi(void);

/*
 * SMP-Erweiterung (Phase 8, Plan-Abschnitt 18 nennt SMP als
 * optional) — MADT enthaelt neben I/O-APIC/Override-Eintraegen auch
 * einen Eintrag PRO LOGISCHEM KERN (Typ 0, "Processor Local APIC"),
 * mit dessen APIC-ID. apic_init() sammelt diese bereits nebenbei ein.
 */
#define APIC_MAX_KERNE 16

/* Kerne, die die MADT meldet, die aber nicht gestartet werden: wegen der Grenze APIC_MAX_KERNE bzw. wegen einer APIC-ID ab 255 (xAPIC-Modus). */
void apic_kerne_nicht_genutzt(int* zu_viele, int* id_zu_gross);

/* Anzahl gefundener, aktivierter Kerne (MADT-Flag ENABLED gesetzt) —
 * inklusive des BSP (der Kern, auf dem wir gerade laufen). Gibt die
 * APIC-IDs in apic_ids_out zurueck (bis zu max Eintraege), liefert
 * die tatsaechliche Anzahl. */
int apic_lokale_kerne(uint8_t* apic_ids_out, int max);

/* Eigene Local-APIC-ID des Kerns, auf dem dieser Code gerade laeuft —
 * jeder Kern liest hier etwas anderes (Register, kein Speicherwert). */
uint8_t apic_eigene_id(void);

/* INIT-IPI an einen Zielkern senden (versetzt ihn in Wartezustand,
 * Schritt 1 der INIT-SIPI-SIPI-Aufwecksequenz). Blockiert kurz, bis
 * die Zustellung laut ICR-Statusbit abgeschlossen ist. */
void apic_init_ipi_senden(uint8_t ziel_apic_id);
/* Fester IPI (Vektor vektor) an einen laufenden Kern; der Zielkern muss seine IDT und seinen Local APIC schon eingerichtet haben. */
void apic_ipi_senden(uint8_t ziel_apic_id, uint8_t vektor);

/* Startup-IPI (SIPI) senden — vektor_seite ist die Zieladresse
 * geteilt durch 4096 (SIPI kann nur auf 4-KB-Seiten unterhalb 1 MB
 * zeigen). Muss laut Intel-Handbuch typischerweise zweimal gesendet
 * werden (siehe smp.c). */
void apic_startup_ipi_senden(uint8_t ziel_apic_id, uint8_t vektor_seite);

/*
 * Lokaler Timer pro Kern (Minimal-SMP Schritt B, siehe SMP_STATUS.md)
 *
 * WICHTIG: NICHT mit dem bestehenden PIT-Timer (timer.c, tick_count)
 * verwechseln oder vermischen — dieser hier treibt AUSSCHLIESSLICH
 * die Verdraengung auf zusaetzlichen Kernen an. Wuerde er denselben
 * globalen tick_count erhoehen wie der PIT, liefe die Systemuhr pro
 * zusaetzlichem Kern schneller (und uneinheitlich, da nicht atomar)
 * — das haette JEDEN Timeout im gesamten Projekt verfaelscht
 * (TCP/DNS/DHCP/ICMP/USB-Polling). Deshalb ein komplett getrennter
 * Interrupt-Vektor mit eigenem, schlankem Handler (siehe idt.c).
 *
 * Bewusste Vereinfachung: KEINE Kalibrierung gegen den PIT — der
 * Anfangszaehlerwert ist grosszuegig fest gewaehlt (siehe apic.c),
 * das Intervall ist deshalb nur ungefaehr, nicht exakt. Fuer den
 * einzigen Zweck hier (gelegentlich pruefen, ob umgeschaltet werden
 * soll) reicht das — anders als beim PIT, wo Praezision zaehlt.
 */
void apic_lokal_aktivieren(void);
uint32_t apic_timer_kalibrieren(void);
void apic_timer_lokal_starten(uint8_t vektor);

/* Ruhezustand (S3): Zustand sichern/zurueckschreiben, NMI an anderen Kern (s3.c). */
void apic_s3_sichern(void);
void apic_s3_wiederherstellen(void);
void apic_nmi_ipi_senden(uint8_t ziel_apic_id);

#endif /* APIC_H */
