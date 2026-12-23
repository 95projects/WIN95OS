/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* System-V-Semaphoren (semget/semop/semtimedop/semctl) und - fuer 32 Bit ueber den Sammelaufruf ipc(117) - gemeinsamer
 * Speicher. Steam (32-Bit-Laufzeit) braucht beides. Bauen: gcc -static sem.c -o sem64; gcc -m32 -static sem.c -o sem32 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <sys/ipc.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <sys/syscall.h>
static int ok, bad;
#define CHK(c, n) do { if (c) ok++; else { bad++; printf("FEHLER: %s (errno %d)\n", n, errno); } } while (0)
union semun { int val; struct semid_ds* buf; unsigned short* array; };
int main(void) {
    int id = semget(IPC_PRIVATE, 2, IPC_CREAT | 0600); CHK(id >= 0, "semget");
    union semun u; u.val = 1; CHK(semctl(id, 0, SETVAL, u) == 0, "SETVAL");
    CHK(semctl(id, 0, GETVAL) == 1, "GETVAL");
    struct sembuf s = { 0, -1, 0 }; CHK(semop(id, &s, 1) == 0 && semctl(id, 0, GETVAL) == 0, "semop -1");
    struct sembuf nw = { 0, -1, IPC_NOWAIT }; errno = 0; CHK(semop(id, &nw, 1) == -1 && errno == EAGAIN, "IPC_NOWAIT -> EAGAIN");
    struct timespec ts = { 0, 50000000 }; errno = 0; CHK(semtimedop(id, &s, 1, &ts) == -1 && errno == EAGAIN, "semtimedop Frist");
    if (fork() == 0) { usleep(200000); struct sembuf p = { 0, 1, 0 }; semop(id, &p, 1); _exit(0); }
    CHK(semop(id, &s, 1) == 0, "warten bis das Kind freigibt");
    wait(0);
    unsigned short alle[2] = { 3, 4 }, zur[2] = { 0, 0 }; u.array = alle; CHK(semctl(id, 0, SETALL, u) == 0, "SETALL");
    u.array = zur; CHK(semctl(id, 0, GETALL, u) == 0 && zur[0] == 3 && zur[1] == 4, "GETALL");
    struct sembuf zwei[2] = { { 0, -3, 0 }, { 1, -5, IPC_NOWAIT } }; errno = 0;
    CHK(semop(id, zwei, 2) == -1 && errno == EAGAIN && semctl(id, 0, GETVAL) == 3, "alles oder nichts");
    int k1 = semget(4712, 1, IPC_CREAT | 0600), k2 = semget(4712, 1, 0); CHK(k1 >= 0 && k1 == k2, "Schluessel");
    errno = 0; CHK(semget(4712, 1, IPC_CREAT | IPC_EXCL | 0600) == -1 && errno == EEXIST, "IPC_EXCL");
    CHK(semctl(id, 0, IPC_RMID) == 0, "IPC_RMID"); errno = 0; CHK(semop(id, &s, 1) == -1, "nach RMID ungueltig");
    semctl(k1, 0, IPC_RMID);
    int sh = shmget(IPC_PRIVATE, 8192, IPC_CREAT | 0600); CHK(sh >= 0, "shmget");
    char* a = shmat(sh, 0, 0); CHK(a != (void*)-1, "shmat"); if (a != (void*)-1) { strcpy(a, "gemeinsam"); CHK(!strcmp(a, "gemeinsam"), "shm schreiben"); }
    struct shmid_ds ds; CHK(shmctl(sh, IPC_STAT, &ds) == 0 && ds.shm_segsz >= 8192, "shm IPC_STAT");
    CHK(shmdt(a) == 0 && shmctl(sh, IPC_RMID, 0) == 0, "shmdt/RMID");
#ifdef __i386__
    /* ausdruecklich ueber ipc(117): SEMGET = 2, SEMCTL = 3 (GETVAL 12) */
    long i2 = syscall(117, 2, IPC_PRIVATE, 1, IPC_CREAT | 0600, 0, 0); CHK(i2 >= 0, "ipc(SEMGET)");
    int v = 7; long r = syscall(117, 3, i2, 0, SETVAL, &v, 0); CHK(r == 0 && syscall(117, 3, i2, 0, GETVAL, &v, 0) == 7, "ipc(SEMCTL)");
    syscall(117, 3, i2, 0, IPC_RMID, &v, 0);
#endif
    printf("sem%d: %d ok, %d Fehler\n", (int)sizeof(void*) * 8, ok, bad); return bad != 0;
}
