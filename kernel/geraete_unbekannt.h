/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef GERAETE_UNBEKANNT_H
#define GERAETE_UNBEKANNT_H

/*
 * Geraete, die da sind, fuer die dieses System aber keinen Treiber hat.
 *
 * Der Geraete-Manager zeigt sie in der Kategorie "Unbekannt" mit dem Status
 * "kein Treiber" und den PCI-Kennungen [Hersteller:Geraet] -- ehrlich, ohne
 * Empfehlung. Brueckenbausteine (PCI-Bridges), fuer die es nichts zu treiben
 * gibt, werden zu EINER Zeile zusammengefasst.
 * Rein lesend: es wird nichts am Geraet veraendert.
 */
void geraete_unbekannt_registrieren(void);

struct pci_device;
const char* geraete_hersteller_text(unsigned vendor);            /* "" wenn unbekannt */
const char* geraete_klasse_text(const struct pci_device* d);

#endif
