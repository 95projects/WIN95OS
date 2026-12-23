/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "maillib.h"
static uint8_t* lese(const char* p, size_t* n){FILE*f=fopen(p,"rb");if(!f)return 0;fseek(f,0,SEEK_END);*n=ftell(f);fseek(f,0,SEEK_SET);uint8_t*b=malloc(*n+1);fread(b,1,*n,f);fclose(f);return b;}
int main(int argc,char**argv){
  size_t n; uint8_t* raw=lese(argv[1],&n);
  static ml_nachricht m; static char text[400000]; static uint8_t scratch[2000000];
  ml_nachricht_lesen(raw,n,&m,text,sizeof text,scratch,sizeof scratch);
  printf("VON:%s\nAN:%s\nCC:%s\nBETREFF:%s\nDATUM:%s\n",m.von,m.an,m.cc,m.betreff,m.datum);
  char k[40]; ml_datum_kurz(m.datum,k,sizeof k); printf("KURZ:%s\n",k);
  printf("ANH:%d\n",m.n_anh);
  for(int i=0;i<m.n_anh;i++){ static uint8_t d[1000000]; size_t dl=ml_anhang_dek(&m.anh[i],d,sizeof d); printf("A%d:%s|%s|%zu\n",i,m.anh[i].name,m.anh[i].typ,dl);}
  printf("HTML:%d\n---TEXT---\n%s\n",m.ist_html,m.text);
  return 0;}
