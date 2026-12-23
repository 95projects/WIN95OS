/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Differenzentester: fuehrt zufaellige x86-64-Befehle auf dem Host-Prozessor und in vmcpu.h aus und vergleicht Register, Flags, Speicher.
 * Aufruf: vmcpu_diff [Anzahl] [Seed] [Klasse: int|sse|all] [-v]
 * Der Host muss ein x86-64 sein. Der Speicher des Gastes liegt an denselben Adressen wie der des Hosts (mmap bei 0x100000). */
#define _GNU_SOURCE
#define VMCPU_IMPL
#include "vmcpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>

typedef struct { uint64_t r[16]; uint64_t xmm[32]; uint64_t flags; uint32_t mxcsr; uint32_t pad; } hs_t;
hs_t g_in, g_out;
uint64_t g_realrsp, g_calleesave[6];
extern void hrun(void* code);
__asm__(".pushsection .text\n.intel_syntax noprefix\n.globl hrun\nhrun:\n"
  "push rbx\npush rbp\npush r12\npush r13\npush r14\npush r15\n"
  "mov [rip+g_realrsp], rsp\n"
  "mov r15, rdi\n"
  "lea rax, [rip+g_in]\n"
  "movdqu xmm0, [rax+128+0]\nmovdqu xmm1, [rax+128+16]\nmovdqu xmm2, [rax+128+32]\nmovdqu xmm3, [rax+128+48]\n"
  "movdqu xmm4, [rax+128+64]\nmovdqu xmm5, [rax+128+80]\nmovdqu xmm6, [rax+128+96]\nmovdqu xmm7, [rax+128+112]\n"
  "movdqu xmm8, [rax+128+128]\nmovdqu xmm9, [rax+128+144]\nmovdqu xmm10, [rax+128+160]\nmovdqu xmm11, [rax+128+176]\n"
  "movdqu xmm12, [rax+128+192]\nmovdqu xmm13, [rax+128+208]\nmovdqu xmm14, [rax+128+224]\nmovdqu xmm15, [rax+128+240]\n"
  "ldmxcsr [rax+392]\n"
  "push qword ptr [rax+384]\npopfq\n"
  "mov rcx, [rax+8]\nmov rdx, [rax+16]\nmov rbx, [rax+24]\nmov rsp, [rax+32]\nmov rbp, [rax+40]\nmov rsi, [rax+48]\nmov rdi, [rax+56]\n"
  "mov r8, [rax+64]\nmov r9, [rax+72]\nmov r10, [rax+80]\nmov r11, [rax+88]\nmov r12, [rax+96]\nmov r13, [rax+104]\nmov r14, [rax+112]\n"
  "mov r15, [rax+120]\nmov rax, [rax+0]\n"
  "jmp [rip+g_codeptr]\n"
  ".globl hret\nhret:\n"
  "mov [rip+g_out+0], rax\nlea rax, [rip+g_out]\n"
  "mov [rax+8], rcx\nmov [rax+16], rdx\nmov [rax+24], rbx\nmov [rax+32], rsp\nmov [rax+40], rbp\nmov [rax+48], rsi\nmov [rax+56], rdi\n"
  "mov [rax+64], r8\nmov [rax+72], r9\nmov [rax+80], r10\nmov [rax+88], r11\nmov [rax+96], r12\nmov [rax+104], r13\nmov [rax+112], r14\nmov [rax+120], r15\n"
  "mov rsp, [rip+g_realrsp]\n"
  "pushfq\npop qword ptr [rax+384]\n"
  "movdqu [rax+128+0], xmm0\nmovdqu [rax+128+16], xmm1\nmovdqu [rax+128+32], xmm2\nmovdqu [rax+128+48], xmm3\n"
  "movdqu [rax+128+64], xmm4\nmovdqu [rax+128+80], xmm5\nmovdqu [rax+128+96], xmm6\nmovdqu [rax+128+112], xmm7\n"
  "movdqu [rax+128+128], xmm8\nmovdqu [rax+128+144], xmm9\nmovdqu [rax+128+160], xmm10\nmovdqu [rax+128+176], xmm11\n"
  "movdqu [rax+128+192], xmm12\nmovdqu [rax+128+208], xmm13\nmovdqu [rax+128+224], xmm14\nmovdqu [rax+128+240], xmm15\n"
  "stmxcsr [rax+392]\n"
  "pop r15\npop r14\npop r13\npop r12\npop rbp\npop rbx\nret\n"
  ".att_syntax\n.popsection\n");
