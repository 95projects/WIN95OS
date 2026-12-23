/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TELEFON_EINBAU_H
#define TELEFON_EINBAU_H

/* Startet das fest einkompilierte Programm Telefon (oder bringt es nach vorn, wenn es schon laeuft).
 * Rueckgabe: 0 ok, sonst ELF_ERR_* (elf_fehlertext). Nichts wird gesendet oder angenommen; das Programm zeigt nur an. */
int telefon_starten(void);
/* Wie telefon_starten(), oeffnet aber eine .SMS-Datei im Bereich SMS. Rueckgabe 1: Telefon laeuft schon (die Datei konnte nicht uebergeben werden). */
int telefon_starten_datei(const char* pfad);

#endif
