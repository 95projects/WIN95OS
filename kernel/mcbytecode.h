/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MCBYTECODE_H
#define MCBYTECODE_H
/*
 * mcbytecode.h — Bytecode-Format von MiniC: Befehle, Typcodes, Eingebaute-Funktionen-IDs, Strukturen.
 * Gemeinsam fuer den Uebersetzer/die Benutzer-VM (userlib/minickern.h) und die Treiber-VM im Kernel
 * (kernel/mcdrv.c). Eine Aenderung hier betrifft beide; MC_EXP_MAGIC in minickern.h hochzaehlen.
 */
#include <stdint.h>
#define MC_NAME 24

enum { MT_INT, MT_FLT, MT_STR, MT_ARR, MT_NONE };
/* Typcodes fuer Deklarationen */
enum { MY_INT, MY_FLT, MY_STR, MY_VAR, MY_VOID };
enum {
    OP_PUSHI, OP_PUSHK, OP_PUSHS, OP_PUSHNONE, OP_POP, OP_DUP, OP_DUP2,
    OP_LOADL, OP_STOREL, OP_LOADG, OP_STOREG, OP_CONVL,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_NEG, OP_NOT, OP_TOBOOL,
    OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE,
    OP_JMP, OP_JZ, OP_JFK, OP_JTK,
    OP_ARRNEW, OP_ALOAD, OP_ASTORE,
    OP_CALL, OP_CALLB, OP_RET, OP_ENTER, OP_HALT
};

typedef struct { uint8_t op, b; uint16_t line; int32_t a; } mc_ins;
typedef struct { char name[MC_NAME]; int32_t entry; int16_t nparams, nlocals; uint8_t defined, ret; int32_t call_line; } mc_fn;

enum { B_PRINT, B_WRITE, B_INPUT, B_CLS, B_ABS, B_SQRT, B_SIN, B_COS, B_TAN, B_ATAN, B_ATAN2, B_EXP, B_LOG, B_POW, B_FLOOR, B_CEIL,
       B_ROUND, B_MIN, B_MAX, B_RND, B_SEED, B_TOINT, B_TOFLOAT, B_STR, B_NUM, B_ISNUM, B_LEN, B_SUBSTR, B_FIND, B_CHR, B_ORD,
       B_UPPER, B_LOWER, B_TICKS, B_SLEEP, B_EXIT,
       B_WINDOW, B_COLOR, B_CLEAR, B_PIXEL, B_LINE, B_RECT, B_FRECT, B_CIRCLE, B_FCIRCLE, B_TEXT, B_FLIP, B_KEY, B_CLICK,
       B_MOUSEX, B_MOUSEY,
       /* ab hier: Bit-Operationen (ueberall) und Treiber-Funktionen (nur in Treibern, siehe mcdrv.h) */
       B_BAND, B_BOR, B_BXOR, B_SHL, B_SHR, B_BNOT,
       B_INB, B_INW, B_INL, B_OUTB, B_OUTW, B_OUTL, B_PCIR, B_PCIW, B_MAUSS, B_TASTES, B_WARTE,
       B_ZEIGER };   /* ganz hinten angehaengt: bestehender Bytecode bleibt gueltig */

#endif