void* g_codeptr;
extern char hret[];

static sigjmp_buf sj;
static volatile int sigfault;
static void onsig(int s, siginfo_t* si, void* uc) { (void)si; (void)uc; sigfault = s; siglongjmp(sj, 1); }

static uint64_t rs = 88172645463325252ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static uint64_t rv64(void) {
    switch (rnd() % 10) {
    case 0: return 0; case 1: return ~0ull; case 2: return 1; case 3: return 0x8000000000000000ull;
    case 4: return 0x7FFFFFFFFFFFFFFFull; case 5: return rnd() & 0xFF; case 6: return rnd() & 0xFFFFFFFFull; case 7: return (uint64_t)(int64_t)(int32_t)rnd();
    default: return rnd();
    }
}
static uint32_t fbits(void) {   /* interessante float-Muster */
    switch (rnd() % 12) {
    case 0: return 0; case 1: return 0x80000000u; case 2: return 0x7F800000u; case 3: return 0xFF800000u; case 4: return 0x7FC00000u; case 5: return 0x7FA00000u;
    case 6: return 0x3F800000u; case 7: return 0xBF800000u; case 8: return 0x00000001u; case 9: return 0x7F7FFFFFu; default: return (uint32_t)rnd();
    }
}
static uint64_t dbits(void) {
    switch (rnd() % 12) {
    case 0: return 0; case 1: return 0x8000000000000000ull; case 2: return 0x7FF0000000000000ull; case 3: return 0xFFF0000000000000ull; case 4: return 0x7FF8000000000000ull; case 5: return 0x7FF4000000000000ull;
    case 6: return 0x3FF0000000000000ull; case 7: return 0xBFF0000000000000ull; case 8: return 1; case 9: return 0x7FEFFFFFFFFFFFFFull; default: return rnd();
    }
}

#define HB 0x100000u
#define HBSZ 0x2000u
static uint8_t *hbuf, *hcode;
#define VRAM 0x200000u
static uint8_t* vram;
static vm_cpu c;

typedef struct { uint8_t b[24]; int n; uint32_t fmask; int cls; } ins_t;   /* cls: 0 int, 1 sse */

static void put(ins_t* x, uint8_t v) { x->b[x->n++] = v; }

/* ModRM mit Speicher ueber RBX (oder R11 durch REX.B): mod 0/1/2, oder Registerform */
static void modrm_gen(ins_t* x, int rex, int allow_mem, int reg_fixed, int regsel, int* ismem, int immlen_after) {
    (void)immlen_after;
    int mem = allow_mem && (rnd() % 100 < 55);
    *ismem = mem;
    int reg = reg_fixed >= 0 ? reg_fixed : (int)(rnd() & 7);
    (void)regsel; (void)rex;
    if (!mem) { put(x, (uint8_t)(0xC0 | (reg << 3) | (int)(rnd() & 7))); return; }
    int mod = (int)(rnd() % 3);
    put(x, (uint8_t)((mod << 6) | (reg << 3) | 3));
    int align16 = (rnd() % 100) < 85;
    if (mod == 1) { int d = (int)(rnd() % 17) - 8; if (align16) d *= 16; else d = (int)(rnd() % 100) - 50; put(x, (uint8_t)d); }
    if (mod == 2) { int32_t d = (int32_t)(rnd() % 1024) - 512; if (align16) d &= ~15; uint32_t u = (uint32_t)d; put(x, (uint8_t)u); put(x, (uint8_t)(u >> 8)); put(x, (uint8_t)(u >> 16)); put(x, (uint8_t)(u >> 24)); }
}
static void imm_n(ins_t* x, int n) { for (int i = 0; i < n; i++) put(x, (uint8_t)rnd()); }

