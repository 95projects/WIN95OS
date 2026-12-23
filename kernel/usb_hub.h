/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_HUB_H
#define USB_HUB_H

struct usb_geraet;   /* siehe usb.h — hier nur Vorwaertsdeklaration,
                       * damit usb.h und usb_hub.h sich nicht
                       * gegenseitig komplett einschliessen muessen */

/*
 * USB-Hub-Klassentreiber (Phase 8a, Plan-Abschnitt 6)
 *
 * Ohne das hier ist an jedem Root-Port Schluss, sobald dort ein Hub
 * haengt statt eines Endgeraets direkt — und das ist auf vielen
 * Mainboards (auch dem B850 Pro-A) der Normalfall: mehrere Rear-USB-
 * Buchsen haengen intern an einem einzigen Root-Port ueber einen
 * eingebauten Hub-Chip (siehe XHCI_REAL_HARDWARE_BUG.md).
 *
 * Wird automatisch von usb.c aufgerufen, sobald ein enumeriertes
 * Geraet bDeviceClass 0x09 (Hub) meldet — kein manueller Aufruf
 * noetig. Kann sich selbst rekursiv aufrufen (Hub hinter Hub), da es
 * am Ende wieder usb_geraet_enumerieren_bei_adresse() aufruft, die
 * bei einem weiteren Hub-Fund wieder hierher zurueckfuehrt.
 *
 * Wichtige eingebaute Einschraenkung, bewusst so gehalten: Der
 * Transaction-Translator (TT) fuer Full-/Low-Speed-Geraete hinter
 * einem High-Speed-Hub wird nur fuer den EINFACHEN, haeufigsten Fall
 * korrekt zugeordnet (der direkte Eltern-Hub selbst hat den TT). Ist
 * irgendwo in der Kette ein reiner Full-Speed-Hub zwischengeschaltet,
 * hinter dem WIEDER ein High-Speed-Hub folgt (sehr unueblich), waere
 * die TT-Zuordnung falsch — dieser Fall wird nicht erkannt.
 */
void usb_hub_enumerieren(struct usb_geraet* hub);

/* Hot-Plug: alle Ports dieses Hubs abfragen, Ein-/Ausstecken behandeln. 1 = etwas hat sich geaendert. */
int usb_hub_poll(struct usb_geraet* hub);

/* Hub-Port-Zustand fuer diesen Listenplatz vergessen (Hub abgezogen / Platz neu belegt). */
void usb_hub_stand_loeschen(int geraete_index);

#endif /* USB_HUB_H */
