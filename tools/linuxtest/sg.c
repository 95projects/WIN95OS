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
#include <errno.h>
#include <sys/wait.h>
static volatile int n1, nchld, nalrm, nsegv; static int ok,bad;
#define T(c,m) do{ if(c)ok++; else {bad++; printf("FAIL %s\n",m);} }while(0)
static void h1(int s){ char b[64]; double d=s*1.5; snprintf(b,64,"sig%d %.1f",s,d); n1++; }
static void hc(int s){ nchld++; }
static void ha(int s){ nalrm++; }
static sigjmp_buf jb;
static void hs(int s, siginfo_t* si, void* u){ nsegv++; siglongjmp(jb,1); }
int main(void){
  struct sigaction sa; memset(&sa,0,sizeof sa); sa.sa_handler=h1; sigemptyset(&sa.sa_mask);
  sigaction(SIGUSR1,&sa,0);
  raise(SIGUSR1); T(n1==1,"raise");
  kill(getpid(),SIGUSR1); T(n1==2,"kill self");
  sigset_t m,o,p; sigemptyset(&m); sigaddset(&m,SIGUSR1); sigprocmask(SIG_BLOCK,&m,&o);
  raise(SIGUSR1); T(n1==2,"blocked"); sigpending(&p); T(sigismember(&p,SIGUSR1),"pending");
  sigprocmask(SIG_SETMASK,&o,0); T(n1==3,"unblock delivers");
  /* SIGCHLD */
  sa.sa_handler=hc; sa.sa_flags=SA_RESTART; sigaction(SIGCHLD,&sa,0);
  pid_t c=fork(); if(c==0)_exit(5);
  int st; waitpid(c,&st,0); T(WEXITSTATUS(st)==5,"wait after sigchld"); T(nchld>=1,"sigchld handler");
  /* alarm + pause */
  sa.sa_handler=ha; sa.sa_flags=0; sigaction(SIGALRM,&sa,0);
  alarm(1); int r=pause(); T(r==-1&&errno==EINTR,"pause eintr"); T(nalrm==1,"alarm handler");
  /* SIGSEGV */
  struct sigaction sg; memset(&sg,0,sizeof sg); sg.sa_sigaction=hs; sg.sa_flags=SA_SIGINFO|SA_NODEFER; sigaction(SIGSEGV,&sg,0);
  if(sigsetjmp(jb,1)==0){ volatile int* q=(int*)8; *q=1; } 
  T(nsegv==1,"sigsegv handler");
  /* SIGPIPE ignoriert -> EPIPE */
  signal(SIGPIPE,SIG_IGN); int pf[2]; pipe(pf); close(pf[0]); r=write(pf[1],"x",1); T(r==-1&&errno==EPIPE,"epipe");
  /* sigsuspend: Kind sendet SIGUSR1 */
  sigprocmask(SIG_BLOCK,&m,&o);
  c=fork(); if(c==0){ usleep(100000); kill(getppid(),SIGUSR1); _exit(0); }
  int before=n1; sigset_t em; sigemptyset(&em); sigsuspend(&em); T(n1==before+1,"sigsuspend");
  waitpid(c,0,0);
  /* Standardaktion: SIGTERM beendet Kind */
  sigprocmask(SIG_SETMASK,&o,0);
  c=fork(); if(c==0){ signal(SIGUSR1,SIG_DFL); kill(getpid(),SIGTERM); for(;;)pause(); }
  waitpid(c,&st,0); T(WIFSIGNALED(st)&&WTERMSIG(st)==SIGTERM,"sigterm default");
  printf("ok=%d bad=%d\n",ok,bad); return 0; }