static const uint8_t sse_ops_np[] = { 0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x28,0x29,0x2B,0x2E,0x2F,0x50,0x51,0x52,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x5B,0x5C,0x5D,0x5E,0x5F,0xC2,0xC6 };
static const uint8_t sse_ops_66[] = { 0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x28,0x29,0x2B,0x2E,0x2F,0x50,0x51,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x5B,0x5C,0x5D,0x5E,0x5F,
    0x60,0x61,0x62,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,0x6B,0x6C,0x6D,0x6E,0x6F,0x70,0x71,0x72,0x73,0x74,0x75,0x76,0x7E,0x7F,0xC2,0xC4,0xC5,0xC6,
    0xD1,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,0xDB,0xDC,0xDD,0xDE,0xDF,0xE0,0xE1,0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xEB,0xEC,0xED,0xEE,0xEF,
    0xF1,0xF2,0xF3,0xF4,0xF5,0xF6,0xF8,0xF9,0xFA,0xFB,0xFC,0xFD,0xFE };
static const uint8_t sse_ops_f3[] = { 0x10,0x11,0x2A,0x2C,0x2D,0x51,0x52,0x53,0x58,0x59,0x5A,0x5B,0x5C,0x5D,0x5E,0x5F,0x6F,0x7E,0x7F,0xC2,0xE6,0x70 };
static const uint8_t sse_ops_f2[] = { 0x10,0x11,0x2A,0x2C,0x2D,0x51,0x58,0x59,0x5A,0x5C,0x5D,0x5E,0x5F,0xC2,0xE6,0x70,0xF0 };

static void gen_sse(ins_t* x) {
    x->cls = 1; x->fmask = 0x8D5;
    int pf = (int)(rnd() % 4);   /* 0 none 1 66 2 F3 3 F2 */
    uint8_t op;
    if (pf == 0) op = sse_ops_np[rnd() % sizeof sse_ops_np];
    else if (pf == 1) op = sse_ops_66[rnd() % sizeof sse_ops_66];
    else if (pf == 2) op = sse_ops_f3[rnd() % sizeof sse_ops_f3];
    else op = sse_ops_f2[rnd() % sizeof sse_ops_f2];
    if (pf == 1) put(x, 0x66); else if (pf == 2) put(x, 0xF3); else if (pf == 3) put(x, 0xF2);
    int rex = 0;
    if (rnd() % 100 < 50) { rex = 0x40 | (int)(rnd() & 7) /* W R X */ ; if (rnd() & 1) rex |= 1; /* B waehlt r11 bei Speicher */ put(x, (uint8_t)rex); }
    put(x, 0x0F); put(x, op);
    int ismem;
    modrm_gen(x, rex, 1, op == 0x71 || op == 0x72 || op == 0x73 ? ((op == 0x71 ? (int[]){2,4,6,2}[rnd()&3] : op == 0x72 ? (int[]){2,4,6,2}[rnd()&3] : (int[]){2,3,6,7}[rnd()&3])) : -1, 0, &ismem, 0);
    if (op == 0x71 || op == 0x72 || op == 0x73) { x->b[x->n - 1] = x->b[x->n - 1]; }
    int immn = (op == 0xC2 || op == 0xC6 || op == 0x70 || op == 0xC4 || op == 0xC5 || op == 0x71 || op == 0x72 || op == 0x73) ? 1 : 0;
    if (op == 0xC2) { put(x, (uint8_t)(rnd() % 8)); immn = 0; }
    imm_n(x, immn);
    (void)ismem;
}

