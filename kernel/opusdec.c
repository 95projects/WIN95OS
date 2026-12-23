/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "opusdec.h"
#include "thirdparty/opus/include/opus.h"
#ifndef OPUSDEC_HOST
#include "heap.h"
#define O_FREI(p) kfree(p)
#define O_ALLOC(n) kmalloc(n)
#else
#include <stdlib.h>
#define O_FREI(p) free(p)
#define O_ALLOC(n) malloc(n)
#endif
struct opusdec { OpusDecoder* dec; int ch; };
struct opusdec* opusdec_neu(int kanaele) {
    int e = 0;
    if (kanaele < 1 || kanaele > 2) return 0;
    OpusDecoder* od = opus_decoder_create(48000, kanaele, &e);
    if (!od || e) return 0;
    struct opusdec* d = (struct opusdec*)O_ALLOC(sizeof *d);
    if (!d) { opus_decoder_destroy(od); return 0; }
    d->dec = od; d->ch = kanaele; return d;
}
void opusdec_frei(struct opusdec* d) { if (!d) return; opus_decoder_destroy(d->dec); O_FREI(d); }
int opusdec_paket(struct opusdec* d, const unsigned char* data, int n, short* pcm, int max_samples) {
    return opus_decode(d->dec, n > 0 ? data : 0, n > 0 ? n : 0, pcm, max_samples, 0);
}
void opusdec_zuruecksetzen(struct opusdec* d) { opus_decoder_ctl(d->dec, OPUS_RESET_STATE); }
