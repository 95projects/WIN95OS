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
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <math.h>
static int cmp(const void*a,const void*b){return *(int*)a-*(int*)b;}
int main(){
  int ok=0,bad=0;
#define T(c) do{ if(c){ok++;}else{bad++;printf("FAIL: %s (line %d)\n",#c,__LINE__);} }while(0)
  T(mkdir("/d1",0755)==0);
  FILE*f=fopen("/d1/a.txt","w");T(f!=0);fputs("0123456789",f);fclose(f);
  f=fopen("/d1/b.txt","w");T(f!=0);fclose(f);
  struct stat st;T(stat("/d1/a.txt",&st)==0 && st.st_size==10 && S_ISREG(st.st_mode));
  T(stat("/d1",&st)==0 && S_ISDIR(st.st_mode));
  T(stat("/nichtda",&st)!=0);
  DIR*d=opendir("/d1");T(d!=0);int n=0;struct dirent*e;while(d&&(e=readdir(d))){n++;printf("de:%s\n",e->d_name);}if(d)closedir(d);T(n==4);
  int fd=open("/d1/a.txt",O_RDWR);T(fd>=0);T(lseek(fd,4,SEEK_SET)==4);char b[8]={0};T(read(fd,b,3)==3&&!strcmp(b,"456"));T(lseek(fd,0,SEEK_END)==10);close(fd);
  T(rename("/d1/b.txt","/d1/c.txt")==0);T(access("/d1/c.txt",F_OK)==0);T(access("/d1/b.txt",F_OK)!=0);
  T(unlink("/d1/c.txt")==0);T(unlink("/d1/a.txt")==0);T(rmdir("/d1")==0);
  T(chdir("/app")==0);char cw[100];T(getcwd(cw,100)&&!strcmp(cw,"/app"));
  int v[]={5,3,9,1,7};qsort(v,5,sizeof(int),cmp);T(v[0]==1&&v[4]==9);
  char s[64];snprintf(s,64,"%.3f %e",3.14159,12345.678);T(!strcmp(s,"3.142 1.234568e+04"));
  T(fabs(sin(1.0)-0.8414709848)<1e-9);
  struct timespec t0,t1;clock_gettime(CLOCK_MONOTONIC,&t0);usleep(200000);clock_gettime(CLOCK_MONOTONIC,&t1);
  long ms=(t1.tv_sec-t0.tv_sec)*1000+(t1.tv_nsec-t0.tv_nsec)/1000000;T(ms>=190&&ms<400);
  char*big=malloc(20<<20);T(big!=0);if(big){memset(big,1,20<<20);free(big);}
  void*p=realloc(0,10);for(int i=1;i<100;i++){p=realloc(p,i*1000);}free(p);
  printf("pid=%d uid=%d\n",getpid(),getuid());
  printf("ok=%d bad=%d\n",ok,bad);
  return bad;
}
