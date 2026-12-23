/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* ALSA-Geraete fuer Linux-Programme (linux_snd.c): /dev/snd/controlC0 und /dev/snd/pcmC0D0p */
#ifndef LINUX_SND_H
#define LINUX_SND_H
#include <stdint.h>

struct lsnd;
/* Rueckrufe in die Linux-Schicht: Benutzerzeiger pruefen, einen Takt warten (1 = Signal, abbrechen) */
struct lsnd_ctx {
    void* g;
    int nonblock;
    int (*ok)(void* g, uint64_t p, uint64_t n);
    int (*warten)(void* g);
};
int lsnd_pfad(const char* n);                       /* 1 control, 2 pcm, 0 kein ALSA-Geraet */
struct lsnd* lsnd_oeffnen(int art, int* fehler);    /* fehler: 0 oder -errno */
void lsnd_schliessen(struct lsnd* s);
int64_t lsnd_ioctl(struct lsnd* s, uint64_t cmd, uint64_t arg, const struct lsnd_ctx* c);
int64_t lsnd_schreiben(struct lsnd* s, uint64_t buf, uint64_t n, const struct lsnd_ctx* c);
int lsnd_bereit(struct lsnd* s);                    /* poll: 4 OUT, 8 ERR */

#endif
