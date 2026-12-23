/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Treiber fuer die offizielle WebAssembly-Testsuite: Zeilenprotokoll auf stdin/stdout (gesteuert von wast.py). */
#include "wasm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MAXI 4096
struct reg { char name[64]; int inst; };
static struct wasm_inst* insts[MAXI]; static int ninst = 0;
static struct reg regs[256]; static int nregs = 0;
static struct wasm_funktion* sp_funcs[8]; static struct wasm_tabelle* sp_tab; static struct wasm_speicher* sp_mem; static struct wasm_global* sp_glob[4];
static int hexv(int c){ return c>='0'&&c<='9'?c-'0':(c|32)-'a'+10; }
static uint8_t* unhex(const char* s, uint32_t* n){ size_t l=strlen(s); *n=(uint32_t)(l/2); uint8_t* b=malloc(*n+1); for(uint32_t i=0;i<*n;i++) b[i]=(uint8_t)(hexv(s[2*i])*16+hexv(s[2*i+1])); return b; }
static int host_nop(void* u, const uint64_t* a, uint64_t* r, char* f, int m){ (void)u;(void)a;(void)r;(void)f;(void)m; return 0; }
static void init_spectest(void){
  static const uint8_t T0[1]={0}; struct wasm_typ t;
  uint8_t p[2];
  t.np=0; t.nr=0; t.par=(uint8_t*)T0; t.res=(uint8_t*)T0; sp_funcs[0]=wasm_host_neu(&t,host_nop,0);
  p[0]=WT_I32; t.np=1; t.par=p; t.res=p; sp_funcs[1]=wasm_host_neu(&t,host_nop,0);
  p[0]=WT_I64; sp_funcs[2]=wasm_host_neu(&t,host_nop,0);
  p[0]=WT_F32; sp_funcs[3]=wasm_host_neu(&t,host_nop,0);
  p[0]=WT_F64; sp_funcs[4]=wasm_host_neu(&t,host_nop,0);
  p[0]=WT_I32; p[1]=WT_F32; t.np=2; sp_funcs[5]=wasm_host_neu(&t,host_nop,0);
  p[0]=WT_F64; p[1]=WT_F64; sp_funcs[6]=wasm_host_neu(&t,host_nop,0);
  for(int i=0;i<7;i++) sp_funcs[i]->eigener_typ.nr=0;
  sp_tab=wasm_tabelle_neu(WT_FUNCREF,10,20,1); sp_mem=wasm_speicher_neu(1,2,1,0);
  sp_glob[0]=wasm_global_neu(WT_I32,0); sp_glob[0]->v[0]=666;
  sp_glob[1]=wasm_global_neu(WT_I64,0); sp_glob[1]->v[0]=666;
  union{float f;uint32_t u;}x; x.f=666.6f; sp_glob[2]=wasm_global_neu(WT_F32,0); sp_glob[2]->v[0]=x.u;
  union{double f;uint64_t u;}y; y.f=666.6; sp_glob[3]=wasm_global_neu(WT_F64,0); sp_glob[3]->v[0]=y.u;
}
static int find_export(struct wasm_inst* in, const char* nm, uint8_t art){
  for(uint32_t i=0;i<in->m->nexp;i++) if(in->m->exp[i].art==art&&!strcmp(in->m->exp[i].name,nm)) return (int)in->m->exp[i].idx; return -1; }
static int resolve(const struct wasm_import* im, union wasm_binding* b){
  memset(b,0,sizeof *b);
  if(!strcmp(im->mod,"spectest")){
    static const char* fn[]={"print","print_i32","print_i64","print_f32","print_f64","print_i32_f32","print_f64_f64"};
    if(im->art==0){ for(int i=0;i<7;i++) if(!strcmp(im->name,fn[i])) { b->f=sp_funcs[i]; return 1; } }
    if(im->art==1&&!strcmp(im->name,"table")){ b->t=sp_tab; return 1; }
    if(im->art==2&&!strcmp(im->name,"memory")){ b->m=sp_mem; return 1; }
    if(im->art==3){ const char* gn[]={"global_i32","global_i64","global_f32","global_f64"}; for(int i=0;i<4;i++) if(!strcmp(im->name,gn[i])) { b->g=sp_glob[i]; return 1; } }
    return 0;
  }
  for(int r=nregs-1;r>=0;r--) if(!strcmp(regs[r].name,im->mod)){
    struct wasm_inst* in=insts[regs[r].inst]; int ix=find_export(in,im->name,im->art);
    if(ix<0) continue;
    switch(im->art){ case 0:b->f=in->funk[ix];break; case 1:b->t=in->tab[ix];break; case 2:b->m=in->mem;break; case 3:b->g=in->glob[ix];break; }
    return 1;
  }
  return 0;
}
static void pr_val(uint8_t t, const uint64_t* v){
  switch(t){
  case WT_I32: printf(" i32:%x",(uint32_t)v[0]); break;
  case WT_I64: printf(" i64:%llx",(unsigned long long)v[0]); break;
  case WT_F32: printf(" f32:%x",(uint32_t)v[0]); break;
  case WT_F64: printf(" f64:%llx",(unsigned long long)v[0]); break;
  case WT_V128: printf(" v128:%016llx%016llx",(unsigned long long)v[1],(unsigned long long)v[0]); break;
  case WT_FUNCREF: if(!v[0]) printf(" ref.null:func"); else printf(" ref.func:1"); break;
  case WT_EXTERNREF: if(!v[0]) printf(" ref.null:extern"); else printf(" ref.extern:%llu",(unsigned long long)(v[0]-1)); break;
  }
}
static char* unhexs(const char* h){ static char buf[4096]; h++; size_t l=strlen(h)/2; for(size_t i=0;i<l;i++) buf[i]=(char)(hexv(h[2*i])*16+hexv(h[2*i+1])); buf[l]=0; return buf; }
static int parse_arg(char* a, uint64_t* out){   /* gibt Slots zurueck */
  char* c=strchr(a,':'); if(!c) { /* ref.null:func ohne Wert */ }
  if(!strncmp(a,"i32:",4)||!strncmp(a,"i64:",4)||!strncmp(a,"f32:",4)||!strncmp(a,"f64:",4)){ out[0]=strtoull(a+4,0,16); return 1; }
  if(!strncmp(a,"v128:",5)){ char* h=a+5; char hi[17],lo[17]; memcpy(hi,h,16); hi[16]=0; memcpy(lo,h+16,16); lo[16]=0; out[1]=strtoull(hi,0,16); out[0]=strtoull(lo,0,16); return 2; }
  if(!strncmp(a,"ref.null",8)){ out[0]=0; return 1; }
  if(!strncmp(a,"ref.extern:",11)){ out[0]=strtoull(a+11,0,10)+1; return 1; }
  if(!strncmp(a,"ref.func:",9)){ out[0]=0; return 1; }
  return 0; }
