/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static pthread_mutex_t m=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv=PTHREAD_COND_INITIALIZER;
static int zaehler=0, fertig=0;
static void*w(void*a){long id=(long)a;for(int i=0;i<1000;i++){pthread_mutex_lock(&m);zaehler++;pthread_mutex_unlock(&m);}
 pthread_mutex_lock(&m);fertig++;pthread_cond_signal(&cv);pthread_mutex_unlock(&m);return (void*)(id*10);}
int main(){pthread_t t[4];for(long i=0;i<4;i++)if(pthread_create(&t[i],0,w,(void*)i)){printf("create fail\n");return 1;}
 pthread_mutex_lock(&m);while(fertig<4)pthread_cond_wait(&cv,&m);pthread_mutex_unlock(&m);
 long sum=0;for(int i=0;i<4;i++){void*r;pthread_join(t[i],&r);sum+=(long)r;}
 printf("zaehler=%d sum=%ld %s\n",zaehler,sum,(zaehler==4000&&sum==60)?"OK":"FEHLER");return 0;}
