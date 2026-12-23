/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer userlib/vmcrypto.h (Vergleich mit openssl/sbsign):
 *   gcc -O1 -w -I../userlib -o vmcrypto_test vmcrypto_test.c
 *   ./vmcrypto_test hash datei                  SHA-1/256/384/512 (je eine Zeile; mit "openssl dgst -sha256 -r" vergleichen)
 *   ./vmcrypto_test hmac datei schluesseldatei  HMAC (openssl dgst -mac HMAC -macopt hexkey:...)
 *   ./vmcrypto_test x509 zert.der [aussteller.der]   Zertifikat lesen, Selbst-/Fremdsignatur pruefen
 *   ./vmcrypto_test p7 signatur.p7 inhalt|- vertrauen.der   PKCS#7 (SignedData) pruefen
 *   ./vmcrypto_test pe programm.efi vertrauen.der    Authenticode (PE-Hash, Signatur, Kette)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vmcrypto.h"
static uint8_t* rd(const char*f,uint32_t*n){FILE*q=fopen(f,"rb");if(!q){perror(f);exit(2);}fseek(q,0,SEEK_END);*n=ftell(q);fseek(q,0,SEEK_SET);uint8_t*b=malloc(*n+1);fread(b,1,*n,q);fclose(q);return b;}
static void hx(const uint8_t*d,int n){for(int i=0;i<n;i++)printf("%02x",d[i]);}
int main(int ac,char**av){
 if(!strcmp(av[1],"hash")){uint32_t n;uint8_t*d=rd(av[2],&n);uint8_t o[64];for(int a=1;a<=4;a++){vc_hash(a,d,n,o);hx(o,vc_hash_len(a));printf("\n");}return 0;}
 if(!strcmp(av[1],"hmac")){uint32_t n,kn;uint8_t*d=rd(av[2],&n);uint8_t*k=rd(av[3],&kn);uint8_t o[64];for(int a=1;a<=4;a++){vc_hmac(a,k,kn,d,n,0,0,o);hx(o,vc_hash_len(a));printf("\n");}return 0;}
 if(!strcmp(av[1],"x509")){uint32_t n,m;uint8_t*c=rd(av[2],&n);vc_x509 x;if(!vc_x509_lesen(&x,c,n)){puts("PARSE FAIL");return 1;}
  printf("rsa=%d hash=%d nlen=%u self=%d\n",x.rsa,x.hash,x.n.n,vc_x509_signiert_von(&x,&x));
  if(ac>3){uint8_t*c2=rd(av[3],&m);vc_x509 y;vc_x509_lesen(&y,c2,m);printf("signed_by_other=%d\n",vc_x509_signiert_von(&x,&y));}return 0;}
 if(!strcmp(av[1],"pe")){ /* pe image trustcert */
  uint32_t n,tn;uint8_t*im=rd(av[2],&n);uint8_t*t=rd(av[3],&tn);vc_zert z={t,tn};uint8_t h[64];const uint8_t*sg;uint32_t sl;
  for(int a=1;a<=4;a++){if(!vc_pe_hash(im,n,a,h,&sg,&sl)){puts("bad pe");return 1;}printf("h%d=",a);hx(h,vc_hash_len(a));printf("\n");}
  if(!sg){puts("unsigned");return 0;}
  /* WIN_CERTIFICATE: len(4) rev(2) type(2) data */
  uint32_t cl=vc_le32(sg);vc_p7 o;int r=vc_p7_pruefen(sg+8,cl-8,0,0,&z,1,&o);
  vc_pe_hash(im,n,o.digest_alg,h,0,0);
  printf("r=%d vertraut=%d dalg=%d dlen=%u match=%d\n",r,o.vertraut,o.digest_alg,o.digest_len,o.digest_len==(uint32_t)vc_hash_len(o.digest_alg)&&!memcmp(h,o.digest,o.digest_len));return 0;}
 if(!strcmp(av[1],"p7")){/* p7 file der, ext file or -, trust cert */
  uint32_t n,en=0,tn;uint8_t*p=rd(av[2],&n);uint8_t*e=strcmp(av[3],"-")?rd(av[3],&en):0;uint8_t*t=rd(av[4],&tn);vc_zert z={t,tn};vc_p7 o;
  int r=vc_p7_pruefen(p,n,e,en,&z,1,&o);printf("r=%d vertraut=%d kette=%d dalg=%d dlen=%u\n",r,o.vertraut,o.kette_n,o.digest_alg,o.digest_len);return 0;}
}
