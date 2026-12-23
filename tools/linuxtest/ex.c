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
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <utime.h>
static int ok, bad;
#define T(c) do { if (c) ok++; else { bad++; printf("FAIL %d: %s (errno %d)\n", __LINE__, #c, errno); } } while (0)
int main(int argc, char** argv) {
    char b[8192]; struct stat st; int fd;
    if (argc > 1 && !strcmp(argv[1], "kind")) { printf("kind: argv0=%s cwd=", argv[0]); getcwd(b, sizeof b); printf("%s\n", b); return 7; }
    /* vorhandene Datei aus dem Image */
    fd = open("/hello.txt", O_RDONLY); T(fd >= 0);
    int n = read(fd, b, sizeof b); T(n == 13); b[n > 0 ? n : 0] = 0; T(!strcmp(b, "Hallo ext2!\n\0") || !strncmp(b, "Hallo ext2!", 11)); close(fd);
    T(stat("/hello.txt", &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 13);
    T(stat("/lnk", &st) == 0 && st.st_size == 13);
    T(lstat("/lnk", &st) == 0 && S_ISLNK(st.st_mode));
    n = readlink("/lnk", b, sizeof b); T(n == 9 && !strncmp(b, "hello.txt", 9));
    T(stat("/nichtda", &st) == -1 && errno == ENOENT);
    /* neue Dateien, Verzeichnisse */
    T(mkdir("/tmp/d1", 0755) == 0);
    T(mkdir("/tmp/d1", 0755) == -1 && errno == EEXIST);
    fd = open("/tmp/d1/a.txt", O_CREAT | O_WRONLY | O_TRUNC, 0644); T(fd >= 0);
    for (int i = 0; i < 100; i++) { memset(b, 'a' + i % 26, 1000); T(write(fd, b, 1000) == 1000); }
    close(fd);
    T(stat("/tmp/d1/a.txt", &st) == 0 && st.st_size == 100000);
    fd = open("/tmp/d1/a.txt", O_RDONLY); T(fd >= 0);
    T(pread(fd, b, 10, 50500) == 10 && b[0] == 'a' + 50 % 26);
    T(lseek(fd, 99990, SEEK_SET) == 99990 && read(fd, b, 100) == 10);
    T(lseek(fd, -5, SEEK_END) == 99995);
    close(fd);
    /* Anhaengen, Kuerzen */
    fd = open("/tmp/d1/a.txt", O_WRONLY | O_APPEND); T(fd >= 0); T(write(fd, "ENDE", 4) == 4); close(fd);
    T(stat("/tmp/d1/a.txt", &st) == 0 && st.st_size == 100004);
    T(truncate("/tmp/d1/a.txt", 500) == 0 && stat("/tmp/d1/a.txt", &st) == 0 && st.st_size == 500);
    fd = open("/tmp/d1/a.txt", O_RDWR); T(fd >= 0 && ftruncate(fd, 2000) == 0 && fstat(fd, &st) == 0 && st.st_size == 2000);
    T(pread(fd, b, 4, 1000) == 4 && b[0] == 0); close(fd);
    /* Gross-/Kleinschreibung */
    fd = open("/tmp/d1/A.TXT", O_CREAT | O_WRONLY, 0600); T(fd >= 0); close(fd);
    T(stat("/tmp/d1/A.TXT", &st) == 0 && st.st_size == 0 && (st.st_mode & 0777) == 0600);
    /* Verzeichnis lesen */
    DIR* d = opendir("/tmp/d1"); T(d != 0); int cnt = 0, hasa = 0, hasA = 0;
    struct dirent* de; while (d && (de = readdir(d))) { cnt++; if (!strcmp(de->d_name, "a.txt")) hasa = 1; if (!strcmp(de->d_name, "A.TXT")) hasA = 1; }
    T(cnt == 4 && hasa && hasA); if (d) closedir(d);
    /* symlink, link, rename, unlink */
    T(symlink("a.txt", "/tmp/d1/s") == 0);
    T(stat("/tmp/d1/s", &st) == 0 && st.st_size == 2000);
    T(link("/tmp/d1/a.txt", "/tmp/d1/h") == 0 && stat("/tmp/d1/h", &st) == 0 && st.st_nlink == 2);
    T(rename("/tmp/d1/h", "/tmp/d1/h2") == 0 && stat("/tmp/d1/h", &st) == -1 && stat("/tmp/d1/h2", &st) == 0);
    T(unlink("/tmp/d1/h2") == 0);
    T(rmdir("/tmp/d1") == -1 && errno == ENOTEMPTY);
    T(chmod("/tmp/d1/a.txt", 0640) == 0 && stat("/tmp/d1/a.txt", &st) == 0 && (st.st_mode & 0777) == 0640);
    struct utimbuf ub = { 1000000, 2000000 }; T(utime("/tmp/d1/a.txt", &ub) == 0 && stat("/tmp/d1/a.txt", &st) == 0 && st.st_mtime == 2000000);
    /* chdir, relative Pfade, openat */
    T(chdir("/tmp/d1") == 0); getcwd(b, sizeof b); T(!strcmp(b, "/tmp/d1"));
    T(access("a.txt", R_OK) == 0 && access("../d1/a.txt", F_OK) == 0 && access("nix", F_OK) == -1);
    int dfd = open("/tmp", O_RDONLY | O_DIRECTORY); T(dfd >= 0);
    fd = openat(dfd, "d1/a.txt", O_RDONLY); T(fd >= 0); close(fd);
    T(fstatat(dfd, "d1", &st, 0) == 0 && S_ISDIR(st.st_mode));
    close(dfd);
    /* mmap einer Datei */
    fd = open("/hello.txt", O_RDONLY); char* m = mmap(0, 4096, PROT_READ, MAP_PRIVATE, fd, 0); T(m != MAP_FAILED && !strncmp(m, "Hallo ext2", 10)); close(fd);
    /* statfs */
    struct statfs sf; T(statfs("/", &sf) == 0 && sf.f_bsize == 4096 && sf.f_blocks > 100);
    /* /proc und /host gehen weiter */
    fd = open("/proc/version", O_RDONLY); T(fd >= 0); close(fd);
    fd = open("/etc/hostname", O_RDONLY); T(fd >= 0); close(fd);
    /* unlink offener Datei */
    fd = open("/tmp/gone", O_CREAT | O_RDWR, 0600); T(fd >= 0 && write(fd, "xyz", 3) == 3 && unlink("/tmp/gone") == 0 && stat("/tmp/gone", &st) == -1);
    T(pread(fd, b, 3, 0) == 3 && !strncmp(b, "xyz", 3)); close(fd);
    /* fork + exec aus dem Image */
    pid_t p = fork();
    if (p == 0) { execl("/bin/ex", "ex", "kind", (char*)0); _exit(99); }
    int stt = 0; waitpid(p, &stt, 0); T(WIFEXITED(stt) && WEXITSTATUS(stt) == 7);
    /* grosse Datei ueber mehrere Bloecke und Indirektion */
    fd = open("/tmp/gross", O_CREAT | O_RDWR | O_TRUNC, 0600); T(fd >= 0);
    for (int i = 0; i < 400; i++) { memset(b, i & 255, 8192); if (write(fd, b, 8192) != 8192) { T(0); break; } }
    T(fstat(fd, &st) == 0 && st.st_size == 400 * 8192);
    int gut = 1; for (int i = 0; i < 400; i += 37) { pread(fd, b, 16, (off_t)i * 8192 + 100); if ((unsigned char)b[0] != (i & 255)) gut = 0; } T(gut);
    close(fd); T(unlink("/tmp/gross") == 0);
    printf("ERGEBNIS ex: %d ok, %d fehler\n", ok, bad);
    return bad ? 1 : 0;
}
