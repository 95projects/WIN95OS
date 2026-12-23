/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DMA_H
#define DMA_H

#include <stdint.h>
#include <stddef.h>

/*
 * DMA-Speicherverwaltung (Phase 8a, Plan-Abschnitt 3 — "am besten
 * eine kleine DMA-Speicherverwaltung dafuer")
 *
 * UHCI-Deskriptoren (Frame List, Transfer-Deskriptoren, Queue Heads)
 * enthalten physische 32-Bit-Adressen — die Hardware kann nur unterhalb
 * von 4 GB adressieren und verlangt bestimmte Ausrichtungen (Frame List
 * 4 KB, TD/QH 16 Byte). Normaler kmalloc()-Speicher garantiert keins
 * von beidem.
 *
 * Warum das trotzdem einfach ist: Win95OS mappt die ersten 4 GB
 * physischen Speicher 1:1 auf dieselben virtuellen Adressen ("Identity
 * 4 GB", siehe Boot-Log). Eine Seite von pmm_alloc_page() ist also
 * gleichzeitig schon ihre eigene physische Adresse — keine Uebersetzung
 * noetig, nur die Garantie, dass die Seite wirklich unterhalb 4 GB
 * liegt (siehe dma_alloc_page()).
 *
 * BEKANNTE EINSCHRAENKUNG: pmm_alloc_page() kann aktuell keine
 * gezielte "irgendeine Seite unterhalb X" liefern — es wird einfach
 * die naechste freie Seite genommen. Auf Systemen mit sehr viel RAM,
 * die schon lange laufen und deren untere 4 GB komplett belegt sind,
 * koennte dma_alloc_page() dann fehlschlagen (gibt 0 zurueck statt
 * abzustuerzen — Aufrufer MUSS das pruefen). Fuer den ueblichen Fall
 * (USB-Initialisierung frueh im Boot, wenn noch fast alles frei ist)
 * ist das kein praktisches Problem. Eine robuste Loesung braeuchte
 * eine eigene Reservierung im PMM selbst — bewusst nicht mitgebaut,
 * um diese Ergaenzung klein zu halten; wird relevant nachgezogen,
 * falls es je wirklich zuschlaegt.
 *
 * KEIN dma_free() fuer einzelne Bloecke: USB-Deskriptor-Pools werden
 * einmal beim Verbinden eines Geraets angelegt und fuer die gesamte
 * Sitzung wiederverwendet, nicht staendig einzeln freigegeben. Ganze
 * Seiten lassen sich ueber pmm_free_page() zurueckgeben, falls ein
 * Aufrufer das je braucht (aktuell keiner).
 */

void dma_init(void);

/* Eine ganze, garantiert 4 KB-ausgerichtete Seite unterhalb 4 GB.
 * Fuer die UHCI-Frame-Liste (genau 1 Seite gross). NULL bei Fehler
 * (siehe Einschraenkung oben) — immer pruefen. */
void* dma_alloc_page(void);

/* Kleinerer Block mit gewuenschter Ausrichtung (Byte), z.B. 16 fuer
 * Transfer-Deskriptoren/Queue Heads. Bump-Allokator ueber mehrere
 * dma_alloc_page()-Seiten — kein Free einzelner Bloecke, siehe oben.
 * NULL bei Fehler. */
void* dma_alloc(size_t groesse, size_t ausrichtung);

/* Virtuelle Adresse (aus dieser Speicherverwaltung ODER ein normaler
 * Kernel-Zeiger, z.B. ein statisches Array ODER eine lokale
 * Stack-Variable) in ihre physische Adresse umwandeln. NICHT nur ein
 * Cast: Speicher aus dma_alloc()/dma_alloc_page() liegt zwar im
 * Identity-Bereich (virt == phys) und ist per Konstruktion IMMER
 * < 4 GB (siehe dma_alloc_page()/PMM_OBERGRENZE in pmm.c), aber
 * gewoehnliche Kernel-Zeiger (ein static-Array in einem ganz anderen
 * Modul, oder eine lokale Variable auf dem Kernel-Stack) liegen im
 * Higher-Half-Adressraum und brauchen eine echte Seitentabellen-
 * Aufloesung — dma_phys() erkennt den Unterschied selbst und macht
 * beides richtig. (Frueher nur ein Cast — das hat bei jedem Zeiger
 * ausserhalb des Identity-Bereichs eine falsche Adresse geliefert,
 * siehe Kommentar in dma.c fuer den konkreten Fall, der das aufdeckte.)
 *
 * WICHTIG (echter Bug, siehe NVME_STATUS.md): der Rueckgabewert ist
 * eine ECHTE 64-Bit-physische Adresse, NICHT auf 32 Bit gekappt. Der
 * "Identity"-Pfad (dma_alloc()-Speicher) ist zwar immer < 4 GB, aber
 * fuer den zweiten Pfad (normale Kernel-/Stack-Zeiger) gilt das NICHT:
 * der Kernel selbst wird vom Bootloader per AllocateAnyPages OHNE
 * Obergrenze geladen (siehe boot/bootx64.c) — auf einer Maschine mit
 * genug RAM kann die UEFI-Firmware den Kernel (und damit seinen
 * Stack UND alle statischen Arrays) durchaus oberhalb von 4 GB
 * platzieren. Eine fruehere Version dieser Funktion hat den
 * Rueckgabewert IMMER auf uint32_t gekappt (auch im Stack-/
 * Kernel-Zeiger-Pfad) — das kappte in diesem Fall eine echte
 * >= 4-GB-Adresse auf eine zufaellige, falsche 32-Bit-Adresse, statt
 * ehrlich zu scheitern. Aufrufer, deren Hardware wirklich nur 32-Bit-
 * Adressen kennt (UHCI, e1000, virtio-net — siehe deren eigene
 * Kommentare "dma_phys() garantiert < 4 GB"), duerfen sich weiterhin
 * darauf verlassen, SOLANGE sie ausschliesslich mit dma_alloc()-
 * Speicher arbeiten (was bei allen dreien der Fall ist) — fuer
 * NVMe/AHCI/xHCI (echte 64-Bit-PRP-/Adressfelder) ist die volle
 * Aufloesung dagegen notwendig und jetzt auch korrekt. */
uint64_t dma_phys(const void* virt_adresse);

#endif /* DMA_H */