static void gen_sse4(ins_t* x) {
    x->cls = 1; x->fmask = 0x8D5;
    static const uint8_t o38[] = { 0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0x10,0x14,0x15,0x17,0x1C,0x1D,0x1E,0x20,0x21,0x22,0x23,0x24,0x25,0x28,0x29,0x2A,0x2B,
        0x30,0x31,0x32,0x33,0x34,0x35,0x37,0x38,0x39,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F,0x40,0x41 };
    static const uint8_t o3a[] = { 0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F,0x14,0x15,0x16,0x17,0x20,0x21,0x22,0x40,0x41,0x42,0x44,0x60,0x61,0x62,0x63 };
    int k = (int)(rnd() % 10), rex = 0, ismem;
    if (k < 4) {                                         /* 66 0F 38 */
        uint8_t op = o38[rnd() % sizeof o38];
        put(x, 0x66); if (rnd() % 100 < 40) { rex = 0x40 | (int)(rnd() & 7); if (rnd() & 1) rex |= 1; put(x, (uint8_t)rex); }
        put(x, 0x0F); put(x, 0x38); put(x, op);
        modrm_gen(x, rex, op != 0x2A ? 1 : 1, -1, 0, &ismem, 0);
        if (op == 0x2A && !ismem) x->b[x->n - 1] = (uint8_t)(0x00 | (x->b[x->n - 1] & 0x3F)), x->b[x->n - 1] = 0x43;   /* nur Speicher */
    } else if (k < 8) {                                  /* 66 0F 3A */
        uint8_t op = o3a[rnd() % sizeof o3a];
        put(x, 0x66); if (rnd() % 100 < 40) { rex = 0x40 | (int)(rnd() & 7); if (rnd() & 1) rex |= 1; put(x, (uint8_t)rex); }
        put(x, 0x0F); put(x, 0x3A); put(x, op);
        modrm_gen(x, rex, 1, -1, 0, &ismem, 1);
        uint8_t im = (uint8_t)rnd();
        if (op >= 0x08 && op <= 0x0B) im |= 8;           /* keine Genauigkeitsausnahme melden */
        if (op >= 0x60 && op <= 0x63) im &= 0x7F;
        put(x, im);
    } else if (k == 8) {                                 /* SSE3 */
        static const struct { uint8_t pf, op; } t[] = { {0x66,0x7C},{0x66,0x7D},{0xF2,0x7C},{0xF2,0x7D},{0x66,0xD0},{0xF2,0xD0},{0xF2,0xF0},{0xF3,0x12},{0xF3,0x16},{0xF2,0x12} };
        int i = (int)(rnd() % 10);
        put(x, t[i].pf); put(x, 0x0F); put(x, t[i].op);
        modrm_gen(x, 0, 1, -1, 0, &ismem, 0);
        if (t[i].op == 0xF0 && !ismem) x->b[x->n - 1] = 0x43;
    } else {                                             /* CRC32 / MOVBE */
        int crc = rnd() & 1, f1 = rnd() & 1;
        if (crc) put(x, 0xF2);
        else if (rnd() & 1) put(x, 0x66);
        if (rnd() & 1) { rex = 0x48; put(x, (uint8_t)rex); }
        put(x, 0x0F); put(x, 0x38); put(x, f1 ? 0xF1 : 0xF0);
        modrm_gen(x, rex, 1, -1, 0, &ismem, 0);
        if (!crc && !ismem) x->b[x->n - 1] = 0x43;
    }
}

