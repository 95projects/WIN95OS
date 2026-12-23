/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/wait.h>
static int ok,bad;
#define T(c,m) do{ if(c)ok++; else {bad++; printf("FAIL %s\n",m);} }while(0)
int main(void){
  int sv[2]; socketpair(AF_UNIX,SOCK_STREAM,0,sv);
  int p[2]; pipe(p);
  pid_t c=fork();
  if(c==0){ close(sv[0]); char d; char cb[CMSG_SPACE(sizeof(int))]; struct iovec io={&d,1}; struct msghdr m={0}; m.msg_iov=&io; m.msg_iovlen=1; m.msg_control=cb; m.msg_controllen=sizeof cb;
    if(recvmsg(sv[1],&m,0)!=1)_exit(2); struct cmsghdr*ch=CMSG_FIRSTHDR(&m); if(!ch||ch->cmsg_type!=SCM_RIGHTS)_exit(3);
    int fd; memcpy(&fd,CMSG_DATA(ch),sizeof fd); write(fd,"durch",5); _exit(0); }
  close(sv[1]); char d='x'; char cb[CMSG_SPACE(sizeof(int))]; memset(cb,0,sizeof cb); struct iovec io={&d,1}; struct msghdr m={0}; m.msg_iov=&io; m.msg_iovlen=1; m.msg_control=cb; m.msg_controllen=sizeof cb;
  struct cmsghdr*ch=CMSG_FIRSTHDR(&m); ch->cmsg_level=SOL_SOCKET; ch->cmsg_type=SCM_RIGHTS; ch->cmsg_len=CMSG_LEN(sizeof(int)); memcpy(CMSG_DATA(ch),&p[1],sizeof(int));
  T(sendmsg(sv[0],&m,0)==1,"sendmsg"); close(p[1]);
  int st; waitpid(c,&st,0); T(WEXITSTATUS(st)==0,"child ok");
  char b[8]={0}; int n=read(p[0],b,7); T(n==5&&!strcmp(b,"durch"),"fd durch pipe");
  printf("ok=%d bad=%d\n",ok,bad); return 0; }
