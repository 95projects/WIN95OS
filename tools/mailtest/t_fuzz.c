/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "maillib.h"
static const char* script =
"* OK ready\r\n"
"* CAPABILITY IMAP4rev1 AUTH=PLAIN UIDPLUS\r\nA0001 OK done\r\n"
"+ \r\nA0002 OK auth\r\n"
"* LIST (\\HasNoChildren) \"/\" INBOX\r\n* LIST (\\Noselect \\HasChildren) \"/\" \"[Gmail]\"\r\n* LIST (\\Trash) \"/\" {8}\r\nPapier&AOQ-\r\nA0003 OK LIST done\r\n"
"* 3 EXISTS\r\n* OK [UIDVALIDITY 5] x\r\n* OK [UIDNEXT 9] x\r\nA0004 OK sel\r\n"
"* 1 FETCH (UID 4 FLAGS (\\Seen \\Flagged) RFC822.SIZE 99 BODY[HEADER.FIELDS (FROM SUBJECT DATE)] {80}\r\nFrom: =?UTF-8?B?w6TDtg==?= <a@b>\r\nSubject: =?utf-8?Q?x=C3=A4?=\r\nDate: Tue, 3 Feb 2026 10:11:12 +0100\r\n\r\n)\r\n"
"* 2 FETCH (BODY[HEADER.FIELDS (FROM SUBJECT DATE)] {20}\r\nSubject: hi\r\n\r\n\r\n UID 5 FLAGS ())\r\nA0005 OK f\r\n"
"* 1 FETCH (UID 4 BODY[]<0> {60}\r\nFrom: a@b\r\nSubject: s\r\nContent-Type: text/plain\r\n\r\nHallo\r\n)\r\nA0006 OK f\r\n"
"* SEARCH 1 2 3\r\nA0007 OK s\r\nA0008 OK\r\nA0009 OK\r\nA0010 OK\r\n";
static uint8_t buf[4096]; static size_t blen, bpos;
static int tsend(void*c,const void*b,int n){return n;}
static int trecv(void*c,void*b,int m){ if(bpos>=blen) return -1; size_t k=blen-bpos; if(k>(size_t)m)k=m; if(k>7)k=1+rand()%k; memcpy(b,buf+bpos,k); bpos+=k; return (int)k;}
int main(int argc,char**argv){
  srand(atoi(argv[1])); int iters=atoi(argv[2]); static uint8_t ab[1<<16]; int worst=0;
  for(int it=0;it<iters;it++){
    blen=strlen(script); memcpy(buf,script,blen); bpos=0;
    int nm=rand()%6; for(int i=0;i<nm;i++){ buf[rand()%blen]=rand()%256; }
    if(rand()%8==0) blen=rand()%blen;
    static ml_tr T; static ml_imap S; T.senden=tsend;T.lesen=trecv;T.c=0; T.warten=0;T.jetzt=0;
    if(!ml_imap_start(&S,&T,ab,sizeof ab)) continue;
    ml_imap_anmelden(&S,"u","p");
    static ml_ordner O[16]; ml_imap_ordner(&S,O,16);
    ml_imap_waehlen(&S,"INBOX");
    static ml_kopf K[16]; ml_imap_kopfzeilen(&S,"1:3",0,K,16);
    const uint8_t* raw; size_t rn; int g; if(ml_imap_holen(&S,4,1000,&raw,&rn,&g)){ static ml_nachricht M; static char tx[20000]; static uint8_t sc[40000]; ml_nachricht_lesen(raw,rn,&M,tx,sizeof tx,sc,sizeof sc);}
    char u[100]; ml_imap_suchen(&S,"x",u,sizeof u,5);
  }
  puts("fertig"); return 0;}
