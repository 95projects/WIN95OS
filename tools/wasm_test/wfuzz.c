/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Zufalls-Test: mutierte Module laden/instanziieren/ausfuehren (mit ASan/UBSan uebersetzen) */
#include "wasm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int fuel;
static int hostdummy(void* u, const uint64_t* a, uint64_t* r, char* e, int m){ (void)u;(void)a;(void)e;(void)m; for(int i=0;i<8;i++) r[i]=0; return 0; }
static int abbruch(void* u){ (void)u; return --fuel < 0; }
static uint64_t rng = 88172645463325252ull;
static uint32_t rnd(void){ rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 11); }
int main(int argc,char**argv){
  long iters = atol(argv[1]); wasm_abbruch = abbruch;
  if (getenv("SEED")) rng = strtoull(getenv("SEED"),0,10);
  uint8_t* base[64]; uint32_t bn[64]; int nb=0;
  for(int a=2;a<argc&&nb<64;a++){ FILE*f=fopen(argv[a],"rb"); if(!f)continue; fseek(f,0,SEEK_END); long n=ftell(f); fseek(f,0,SEEK_SET); base[nb]=malloc(n); if(fread(base[nb],1,n,f)!=(size_t)n)return 2; fclose(f); bn[nb++]=(uint32_t)n; }
  long valid=0, inst=0, calls=0;
  for(long it=0; it<iters; it++){
    int k=rnd()%nb; uint32_t n=bn[k]; uint8_t* b=malloc(n+16); memcpy(b,base[k],n);
    int nm=1+rnd()%6; for(int i=0;i<nm;i++){ uint32_t p=rnd()%n; switch(rnd()%4){ case 0:b[p]=(uint8_t)rnd();break; case 1:b[p]^=1u<<(rnd()%8);break; case 2:b[p]=(uint8_t)(b[p]+1);break; case 3:if(p>8)b[p]=(uint8_t)(rnd()%2?0x0b:0x41);break; } }
    uint32_t nn=n; if(rnd()%8==0&&nn>20) nn-=rnd()%16;
    char err[256]; struct wasm_modul*m=wasm_laden(b,nn,err,sizeof err);
    if(m){ valid++;
      union wasm_binding imp[64]; memset(imp,0,sizeof imp);
      /* Importe mit Hostobjekten bedienen */
      int ok=m->nimp<64;
      for(uint32_t i=0;ok&&i<m->nimp;i++){
        struct wasm_import*im=&m->imp[i];
        if(im->art==1) imp[i].t=wasm_tabelle_neu(im->etyp,im->min,im->hat_max?im->max:im->min+4,im->hat_max);
        else if(im->art==2) imp[i].m=wasm_speicher_neu(im->min,im->max,im->hat_max,0);
        else if(im->art==3){ imp[i].g=wasm_global_neu(im->gtyp,im->gmut); }
        else if(im->art==0) imp[i].f=wasm_host_neu(&m->typ[im->typ_idx],hostdummy,0);
        if(!imp[i].f) ok=0;
      }
      if(ok){ int lf; fuel=20; struct wasm_inst*in=wasm_instanziieren(m,imp,err,sizeof err,&lf);
        if(in){ inst++;
          for(uint32_t i=0;i<m->nexp;i++) if(m->exp[i].art==0){ struct wasm_funktion*f=in->funk[m->exp[i].idx]; if(f->host) continue; uint64_t args[256],res[256]; memset(args,0,sizeof args); for(int q=0;q<256&&q<(int)f->typ->np*2;q++) args[q]=rnd(); fuel=20; wasm_aufruf(f,args,res,err,sizeof err); calls++; }
        } }
    }
    free(b);
  }
  printf("iters=%ld valid=%ld instanziiert=%ld aufrufe=%ld\n",iters,valid,inst,calls); return 0; }
