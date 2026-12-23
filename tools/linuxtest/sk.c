/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/wait.h>
#include <poll.h>
static int ok,bad;
#define T(c,m) do{ if(c)ok++; else {bad++; printf("FAIL %s (errno)\n",m);} }while(0)
int main(void){
  /* AF_UNIX */
  int ls=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un ua={0}; ua.sun_family=AF_UNIX; strcpy(ua.sun_path,"/tmp/test.sock");
  T(bind(ls,(void*)&ua,sizeof ua)==0,"unix bind"); T(listen(ls,4)==0,"unix listen");
  pid_t c=fork();
  if(c==0){ int s=socket(AF_UNIX,SOCK_STREAM,0); if(connect(s,(void*)&ua,sizeof ua)!=0)_exit(2); write(s,"ping",4); char b[8]={0}; read(s,b,7); _exit(strcmp(b,"pong")?3:0);}
  int a=accept(ls,0,0); char b[8]={0}; int n=read(a,b,7); T(n==4&&!strcmp(b,"ping"),"unix read"); write(a,"pong",4);
  int st; waitpid(c,&st,0); T(WIFEXITED(st)&&WEXITSTATUS(st)==0,"unix child");
  close(a); close(ls);
  /* TCP loopback */
  ls=socket(AF_INET,SOCK_STREAM,0); struct sockaddr_in sa={0}; sa.sin_family=AF_INET; sa.sin_port=htons(5555); sa.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
  T(bind(ls,(void*)&sa,sizeof sa)==0,"tcp bind"); listen(ls,4);
  c=fork();
  if(c==0){ int s=socket(AF_INET,SOCK_STREAM,0); if(connect(s,(void*)&sa,sizeof sa)!=0)_exit(2); write(s,"hi",2); _exit(0);}
  a=accept(ls,0,0); struct pollfd p={a,POLLIN,0}; T(poll(&p,1,3000)==1,"tcp poll"); n=read(a,b,7); T(n==2,"tcp read");
  waitpid(c,&st,0); close(a); close(ls);
  /* DNS */
  struct addrinfo h={0},*r=0; h.ai_family=AF_INET; h.ai_socktype=SOCK_STREAM;
  int e=getaddrinfo("localhost",0,&h,&r); T(e==0&&r,"gai localhost");
  if(e==0&&r){ char s[32]; inet_ntop(AF_INET,&((struct sockaddr_in*)r->ai_addr)->sin_addr,s,32); T(!strcmp(s,"127.0.0.1"),"localhost ip"); }
  e=getaddrinfo("example.com","80",&h,&r); printf("example.com: %s\n",e?gai_strerror(e):"aufgeloest");
  if(e==0&&r){ char s[32]; inet_ntop(AF_INET,&((struct sockaddr_in*)r->ai_addr)->sin_addr,s,32); printf(" ip=%s\n",s);
    int s2=socket(AF_INET,SOCK_STREAM,0); int ce=connect(s2,r->ai_addr,r->ai_addrlen); printf(" connect=%d\n",ce);
    if(ce==0){ const char*q="GET / HTTP/1.0\r\nHost: example.com\r\n\r\n"; write(s2,q,strlen(q)); char bb[64]={0}; int k=read(s2,bb,40); printf(" antwort(%d): %.12s\n",k,bb);} }
  printf("ok=%d bad=%d\n",ok,bad); return 0; }