static void gen_int(ins_t* x) {
    x->cls = 0; x->fmask = 0x8D5;
    int rex = 0;
    int o66 = (rnd() % 100) < 12;
    if (o66) put(x, 0x66);
    if (rnd() % 100 < 75) { rex = 0x40 | (int)(rnd() & 15); put(x, (uint8_t)rex); }
    int ismem;
    int k = (int)(rnd() % 32);
    int w = (rex & 8) != 0;
    int immsz = o66 ? 2 : 4;
    switch (k) {
    case 0: case 1: case 2: case 3: {   /* ALU r/m, r  und  r, r/m */
        int alu = (int)(rnd() % 8), form = (int)(rnd() % 4);
        put(x, (uint8_t)(alu * 8 + form)); modrm_gen(x, rex, 1, -1, 0, &ismem, 0);
        if (alu == 1 || alu == 4 || alu == 6) x->fmask &= ~0x10u;
        break; }
    case 4: case 5: {                   /* ALU Gruppe 80/81/83 */
        int op = (int[]){0x80, 0x81, 0x83}[rnd() % 3]; put(x, (uint8_t)op);
        int alu = (int)(rnd() % 8); modrm_gen(x, rex, 1, alu, 0, &ismem, 0);
        imm_n(x, op == 0x81 ? immsz : 1);
        if (alu == 1 || alu == 4 || alu == 6) x->fmask &= ~0x10u;
        break; }
    case 6: put(x, (uint8_t)(0x84 + (rnd() & 1))); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); x->fmask &= ~0x10u; break;
    case 7: put(x, (uint8_t)(0x86 + (rnd() & 1))); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); break;
    case 8: put(x, (uint8_t)(0x88 + (rnd() & 3))); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); break;
    case 9: put(x, 0x8D); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); if (!ismem) { x->n = 0; put(x, 0x90); } break;
    case 10: case 11: {                 /* Schiebebefehle */
        int op = (int[]){0xC0, 0xC1, 0xD0, 0xD1, 0xD2, 0xD3}[rnd() % 6]; put(x, (uint8_t)op);
        int sub = (int)(rnd() % 8); if (sub == 6) sub = 4;
        modrm_gen(x, rex, 1, sub, 0, &ismem, 0);
        if (op < 0xD0) { uint8_t cnt = (uint8_t)(rnd() % 70); put(x, cnt); if ((cnt & (w && (op & 1) ? 63 : 31)) != 1) x->fmask &= ~0x800u; }
        else x->fmask &= ~0x800u;
        if (op >= 0xD2) x->fmask &= ~0x800u;
        x->fmask &= ~0x10u;
        if (sub < 4) x->fmask &= 0x801u;       /* Rotationen: nur CF/OF */
        break; }
    case 12: case 13: {                 /* F6/F7: test not neg mul imul div idiv */
        int op = 0xF6 + (int)(rnd() & 1); put(x, (uint8_t)op);
        int sub = (int)(rnd() % 8); modrm_gen(x, rex, 1, sub, 0, &ismem, 0);
        if (sub < 2) { imm_n(x, op == 0xF6 ? 1 : immsz); x->fmask &= ~0x10u; }
        else if (sub == 2) x->fmask = 0;
        else if (sub == 3) x->fmask = 0x8D5;
        else if (sub == 4 || sub == 5) x->fmask &= 0x801u;
        else x->fmask = 0;
        break; }
    case 14: {                          /* inc/dec FE/FF */
        int op = 0xFE + (int)(rnd() & 1); put(x, (uint8_t)op);
        modrm_gen(x, rex, 1, (int)(rnd() & 1), 0, &ismem, 0); break; }
    case 15: case 16: {                 /* 0F AF, 0F B6.. */
        uint8_t op = (uint8_t[]){0xAF, 0xB6, 0xB7, 0xBE, 0xBF}[rnd() % 5];
        put(x, 0x0F); put(x, op); modrm_gen(x, rex, 1, -1, 0, &ismem, 0);
        if (op == 0xAF) x->fmask &= 0x801u;
        break; }
    case 17: {                          /* BT-Gruppe */
        int o = (int[]){0xA3, 0xAB, 0xB3, 0xBB}[rnd() % 4];
        put(x, 0x0F); put(x, (uint8_t)o); modrm_gen(x, rex, 0, -1, 0, &ismem, 0); x->fmask = 0x001; break; }
    case 18: {
        put(x, 0x0F); put(x, 0xBA); modrm_gen(x, rex, 1, 4 + (int)(rnd() & 3), 0, &ismem, 0); imm_n(x, 1); x->fmask = 0x001; break; }
    case 19: {
        put(x, 0x0F); put(x, (uint8_t)(0xBC + (rnd() & 1))); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); x->fmask = 0x040; break; }
    case 20: {                          /* shld/shrd */
        uint8_t op = (uint8_t[]){0xA4, 0xA5, 0xAC, 0xAD}[rnd() % 4];
        put(x, 0x0F); put(x, op); modrm_gen(x, rex, 1, -1, 0, &ismem, 0);
        if (!(op & 1)) { uint8_t cnt = (uint8_t)(rnd() % 40); if (o66 && !w) cnt = (uint8_t)(rnd() % 17); put(x, cnt); }
        x->fmask &= ~0x810u; if (o66 && !w) x->n = 0, put(x, 0x90);
        if (op & 1) { x->fmask &= ~0x800u; }
        break; }
    case 21: put(x, 0x0F); put(x, (uint8_t)(0x40 + (rnd() & 15))); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); break;
    case 22: put(x, 0x0F); put(x, (uint8_t)(0x90 + (rnd() & 15))); modrm_gen(x, rex, 1, 0, 0, &ismem, 0); break;
    case 23: put(x, 0x0F); put(x, (uint8_t)(0xB0 + (rnd() & 1))); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); break;
    case 24: put(x, 0x0F); put(x, (uint8_t)(0xC0 + (rnd() & 1))); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); break;
    case 25: if (o66) { x->n = 0; } put(x, 0x0F); put(x, (uint8_t)(0xC8 + (rnd() & 7))); break;
    case 26: put(x, (uint8_t)(rnd() & 1 ? 0x98 : 0x99)); break;
    case 27: put(x, (uint8_t)(0x91 + (rnd() % 7))); break;
    case 28: put(x, 0x63); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); break;
    case 29: put(x, (uint8_t)(0xB8 + (rnd() & 7))); imm_n(x, w ? 8 : o66 ? 2 : 4); break;
    case 30: put(x, 0x69); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); imm_n(x, immsz); x->fmask &= 0x801u; break;
    default: put(x, 0x6B); modrm_gen(x, rex, 1, -1, 0, &ismem, 0); imm_n(x, 1); x->fmask &= 0x801u; break;
    }
    if (k == 31 || k == 30) { /* imul mit imm */ }
}

