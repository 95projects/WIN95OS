/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef RECHTE_H
#define RECHTE_H
/* Rechte installierter Programme (Manifest "Rechte="), vom Kernel erzwungen (elf.c, syscall.c, syscall_gui.c). */
#define PKG_R_DATEIEN 1u    /* Dateien ausserhalb der eigenen Ordner */
#define PKG_R_NETZ    2u
#define PKG_R_MIKRO   4u
#define PKG_R_KAMERA  8u

/* Rechte der Task task_id: 1 = erlaubt (auch fuer portable Programme, die keine Einschraenkung haben) */
int elf_recht_hat(int task_id, unsigned recht);
int elf_eingeschraenkt(int task_id);   /* 1 = installiertes (eingeschraenktes) Programm; Mobilfunk-Aufrufe bleiben ihm verschlossen */
/* Darf die Task diesen Pfad oeffnen/anlegen/loeschen? Portable Programme: immer. Paketprogramme ohne
 * Recht "Dateien": nur der eigene Programmordner, der eigene Datenordner und die beim Start uebergebene Datei. */
int elf_pfad_erlaubt(int task_id, const char* pfad);
#endif
