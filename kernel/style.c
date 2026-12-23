/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "style.h"
#include "wfont.h"
#include "text.h"

/* Der berechnete Stil (struct style) wird von css.c / cssprop.c gefuellt; hier bleibt nur die Zeilenhoehe. */

/* Hoehe einer Zeile in Pixeln: "normal" = 1.15 x Schriftgroesse (wie die meisten Browser fuer Sans-Serif) */
int style_zeilenhoehe(const struct style* s) {
    int px = s->font_px > 0 ? s->font_px : 16;
    int h;
    if (s->lh_kind == 1) h = (px * s->lh_val + 50) / 100;
    else if (s->lh_kind == 2) h = s->lh_val;
    else {   /* normal: bei Webschriften Aufstieg + Abstieg + Zeilenabstand der Schrift (wie Chromium), sonst 1,15 */
        int a, d, g;
        int f = txt_schrift(s->mono);   /* auch die Systemschriften (Nov 2026) */
        if (f >= WF_ID_BASIS && wf_metrik(f, (s->weight >= 600 ? 1 : 0) | (s->italic ? 2 : 0), px, &a, &d, &g)) h = a + d + g;
        else h = (px * 115 + 50) / 100;
    }
    return h < 1 ? 1 : h;
}
