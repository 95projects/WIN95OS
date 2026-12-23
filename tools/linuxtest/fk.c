/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include <string.h>
#include <stdlib.h>
int main(int argc,char**argv){
  if(argc>1&&!strcmp(argv[1],"kind")){printf("kind: exec ok arg=%s\n",argc>2?argv[2]:"-");return 7;}
  int ok=0,bad=0;
  int p[2]; pipe(p);
  pid_t c=fork();
  if(c==0){ close(p[0]); write(p[1],"hallo",5); _exit(3); }
  close(p[1]); char b[16]={0}; int n=read(p[0],b,15);
  int st=0; pid_t w=waitpid(c,&st,0);
  if(n==5&&!strcmp(b,"hallo"))ok++;else{bad++;printf("pipe bad\n");}
  if(w==c&&WIFEXITED(st)&&WEXITSTATUS(st)==3)ok++;else{bad++;printf("wait bad %d %d\n",w,st);}
  c=fork();
  if(c==0){ execl("/app/fkL.elf","fkL.elf","kind","xyz",(char*)0); _exit(99);}
  waitpid(c,&st,0);
  if(WIFEXITED(st)&&WEXITSTATUS(st)==7)ok++;else{bad++;printf("exec bad %d\n",st);}
  printf("ok=%d bad=%d\n",ok,bad);
  return 0;}
