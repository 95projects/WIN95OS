/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <pthread.h>
#include <poll.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <fcntl.h>
static int p[2];
static void* schreiber(void*a){ usleep(100000); write(p[1],"hallo",5); usleep(100000); close(p[1]); return 0;}
int main(){int ok=0,bad=0;
#define T(c) do{ if(c){ok++;}else{bad++;printf("FAIL: %s (line %d)\n",#c,__LINE__);} }while(0)
 T(pipe(p)==0);
 pthread_t t;pthread_create(&t,0,schreiber,0);
 struct pollfd pf={p[0],POLLIN,0};T(poll(&pf,1,2000)==1&&(pf.revents&POLLIN));
 char b[16]={0};T(read(p[0],b,16)==5&&!strcmp(b,"hallo"));
 T(read(p[0],b,16)==0);   /* blockiert bis close(p[1]) -> EOF */
 pthread_join(t,0);
 int e=eventfd(0,0);T(e>=0);uint64_t v=5;T(write(e,&v,8)==8);v=0;T(read(e,&v,8)==8&&v==5);
 int ep=epoll_create1(0);T(ep>=0);struct epoll_event ev={.events=EPOLLIN,.data.u64=42};T(epoll_ctl(ep,EPOLL_CTL_ADD,e,&ev)==0);
 struct epoll_event out[2];T(epoll_wait(ep,out,2,50)==0);
 v=1;write(e,&v,8);T(epoll_wait(ep,out,2,500)==1&&out[0].data.u64==42);
 int sv[2];T(socketpair(AF_UNIX,SOCK_STREAM,0,sv)==0);T(write(sv[0],"ab",2)==2);T(read(sv[1],b,16)==2&&b[0]=='a');
 T(write(sv[1],"xyz",3)==3);T(read(sv[0],b,16)==3&&b[2]=='z');
 fd_set rs;FD_ZERO(&rs);FD_SET(sv[0],&rs);struct timeval tv={0,50000};T(select(sv[0]+1,&rs,0,0,&tv)==0);
 write(sv[1],"q",1);FD_ZERO(&rs);FD_SET(sv[0],&rs);tv.tv_usec=50000;T(select(sv[0]+1,&rs,0,0,&tv)==1);
 int d=dup(p[0]);T(d>=0&&d!=p[0]);int d2=dup2(sv[0],20);T(d2==20);
 printf("ok=%d bad=%d\n",ok,bad);return bad;}
