/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VIRTIO_NET_H
#define VIRTIO_NET_H

/*
 * virtio-net (Legacy-Virtio-PCI-Transport) — fuenfte unterstuetzte
 * Netzwerkkarte, aber ein GANZ ANDERER Fall als die anderen vier:
 *
 * Die VirtIO-Spezifikation ist eine offene OASIS-Norm, VOLLSTAENDIG
 * oeffentlich dokumentiert — anders als bei RTL8139/e1000 (die haben
 * echte Datenblaetter) UND anders als RTL8125/RTL8168 (die haben gar
 * kein oeffentliches Datenblatt). Bei virtio ist die Unsicherheit
 * also am NIEDRIGSTEN von allen fuenf Treibern.
 *
 * Dafuer ist virtio nur fuer VIRTUELLE MASCHINEN relevant (QEMU/KVM
 * mit "-device virtio-net-pci") — auf echter Hardware gibt es keinen
 * virtio-net-Chip. Ergaenzt die anderen vier, ersetzt sie nicht.
 *
 * Architektur komplett anders als die deskriptor-ring-basierten
 * Treiber: virtio nutzt "Virtqueues" (Split-Virtqueue-Layout hier),
 * bestehend aus Deskriptor-Tabelle + Available-Ring (Treiber->Geraet)
 * + Used-Ring (Geraet->Treiber).
 *
 * Bewusste Einschraenkungen:
 *   - NUR Legacy-Transport (I/O-Port-basiert, PCI-Geraete-ID 0x1000).
 *     Der neuere "Modern"-Transport (MMIO ueber PCI-Capabilities,
 *     Geraete-ID 0x1041+) wird NICHT unterstuetzt — QEMUs
 *     virtio-net-pci ist standardmaessig "transitional" und bietet
 *     Legacy mit an, das reicht.
 *   - Nur die Feature-Bits fuer die MAC-Adresse werden ausgehandelt
 *     (VIRTIO_NET_F_MAC) — kein Pruefsummen-Offload, kein GSO/TSO,
 *     kein Mergeable-RX-Buffer, keine Kontroll-Warteschlange. Wir
 *     berechnen ohnehin alle Pruefsummen selbst (ip.c/udp.c/tcp.c).
 *   - Reines Polling, kein MSI-X/Interrupt-Betrieb.
 */

int virtio_net_init(void);
void virtio_net_s3_wecken(void);

#endif /* VIRTIO_NET_H */
