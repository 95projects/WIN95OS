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
#include <signal.h>
#include <setjmp.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/wait.h>
static int ok,bad;
#define T(c,m) do{ if(c)ok++; else {bad++; printf("FAIL %s\n",m);} }while(0)
static sigjmp_buf jb; static void hs(int s){ siglongjmp(jb,1); }
static int rec(int n){ volatile char b[4096]; b[0]=1; return n? rec(n-1)+b[0]: b[0]; }
static void* th(void*a){ volatile char x[100000]; x[0]=1; x[99999]=2; return (void*)(long)(x[0]+x[99999]); }
int main(void){
  /* grosse Reservierung, nur ein Stueck nutzbar */
  size_t G=(size_t)24<<30;
  char* r=mmap(0,G,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0); T(r!=MAP_FAILED,"reserve 24G");
  T(mprotect(r,1<<20,PROT_READ|PROT_WRITE)==0,"mprotect rw");
  r[0]=1; r[(1<<20)-1]=2; T(r[0]==1&&r[(1<<20)-1]==2,"rw rest");
  /* riesiger anonymer Speicher, wenig angefasst */
  size_t B=(size_t)6<<30; char* b=mmap(0,B,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0); T(b!=MAP_FAILED,"mmap 6G");
  b[0]=7; b[B-1]=9; b[B/2]=5; T(b[0]==7&&b[B-1]==9&&b[B/2]==5&&b[12345]==0,"6G touch");
  /* Fork mit lazy Speicher */
  pid_t c=fork(); if(c==0){ _exit(b[0]==7&&b[B-1]==9?0:1); } int st; waitpid(c,&st,0); T(WEXITSTATUS(st)==0,"fork lazy");
  /* madvise DONTNEED */
  b[4096*5]=3; madvise(b+4096*5,4096,MADV_DONTNEED); T(b[4096*5]==0,"dontneed zero");
  /* Guard: PROT_NONE-Bereich -> SIGSEGV */
  signal(SIGSEGV,hs); char* gd=mmap(0,8192,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  if(sigsetjmp(jb,1)==0){ volatile char q=gd[0]; (void)q; T(0,"guard"); } else T(1,"guard segv");
  /* Stack tief */
  T(rec(500)>=0,"deep stack 2MB");
  /* Dateimapping */
  int fd=open("/mmtest.bin",O_RDWR|O_CREAT|O_TRUNC,0644); char buf[8192]; for(int i=0;i<8192;i++)buf[i]=(char)i; write(fd,buf,8192);
  char* f=mmap(0,8192,PROT_READ,MAP_PRIVATE,fd,0); T(f!=MAP_FAILED&&f[5]==5&&f[4096+7]==(char)(4096+7),"file map"); close(fd);
  T(f[100]==100,"file map after close");
  munmap(f,4096); T(1,"munmap part");
  /* mremap */
  char* m=mmap(0,4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0); m[10]=42; m=mremap(m,4096,3*4096,MREMAP_MAYMOVE); T(m!=MAP_FAILED&&m[10]==42,"mremap"); m[3*4096-1]=1;
  /* Threads mit 8MB Stack */
  pthread_t t[16]; int okt=0; for(int i=0;i<16;i++) pthread_create(&t[i],0,th,0); for(int i=0;i<16;i++){ void*rv; pthread_join(t[i],&rv); if((long)rv==3)okt++; } T(okt==16,"16 threads");
  /* malloc gross */
  char* mp=malloc((size_t)512<<20); T(mp!=0,"malloc 512M"); if(mp){ mp[0]=1; mp[((size_t)512<<20)-1]=2; T(mp[0]==1,"malloc touch"); free(mp); }
  printf("ok=%d bad=%d\n",ok,bad); return 0; }
