/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <string.h>
#include <stdlib.h>
int main(void) {
    int ok = 0; char b[64]; ssize_t n;
    mkdir("/tmp/lt", 0755); chdir("/tmp/lt"); unlink("a"); unlink("s1"); unlink("s2"); unlink("h"); unlink("r");
    FILE* f = fopen("a", "w"); fputs("hallo", f); fclose(f);
    if (symlink("a", "s1") == 0 && (n = readlink("s1", b, 63)) == 1 && b[0] == 'a') ok++; else printf("symlink FEHLER\n");
    if (symlinkat("a", AT_FDCWD, "s2") == 0) ok++; else printf("symlinkat FEHLER\n");
    if (link("a", "h") == 0) { struct stat st; stat("a", &st); if (st.st_nlink == 2) ok++; else printf("link nlink FEHLER\n"); } else printf("link FEHLER\n");
    if (renameat(AT_FDCWD, "h", AT_FDCWD, "r") == 0 && access("r", F_OK) == 0) ok++; else printf("renameat FEHLER\n");
    if (fchmodat(AT_FDCWD, "a", 0600, 0) == 0) ok++; else printf("fchmodat FEHLER\n");
    if (linkat(AT_FDCWD, "a", AT_FDCWD, "h", 0) == 0) ok++; else printf("linkat FEHLER\n");
    printf("LN %d/6\n", ok); return 0;
}
