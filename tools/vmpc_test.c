/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VMCPU_IMPL
#define VMPC_IMPL
#include "vmpc.h"
static uint8_t img[1440*1024];
static int dl(void* h,int lw,uint32_t lba,uint32_t n,void* p){ (void)h;(void)lw; if((lba+n)*512>sizeof img) return 0; memcpy(p,img+lba*512,n*512); return 1;}
static int ds(void* h,int lw,uint32_t lba,uint32_t n,const void* p){ (void)h;(void)lw; memcpy(img+lba*512,p,n*512); return 1;}
static void uz(void* h,int*J,int*M,int*T,int*s,int*m,int*x){(void)h;*J=2026;*M=10;*T=24;*s=12;*m=34;*x=56;}
static uint8_t gl[16];
static const uint8_t* sf(void* h,int c){(void)h; for(int i=0;i<16;i++) gl[i]=(c>=32&&c<127)?0x7E:0; return gl;}
int main(int argc,char**argv){
  FILE*f=fopen(argv[1],"rb"); fread(img,1,sizeof img,f); fclose(f);
  static uint8_t ram[2*1024*1024], pl[4*65536]; static vm_pc pc;
  pc.disk_lesen=dl; pc.disk_schreiben=ds; pc.uhrzeit=uz; pc.schrift=sf;
  if(!vm_pc_init(&pc,ram,sizeof ram,pl)) return 2;
  vm_pc_laufwerk_setzen(&pc,0,2880,1,0);
  vm_pc_neustart(&pc);
  int tot=0; for(int i=0;i<200;i++){ if(i==50){vm_pc_taste(&pc,0x1E,1,0);vm_pc_taste(&pc,0x1E,0,0);} tot+=vm_pc_laufen(&pc,50000);}
  printf("befehle=%d halted=%d shutdown=%d ticks=%u\n",tot,pc.cpu.halted,pc.cpu.shutdown,*(uint32_t*)(ram+0x46C));
  for(int r=0;r<25;r++){ char z[81]; for(int c=0;c<80;c++){uint8_t ch=pl[r*80+c]; z[c]=ch>=32&&ch<127?ch:' ';} z[80]=0; int e=79; while(e>=0&&z[e]==' ')z[e--]=0; if(z[0]) printf("|%s\n",z);}
  return 0;
}