int main(void){
  init_spectest();
  char* line=malloc(1<<26);
  while(fgets(line,1<<26,stdin)){
    size_t L=strlen(line); while(L&&(line[L-1]=='\n'||line[L-1]=='\r')) line[--L]=0;
    char* cmd=strtok(line," ");
    if(!cmd) continue;
    if(!strcmp(cmd,"MODULE")||!strcmp(cmd,"VALIDATE")){
      int val=!strcmp(cmd,"VALIDATE");
      char* hx=strtok(0," "); uint32_t n=0; uint8_t* b=hx?unhex(hx,&n):unhex("",&n);
      char err[300]; err[0]=0; struct wasm_modul* m=wasm_laden(b,n,err,sizeof err);
      if(!m){ printf("ERR compile %s\n",err); fflush(stdout); continue; }
      if(val){ printf("OK\n"); fflush(stdout); continue; }
      union wasm_binding* imp=calloc(m->nimp+1,sizeof *imp); int bad=0;
      for(uint32_t i=0;i<m->nimp;i++) if(!resolve(&m->imp[i],&imp[i])){ printf("ERR link unknown import %s.%s\n",m->imp[i].mod,m->imp[i].name); bad=1; break; }
      if(bad){ fflush(stdout); continue; }
      int lf=0; struct wasm_inst* in=wasm_instanziieren(m,imp,err,sizeof err,&lf);
      if(!in){ printf("ERR %s %s\n",lf?"link":"trap",err); fflush(stdout); continue; }
      insts[ninst++]=in; printf("OK %d\n",ninst-1); fflush(stdout); continue;
    }
    if(!strcmp(cmd,"REGISTER")){ int i=atoi(strtok(0," ")); char* nm=unhexs(strtok(0," ")); strcpy(regs[nregs].name,nm); regs[nregs++].inst=i; printf("OK\n"); fflush(stdout); continue; }
    if(!strcmp(cmd,"INVOKE")){
      int ii=atoi(strtok(0," ")); char* nm=unhexs(strtok(0," "));
      struct wasm_inst* in=insts[ii]; int ix=find_export(in,nm,0);
      if(ix<0){ printf("ERR nofunc\n"); fflush(stdout); continue; }
      struct wasm_funktion* f=in->funk[ix]; uint64_t args[256]; int na=0; char* a;
      while((a=strtok(0," "))) na+=parse_arg(a,args+na);
      uint64_t res[256]; char e[300];
      if(wasm_aufruf(f,args,res,e,sizeof e)){ printf("TRAP %s\n",e); fflush(stdout); continue; }
      printf("OK"); int k=0; for(uint32_t i=0;i<f->typ->nr;i++){ pr_val(f->typ->res[i],res+k); k+=f->typ->res[i]==WT_V128?2:1; } printf("\n"); fflush(stdout); continue;
    }
    if(!strcmp(cmd,"GET")){
      int ii=atoi(strtok(0," ")); char* nm=unhexs(strtok(0," ")); struct wasm_inst* in=insts[ii]; int ix=find_export(in,nm,3);
      if(ix<0){ printf("ERR noglobal\n"); fflush(stdout); continue; }
      printf("OK"); pr_val(in->glob[ix]->typ,in->glob[ix]->v); printf("\n"); fflush(stdout); continue;
    }
    printf("ERR badcmd\n"); fflush(stdout);
  }
  return 0; }
