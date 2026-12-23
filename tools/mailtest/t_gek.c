/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <time.h>
#include "../../userlib/maillib.h"
static int verb(int port){int s=socket(AF_INET,SOCK_STREAM,0);struct sockaddr_in a={0};a.sin_family=AF_INET;a.sin_port=htons(port);a.sin_addr.s_addr=inet_addr("127.0.0.1");if(connect(s,(void*)&a,sizeof a)){perror("connect");exit(1);}fcntl(s,F_SETFL,O_NONBLOCK);return s;}
static int tsend(void*c,const void*b,int n){int r=send(*(int*)c,b,n,0);return r<0?0:r;}
static int trecv(void*c,void*b,int m){int r=recv(*(int*)c,b,m,0);if(r==0)return -1;if(r<0)return 0;return r;}
static int twait(void*c){usleep(1000);return 0;}
static uint32_t tnow(void*c){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1000+t.tv_nsec/1000000;}
int main(){
  static uint8_t ab[10<<20]; static ml_tr T; static ml_imap S; int sock=verb(14300);
  T.senden=tsend;T.lesen=trecv;T.warten=twait;T.jetzt=tnow;T.c=&sock;
  ml_imap_start(&S,&T,ab,sizeof ab); ml_imap_anmelden(&S,"user@x.de","geheim\xe4"); ml_imap_waehlen(&S,"INBOX");
  static ml_kopf K[200]; int nk=ml_imap_kopfzeilen(&S,"1:13",0,K,200);
  static ml_nachricht M; static char text[1<<20]; static uint8_t scr[4<<20];
  for(int i=0;i<nk;i++){ const uint8_t*raw; size_t rn; int gek=0; ml_imap_holen(&S,K[i].uid,8<<20,&raw,&rn,&gek);
    memset(&M,0,sizeof M); ml_nachricht_lesen(raw,rn,&M,text,sizeof text,scr,sizeof scr);
    printf("%2d uid=%u %-12s gek_imap=%d M.gek=%d n_anh=%d rn=%zu\n",i,K[i].uid,K[i].betreff,gek,M.gekuerzt,M.n_anh,rn);}
}
