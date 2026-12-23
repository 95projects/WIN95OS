/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
typedef unsigned long long U; typedef unsigned short W; typedef unsigned int D; typedef unsigned char B;
typedef struct { B g[16]; } G;
struct TO { U r; U (*out)(struct TO*, W*); U x[7]; };
struct TI { U r; U (*rk)(struct TI*, void*); };
struct BS { B h[24]; U f[50]; };
struct ST { B h[24]; W* vendor; D rev; D pad; U chin; struct TI* cin; U chout; struct TO* cout; U cherr; struct TO* cerr; void* rt; struct BS* bs; U n; void* ct; };
typedef U (*F3)(U,U,U); typedef U (*F4)(U,U,U,U); typedef U (*F5)(U,U,U,U,U);
static void pr(struct ST* st, W* s) { st->cout->out(st->cout, s); }
static void hex(struct ST* st, U v) { W b[20]; int n = 0; for (int i = 15; i >= 0; i--) b[n++] = L"0123456789abcdef"[(v >> (4*i)) & 15]; b[n++] = '\r'; b[n++] = '\n'; b[n] = 0; pr(st, b); }
U efi_main(void* img, struct ST* st) {
    pr(st, L"Hello from EFI!\r\n");
    /* BS offsets: HandleProtocol 152, LocateProtocol 320, GetMemoryMap 56, AllocatePool 64 */
    static const G gop = {{0xde,0xa9,0x42,0x90,0xdc,0x23,0x38,0x4a,0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a}};
    static const G sfs = {{0x22,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
    static const G li = {{0xa1,0x31,0x1b,0x5b,0x62,0x95,0xd2,0x11,0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
    U (*LocP)(const G*, void*, void**) = (void*)(*(U*)((B*)st->bs + 320));
    U (*HandleP)(U, const G*, void**) = (void*)(*(U*)((B*)st->bs + 152));
    U (*GMM)(U*, void*, U*, U*, D*) = (void*)(*(U*)((B*)st->bs + 56));
    static U mm[512]; U sz = sizeof mm, key, ds; D dv;
    U r = GMM(&sz, mm, &key, &ds, &dv);
    pr(st, L"GetMemoryMap: "); hex(st, r); pr(st, L"size: "); hex(st, sz); pr(st, L"descsz: "); hex(st, ds);
    void* g = 0; r = LocP(&gop, 0, &g); pr(st, L"GOP: "); hex(st, r);
    if (!r) {
        U* gp = (U*)g; U (*blt)(void*, void*, D, U, U, U, U, U, U, U) = (void*)gp[2];
        D px = 0x00FF8000; r = blt(g, &px, 0, 0, 0, 100, 100, 300, 200, 0); pr(st, L"Blt: "); hex(st, r);
    }
    void* l = 0; r = HandleP((U)img, &li, &l); pr(st, L"LoadedImage: "); hex(st, r);
    if (!r) {
        U dev = ((U*)l)[3]; void* s = 0; r = HandleP(dev, &sfs, &s); pr(st, L"SFS: "); hex(st, r);
        if (!r) {
            void* root = 0; U (*ov)(void*, void**) = (void*)((U*)s)[1]; r = ov(s, &root); pr(st, L"OpenVolume: "); hex(st, r);
            if (!r) {
                void* f = 0; U (*op)(void*, void**, W*, U, U) = (void*)((U*)root)[1]; r = op(root, &f, L"\\hello.txt", 1, 0); pr(st, L"Open: "); hex(st, r);
                if (!r) { char buf[64]; U n = 63; U (*rd)(void*, U*, void*) = (void*)((U*)f)[4]; r = rd(f, &n, buf); buf[n] = 0; pr(st, L"Read: "); hex(st, n); W w[64]; int i; for (i = 0; i < (int)n && i < 60; i++) w[i] = buf[i] == '\n' ? ' ' : buf[i]; w[i++] = '\r'; w[i++] = '\n'; w[i] = 0; pr(st, w); }
            }
        }
    }
    pr(st, L"Press a key...\r\n");
    U (*WFE)(U, void*, U*) = (void*)(*(U*)((B*)st->bs + 96));
    void* ev = st->cin ? *(void**)((B*)st->cin + 16) : 0; U idx;
    WFE(1, &ev, &idx);
    D key2[1]; st->cin->rk(st->cin, key2); pr(st, L"Key: "); hex(st, key2[0]);
    return 0;
}
