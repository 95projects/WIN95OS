/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
typedef unsigned int u32; typedef unsigned long long u64;
static inline int sc(int nr, int a, int b, int c, int d, int e, int f) {
    int r; __asm__ volatile("push %%ebp\n mov %7, %%ebp\n int $0x80\n pop %%ebp" : "=a"(r) : "0"(nr), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e), "m"(f) : "memory");
    return r;
}
static int len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void out(const char* s) { sc(4, 1, (int)s, len(s), 0, 0, 0); }
static void hex(u32 v) { char b[11]; b[0]='0'; b[1]='x'; for (int i = 0; i < 8; i++) b[2+i] = "0123456789abcdef"[(v >> (28 - 4*i)) & 15]; b[10]=0; out(b); }
struct ud { u32 entry, base, limit, flags; };
static u32 tlsdata[4] = { 0x11111111, 0x22222222, 0, 0 };
int main_c(int argc, char** argv) {
    int ok = 0, bad = 0;
    out("hallo aus 32 Bit\n");
    out("argc="); hex(argc); out(" argv0="); out(argv[0]); out("\n");
    int pid = sc(20, 0,0,0,0,0,0); out("pid="); hex(pid); out("\n"); if (pid > 0) ok++; else bad++;
    /* mmap2 anonym, schreiben, lesen */
    int a = sc(192, 0, 1 << 20, 3, 0x22, -1, 0); out("mmap2="); hex(a); out("\n");
    if (a > 0 || a < -4096) { volatile u32* p = (u32*)a; p[0] = 0xCAFE; p[(1 << 18) - 1] = 0xBEEF; if (p[0] == 0xCAFE && p[(1<<18)-1] == 0xBEEF) ok++; else bad++; } else bad++;
    /* fstat64 auf stdout */
    u32 st[24]; int r = sc(197, 1, (int)st, 0, 0, 0, 0); out("fstat64="); hex(r); out(" mode="); hex(st[4]); out("\n"); if (r == 0) ok++; else bad++;
    /* clock_gettime */
    u32 ts[2]; r = sc(265, 1, (int)ts, 0, 0, 0, 0); out("clock="); hex(r); out(" s="); hex(ts[0]); out("\n"); if (r == 0 && ts[0] > 1000) ok++; else bad++;
    /* TLS ueber set_thread_area + %gs */
    struct ud u = { (u32)-1, (u32)tlsdata, 15, 0x51 };   /* seg_32bit=1, useable=1(0x40)... */
    r = sc(243, (int)&u, 0, 0, 0, 0, 0); out("set_thread_area="); hex(r); out(" entry="); hex(u.entry); out("\n");
    if (r == 0) {
        u32 sel = u.entry * 8 + 3; u32 v1, v2;
        __asm__ volatile("mov %0, %%gs" : : "r"((unsigned short)sel));
        __asm__ volatile("mov %%gs:0, %0" : "=r"(v1)); __asm__ volatile("mov %%gs:4, %0" : "=r"(v2));
        out("gs:0="); hex(v1); out(" gs:4="); hex(v2); out("\n");
        if (v1 == 0x11111111 && v2 == 0x22222222) ok++; else bad++;
    } else bad++;
    /* writev */
    struct { u32 b, l; } iov[2] = { { (u32)"wri", 3 }, { (u32)"tev\n", 4 } };
    r = sc(146, 1, (int)iov, 2, 0, 0, 0); if (r == 7) ok++; else { bad++; out("writev="); hex(r); out("\n"); }
    out("t32: ok="); hex(ok); out(" bad="); hex(bad); out("\n");
    return bad;
}
__asm__(".globl _start\n_start:\n mov %esp, %eax\n and $-16, %esp\n sub $8, %esp\n lea 4(%eax), %edx\n push %edx\n push (%eax)\n call main_c\n mov %eax, %ebx\n mov $252, %eax\n int $0x80\n");
