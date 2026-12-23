/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/wait.h>
static int ok, bad;
#define CHK(c, n) do { if (c) ok++; else { bad++; printf("FEHLER: %s\n", n); } } while (0)
int main(void) {
    int id = shmget(IPC_PRIVATE, 10000, IPC_CREAT | 0600); CHK(id >= 0, "shmget");
    char* a = shmat(id, 0, 0); char* b = shmat(id, 0, 0);
    CHK(a != (void*)-1 && b != (void*)-1 && a != b, "shmat x2");
    strcpy(a, "hallo"); CHK(!strcmp(b, "hallo"), "geteilt");
    struct shmid_ds ds; CHK(shmctl(id, IPC_STAT, &ds) == 0 && ds.shm_segsz >= 10000, "IPC_STAT");
    int id2 = shmget(4711, 4096, IPC_CREAT | 0600), id3 = shmget(4711, 4096, 0); CHK(id2 >= 0 && id2 == id3, "Schluessel");
    if (fork() == 0) { char* c = shmat(id, 0, 0); strcpy(c, "kind"); _exit(0); }
    wait(0); CHK(!strcmp(a, "kind"), "fork-Kind schreibt");
    CHK(shmdt(b) == 0, "shmdt"); CHK(shmctl(id, IPC_RMID, 0) == 0, "RMID"); CHK(!strcmp(a, "kind"), "nach RMID noch da");
    printf("sysv: %d ok, %d Fehler\n", ok, bad); return bad != 0;
}
