/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HV_H
#define HV_H
#include <stdint.h>
/*
 * Hardware-Virtualisierung, Stufe 2 (AMD-V): ein Gast, dessen RAM im Benutzer-Heap des aufrufenden Programms liegt
 * (ueber NPT als Gast-Adressen 0..ram eingeblendet), "laufen bis zum naechsten Austritt" und die Uebergabe von
 * Zustand und Austrittsgrund. Das Programm (Virtuelle Maschine) fuehrt jeden Austritt, der Geraete betrifft
 * (Port-Zugriffe, MMIO, CPUID, MSR, BIOS-Bereich), mit seinem Interpreter und den vorhandenen Geraetemodellen aus.
 *
 * Aufruf: Systemaufruf SYS_HV (200), arg1 = Befehl:
 *   HV_BEFEHL_ERZEUGEN: arg2 = struct hv_erzeugen*   -> 0 oder negativer Fehler
 *   HV_BEFEHL_LAUFEN:   arg2 = struct hv_zustand*    -> Grund (HV_G_*) oder negativer Fehler; der Zustand wird ein- und ausgelesen
 *   HV_BEFEHL_ENDEN:                                  -> 0
 *   HV_BEFEHL_PRUEFEN:                                -> 1, wenn AMD-V benutzt werden kann, sonst 0
 */
#define HV_BEFEHL_ERZEUGEN 1
#define HV_BEFEHL_LAUFEN   2
#define HV_BEFEHL_ENDEN    3
#define HV_BEFEHL_PRUEFEN  4
#define HV_BEFEHL_SELBSTTEST 5   /* arg2 = char* (Bericht), arg3 = Groesse (mind. 600): Gast mit eigenem Kernel-Speicher, Seiten vertauscht; 0 = bestanden */

/* Gruende, aus denen hv_laufen zurueckkehrt */
#define HV_G_EMULIEREN   1   /* der Befehl bei rip muss im Interpreter ausgefuehrt werden (Port, MMIO, CPUID, MSR, ...); rip steht auf dem Befehl */
#define HV_G_HLT         2   /* Gast steht in HLT (rip hinter dem HLT); weiter nach einer Unterbrechung */
#define HV_G_ZEIT        3   /* echte Unterbrechung des Wirts: Zeitscheibe zu Ende, nichts Besonderes */
#define HV_G_IRQFENSTER  4   /* der Gast nimmt jetzt Unterbrechungen an (angefordert mit irq_fenster) */
#define HV_G_SHUTDOWN    5   /* Dreifachfehler im Gast */
#define HV_G_FEHLER      6   /* ungueltige VMCB oder unerwarteter Austritt (info1/info2/exit_code) */
#define HV_G_ENDE_GAST   7   /* reserviert */

#define HV_FEHLER_UNGUELTIG -1
#define HV_FEHLER_NICHT_MOEGLICH -2   /* kein AMD-V / BIOS aus / schon belegt */
#define HV_FEHLER_SPEICHER -3
#define HV_FEHLER_ZUSTAND -4          /* kein Gast erzeugt oder von einem anderen Programm */

struct hv_loch { uint64_t von, bis; };   /* Gast-Adressbereich [von, bis): NICHT abgebildet, Zugriffe gehen an den Interpreter */
#define HV_LOECHER_MAX 8
struct hv_erzeugen {
    uint64_t ram_adresse;         /* Benutzer-Adresse des Gast-RAMs (aus alloc, virtuell zusammenhaengend, Gast-Adresse 0 = Anfang) */
    uint64_t ram_groesse;         /* Bytes (Gast-Adresse des Endes), Vielfaches von 4096, hoechstens 12 GB */
    uint32_t anzahl_loecher;
    uint32_t rsv;
    struct hv_loch loecher[HV_LOECHER_MAX];
};

struct hv_seg { uint16_t sel, attr; uint32_t limit; uint64_t base; };   /* attr: VMCB-Format (Typ 0-3, S 4, DPL 5-6, P 7, AVL 8, L 9, DB 10, G 11) */

struct hv_zustand {
    uint64_t r[16];               /* rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi, r8..r15 (Reihenfolge wie im Interpreter) */
    uint64_t rip, rflags;
    struct hv_seg es, cs, ss, ds, fs, gs, ldtr, tr, gdtr, idtr;
    uint64_t cr0, cr2, cr3, cr4, efer, dr6, dr7, gpat;
    uint64_t star, lstar, cstar, sfmask, kgsbase, sysenter_cs, sysenter_esp, sysenter_eip;
    uint32_t cpl;
    uint32_t int_shadow;          /* 1 = der naechste Befehl nach MOV SS / STI laesst keine Unterbrechung zu */
    /* Eingaben */
    uint32_t inj;                 /* Bit 31 gueltig; Bits 0-7 Vektor; Bits 8-10 Art (0 Unterbrechung, 2 NMI, 3 Ausnahme, 4 Software); Bit 11 Fehlercode gueltig */
    uint32_t inj_fehlercode;
    uint32_t irq_fenster;         /* 1 = zurueckkehren, sobald der Gast Unterbrechungen annimmt (IF=1, kein Schatten) */
    uint32_t rsv1;
    /* Ausgaben */
    uint32_t grund;               /* HV_G_* (auch als Rueckgabewert) */
    uint32_t rsv2;
    uint64_t exit_code, info1, info2;
    uint64_t laeufe;              /* Zahl der Eintritte (VMRUN) seit dem Erzeugen */
};

int  hv_befehl(uint64_t befehl, uint64_t arg2, uint64_t arg3);   /* Systemaufruf-Rumpf */
void hv_aufraeumen_fuer_task(int task_id);                       /* beim Beenden eines Programms */
int  hv_selbsttest(char* text, int max);                         /* Gast mit eigenem Speicher im Kernel (Entwicklung) */
#endif
