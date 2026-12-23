/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Messtest fuer den CPU-Interpreter (32-Bit-Flachmodus, ca. 393 Mio Befehle, Pruefsumme hash=9a819567 muss unveraendert bleiben).
 *   nasm -f bin tools/vmcpu_bench.asm -o /tmp/b.bin; gcc -O2 -w -Iuserlib tools/vmcpu_bench.c -o /tmp/b; /tmp/b /tmp/b.bin   (optional 2. Argument: Befehlsgrenze) */
#define VMCPU_IMPL
#include "vmcpu.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <stdlib.h>
static uint8_t ram[0x100000];
int main(int argc,char**argv){
  FILE*f=fopen(argv[1],"rb"); fread(ram+0x1000,1,4096,f); fclose(f);
  vm_cpu c; memset(&c,0,sizeof c); c.gen=6; vm_cpu_reset(&c);
  c.ram=ram; c.ram_size=sizeof ram; c.a20=1; c.phys_mask=0xFFFFFFFFu;
  for(int s=0;s<6;s++){ c.s[s].sel=0; c.s[s].base=0; c.s[s].limit=0xFFFFFFFF; c.s[s].big=1; c.s[s].acc=s==VM_CS?0x9B:0x93; c.s[s].fl=VM_FL_R|VM_FL_W|(s==VM_CS?VM_FL_CODE:0);}
  c.eip=0x1000; c.eflags=2;
  unsigned long long lim=argc>2?strtoull(argv[2],0,10):400000000ull; struct timespec a,b; clock_gettime(CLOCK_MONOTONIC,&a);
  static int z0; int st; while(!c.halted && c.zaehler<lim) vm_cpu_laufen(&c,32,&z0,&z0,&z0,&st);
  clock_gettime(CLOCK_MONOTONIC,&b);
  double t=(b.tv_sec-a.tv_sec)+(b.tv_nsec-a.tv_nsec)/1e9;
  uint32_t h=0; for(unsigned i=0;i<sizeof ram;i++) h=h*31+ram[i];
  for(int i=0;i<8;i++) h=h*31+(uint32_t)c.r[i];
  printf("Befehle=%llu Zeit=%.2fs MIPS=%.1f hash=%08x eip=%x edx=%08x\n",(unsigned long long)c.zaehler,t,c.zaehler/t/1e6,h,(unsigned)c.eip,(unsigned)c.r[2]);
}
