/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "virt.h"
static void cpuid_(uint32_t l, uint32_t s, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(l), "c"(s));
}
static uint64_t rdmsr_(uint32_t m) { uint32_t lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((uint64_t)hi << 32) | lo; }
static uint64_t cr4_(void) { uint64_t v; __asm__ volatile("mov %%cr4, %0" : "=r"(v)); return v; }

void virt_info_lesen(struct virt_info* v) {
    uint32_t a, b, c, d;
    uint8_t* z = (uint8_t*)v; for (unsigned i = 0; i < sizeof *v; i++) z[i] = 0;
    cpuid_(0, 0, &a, &b, &c, &d);
    uint32_t hoechste = a;
    if (b == 0x756E6547 && d == 0x49656E69 && c == 0x6C65746E) v->hersteller = VIRT_HERSTELLER_INTEL;      /* "GenuineIntel" */
    else if (b == 0x68747541 && d == 0x69746E65 && c == 0x444D4163) v->hersteller = VIRT_HERSTELLER_AMD;    /* "AuthenticAMD" */
    uint32_t c1 = 0;
    if (hoechste >= 1) { cpuid_(1, 0, &a, &b, &c1, &d); v->cpu_eax1 = a; v->unter_hypervisor = (c1 >> 31) & 1; }
    cpuid_(0x80000000u, 0, &a, &b, &c, &d);
    uint32_t ext = a;
    if (ext >= 0x80000004u) {
        uint32_t* n = (uint32_t*)v->name;
        for (uint32_t i = 0; i < 3; i++) cpuid_(0x80000002u + i, 0, &n[i * 4], &n[i * 4 + 1], &n[i * 4 + 2], &n[i * 4 + 3]);
        v->name[48] = 0;
    }
    if (v->hersteller == VIRT_HERSTELLER_INTEL) {
        if (!((c1 >> 5) & 1)) { v->status = VIRT_NICHT_UNTERSTUETZT; return; }                 /* CPUID.1:ECX.VMX */
        v->vmx_basic = rdmsr_(0x480); v->vmx_rev = (uint32_t)(v->vmx_basic & 0x7FFFFFFF);
        uint64_t fc = rdmsr_(0x3A);                                                           /* IA32_FEATURE_CONTROL */
        int gesperrt = fc & 1, vmx_aus = !(fc & 4);                                           /* Bit 2: VMX ausserhalb SMX */
        if (!gesperrt) v->flags |= VIRT_F_SPERRE_OFFEN;
        if (gesperrt && vmx_aus) v->status = VIRT_BIOS_AUS;
        else v->status = VIRT_VERFUEGBAR;
        if (cr4_() & (1ull << 13)) v->status = VIRT_BELEGT;                                    /* CR4.VMXE schon gesetzt */
        /* Zusatzfaehigkeiten schrittweise: 0x48B gibt es nur, wenn 0x482 "sekundaere Steuerungen" erlaubt */
        uint64_t pb = rdmsr_(0x482);
        if ((pb >> 63) & 1) {
            uint64_t sec = rdmsr_(0x48B) >> 32;                                               /* erlaubte 1-Einstellungen */
            if ((sec >> 1) & 1) v->flags |= VIRT_F_GESCHACHTELT_SEITEN;                       /* Enable EPT */
            if ((sec >> 7) & 1) v->flags |= VIRT_F_UNRESTRICTED;                              /* Unrestricted Guest */
            if ((sec >> 5) & 1) v->flags |= VIRT_F_VPID_ASID;                                 /* Enable VPID */
            if ((sec >> 14) & 1) v->flags |= VIRT_F_VMCS_SCHATTEN;
            if (((sec >> 1) & 1) || ((sec >> 5) & 1)) {
                v->ept_cap = rdmsr_(0x48C);
                if ((v->ept_cap >> 16) & 1) v->flags |= VIRT_F_EPT_2M;
                if ((v->ept_cap >> 17) & 1) v->flags |= VIRT_F_EPT_1G;
            }
        }
    } else if (v->hersteller == VIRT_HERSTELLER_AMD) {
        if (ext < 0x80000001u) { v->status = VIRT_NICHT_UNTERSTUETZT; return; }
        cpuid_(0x80000001u, 0, &a, &b, &c, &d);
        if (!((c >> 2) & 1)) { v->status = VIRT_NICHT_UNTERSTUETZT; return; }                 /* CPUID 80000001:ECX.SVM */
        uint64_t vmcr = rdmsr_(0xC0010114);                                                    /* VM_CR */
        v->status = (vmcr & (1u << 4)) ? VIRT_BIOS_AUS : VIRT_VERFUEGBAR;                      /* Bit 4: SVMDIS */
        if (rdmsr_(0xC0000080) & (1u << 12)) v->status = VIRT_BELEGT;                          /* EFER.SVME schon gesetzt */
        if (ext >= 0x8000000Au) {
            cpuid_(0x8000000Au, 0, &a, &b, &c, &d);
            v->svm_rev = a & 0xFF; v->svm_asids = b;
            if (d & 1) v->flags |= VIRT_F_GESCHACHTELT_SEITEN;                                 /* NPT */
            if (d & 8) v->flags |= VIRT_F_NRIPS;
            if (b > 1) v->flags |= VIRT_F_VPID_ASID;
        }
        v->flags |= VIRT_F_UNRESTRICTED;                                                       /* SVM fuehrt Real Mode ohne Zusatz aus */
    } else {
        v->status = VIRT_NICHT_UNTERSTUETZT;
    }
}
