/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SVM_H
#define SVM_H
#include <stdint.h>
/* Hardware-Virtualisierung Stufe 1 (AMD-V): kurzer Gast-Test, danach wird alles wieder ausgeschaltet. */
struct svm_bericht {
    int32_t  ergebnis;                 /* 0 Test bestanden, 1 nicht moeglich (Grund im Text), 2 Fehler/Abweichung */
    uint32_t exits;
    uint32_t exit_code[16], exit_info1[16];
    uint32_t port, port_wert, cpuid_ebx, cpuid_edx, cpuid_ecx, gast_speicher;
    uint64_t gast_rax, letzte_rip, letzte_info2;
    char     text[640];                /* fertiger Bericht, Zeilen mit '\n' */
};
void svm_gast_test(struct svm_bericht* b);
#endif
