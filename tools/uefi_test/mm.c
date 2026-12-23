/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
typedef unsigned long long U; typedef unsigned short W; typedef unsigned int D; typedef unsigned char B;
struct TO { U r; U (*out)(struct TO*, W*); U x[7]; };
struct BS { B h[24]; U f[50]; };
struct ST { B h[24]; W* vendor; D rev; D pad; U chin; void* cin; U chout; struct TO* cout; U cherr; struct TO* cerr; void* rt; struct BS* bs; U n; void* ct; };
static void pr(struct ST* st, W* s) { st->cout->out(st->cout, s); }
static void hex(struct ST* st, U v) { W b[20]; int n = 0; for (int i = 15; i >= 0; i--) b[n++] = L"0123456789abcdef"[(v >> (4*i)) & 15]; b[n++] = ' '; b[n] = 0; pr(st, b); }
static void nl(struct ST* st) { pr(st, L"\r\n"); }
U efi_main(void* img, struct ST* st) {
    U (*GMM)(U*, void*, U*, U*, D*) = (void*)(*(U*)((B*)st->bs + 56));
    U (*AP)(D, D, U, U*) = (void*)(*(U*)((B*)st->bs + 40));
    static B mm[16384]; U sz = sizeof mm, key, ds; D dv;
    U r = GMM(&sz, mm, &key, &ds, &dv);
    pr(st, L"MM r="); hex(st, r); pr(st, L"n="); hex(st, sz / ds); nl(st);
    U hoechste = 0, gesamt = 0;
    for (U o = 0; o + ds <= sz; o += ds) {
        D t = *(D*)(mm + o); U ps = *(U*)(mm + o + 8), np = *(U*)(mm + o + 24);
        pr(st, L"T"); hex(st, t); hex(st, ps); hex(st, np); nl(st);
        if (t == 7) { gesamt += np; if (ps + np * 4096 > hoechste) hoechste = ps + np * 4096; }
    }
    pr(st, L"frei(MB)="); hex(st, gesamt >> 8); pr(st, L"oberstes="); hex(st, hoechste); nl(st);
    U a = 0; r = AP(0, 2, 1000, &a); pr(st, L"AllocAny r="); hex(st, r); pr(st, L"a="); hex(st, a); nl(st);
    /* Speicher oberhalb 4 GB beschreiben und lesen */
    U hoch = hoechste - 4096;
    if (hoch >= 0x100000000ull) { volatile U* p = (volatile U*)hoch; *p = 0x1122334455667788ull; pr(st, L"hoch="); hex(st, hoch); hex(st, *p); nl(st); }
    pr(st, L"FERTIG\r\n");
    for (;;) { }
    return 0;
}
