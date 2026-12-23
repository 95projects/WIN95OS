/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
static inline int sc(int nr, int a, int b, int c) { int r; __asm__ volatile("int $0x80" : "=a"(r) : "0"(nr), "b"(a), "c"(b), "d"(c) : "memory"); return r; }
static void out(const char* s) { int n = 0; while (s[n]) n++; sc(4, 1, (int)s, n); }
int main_c(void) {
    int pid = sc(2, 0, 0, 0);
    if (pid == 0) { out("kind\n"); sc(1, 9, 0, 0); }
    int st = 0; int w = sc(114, pid, (int)&st, 0);
    out(w == pid ? "eltern ok\n" : "eltern FAIL\n");
    if (((st >> 8) & 255) == 9) out("status ok\n"); else out("status FAIL\n");
    return 0;
}
__asm__(".globl _start\n_start:\n call main_c\n mov %eax, %ebx\n mov $252, %eax\n int $0x80\n");
