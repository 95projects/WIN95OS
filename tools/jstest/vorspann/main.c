/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "quickjs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static char* rd(const char* p){FILE*f=fopen(p,"rb");if(!f){perror(p);exit(2);}fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);char*b=malloc(n+1);fread(b,1,n,f);b[n]=0;fclose(f);return b;}
static JSValue pr(JSContext*c,JSValueConst t,int argc,JSValueConst*argv){for(int i=0;i<argc;i++){const char*s=JS_ToCString(c,argv[i]);printf("%s%s",i?" ":"",s?s:"?");JS_FreeCString(c,s);}printf("\n");return JS_UNDEFINED;}
int main(int argc,char**argv){
  JSRuntime*rt=JS_NewRuntime();JSContext*c=JS_NewContext(rt);
  JSValue g=JS_GetGlobalObject(c);JS_SetPropertyStr(c,g,"print",JS_NewCFunction(c,pr,"print",1));
  for(int i=1;i<argc;i++){char*s=rd(argv[i]);JSValue v=JS_Eval(c,s,strlen(s),argv[i],JS_EVAL_TYPE_GLOBAL);
    if(JS_IsException(v)){JSValue e=JS_GetException(c);const char*m=JS_ToCString(c,e);printf("EXC %s: %s\n",argv[i],m);JSValue st=JS_GetPropertyStr(c,e,"stack");const char*ss=JS_ToCString(c,st);if(ss)printf("%s\n",ss);return 1;}
    JS_FreeValue(c,v);
    JSContext*c2;while(JS_ExecutePendingJob(rt,&c2)>0);}
  return 0;}
