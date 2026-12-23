/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VIRT_H
#define VIRT_H
#include <stdint.h>
/* Hardware-Virtualisierung: reine Abfrage (CPUID, bei Zusage des Prozessors auch die Faehigkeits-MSRs). Schaltet nichts ein. */
#define VIRT_HERSTELLER_UNBEKANNT 0
#define VIRT_HERSTELLER_INTEL     1
#define VIRT_HERSTELLER_AMD       2
/* status */
#define VIRT_NICHT_UNTERSTUETZT   0   /* der Prozessor meldet weder VT-x noch AMD-V */
#define VIRT_BIOS_AUS             1   /* der Prozessor kann es, die Firmware (BIOS) hat es abgeschaltet/gesperrt */
#define VIRT_VERFUEGBAR           2   /* kann eingeschaltet werden */
#define VIRT_BELEGT               3   /* ist schon eingeschaltet (anderer Hypervisor / Treiber) */
/* flags */
#define VIRT_F_GESCHACHTELT_SEITEN 0x01   /* EPT (Intel) bzw. NPT (AMD) */
#define VIRT_F_UNRESTRICTED        0x02   /* Gast im Real Mode / ohne Paging direkt ausfuehrbar (Intel: Unrestricted Guest; AMD: immer) */
#define VIRT_F_VPID_ASID           0x04   /* VPID (Intel) bzw. mehrere ASIDs (AMD) */
#define VIRT_F_EPT_2M              0x08
#define VIRT_F_EPT_1G              0x10
#define VIRT_F_NRIPS               0x20   /* AMD: naechste Befehlsadresse wird beim Austritt geliefert */
#define VIRT_F_SPERRE_OFFEN        0x40   /* Intel: Feature-Control nicht gesperrt (VMX kann durch das System freigegeben werden) */
#define VIRT_F_VMCS_SCHATTEN       0x80   /* Intel: VMCS-Shadowing */
struct virt_info {
    uint32_t hersteller, status, flags, unter_hypervisor;   /* unter_hypervisor: 1 = Win95OS laeuft selbst in einer VM */
    uint32_t cpu_eax1;               /* Familie/Modell/Stepping (CPUID 1 EAX) */
    uint32_t svm_rev, svm_asids;     /* AMD: CPUID 8000000A EAX/EBX */
    uint32_t vmx_rev, rsv;           /* Intel: IA32_VMX_BASIC Bits 0-30 */
    uint64_t vmx_basic, ept_cap;     /* Rohwerte (0, wenn nicht gelesen) */
    char     name[52];               /* Prozessorname (CPUID 80000002-4) */
};
void virt_info_lesen(struct virt_info* v);
#endif
