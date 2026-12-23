/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef UHCI_H
#define UHCI_H

#include <stdint.h>
#include "pci.h"
#include "usb.h"

/*
 * UHCI-Treiber (Phase 8a, Plan-Abschnitt 3)
 *
 * Portbasiert, Frame-Liste, Transfer-Deskriptoren/Queue Heads — der
 * einfachste USB-Controller-Typ, deshalb zuerst gebaut (siehe
 * Architektur-Kommentar in pci.c / PHASE8_PLAN-1.md Abschnitt 1).
 *
 * DIESER STAND: nur Control-Transfers (siehe Kommentar oben in der
 * Chat-Antwort — Bulk/Interrupt kommen mit usb_msc.c/usb_hid.c dazu,
 * wenn sie gebraucht UND getestet werden koennen).
 *
 * UHCI hat IMMER genau 2 Root-Hub-Ports (Teil der Spezifikation,
 * nicht geraeteabhaengig).
 */

/* Findet den ersten UHCI-Controller (PCI-Klasse 0x0C, Subklasse 0x03,
 * Prog-IF 0x00) und initialisiert ihn: Reset, Frame-Liste anlegen,
 * Controller starten. Gibt 1 bei Erfolg zurueck, 0 wenn kein
 * UHCI-Controller gefunden wurde oder die Initialisierung fehlschlug. */
int uhci_init(void);

int uhci_port_anzahl(void);   /* immer 2, siehe oben */

/* Rohen PORTSC-Wert lesen — fuer Diagnose/Boot-Log. */
uint16_t uhci_port_status_roh(int port);

int  uhci_port_geraet_verbunden(int port);
int  uhci_port_ist_lowspeed(int port);

/* Port zuruecksetzen (>=50ms Reset-Signal, siehe USB-Spezifikation)
 * und danach aktivieren. Nach dem Aufruf ist das Geraet (falls eins
 * angeschlossen ist) unter Adresse 0 ansprechbar — naechster Schritt
 * waere GET_DESCRIPTOR ueber uhci_control_transfer(), siehe usb.c
 * (noch nicht gebaut). */
void uhci_port_reset_und_aktivieren(int port);

/*
 * Control-Transfer — blockiert (Polling mit Zeitlimit) bis der
 * Transfer abgeschlossen ist oder fehlschlaegt.
 *
 *   adresse       USB-Geraeteadresse (0 fuer ein frisch resetetes,
 *                 noch nicht adressiertes Geraet)
 *   setup_paket   die 8 Bytes des Setup-Pakets (bmRequestType,
 *                 bRequest, wValue, wIndex, wLength) — Aufrufer baut
 *                 das zusammen, uhci.c kennt die Bedeutung nicht
 *   daten         Puffer fuer die Datenphase (kann NULL sein, wenn
 *                 wLength im Setup-Paket 0 ist)
 *   laenge        Groesse von daten in Byte (muss zu wLength passen)
 *   richtung_in   1 = Geraet->Host (IN), 0 = Host->Geraet (OUT) —
 *                 nur relevant wenn laenge > 0, muss zu Bit 7 von
 *                 bmRequestType im Setup-Paket passen
 *   lowspeed      1 wenn das Geraet ein Low-Speed-Geraet ist (siehe
 *                 uhci_port_ist_lowspeed) — UHCI muss das pro
 *                 Transfer wissen, nicht nur beim Reset
 *
 * Rueckgabe: uebertragene Bytes der Datenphase (0 wenn keine), oder
 * -1 bei Fehler/Zeitueberschreitung.
 */
int uhci_control_transfer(uint8_t adresse, uint8_t max_paketgroesse,
                          const void* setup_paket,
                          void* daten, uint16_t laenge, int richtung_in,
                          int lowspeed);

/* Fertig ausgefuellter usb_hc_ops-Satz (siehe usb.h) — alle
 * Funktionssignaturen oben passen exakt, keine Wrapper noetig.
 * usb_hc_registrieren(&uhci_ops) in kernel.c aktiviert UHCI als
 * Host-Controller fuer den USB-Kern. */
extern const struct usb_hc_ops uhci_ops;

/* BEKANNTER OFFENER PUNKT (Ruecksprache mit dem Nutzer, nicht
 * geloest, bewusst zurueckgestellt): In QEMU 8.2.2 (i440fx,
 * piix3-usb-uhci) schlaegt die DATENPHASE jedes Control-Transfers mit
 * Stall fehl — unabhaengig vom angeschlossenen Geraet (usb-mouse UND
 * usb-tablet identisch betroffen, byte-identische Fehlerwerte). Die
 * SETUP-Stufe gelingt dabei immer einwandfrei. Jedes TD-Feld (PID,
 * Adresse, Endpunkt, Toggle, Laengenkodierung, Pufferadressen) wurde
 * von Hand gegen die UHCI-Spezifikation nachgerechnet und ist korrekt
 * — die Ursache liegt vermutlich nicht in diesem Code, sondern
 * entweder an einer QEMU-Eigenheit oder an etwas, das sich nur mit
 * einem echten Paket-Trace weiter eingrenzen liesse. Da der
 * eigentliche Zweck von UHCI in diesem Projekt der Lern-/Test-Umweg
 * vor xHCI ist (siehe PHASE8_PLAN-1.md Abschnitt 1) und die echte
 * Zielhardware ohnehin nur xHCI hat, wurde die Suche hier bewusst
 * nicht weiter vertieft. */

#endif /* UHCI_H */
