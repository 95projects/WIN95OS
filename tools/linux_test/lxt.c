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
static uint8_t *disk; static uint32_t dsec;
static int dl(void* h,int lw,uint32_t lba,uint32_t n,void* p){ (void)h;(void)lw; if(!disk||lba+n>dsec) return 0; memcpy(p,disk+(size_t)lba*512,n*512); return 1;}
static int ds(void* h,int lw,uint32_t lba,uint32_t n,const void* p){ (void)h;(void)lw; if(!disk||lba+n>dsec) return 0; memcpy(disk+(size_t)lba*512,p,n*512); return 1;}
static void uz(void* h,int*J,int*M,int*T,int*s,int*m,int*x){(void)h;*J=2026;*M=10;*T=25;*s=12;*m=34;*x=56;}
static const uint8_t* sf(void* h,int c){(void)h;(void)c; static uint8_t g[16]; return g;}
static uint8_t* rd(const char*n,uint32_t*len){FILE*f=fopen(n,"rb");if(!f)return 0;fseek(f,0,SEEK_END);*len=ftell(f);fseek(f,0,SEEK_SET);uint8_t*b=malloc(*len);fread(b,1,*len,f);fclose(f);return b;}
static uint8_t *g_k,*g_i;
static int lies(void*h,int w,uint32_t pos,void*z,uint32_t n){ (void)h; memcpy(z,(w?g_i:g_k)+pos,n); return 1; }
int main(int argc,char**argv){
  uint32_t kl,il=0; uint8_t*k=rd(argv[1],&kl); uint8_t*ir=argc>2&&strcmp(argv[2],"-")?rd(argv[2],&il):0;
  const char* cl=argc>3?argv[3]:"console=ttyS0";
  double gi=argc>4?atof(argv[4]):2000;   /* Milliarden Befehle? hier: Millionen */
  if(argc>5){ uint32_t l; disk=rd(argv[5],&l); dsec=l/512; }
  uint32_t ramb=256u<<20; uint8_t*ram=calloc(1,ramb); uint8_t*pl=calloc(1,4*65536); vm_pc*pc=calloc(1,sizeof(vm_pc));
  pc->disk_lesen=dl; pc->disk_schreiben=ds; pc->uhrzeit=uz; pc->schrift=sf;
  if(!vm_pc_init(pc,ram,ramb,pl)) return 2;
  if(disk) vm_pc_laufwerk_setzen(pc,2,dsec,0,0);
  g_k=k; g_i=ir; if(!vm_pc_linux_start(pc,lies,0,kl,il,cl)){fprintf(stderr,"Start fehlgeschlagen\n");return 3;}
  if(getenv("TRACE")){ vm_cpu*c=&pc->cpu; static uint64_t ring[64]; uint64_t i=0; while(!c->shutdown && i<200000000ull){ ring[i&63]=c->eip; vm_cpu_schritt(c); i++; }
    fprintf(stderr,"nach %llu Befehlen shutdown=%d\n",(unsigned long long)i,c->shutdown); for(int k=0;k<64;k++) fprintf(stderr,"%llx ",(unsigned long long)ring[(i+k)&63]); fprintf(stderr,"\n");
    for(int r=0;r<16;r++) fprintf(stderr,"r%d=%llx ",r,(unsigned long long)c->r[r]); fprintf(stderr,"\ncr0=%llx cr3=%llx cr4=%llx efer=%llx\n",(unsigned long long)c->cr0,(unsigned long long)c->cr3,(unsigned long long)c->cr4,(unsigned long long)c->efer); return 0; }
  uint64_t tot=0, lim=(uint64_t)(gi*1e6); clock_t t0=clock(); char buf[4096];
  int sent=0; static const int sc[]={0x1E,0x30,0x2E,0x1C};
  while(tot<lim){ if(!sent&&getenv("KEYS")&&tot>(uint64_t)atof(getenv("KEYS"))*1e6){ sent=1; for(int i=0;i<4;i++){ vm_pc_taste(pc,sc[i],1,0); vm_pc_taste(pc,sc[i],0,0);} } int n=vm_pc_laufen(pc,1000000); tot+=n?n:1; int m=vm_pc_seriell_lesen(pc,buf,sizeof buf); if(m) fwrite(buf,1,m,stdout);
    if(pc->cpu.shutdown){fprintf(stderr,"\n[SHUTDOWN eip=%llx]\n",(unsigned long long)pc->cpu.eip);break;} fflush(stdout);}
  double sec=(double)(clock()-t0)/CLOCKS_PER_SEC;
  fprintf(stderr,"\n[%llu Mio Befehle in %.1f s = %.1f MIPS, rip=%llx halted=%d cr0=%llx lma=%d]\n",(unsigned long long)(tot/1000000),sec,tot/1e6/sec,(unsigned long long)pc->cpu.eip,pc->cpu.halted,(unsigned long long)pc->cpu.cr0,pc->cpu.lma);
  if(getenv("DUMPVGA")){ int so=(pc->crtc[0xC]<<8)|pc->crtc[0xD]; fprintf(stderr,"start=%x cols? mode crtc1=%d misc=%x gc6=%x\n",so,pc->crtc[1],pc->misc,pc->gc[6]); for(int r=0;r<25;r++){ char z[81]; for(int c=0;c<80;c++){uint8_t ch=pl[(so+r*80+c)&0xFFFF]; z[c]=ch>=32&&ch<127?ch:' ';} z[80]=0; int e=79; while(e>=0&&z[e]==' ')z[e--]=0; fprintf(stderr,"|%s\n",z);} }
  if(disk&&getenv("DISKOUT")){FILE*f=fopen(getenv("DISKOUT"),"wb");fwrite(disk,1,(size_t)dsec*512,f);fclose(f);}
  return 0;}
