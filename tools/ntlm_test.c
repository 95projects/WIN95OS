/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <string.h>
#include "ntlm.h"
static void hx(const char*n,const uint8_t*b,int l){printf("%s ",n);for(int i=0;i<l;i++)printf("%02x",b[i]);printf("\n");}
int main(){uint8_t o[32];
md4("abc",3,o);hx("md4",o,16);
md5("abc",3,o);hx("md5",o,16);
sha256("abc",3,o);hx("sha",o,32);
char big[1000];memset(big,'a',1000);md5(big,1000,o);hx("md5big",o,16);sha256(big,1000,o);hx("shabig",o,32);md4(big,1000,o);hx("md4big",o,16);
uint8_t k[20];memset(k,0x0b,20);hmac_sha256(k,20,"Hi There",8,o);hx("hs",o,32);
hmac_md5(k,16,"Hi ",3,"There",5,o);hx("hm",o,16);
uint8_t h[16];ntlm_nt_hash("Password",h);hx("nt",h,16);
uint8_t ti[]={2,0,12,0,'D',0,'o',0,'m',0,'a',0,'i',0,'n',0,1,0,12,0,'S',0,'e',0,'r',0,'v',0,'e',0,'r',0,0,0,0,0};
uint8_t sc[8]={1,0x23,0x45,0x67,0x89,0xab,0xcd,0xef},cc[8];memset(cc,0xaa,8);
uint8_t nt[400],lm[24],sk[16];uint32_t nl;
ntlm_v2_antwort("User","Domain",h,sc,ti,sizeof ti,0,cc,nt,&nl,lm,sk);
hx("proof",nt,16);hx("lm",lm,24);hx("sk",sk,16);printf("ntlen %u\n",nl);
return 0;}
