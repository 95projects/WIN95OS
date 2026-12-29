/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* braucht_version(programm, version) - im SDK ab v0.3.5; die Meldung laeuft auch auf aelteren Systemen.
 * Programme, die neue Systemaufrufe nutzen: fehlt der Aufruf im Kernel (-1), beim Start
 * braucht_version("vX.Y.Z") - zeigt die Meldung in einem Fenster und beendet das Programm.
 * Benutzt nur alte Aufrufe. Die Texte stehen hier in beiden Sprachen, weil die Tabelle eines
 * aelteren Kernels sie nicht kennt. */
#ifndef BRAUCHT_H
#define BRAUCHT_H
#include "w95lib.h"
#include "../kernel/widgets.h"
#include "framebuffer_user.h"   /* wg_fenster_setzen() */

const char* tr_schwach(const char* de);   /* Systemsprache (w95lib.c) */

static inline void braucht_version(const char* programm, const char* version) {
    /* Englisch, wenn das System ein bekanntes Wort uebersetzt */
    const char* a = tr_schwach("Abbrechen");
    int en = a[0] != 'A' || a[1] != 'b';
    char text[96]; int n = 0;
    const char* teil[3] = { en ? "This program needs Win95OS " : "Dieses Programm braucht Win95OS ",
                            version, en ? " or newer." : " oder neuer." };
    for (int i = 0; i < 3; i++) for (const char* s = teil[i]; *s && n < 95; s++) text[n++] = *s;
    text[n] = 0;

    int win = win_create(programm, 140, 120, 444, 120);
    if (win < 0) sys_exit();
    struct event ev;
    int ende = 0, neu = 1;
    while (!ende) {
        while (evt_poll(&ev)) {
            if (ev.type == EVT_CLOSE) ende = 1;
            else if (ev.type == EVT_KEY && (ev.param1 == '\n' || ev.param1 == '\r' || ev.param1 == 27)) ende = 1;
            else if (ev.type == EVT_CLICK && ev.param1 >= 174 && ev.param1 < 264 && ev.param2 >= 56 && ev.param2 < 80) ende = 1;
            else if (ev.type == EVT_REDRAW) neu = 1;
        }
        if (neu && !ende) {
            wg_fenster_setzen(win);
            gfx_fill_rect(win, 0, 0, 438, 96, COLOR_GREY);
            wg_text(16, 24, text, 0);
            wg_knopf(174, 56, 90, 24, "OK", 0, 1);
            neu = 0;
        }
        sys_sleep(100);
    }
    win_destroy(win);
    sys_exit();
}
#endif