static void fill_state(hs_t* s) {
    for (int i = 0; i < 16; i++) s->r[i] = rv64();
    s->r[3] = HB + 0x1000;      /* rbx */
    s->r[11] = HB + 0x1000;     /* r11 */
    s->r[4] = HB + 0x1800;      /* rsp */
    for (int i = 0; i < 16; i++) { if (rnd() & 1) { s->xmm[i*2] = ((uint64_t)fbits() << 32) | fbits(); s->xmm[i*2+1] = ((uint64_t)fbits() << 32) | fbits(); } else { s->xmm[i*2] = dbits(); s->xmm[i*2+1] = dbits(); } }
    s->flags = 0x202 | (rnd() & 0x8D5);
    s->mxcsr = 0x1F80 | ((uint32_t)(rnd() % 4) << 13) | ((rnd() % 4 == 0) ? 0x8040u : 0);
}

int main(int argc, char** argv) {
    long N = argc > 1 ? atol(argv[1]) : 10000;
    if (argc > 2) rs ^= (uint64_t)atoll(argv[2]) * 0x9E3779B97F4A7C15ull;
    const char* cl = argc > 3 ? argv[3] : "all";
    int verbose = argc > 4;
    hbuf = mmap((void*)HB, HBSZ, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (hbuf == MAP_FAILED || (uint64_t)hbuf != HB) { perror("mmap hbuf"); return 2; }
    hcode = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    vram = calloc(1, VRAM + 0x4000);
    { static char alt[65536]; stack_t ss; ss.ss_sp = alt; ss.ss_size = sizeof alt; ss.ss_flags = 0; sigaltstack(&ss, 0); }
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = onsig; sa.sa_flags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, 0); sigaction(SIGFPE, &sa, 0); sigaction(SIGILL, &sa, 0); sigaction(SIGBUS, &sa, 0);
    long bad = 0, faultcmp = 0, hostfault = 0, total = 0, vmfaultonly = 0;
    int shown = 0;
    for (long it = 0; it < N; it++) {
        ins_t x; x.n = 0; x.fmask = 0x8D5;
        int want_sse = !strcmp(cl, "sse") || (!strcmp(cl, "all") && (rnd() & 1));
        if (!strcmp(cl, "sse4")) gen_sse4(&x); else if (want_sse) gen_sse(&x); else gen_int(&x);
        hs_t st; fill_state(&st);
        uint8_t mem0[HBSZ]; for (int i = 0; i < (int)HBSZ; i++) mem0[i] = (uint8_t)rnd();
        /* 16-Byte-Muster haeufiger mit Float-Bitmustern */
        for (int i = 0; i < (int)HBSZ; i += 4) if (rnd() % 3 == 0) { uint32_t f = fbits(); memcpy(mem0 + i, &f, 4); }
        /* Host */
        memcpy(hbuf, mem0, HBSZ);
        memcpy(hcode, x.b, x.n);
        hcode[x.n] = 0xFF; hcode[x.n + 1] = 0x25; hcode[x.n + 2] = 0; hcode[x.n + 3] = 0; hcode[x.n + 4] = 0; hcode[x.n + 5] = 0;
        { uint64_t a = (uint64_t)hret; memcpy(hcode + x.n + 6, &a, 8); }
        g_in.flags = 0; memcpy(&g_in, &st, sizeof st); g_in.pad = 0;
        { hs_t* gi = &g_in; /* layout: r[16]=128B, xmm[32]=256B, flags @ 384, mxcsr @ 392 */ (void)gi; }
        g_codeptr = hcode;
        sigfault = 0;
        int hfault = 0;
        if (sigsetjmp(sj, 1) == 0) hrun(hcode); else hfault = sigfault;
        memcpy(&g_out.flags, &g_out.flags, 0);
        total++;
        /* VM */
        memset(vram, 0, VRAM + 0x4000);
        memcpy(vram + HB, mem0, HBSZ);
        memcpy(vram + 0x1000, x.b, x.n); vram[0x1000 + x.n] = 0xF4;
        memset(&c, 0, sizeof c);
        c.gen = 6; vm_cpu_reset(&c);
        c.ram = vram; c.ram_size = VRAM; c.mmio_lo = c.mmio_hi = 0;
        c.cr0 = 0x11; c.cr4 = 0x200; c.efer = VM_EFER_LME | VM_EFER_LMA | VM_EFER_NXE; c.lma = 1;
        for (int i = 0; i < 6; i++) { c.s[i].base = 0; c.s[i].limit = 0xFFFFFFFFu; c.s[i].big = 0; c.s[i].fl = VM_FL_R | VM_FL_W; c.s[i].acc = 0x93; c.s[i].lng = 0; }
        c.s[VM_CS].lng = 1; c.s[VM_CS].fl = VM_FL_R | VM_FL_W | VM_FL_CODE; c.s[VM_CS].acc = 0x9B; c.s[VM_CS].sel = 0x18; c.cpl = 0; c.l64 = 1;
        c.idt_base = 0x1F000; c.idt_limit = 0;  /* keine Behandlung: jede Ausnahme endet im Doppelfehler/Abschaltung */
        for (int i = 0; i < 16; i++) c.r[i] = st.r[i];
        for (int i = 0; i < 32; i++) c.xmm[i] = st.xmm[i];
        c.eflags = (uint32_t)st.flags; c.mxcsr = st.mxcsr;
        c.eip = 0x1000;
        vm_cpu_schritt(&c);
        int vfault = c.shutdown || c.eip != 0x1000 + (uint64_t)x.n;
        if (hfault || vfault) {
            if (hfault && vfault) faultcmp++;
            else if (hfault) { hostfault++; if (verbose && shown < 20) { shown++; printf("HOSTFAULT(sig %d) vm ok: ", hfault); for (int i = 0; i < x.n; i++) printf("%02x ", x.b[i]); printf("\n"); } bad++; }
            else { vmfaultonly++; bad++; if (shown < 30) { shown++; printf("VMFAULT (exc %d) host ok: ", c.exc_vec); for (int i = 0; i < x.n; i++) printf("%02x ", x.b[i]); printf("\n"); } }
            continue;
        }
        /* vergleichen */
        int diff = 0; char why[256] = "";
        for (int i = 0; i < 16; i++) if (g_out.r[i] != c.r[i]) { diff = 1; snprintf(why + strlen(why), 200, " r%d h=%llx v=%llx", i, (unsigned long long)g_out.r[i], (unsigned long long)c.r[i]); }
        for (int i = 0; i < 32; i++) if (g_out.xmm[i] != c.xmm[i]) { diff = 1; snprintf(why + strlen(why), 200, " x%d.%d h=%llx v=%llx", i / 2, i & 1, (unsigned long long)g_out.xmm[i], (unsigned long long)c.xmm[i]); }
        if (((uint32_t)g_out.flags ^ c.eflags) & x.fmask) { diff = 1; snprintf(why + strlen(why), 200, " fl h=%x v=%x m=%x", (unsigned)g_out.flags & 0xFFF, c.eflags & 0xFFF, x.fmask); }
        if (x.cls == 1 && ((g_out.mxcsr ^ c.mxcsr) & 0x3F)) { diff = 1; snprintf(why + strlen(why), 200, " mxcsr h=%x v=%x", g_out.mxcsr, c.mxcsr); }
        if (memcmp(hbuf, vram + HB, HBSZ)) { diff = 1; for (int i = 0; i < (int)HBSZ; i++) if (hbuf[i] != vram[HB + i]) { snprintf(why + strlen(why), 100, " mem[%x] h=%02x v=%02x", i, hbuf[i], vram[HB + i]); break; } }
        if (diff) {
            bad++;
            if (shown < 30) { shown++; printf("DIFF "); for (int i = 0; i < x.n; i++) printf("%02x ", x.b[i]); printf(":%s\n", why); }
        }
    }
    printf("%s: %ld Tests, %ld Abweichungen (beide Seiten Ausnahme: %ld, nur Host: %ld, nur VM: %ld)\n", cl, total, bad, faultcmp, hostfault, vmfaultonly);
    return bad ? 1 : 0;
}
