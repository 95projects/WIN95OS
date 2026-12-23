/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/syscall.h>
static int ok, bad;
#define T(c) do { if (c) ok++; else { bad++; printf("FAIL %d: %s (errno %d)\n", __LINE__, #c, errno); } } while (0)
int main(void) {
    int fd = syscall(SYS_memfd_create, "w95", 0); T(fd >= 0);
    T(ftruncate(fd, 1 << 20) == 0);
    volatile unsigned* p = mmap(0, 1 << 20, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); T(p != MAP_FAILED);
    p[0] = 1; p[(1 << 18) - 1] = 5;
    volatile unsigned* q = mmap(0, 1 << 20, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); T(q != MAP_FAILED && q != p);
    T(q[0] == 1 && q[(1 << 18) - 1] == 5);
    volatile int* an = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); T(an != MAP_FAILED); an[0] = 0;
    pid_t c = fork();
    if (c == 0) { p[1] = 42; an[0] = 7; _exit(0); }
    int st; waitpid(c, &st, 0);
    T(p[1] == 42); T(an[0] == 7); T(q[1] == 42);
    /* fd per SCM_RIGHTS an ein Kind schicken, dort mmap */
    int sv[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    c = fork();
    if (c == 0) {
        char b; char cb[CMSG_SPACE(sizeof(int))]; struct iovec io = { &b, 1 }; struct msghdr m; memset(&m, 0, sizeof m); m.msg_iov = &io; m.msg_iovlen = 1; m.msg_control = cb; m.msg_controllen = sizeof cb;
        if (recvmsg(sv[1], &m, 0) != 1) _exit(1);
        struct cmsghdr* ch = CMSG_FIRSTHDR(&m); int nfd; memcpy(&nfd, CMSG_DATA(ch), sizeof nfd);
        volatile unsigned* z = mmap(0, 1 << 20, PROT_READ | PROT_WRITE, MAP_SHARED, nfd, 0); if (z == MAP_FAILED) _exit(2);
        z[2] = z[1] + 1; _exit(0);
    }
    { char b = 'x'; char cb[CMSG_SPACE(sizeof(int))]; struct iovec io = { &b, 1 }; struct msghdr m; memset(&m, 0, sizeof m); m.msg_iov = &io; m.msg_iovlen = 1; m.msg_control = cb; m.msg_controllen = sizeof cb;
      struct cmsghdr* ch = CMSG_FIRSTHDR(&m); ch->cmsg_level = SOL_SOCKET; ch->cmsg_type = SCM_RIGHTS; ch->cmsg_len = CMSG_LEN(sizeof(int)); memcpy(CMSG_DATA(ch), &fd, sizeof fd); sendmsg(sv[0], &m, 0); }
    waitpid(c, &st, 0); T(WEXITSTATUS(st) == 0); T(p[2] == 43);
    /* read/write auf dem fd */
    char b[8]; lseek(fd, 4, SEEK_SET); T(read(fd, b, 4) == 4 && *(unsigned*)b == 42);
    T(munmap((void*)q, 1 << 20) == 0); T(p[1] == 42);
    printf("shm: ok=%d bad=%d\n", ok, bad); return bad;
}
