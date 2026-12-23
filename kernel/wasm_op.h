/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Interne Operationscodes des uebersetzten WebAssembly-Codes. Werte unter 0x100 sind die Original-Opcodes (Zahlen, Laden/Speichern). */
#ifndef WASM_OP_H
#define WASM_OP_H
enum {
    OP_UNREACHABLE = 0x100, OP_IF, OP_JMP, OP_BR, OP_BR_IF, OP_BR_TABLE, OP_RETURN, OP_CALL, OP_CALL_INDIRECT,
    OP_DROP, OP_DROP2, OP_SELECT, OP_SELECT2,
    OP_LGET, OP_LSET, OP_LTEE, OP_LGET2, OP_LSET2, OP_LTEE2, OP_GGET, OP_GSET, OP_GGET2, OP_GSET2,
    OP_TABLE_GET, OP_TABLE_SET, OP_I32_CONST, OP_I64_CONST, OP_REF_NULL, OP_REF_IS_NULL, OP_REF_FUNC,
    OP_MEM_INIT, OP_DATA_DROP, OP_MEM_COPY, OP_MEM_FILL, OP_TABLE_INIT, OP_ELEM_DROP, OP_TABLE_COPY,
    OP_TABLE_GROW, OP_TABLE_SIZE, OP_TABLE_FILL, OP_RETURN_CALL, OP_RETURN_CALL_INDIRECT,
    OP_SAT_BASIS = 0x200,                 /* 0x200..0x207 */
    OP_SIMD_BASIS = 0x400                 /* 0x400 + Unter-Opcode (< 0x100) */
};
#endif
