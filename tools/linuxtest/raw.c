/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
static long sc(long n,long a,long b,long c){long r;__asm__ volatile("syscall":"=a"(r):"a"(n),"D"(a),"S"(b),"d"(c):"rcx","r11","memory");return r;}
void _start(void){
  const char m[]="Hallo aus Linux auf Win95OS!\n";
  sc(1,1,(long)m,sizeof m-1);
  long p=sc(12,0,0,0); sc(12,p+8192,0,0); *(volatile char*)p='x';
  long q=sc(9,0,4096*3,0)+0; (void)q;
  sc(231,7,0,0);
}
