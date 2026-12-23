/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define VMCPU_IMPL
#define VMPC_IMPL
#include "vmpc.h"
static uint8_t nvbuf[131072];
static uint8_t *disk, *cdimg; static uint32_t dsec, csec;
static int dl(void* h,int lw,uint32_t lba,uint32_t n,void* p){ (void)h; uint8_t*d=lw==5?cdimg:disk; uint32_t s=lw==5?csec:dsec; if(!d||(uint64_t)lba+n>s) return 0; memcpy(p,d+(size_t)lba*512,(size_t)n*512); return 1;}
static int ds(void* h,int lw,uint32_t lba,uint32_t n,const void* p){ (void)h;(void)lw; if(!disk||(uint64_t)lba+n>dsec) return 0; memcpy(disk+(size_t)lba*512,p,(size_t)n*512); return 1;}
static void uz(void* h,int*J,int*M,int*T,int*s,int*m,int*x){(void)h;*J=2026;*M=10;*T=25;*s=12;*m=34;*x=56;}
static const uint8_t* sf(void* h,int c){(void)h; static uint8_t g[16]; for(int i=0;i<16;i++) g[i]=0; if(c>32&&c<127){ for(int i=2;i<14;i++) g[i]=0x7E; } return g; }
static uint8_t* rd(const char*n,uint32_t*len){FILE*f=fopen(n,"rb");if(!f)return 0;fseek(f,0,SEEK_END);*len=ftell(f);fseek(f,0,SEEK_SET);uint8_t*b=malloc(*len);fread(b,1,*len,f);fclose(f);return b;}
int main(int argc,char**argv){
  double mio=argc>1?atof(argv[1]):100;
  if(argc>2&&strcmp(argv[2],"-")){ uint32_t l; disk=rd(argv[2],&l); dsec=l/512; }
  if(argc>3&&strcmp(argv[3],"-")){ uint32_t l; cdimg=rd(argv[3],&l); csec=l/512; }
  uint32_t ramb=(getenv("RAMMB")?atoi(getenv("RAMMB")):256)<<20; uint8_t*ram=calloc(1,ramb); uint8_t*pl=calloc(1,4*65536); vm_pc*pc=calloc(1,sizeof(vm_pc));
  pc->disk_lesen=dl; pc->disk_schreiben=ds; pc->uhrzeit=uz; pc->schrift=sf;
  if(!vm_pc_init(pc,ram,ramb,pl)) return 2;
  if(disk) vm_pc_laufwerk_setzen(pc,2,dsec,0,0);
  if(cdimg) vm_pc_laufwerk_setzen(pc,5,csec,0,1);
  pc->nv_buf=nvbuf; if(getenv("NV")){ FILE*f=fopen(getenv("NV"),"rb"); if(f){ pc->nv_n=fread(nvbuf,1,sizeof nvbuf,f); fclose(f);} }
  if(getenv("SBK")){ uint32_t l; pc->sb_bund=rd(getenv("SBK"),&l); pc->sb_bund_n=l; }
  pc->uefi_modus=1; if(getenv("CMD")) strncpy(pc->uefi_cmd,getenv("CMD"),511); pc->uefi.dbg=getenv("DBG")!=0;
  vm_pc_neustart(pc);
  uint64_t tot=0, lim=(uint64_t)(mio*1e6); clock_t t0=clock(); char buf[4096]; int sent=0;
  while(tot<lim){ int n=vm_pc_laufen(pc,1000000); tot+=n?n:1; int m=vm_pc_seriell_lesen(pc,buf,sizeof buf); if(m){ fwrite(buf,1,m,stdout); fflush(stdout);} 
    if(getenv("KEYS")&&!sent&&tot>(uint64_t)atof(getenv("KEYS"))*1e6){ sent=1; vm_pc_taste(pc,0x1C,1,0); vm_pc_taste(pc,0x1C,0,0); }
    if(pc->uefi.nv_dirty) vm_uefi_nv_export(pc);
    if(pc->aus_angefordert){fprintf(stderr,"\n[AUS %d]\n",pc->aus_angefordert);break;}
    if(pc->cpu.shutdown){fprintf(stderr,"\n[SHUTDOWN eip=%llx]\n",(unsigned long long)pc->cpu.eip);break;} }
  fprintf(stderr,"\n[%llu Mio Befehle %.1fs rip=%llx]\n",(unsigned long long)(tot/1000000),(double)(clock()-t0)/CLOCKS_PER_SEC,(unsigned long long)pc->cpu.eip);
  if(getenv("PPM")){ FILE*f=fopen(getenv("PPM"),"wb"); fprintf(f,"P6\n%u %u\n255\n",pc->uefi.gop_w,pc->uefi.gop_h); uint32_t*fb=(uint32_t*)(ram+pc->uefi.fb_base); for(size_t i=0;i<(size_t)pc->uefi.gop_w*pc->uefi.gop_h;i++){ uint32_t v=fb[i]; fputc(v>>16,f);fputc(v>>8,f);fputc(v,f);} fclose(f);}
  if(getenv("NV")&&pc->nv_n){ FILE*f=fopen(getenv("NV"),"wb"); fwrite(nvbuf,1,pc->nv_n,f); fclose(f);} 
  return 0; }
