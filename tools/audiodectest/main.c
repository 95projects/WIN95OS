/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test audiodec: Datei -> PCM, schreibt rohes S16LE nach <aus> und meldet Rate/Kanaele/Frames. */
#include <stdio.h>
#include <stdlib.h>
#include "audiodec.h"
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb"); if (!f) return 2; fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char* d = malloc(n); if (fread(d, 1, n, f) != (size_t)n) return 2; fclose(f);
    int16_t* pcm; uint32_t fr; int kan, rate; const char* fe = "";
    int r = audiodec_dekodieren(d, n, &pcm, &fr, &kan, &rate, &fe);
    if (r) { printf("FEHLER %s\n", fe); return 1; }
    printf("OK rate=%d kan=%d frames=%u\n", rate, kan, fr);
    if (argc > 2) { FILE* o = fopen(argv[2], "wb"); fwrite(pcm, 2, (size_t)fr * kan, o); fclose(o); }
    return 0;
}
