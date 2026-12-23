/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <dirent.h>
#include <pwd.h>
#include <pthread.h>
#include <fcntl.h>
#include <sys/stat.h>
static int ok,bad;
#define T(c,m) do{ if(c)ok++; else {bad++; printf("FAIL %s\n",m);} }while(0)
static int rd(const char*p,char*b,int n){ int f=open(p,O_RDONLY); if(f<0)return -1; int k=read(f,b,n-1); close(f); if(k>=0)b[k]=0; return k; }
int main(void){
  char b[4096];
  T(rd("/proc/self/status",b,sizeof b)>0 && strstr(b,"Name:"),"status");
  T(rd("/proc/cpuinfo",b,sizeof b)>0 && strstr(b,"processor"),"cpuinfo");
  T(rd("/proc/meminfo",b,sizeof b)>0 && strstr(b,"MemTotal"),"meminfo");
  T(rd("/proc/sys/kernel/osrelease",b,sizeof b)>0,"osrelease");
  T(sysconf(_SC_NPROCESSORS_ONLN)>=1,"nproc");
  int n=0; DIR*d=opendir("/proc/self/fd"); struct dirent*e; if(d){ while((e=readdir(d))) n++; closedir(d);} T(n>=5,"fd dir");
  ssize_t k=readlink("/proc/self/exe",b,sizeof b-1); T(k>0,"readlink exe");
  T(rd("/proc/self/maps",b,sizeof b)>0 && strstr(b,"[stack]"),"maps stack");
  pthread_attr_t at; void*sa; size_t ss; T(pthread_getattr_np(pthread_self(),&at)==0 && pthread_attr_getstack(&at,&sa,&ss)==0 && ss>4096,"getattr_np");
  struct passwd*pw=getpwuid(1000); T(pw && !strcmp(pw->pw_name,"win95"),"getpwuid");
  struct stat st; T(stat("/proc/self",&st)==0 && S_ISDIR(st.st_mode),"stat proc self");
  T(access("/sys/devices/system/cpu/online",R_OK)==0,"access sys");
  T(rd("/sys/devices/system/cpu/online",b,sizeof b)>0 && b[0]=='0',"cpu online");
  T(rd("/etc/hostname",b,sizeof b)>0,"etc hostname");
  T(rd("/proc/nichtda",b,sizeof b)<0,"proc enoent");
  printf("ok=%d bad=%d\n",ok,bad); return 0; }
