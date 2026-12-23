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
#include <sys/sendfile.h>
#include <sys/inotify.h>
#include <sys/syscall.h>
int main(void) {
    int ok = 0, bad = 0;
    int a = open("/tmp/sfa", O_RDWR | O_CREAT | O_TRUNC, 0644), b = open("/tmp/sfb", O_RDWR | O_CREAT | O_TRUNC, 0644);
    char buf[100000], r[100000]; for (int i = 0; i < 100000; i++) buf[i] = (char)('a' + i % 26);
    write(a, buf, sizeof buf);
    off_t off = 10; ssize_t n = sendfile(b, a, &off, 90000);
    printf("sendfile n=%zd off=%ld\n", n, (long)off); if (n == 90000 && off == 90010) ok++; else bad++;
    lseek(b, 0, SEEK_SET); n = read(b, r, sizeof r); if (n == 90000 && !memcmp(r, buf + 10, 90000)) ok++; else { bad++; printf("FAIL inhalt n=%zd\n", n); }
    int c = open("/tmp/sfc", O_RDWR | O_CREAT | O_TRUNC, 0644); lseek(a, 0, SEEK_SET);
    n = copy_file_range(a, 0, c, 0, 5000, 0); printf("cfr n=%zd\n", n); if (n == 5000) ok++; else bad++;
    errno = 0; long q = syscall(435, 0, 0); printf("clone3 -> %ld errno=%d\n", q, errno); if (q == -1 && errno == ENOSYS) ok++; else bad++;
    int in = inotify_init1(IN_NONBLOCK); if (in >= 0 && inotify_add_watch(in, "/tmp", IN_CREATE) >= 0) ok++; else bad++;
    printf("sf: ok=%d bad=%d\n", ok, bad); return bad;
}
