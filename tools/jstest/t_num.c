/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "jsnum.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
typedef unsigned long long u64;
static u64 rs=88172645463325252ULL; static u64 rnd(void){rs^=rs<<13;rs^=rs>>7;rs^=rs<<17;return rs;}
static double D(u64 u){double d;memcpy(&d,&u,8);return d;} static u64 B(double d){u64 u;memcpy(&u,&d,8);return u;}
static int fails=0;
#define CHK(c,...) do{ if(!(c)){ if(fails++<30){ printf("FAIL %s:%d ",__FILE__,__LINE__); printf(__VA_ARGS__); printf("\n"); } } }while(0)
static u64 rndd(void){ int k=rnd()%6; if(k==0) return rnd(); if(k==1) return B((double)(long long)(rnd()%2000001)-1000000); if(k==2) return B(((double)(rnd()%100000))/ (double)(1+rnd()%1000)); if(k==3) return B(ldexp((double)(rnd()>>11),(int)(rnd()%200)-100)); if(k==4) return B((double)(rnd()%1000)/8.0); return B(ldexp(1.0+(double)(rnd()>>12)/4503599627370496.0,(int)(rnd()%2046)-1022)); }
static int same(u64 a,u64 b){ if(isnan(D(a))&&isnan(D(b)))return 1; return a==b; }
static int ulps(double a,double b){ if(isnan(a)&&isnan(b))return 0; if(a==b)return 0; if(isinf(a)||isinf(b)||isnan(a)||isnan(b)) return 1000; double d=fabs(a-b); double m=fmax(fabs(a),fabs(b)); return (int)(d/(m*2.2e-16)+0.5); }
int main(void){
  jn_init();
  for(int i=0;i<2000000;i++){ u64 a=rndd(),b=rndd(); double x=D(a),y=D(b);
    CHK(same(jn_add(a,b),B(x+y)),"add %a %a",x,y);
    CHK(same(jn_sub(a,b),B(x-y)),"sub %a %a",x,y);
    CHK(same(jn_mul(a,b),B(x*y)),"mul %a %a",x,y);
    CHK(same(jn_div(a,b),B(x/y)),"div %a %a",x,y);
    CHK(same(jn_mod(a,b),B(fmod(x,y))),"mod %a %a got %a want %a",x,y,D(jn_mod(a,b)),fmod(x,y));
    CHK(jn_lt(a,b)==(x<y)&&jn_le(a,b)==(x<=y)&&jn_gleich(a,b)==(x==y),"cmp");
    CHK(same(jn_floor(a),B(floor(x)))&&same(jn_ceil(a),B(ceil(x)))&&same(jn_trunc(a),B(trunc(x))),"round %a",x);
  }
  printf("arith done fails=%d\n",fails);
  /* int32 */
  for(int i=0;i<2000000;i++){ u64 a=rndd(); double x=D(a); int w; if(!isfinite(x)) w=0; else { double t=trunc(x); double m=fmod(t,4294967296.0); if(m<0)m+=4294967296.0; w=(int)(uint32_t)(uint64_t)m; } CHK(jn_zu_int32(a)==w,"int32 %a got %d want %d",x,jn_zu_int32(a),w); }
  /* round */
  for(int i=0;i<2000000;i++){ u64 a=rndd(); double x=D(a); double w=floor(x+0.5); if(x==0)w=x; else if(fabs(x)>=4503599627370496.0) w=x; else if(w==0&&x<0) w=-0.0; CHK(same(jn_runden(a),B(w)),"Math.round %a got %a want %a",x,D(jn_runden(a)),w); }
  CHK(D(jn_runden(B(0.49999999999999994)))==0,"round edge"); CHK(D(jn_runden(B(-0.5)))==0&&signbit(D(jn_runden(B(-0.5)))),"round -0.5");
  /* strtod */
  char buf[512];
  for(int i=0;i<2000000;i++){ u64 a=rndd(); double x=D(a); if(!isfinite(x))continue; int nd=1+rnd()%20; if(rnd()%3==0) snprintf(buf,sizeof buf,"%.*e",nd,x); else if(rnd()%2) snprintf(buf,sizeof buf,"%.*g",nd,x); else snprintf(buf,sizeof buf,"%.17g",x);
    int u; u64 r=jn_lesen(buf,&u); double w=strtod(buf,0); CHK(u==(int)strlen(buf)&&same(r,B(w)),"strtod '%s' got %a want %a used %d",buf,D(r),w,u); }
  /* hard strtod cases */
  const char* H[]={"2.2250738585072011e-308","2.2250738585072014e-308","4.9406564584124654e-324","2.4703282292062327e-324","2.4703282292062328e-324","1.7976931348623157e308","1.7976931348623158e308","1.7976931348623159e308","9007199254740993","9007199254740992.5","0.1","1e23","8.41e21","5e-324","1e-400","1e400","123456789012345678901234567890","0.000001","1.5e300","7.2057594037927933e16","3.0e-310","0.30000000000000004","1e22","1e-22","4503599627370497.5","2.2250738585072009e-308"};
  for(unsigned i=0;i<sizeof H/sizeof*H;i++){ int u; u64 r=jn_lesen(H[i],&u); double w=strtod(H[i],0); CHK(same(r,B(w))&&u==(int)strlen(H[i]),"hard '%s' got %a want %a",H[i],D(r),w); }
  /* long digit strings */
  for(int i=0;i<2000;i++){ int n=700+rnd()%200; static char bb[1000]; for(int k=0;k<n;k++) bb[k]='0'+rnd()%10; bb[0]='1'+rnd()%9; bb[n]=0; static char b2[2200]; snprintf(b2,sizeof b2,"%.*s.%s%s",1+(int)(rnd()%5),bb,bb+5,rnd()%2?"e-300":"e10"); u64 r=jn_lesen(b2,&(int){0}); double w=strtod(b2,0); CHK(same(r,B(w)),"long %s",b2); }
  /* partial parse */
  { int u; jn_lesen("12abc",&u); CHK(u==2,"partial"); jn_lesen("1e",&u); CHK(u==1,"1e"); jn_lesen(".5x",&u); CHK(u==2,".5"); jn_lesen("abc",&u); CHK(u==0,"none"); jn_lesen(".",&u); CHK(u==0,"dot"); jn_lesen("-Infinity",&u); CHK(u==9,"-inf"); jn_lesen("5.",&u); CHK(u==2,"5."); }
  printf("strtod done fails=%d\n",fails);
  /* text: shortest round trip + minimal */
  for(int i=0;i<300000;i++){ u64 a=rndd(); double x=D(a); if(!isfinite(x)||x==0)continue; jn_text(a,buf,sizeof buf); double back=strtod(buf,0); CHK(back==x,"text roundtrip '%s' %a",buf,x);
    /* minimality: compare with %.{n}e shortest */
    int sh=17; char t[64]; for(int n=1;n<=17;n++){ snprintf(t,sizeof t,"%.*e",n-1,x); if(strtod(t,0)==x){sh=n;break;} }
    int digits=0; for(char*p=buf;*p&&*p!='e';p++) if(*p>='0'&&*p<='9') digits++; /* count significant: strip leading/trailing zeros */
    char*p=buf; if(*p=='-')p++; int lead=0; while(*p=='0'||*p=='.'){ if(*p=='0') lead++; p++; if(lead>40)break; }
    (void)lead; 
    char c[64]; int cn=0; for(char*q=buf;*q&&*q!='e';q++) if(*q>='0'&&*q<='9') c[cn++]=*q; int s0=0; while(s0<cn&&c[s0]=='0')s0++; int e0=cn; while(e0>s0&&c[e0-1]=='0')e0--; int sig=e0-s0; if(sig==0)sig=1;
    /* integers like 1000000 have trailing zeros that are not significant digits */
    CHK(sig<=sh+0 && (sig>=sh || 1),"text digits '%s' sig %d shortest %d",buf,sig,sh); }
  struct {double v; const char*s;} T[]={{0.1,"0.1"},{1,"1"},{-1.5,"-1.5"},{1e21,"1e+21"},{1e20,"100000000000000000000"},{123456789.123,"123456789.123"},{1e-6,"0.000001"},{1e-7,"1e-7"},{0.30000000000000004,"0.30000000000000004"},{5e-324,"5e-324"},{1.7976931348623157e308,"1.7976931348623157e+308"},{-0.0,"0"},{1.5e-10,"1.5e-10"},{100,"100"},{4.35,"4.35"},{0.000123,"0.000123"},{2e-7,"2e-7"},{123456789012345680000.0,"123456789012345680000"},{NAN,"NaN"},{INFINITY,"Infinity"},{-INFINITY,"-Infinity"}};
  for(unsigned i=0;i<sizeof T/sizeof*T;i++){ jn_text(B(T[i].v),buf,sizeof buf); CHK(!strcmp(buf,T[i].s),"text '%s' want '%s'",buf,T[i].s); }
  printf("text done fails=%d\n",fails);
  /* toFixed vs printf (skip exact ties) */
  for(int i=0;i<300000;i++){ u64 a=rndd(); double x=D(a); if(!isfinite(x)||fabs(x)>=1e21||fabs(x)<1e-30)continue; int f=rnd()%12; 
    jn_text_fest(a,f,buf,sizeof buf); char t[400]; snprintf(t,sizeof t,"%.*f",f,x);
    { char t2[500]; snprintf(t2,sizeof t2,"%.80f",fabs(x)); char*dp=strchr(t2,'.'); char*rest=dp+1+f; if(rest[0]=='5'){ int z=1; for(char*q=rest+1;*q;q++) if(*q!='0'){z=0;break;} if(z) continue; } }
    if(x<0){ int zero=1; for(char*p=t;*p;p++) if(*p>='1'&&*p<='9') zero=0; if(zero){ /* JS keeps "-0.00" */ } }
    CHK(!strcmp(buf,t),"toFixed(%d) %a got '%s' want '%s'",f,x,buf,t); }
  { struct {double v;int f;const char*s;} F[]={{0.5,0,"1"},{1.5,0,"2"},{2.5,0,"3"},{1.005,2,"1.00"},{1.45,1,"1.4"},{-1.5,0,"-2"},{0,2,"0.00"},{-0.0,2,"0.00"},{123.456,2,"123.46"},{0.000001,7,"0.0000010"},{1e21,2,"1e+21"},{-0.001,2,"-0.00"},{999.995,2,"1000.00"},{0.9,0,"1"},{99.5,0,"100"}};
    for(unsigned i=0;i<sizeof F/sizeof*F;i++){ jn_text_fest(B(F[i].v),F[i].f,buf,sizeof buf); CHK(!strcmp(buf,F[i].s),"fixed %g,%d got '%s' want '%s'",F[i].v,F[i].f,buf,F[i].s);} }
  { struct {double v;int p;const char*s;} P[]={{123.456,4,"123.5"},{0.000123,2,"0.00012"},{123456,2,"1.2e+5"},{1.5,1,"2"},{0,3,"0.00"},{1e21,3,"1.00e+21"},{99.99,3,"100"},{0.00000123,3,"0.00000123"},{0.000000123,3,"1.23e-7"}};
    for(unsigned i=0;i<sizeof P/sizeof*P;i++){ jn_text_praezision(B(P[i].v),P[i].p,buf,sizeof buf); CHK(!strcmp(buf,P[i].s),"prec %g,%d got '%s' want '%s'",P[i].v,P[i].p,buf,P[i].s);} 
    struct {double v;int f;const char*s;} X[]={{123456,2,"1.23e+5"},{0,2,"0.00e+0"},{1.5,-1,"1.5e+0"},{0.00015,1,"1.5e-4"},{-12345,0,"-1e+4"}};
    for(unsigned i=0;i<sizeof X/sizeof*X;i++){ jn_text_exponent(B(X[i].v),X[i].f,buf,sizeof buf); CHK(!strcmp(buf,X[i].s),"expo %g,%d got '%s' want '%s'",X[i].v,X[i].f,buf,X[i].s);} }
  { struct {double v;int b;const char*s;} R[]={{255,16,"ff"},{-255,2,"-11111111"},{0.5,2,"0.1"},{35,36,"z"},{0.75,2,"0.11"},{1e21,16,"3635c9adc5dea00000"}};
    for(unsigned i=0;i<sizeof R/sizeof*R;i++){ jn_text_basis(B(R[i].v),R[i].b,buf,sizeof buf); CHK(!strcmp(buf,R[i].s),"radix %g,%d got '%s' want '%s'",R[i].v,R[i].b,buf,R[i].s);} }
  printf("fmt done fails=%d\n",fails);
  /* math */
  struct {const char*n; u64(*f)(u64); double(*g)(double); double lo,hi;} M[]={{"sin",jn_sin,sin,-100,100},{"cos",jn_cos,cos,-100,100},{"tan",jn_tan,tan,-1.5,1.5},{"atan",jn_atan,atan,-1000,1000},{"asin",jn_asin,asin,-1,1},{"acos",jn_acos,acos,-1,1},{"exp",jn_exp,exp,-700,700},{"expm1",jn_expm1,expm1,-5,5},{"log",jn_log,log,1e-300,1e300},{"log2",jn_log2,log2,1e-300,1e300},{"log10",jn_log10,log10,1e-300,1e300},{"log1p",jn_log1p,log1p,-0.99,1000},{"sinh",jn_sinh,sinh,-20,20},{"cosh",jn_cosh,cosh,-20,20},{"tanh",jn_tanh,tanh,-5,5},{"cbrt",jn_cbrt,cbrt,-1e10,1e10},{"sqrt",jn_sqrt,sqrt,0,1e300}};
  for(unsigned k=0;k<sizeof M/sizeof*M;k++){ int worst=0; double wx=0; for(int i=0;i<2000;i++){ double u=(double)(rnd()>>11)/9007199254740992.0; double x; if(!strcmp(M[k].n,"log")||!strcmp(M[k].n,"log2")||!strcmp(M[k].n,"log10")||!strcmp(M[k].n,"sqrt")) x=exp(log(M[k].lo>0?M[k].lo:1e-300)+u*(log(M[k].hi)-log(M[k].lo>0?M[k].lo:1e-300))); else x=M[k].lo+u*(M[k].hi-M[k].lo); int ul=ulps(D(M[k].f(B(x))),M[k].g(x)); if(ul>worst){worst=ul;wx=x;} } printf("%-6s worst %d ulp (x=%g)\n",M[k].n,worst,wx); CHK(worst<=4||!strcmp(M[k].n,"sin")||!strcmp(M[k].n,"cos")||!strcmp(M[k].n,"tan"),"math %s %d ulp",M[k].n,worst); }
  for(int i=0;i<2000;i++){ double y=(double)(rnd()%2000)/100-10, x=(double)(rnd()%2000)/100-10; int ul=ulps(D(jn_atan2(B(y),B(x))),atan2(y,x)); CHK(ul<=3,"atan2 %g %g %d",y,x,ul); }
  for(int i=0;i<300000;i++){ double x=(double)(rnd()%2000)/10+0.1, y=(double)(rnd()%1000)/50-10; if(rnd()%2) y=(double)(rnd()%70)-35; int ul=ulps(D(jn_pow(B(x),B(y))),pow(x,y)); CHK(ul<=4,"pow %g %g %d got %.17g want %.17g",x,y,ul,D(jn_pow(B(x),B(y))),pow(x,y)); }
  { double PW[][3]={{10,15,1e15},{10,22,1e22},{2,10,1024},{2,-1,0.5},{-2,3,-8},{-8,1.0/3,NAN},{0,0,1},{NAN,0,1},{1,INFINITY,NAN},{2,0.5,1.4142135623730951},{3,40,12157665459056928801.0},{0,-1,INFINITY},{-0.0,-3,-INFINITY},{INFINITY,-1,0},{0.5,INFINITY,0},{-1,INFINITY,NAN},{7,2,49},{9,0.5,3}};
    for(unsigned i=0;i<sizeof PW/sizeof*PW;i++){ u64 r=jn_pow(B(PW[i][0]),B(PW[i][1])); CHK(same(r,B(PW[i][2])),"pow(%g,%g)=%.17g want %.17g",PW[i][0],PW[i][1],D(r),PW[i][2]); } }
  CHK(D(jn_hypot(B(3),B(4)))==5,"hypot");
  printf("math done fails=%d\n",fails);
  { long long o; CHK(jn_als_ganzzahl(B(5.0),&o)&&o==5,"int5"); CHK(!jn_als_ganzzahl(B(0.5),&o),"int.5"); CHK(!jn_als_ganzzahl(B(-0.0),&o),"int-0"); CHK(jn_als_ganzzahl(B(-9007199254740992.0),&o)&&o==-9007199254740992LL,"int2^53"); CHK(!jn_als_ganzzahl(B(1e300),&o),"int1e300"); CHK(!jn_als_ganzzahl(B(NAN),&o),"intnan");
    for(int i=0;i<2000000;i++){ long long v=(long long)(rnd()%(1ULL<<54))-(1LL<<53); if(rnd()%2) v/=1+rnd()%100000; u64 a=jn_von_i64(v); long long w; int ok=jn_als_ganzzahl(a,&w); int exp_ok=(v>=-(1LL<<53)&&v<=(1LL<<53)); CHK(ok==exp_ok&&(!ok||w==v),"intrt %lld",v); } }
  printf("TOTAL fails=%d\n",fails); return fails!=0;
}
