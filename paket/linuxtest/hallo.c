/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
int main(int argc,char**argv){
  printf("glibc hello, argc=%d argv0=%s\n",argc,argv[0]);
  for(int i=1;i<argc;i++)printf(" arg%d=%s\n",i,argv[i]);
  char*p=malloc(100000);memset(p,'a',100000);p[99999]=0;printf("malloc ok %zu\n",strlen(p));free(p);
  void*big=malloc(3<<20);printf("big %p\n",big);free(big);
  FILE*f=fopen("/test.txt","w");if(f){fprintf(f,"zeile %d\n",42);fclose(f);}else printf("fopen w fail\n");
  f=fopen("/test.txt","r");char b[64]={0};if(f){fgets(b,64,f);fclose(f);printf("gelesen: %s",b);}else printf("fopen r fail\n");
  printf("time %ld\n",(long)time(0));
  fflush(stdout);
  return 3;
}
