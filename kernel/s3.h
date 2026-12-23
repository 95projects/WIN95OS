/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef S3_H
#define S3_H

#include <stdint.h>

/*
 * Ruhezustand (ACPI S3, "Standby", Arbeitsspeicher bleibt unter Strom).
 *
 * Ablauf: Zusatzkerne per NMI parken -> Zustand von BSP/APIC/PIC sichern ->
 * Aufwach-Stub nach 0x7000 kopieren, Adresse in die FACS eintragen -> SLP_TYP|SLP_EN
 * schreiben. Beim Aufwachen springt die Firmware in den Stub (Real Mode), der bis
 * in den Long Mode hochschaltet und mit s3_ctx_restore() mitten in
 * s3_ruhezustand() weitermacht. Danach: Controller/Geraete neu aufsetzen
 * (s3_geraete_wecken), Zusatzkerne per INIT/SIPI neu starten.
 *
 * Siehe RUHEZUSTAND_STATUS.md.
 */

#define S3_OK                 0
#define S3_NICHT_UNTERSTUETZT (-1)   /* kein \_S3_ / keine FACS / Seitentabellen > 4 GB */
#define S3_ZUSATZKERNE        (-2)   /* ein Zusatzkern liess sich nicht parken */
#define S3_KEIN_SCHLAF        (-3)   /* Hardware ist nicht eingeschlafen */
#define S3_NICHT_GESPERRT     (-4)   /* Aufrufer hat die Kernel-Sperre nicht */

int  s3_verfuegbar(void);                 /* 1, wenn die Plattform S3 anbietet */
const char* s3_status_text(void);         /* kurze Erklaerung (warum ja/nein) */
int  s3_ruhezustand(void);                /* blockiert bis zum Aufwachen; 0 = ok */

/* Geraete (s3_geraete.c) */
void s3_geraete_ruhen(void);
void s3_geraete_wecken(void);

/* Aus der Interruptbehandlung (NMI auf einem Zusatzkern) und smp.c */
int  s3_nmi_behandeln(void);
extern volatile int g_s3_ap_wake;
void s3_ap_aufwachen(int kern_index);

/* Aus s3_asm.asm */
struct s3_ctx;
int  s3_ctx_save(struct s3_ctx* ctx) __attribute__((returns_twice));
void s3_ctx_restore(struct s3_ctx* ctx) __attribute__((noreturn));

#endif
