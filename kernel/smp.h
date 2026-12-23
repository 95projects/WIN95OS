/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SMP_H
#define SMP_H

#include <stdint.h>

/*
 * Minimal-SMP — Schritt A: Kerne aufwecken und beweisen, dass sie
 * unabhaengig laufen. Siehe SMP_STATUS.md fuer die Einordnung nach
 * Zuversicht (der Realmode->Long-Mode-Uebergang im AP-Trampolin ist
 * NICHT assemblertest-verifiziert — kein nasm in dieser Umgebung
 * verfuegbar, anders als bei jedem C-Treiber dieses Projekts).
 *
 * Architektur-Entscheidung (mit Quadrat besprochen): eine GLOBALE
 * Kernel-Sperre (smp_lock.h) statt eines fest zugewiesenen "nur
 * Userspace"-Kerns. Grund: ein fester Kernel-Kern wuerde jeden
 * Syscall in ein Interprozessor-Interrupt-Relais verwandeln (im
 * Kern eine Mini-Nachrichtenvermittlung, selbst ein grosses
 * Subsystem) — die globale Sperre erreicht dieselbe Sicherheit vor
 * Race Conditions mit viel weniger neuem Code und laesst bestehenden
 * Code (Heap/VFS/Scheduler/Treiber) komplett unveraendert.
 *
 * Schritt A liefert: Kerne finden (MADT), aufwecken (INIT-SIPI-SIPI),
 * jeder Kern eigener Stack/GDT/TSS, Nachweis per unabhaengigem
 * Heartbeat-Zaehler (Ressourcenmonitor).
 *
 * Schritt B (inzwischen ebenfalls umgesetzt, siehe SMP_STATUS.md):
 * der bestehende Task-Scheduler (task.c) verteilt Tasks jetzt
 * tatsaechlich auf mehrere Kerne — eigener Local-APIC-Timer pro
 * Kern, eigene Idle-Task pro Kern, die allgemeine Sperre wurde dafuer
 * rekursiv gemacht. Wurde bewusst als eigener, spaeterer Schritt
 * behandelt (nicht in derselben Sitzung wie Schritt A), weil der
 * Scheduler laut eigener Code-Kommentare in task.c/kernel.c schon als
 * Single-Core-Code neun harte Bugs gekostet hat, bevor er lief, und
 * hier nicht blind angefasst werden sollte.
 */

#define SMP_MAX_KERNE 16

/* MADT auslesen, alle zusaetzlichen (Nicht-BSP-)Kerne der Reihe nach
 * aufwecken und auf ihre Meldung warten (mit Timeout pro Kern).
 * Macht nichts und gibt 0 zurueck, wenn apic_aktiv() false ist (SMP
 * braucht den Local APIC fuer IPIs — ohne APIC bleibt es bei einem
 * Kern, genau wie bisher). Gibt die Anzahl ZUSAETZLICH gestarteter
 * Kerne zurueck (ohne den BSP). */
int smp_init(void);

/* Gesamtzahl bekannter Kerne (BSP + erfolgreich gestartete APs). */
int smp_kern_anzahl(void);

/* Vom BSP selbst aus der Hauptschleife (kernel.c) aufgerufen — ohne
 * das bliebe der BSP-Heartbeat (Index 0) immer bei 0, waehrend die
 * APs unabhaengig hochzaehlen, was im Ressourcenmonitor faelschlich
 * nach "Kern 0 haengt" aussehen wuerde. Der BSP macht ja tatsaechlich
 * etwas (die normale Kernel-Hauptschleife) — dieser Zaehler macht
 * das nur sichtbar, genau wie bei den APs. */
void smp_bsp_heartbeat_tick(void);

/* Kern-Index (0 = BSP, sonst Reihenfolge aus smp_init()) des Kerns,
 * auf dem dieser Aufruf gerade laeuft — fuer task.c (Schritt B,
 * siehe SMP_STATUS.md), das pro Kern eine eigene "aktuelle Task"
 * braucht. Leitet die Local-APIC-ID des aufrufenden Kerns auf ihren
 * Index in der internen Kernliste zurueck. Gibt 0 zurueck, wenn kein
 * SMP aktiv ist (dann ist der BSP ohnehin der einzige Kern). */
int smp_eigener_kern_index(void);

/* Minimal-SMP, Schritt B (siehe SMP_STATUS.md): fuer jeden ZUSAETZLICH
 * gestarteten Kern eine eigene Idle-Task anlegen und dem Kern
 * signalisieren, seine Heartbeat-Schleife zu verlassen und echte
 * Verdraengung zu starten. MUSS erst NACH task_init() UND einem
 * erfolgreichen smp_init()-Aufruf laufen (kernel.c) — vorher gibt es
 * weder einen Scheduler noch eine Kernliste, in die man eintragen
 * koennte. Kein Rueckgabewert: siehe serial_debug_print()-Meldungen
 * fuer Fehlschlaege pro Kern (z.B. kein Speicher fuer eine
 * Idle-Task) — ein einzelner fehlgeschlagener Kern bleibt dann
 * einfach in seiner Schritt-A-Heartbeat-Schleife stehen, kein
 * Totalausfall. */
void smp_scheduling_aktivieren(void);

/* Aktueller Heartbeat-Zaehler eines Kerns (0 = BSP) — jeder Kern
 * zaehlt seinen EIGENEN Zaehler unabhaengig hoch, ohne die Kernel-
 * Sperre zu brauchen (kein gemeinsam beschriebener Speicherort,
 * siehe smp.c). Fuer den Ressourcenmonitor: staendig wachsende Werte
 * auf mehreren Kernen beweisen echte parallele Ausfuehrung. */
uint64_t smp_kern_heartbeat(int kern_index);

/* Phase 0 (SMP_PLAN.md): Messwerte. Zeile n = 0..15, Rueckgabe 0 = keine weitere. Nur Messwerte, keine Deutung. */
int  smp_diag_zeile(int n, char* buf, int max);
void smp_lock_stat_fenster_rollen(void);   /* einmal pro Sekunde */
void smp_lock_stat_zuruecksetzen(void);    /* Ressourcenmonitor: Datei > Messwerte zuruecksetzen */

/* Phase 2 (SMP_PLAN.md): IPIs. smp_ipi_poll() ist sperrenfrei und beantwortet einen offenen TLB-Shootdown fuer den eigenen Kern; wird im IPI-Handler
 * und in Warteschleifen mit gesperrten Interrupts gerufen. smp_tlb_shootdown(~0) = alles leeren. */
extern volatile unsigned int g_tlb_ausstehend;
extern volatile unsigned long long g_ipi_empfangen;
void smp_ipi_poll(void);
void smp_tlb_shootdown(unsigned long long addr);
void smp_kern_aufwecken(int k);
void smp_kern_ipi_bereit_setzen(int k, int bereit);

/* hlt der Hauptschleife, Schlafzeit wird dem Leerlauf des Kerns gutgeschrieben (Ressourcenmonitor); smp_hlt_leerlauf_us(): Summe in us. */
void smp_hlt_als_leerlauf(void);
unsigned long long smp_hlt_leerlauf_us(int k);

/* Phase 1: Ring-0-Ausnahme -> alle anderen Kerne per NMI anhalten; im NMI-Pfad smp_halt_nmi_behandeln() (kehrt dann nie zurueck). */
void smp_andere_kerne_anhalten(void);
int  smp_halt_nmi_behandeln(void);

/* Ruhezustand (S3, s3.c) */
int smp_kern_parkbar(int i);
uint8_t smp_kern_apic_id(int i);
void smp_kern_neu_starten(int i);

#endif /* SMP_H */
