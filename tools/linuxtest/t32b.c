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
#include <pthread.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
static int ok, bad;
#define T(c) do { if (c) ok++; else { bad++; printf("FAIL %d: %s (errno %d)\n", __LINE__, #c, errno); } } while (0)
static volatile int got; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static int zaehler;
static __thread int tl = 7;
static void h(int s) { got = s; }
static void* work(void* a) { tl += (int)(long)a; for (int i = 0; i < 1000; i++) { pthread_mutex_lock(&mu); zaehler++; pthread_mutex_unlock(&mu); } return (void*)(long)tl; }
static void* srv(void* a) {
    int ls = (int)(long)a; int c = accept(ls, 0, 0); char b[64]; int n = recv(c, b, sizeof b, 0);
    if (n > 0) send(c, b, n, 0); close(c); return 0;
}
int main(void) {
    signal(SIGUSR1, h); raise(SIGUSR1); T(got == SIGUSR1);
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = h; sigaction(SIGUSR2, &sa, 0); kill(getpid(), SIGUSR2); T(got == SIGUSR2);
    pthread_t t[4]; for (long i = 0; i < 4; i++) T(pthread_create(&t[i], 0, work, (void*)i) == 0);
    for (long i = 0; i < 4; i++) { void* r; pthread_join(t[i], &r); T((long)r == 7 + i); }
    T(zaehler == 4000); T(tl == 7);
    int sv[2]; T(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0); T(send(sv[0], "abc", 3, 0) == 3); char b[16]; T(recv(sv[1], b, 16, 0) == 3 && !memcmp(b, "abc", 3));
    int ls = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(0x7F000001); a.sin_port = htons(5555);
    T(bind(ls, (void*)&a, sizeof a) == 0); T(listen(ls, 4) == 0);
    pthread_t st; pthread_create(&st, 0, srv, (void*)(long)ls);
    int c = socket(AF_INET, SOCK_STREAM, 0); T(connect(c, (void*)&a, sizeof a) == 0); T(send(c, "ping", 4, 0) == 4); T(recv(c, b, 16, 0) == 4 && !memcmp(b, "ping", 4)); pthread_join(st, 0);
    pid_t p = fork(); if (p == 0) _exit(9); int st2 = 0; T(waitpid(p, &st2, 0) == p && WEXITSTATUS(st2) == 9);
    printf("t32b: ok=%d bad=%d\n", ok, bad); return bad;
}
