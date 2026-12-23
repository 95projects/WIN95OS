/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AML_OPCODES_H
#define AML_OPCODES_H

/*
 * AML-Opcode-Konstanten, gemeinsam fuer aml.c (Stufe 1) und
 * aml_exec.c (Stufe 2) -- Werte 1:1 aus ACPI 6.5 Kapitel 20 ("AML
 * Byte Stream Byte Values", Tabelle 20.2). Siehe aml.h fuer die
 * Gesamteinordnung.
 */

#define AML_OP_ZERO            0x00
#define AML_OP_ONE             0x01
#define AML_OP_ALIAS           0x06
#define AML_OP_NAME            0x08
#define AML_OP_BYTE_PREFIX     0x0A
#define AML_OP_WORD_PREFIX     0x0B
#define AML_OP_DWORD_PREFIX    0x0C
#define AML_OP_STRING_PREFIX   0x0D
#define AML_OP_QWORD_PREFIX    0x0E
#define AML_OP_SCOPE           0x10
#define AML_OP_BUFFER          0x11
#define AML_OP_PACKAGE         0x12
#define AML_OP_VARPACKAGE      0x13
#define AML_OP_METHOD          0x14
#define AML_OP_EXTERNAL        0x15
#define AML_OP_DUAL_NAME       0x2E
#define AML_OP_MULTI_NAME      0x2F
#define AML_OP_EXT_PREFIX      0x5B
#define AML_OP_ROOT_CHAR       0x5C
#define AML_OP_PARENT_PREFIX   0x5E
#define AML_OP_LOCAL0          0x60   /* bis 0x67 = Local7 */
#define AML_OP_ARG0            0x68   /* bis 0x6E = Arg6 */
#define AML_OP_STORE           0x70
#define AML_OP_REFOF           0x71
#define AML_OP_ADD             0x72
#define AML_OP_CONCAT          0x73
#define AML_OP_SUBTRACT        0x74
#define AML_OP_INCREMENT       0x75
#define AML_OP_DECREMENT       0x76
#define AML_OP_MULTIPLY        0x77
#define AML_OP_DIVIDE          0x78
#define AML_OP_SHL             0x79
#define AML_OP_SHR             0x7A
#define AML_OP_AND             0x7B
#define AML_OP_NAND            0x7C
#define AML_OP_OR              0x7D
#define AML_OP_NOR             0x7E
#define AML_OP_XOR             0x7F
#define AML_OP_NOT             0x80
#define AML_OP_FINDSETLEFT     0x81
#define AML_OP_FINDSETRIGHT    0x82
#define AML_OP_DEREFOF         0x83
#define AML_OP_CONCATRES       0x84
#define AML_OP_MOD             0x85
#define AML_OP_NOTIFY          0x86
#define AML_OP_SIZEOF          0x87
#define AML_OP_INDEX           0x88
#define AML_OP_MATCH           0x89
#define AML_OP_CREATE_DWORD    0x8A
#define AML_OP_CREATE_WORD     0x8B
#define AML_OP_CREATE_BYTE     0x8C
#define AML_OP_CREATE_BIT      0x8D
#define AML_OP_OBJECTTYPE      0x8E
#define AML_OP_CREATE_QWORD    0x8F
#define AML_OP_LAND            0x90
#define AML_OP_LOR             0x91
#define AML_OP_LNOT            0x92
#define AML_OP_LEQUAL          0x93
#define AML_OP_LGREATER        0x94
#define AML_OP_LLESS           0x95
#define AML_OP_TOBUFFER        0x96
#define AML_OP_TODECSTRING     0x97
#define AML_OP_TOHEXSTRING     0x98
#define AML_OP_TOINTEGER       0x99
#define AML_OP_TOSTRING        0x9C
#define AML_OP_COPYOBJECT      0x9D
#define AML_OP_MID             0x9E
#define AML_OP_CONTINUE        0x9F
#define AML_OP_IF              0xA0
#define AML_OP_ELSE            0xA1
#define AML_OP_WHILE           0xA2
#define AML_OP_NOOP            0xA3
#define AML_OP_RETURN          0xA4
#define AML_OP_BREAK           0xA5
#define AML_OP_BREAKPOINT      0xCC
#define AML_OP_ONES            0xFF

/* Extended-Opcodes (nach 0x5B) */
#define AML_EXT_MUTEX          0x01
#define AML_EXT_EVENT          0x02
#define AML_EXT_COND_REFOF     0x12
#define AML_EXT_CREATE_FIELD   0x13
#define AML_EXT_LOADTABLE      0x1F
#define AML_EXT_LOAD           0x20
#define AML_EXT_STALL          0x21
#define AML_EXT_SLEEP          0x22
#define AML_EXT_ACQUIRE        0x23
#define AML_EXT_SIGNAL         0x24
#define AML_EXT_WAIT           0x25
#define AML_EXT_RESET          0x26
#define AML_EXT_RELEASE        0x27
#define AML_EXT_FROM_BCD       0x28
#define AML_EXT_TO_BCD         0x29
#define AML_EXT_REVISION       0x30
#define AML_EXT_DEBUG          0x31
#define AML_EXT_FATAL          0x32
#define AML_EXT_TIMER          0x33
#define AML_EXT_OPREGION       0x80
#define AML_EXT_FIELD          0x81
#define AML_EXT_DEVICE         0x82
#define AML_EXT_PROCESSOR      0x83
#define AML_EXT_POWERRES       0x84
#define AML_EXT_THERMALZONE    0x85
#define AML_EXT_INDEXFIELD     0x86
#define AML_EXT_BANKFIELD      0x87
#define AML_EXT_DATAREGION     0x88

#endif /* AML_OPCODES_H */
