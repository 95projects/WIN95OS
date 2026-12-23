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
#include "maillib.h"
static int verb(int port){int s=socket(AF_INET,SOCK_STREAM,0);struct sockaddr_in a={0};a.sin_family=AF_INET;a.sin_port=htons(port);a.sin_addr.s_addr=inet_addr("127.0.0.1");if(connect(s,(void*)&a,sizeof a)){perror("connect");exit(1);}fcntl(s,F_SETFL,O_NONBLOCK);return s;}
static int tsend(void*c,const void*b,int n){int r=send(*(int*)c,b,n,0);return r<0?0:r;}
static int trecv(void*c,void*b,int m){int r=recv(*(int*)c,b,m,0);if(r==0)return -1;if(r<0)return 0;return r;}
static int twait(void*c){usleep(1000);return 0;}
static uint32_t tnow(void*c){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1000+t.tv_nsec/1000000;}
#define CHECK(c) do{if(!(c)){printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);fails++;}}while(0)
static int fails;
int main(){
  static uint8_t ab[16<<20]; static ml_tr T; static ml_imap S; int sock=verb(14300);
  T.senden=tsend;T.lesen=trecv;T.warten=twait;T.jetzt=tnow;T.c=&sock;
  CHECK(ml_imap_start(&S,&T,ab,sizeof ab));
  /* falsches Passwort */
  CHECK(ml_imap_anmelden(&S,"user@x.de","falsch")==0); printf("Fehler bei falschem Kennwort: %s\n",S.fehler);
  CHECK(ml_imap_anmelden(&S,"user@x.de","geheim\xe4")==1);
  CHECK(S.hat_uidplus);
  static ml_ordner O[40]; int no=ml_imap_ordner(&S,O,40); printf("Ordner: %d\n",no);
  for(int i=0;i<no;i++) printf("  [%s] -> %s attr=%d trenner=%c\n",O[i].name,O[i].anzeige,O[i].attr,O[i].trenner);
  CHECK(no==5);
  CHECK(strcmp(O[1].anzeige,"Entw\xfc" "rfe")==0);
  CHECK(strcmp(O[4].name,"Gesendet")==0 && (O[4].attr&ML_A_SENT));
  CHECK(O[2].attr&ML_A_NOSELECT);
  CHECK(ml_imap_waehlen(&S,"INBOX")==1); printf("exists=%u uidvalidity=%u uidnext=%u\n",S.exists,S.uidvalidity,S.uidnext);
  CHECK(S.exists==163 && S.uidvalidity==777);
  static ml_kopf K[200]; char set[40]; sprintf(set,"%u:%u",S.exists-99,S.exists);
  int nk=ml_imap_kopfzeilen(&S,set,0,K,200); printf("Kopfzeilen: %d\n",nk); CHECK(nk==100);
  printf("  erste: uid=%u seq=%u fl=%d von=%s | %s | %s\n",K[0].uid,K[0].seq,K[0].flags,K[0].von,K[0].betreff,K[0].datum);
  printf("  letzte: uid=%u seq=%u fl=%d von=%s | %s | %s\n",K[nk-1].uid,K[nk-1].seq,K[nk-1].flags,K[nk-1].von,K[nk-1].betreff,K[nk-1].datum);
  CHECK(K[nk-1].seq==163);
  /* die ersten 13 Nachrichten (eml) mit Umlauten */
  nk=ml_imap_kopfzeilen(&S,"1:13",0,K,200); CHECK(nk==13);
  for(int i=0;i<nk;i++) printf("  %2u uid=%u %-28s | %s | %s\n",K[i].seq,K[i].uid,K[i].von,K[i].betreff,K[i].datum);
  /* Nachricht holen + lesen (mixed.eml ist Nr. 7 -> uid 28) */
  const uint8_t* raw; size_t rn; int gek=0;
  CHECK(ml_imap_holen(&S,K[4].uid,8<<20,&raw,&rn,&gek)==1); printf("geholt: %zu Bytes uid %u\n",rn,K[4].uid);
  static ml_nachricht M; static char text[300000]; static uint8_t scr[2<<20];
  ml_nachricht_lesen(raw,rn,&M,text,sizeof text,scr,sizeof scr); printf("  Betreff: %s | Anhaenge %d | Text: %.40s\n",M.betreff,M.n_anh,M.text);
  /* Begrenzung */
  CHECK(ml_imap_holen(&S,K[4].uid,1000,&raw,&rn,&gek)==1 && rn==1000 && gek);
  /* Suche */
  char uids[400]; int ns=ml_imap_suchen(&S,"Nr. 14",uids,sizeof uids,50); printf("Suche: %d -> %s\n",ns,uids); CHECK(ns>=1);
  /* Flags + Loeschen */
  CHECK(ml_imap_flags(&S,K[0].uid,1,"\\Seen")==1);
  CHECK(ml_imap_loeschen(&S,K[1].uid,"[Gmail]/Papierkorb")==1);
  CHECK(ml_imap_waehlen(&S,"INBOX")==1); printf("nach Loeschen exists=%u\n",S.exists); CHECK(S.exists==162);
  CHECK(ml_imap_waehlen(&S,"[Gmail]/Papierkorb")==1); CHECK(S.exists==1);
  CHECK(ml_imap_ablegen(&S,"Gesendet","\\Seen",(const uint8_t*)"Subject: x\r\n\r\nhi\r\n",18)==1);
  CHECK(ml_imap_waehlen(&S,"Gesendet")==1); CHECK(S.exists==1);
  ml_imap_ende(&S);
  /* ---- SMTP ---- */
  int s2=verb(14250); static ml_tr T2; T2.senden=tsend;T2.lesen=trecv;T2.warten=twait;T2.jetzt=tnow;T2.c=&s2;
  static ml_smtp SM; static uint8_t* out; out=malloc(12<<20);
  static uint8_t blob[300000]; for(int i=0;i<sizeof blob;i++)blob[i]=(uint8_t)(i*7+i/256);
  ml_sende_anhang an[2]={{"Gr\xfc\xdf" "e.bin",blob,sizeof blob},{"x.txt",(const uint8_t*)"abc",3}};
  ml_entwurf E={0}; E.von_name="J\xfcrgen M\xfcller"; E.von_adr="user@x.de"; E.an="Anna <a@b.de>, \"\xdcnal, Z\xe9\" <u@x.de>, bad@x.de"; E.cc=""; E.betreff="Gr\xfc\xdf" "e \x80 test";
  E.text=".Punktzeile\nSch\xf6ne Gr\xfc\xdf" "e \x80\nZeile 3\n"; E.antwort_msgid="<abc@x>"; E.references="<r0@x>"; E.anh=an; E.n_anh=2;
  E.jahr=2026;E.mon=10;E.tag=12;E.std=3;E.min=30;E.sek=5;E.zufall=424242;
  size_t ol=ml_bauen(&E,out,12<<20); printf("gebaut: %zu\n",ol); CHECK(ol>0);
  char empf[8][128]; int ne=ml_adressen(E.an,empf,8); printf("Empfaenger: %d: %s | %s | %s\n",ne,empf[0],empf[1],empf[2]); CHECK(ne==3);
  int r=ml_smtp_senden(&SM,&T2,"win95os.local","user@x.de","geheim\xe4","user@x.de",empf,ne,out,ol); printf("SMTP r=%d code=%d '%s'\n",r,SM.code,SM.fehler); CHECK(r==0 && SM.code==550);
  close(s2); s2=verb(14250); T2.c=&s2;
  ne=2; r=ml_smtp_senden(&SM,&T2,"win95os.local","user@x.de","geheim\xe4","user@x.de",empf,ne,out,ol); printf("SMTP r=%d code=%d '%s'\n",r,SM.code,SM.fehler); CHECK(r==1);
  close(s2); s2=verb(14250); T2.c=&s2;
  r=ml_smtp_senden(&SM,&T2,"win95os.local","user@x.de","falsch","user@x.de",empf,ne,out,ol); printf("SMTP falsch: r=%d code=%d '%s'\n",r,SM.code,SM.fehler); CHECK(r==0 && SM.code==535);
  printf("%s\n",fails?"FEHLER":"ALLES OK"); return fails;}
