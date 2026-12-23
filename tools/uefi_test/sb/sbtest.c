/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
typedef unsigned long long U; typedef unsigned short W; typedef unsigned int D; typedef unsigned char B;
typedef struct { B g[16]; } G;
struct TO { U r; U (*out)(struct TO*, W*); U x[7]; };
struct BS { B h[24]; U f[50]; };
struct RT { B h[24]; U f[16]; };
struct ST { B h[24]; W* vendor; D rev; D pad; U chin; void* cin; U chout; struct TO* cout; U cherr; struct TO* cerr; struct RT* rt; struct BS* bs; U n; void* ct; };
static struct ST* ST;
static void pr(W* s) { ST->cout->out(ST->cout, s); }
static void pa(const char* s) { W b[2]; for (; *s; s++) { b[0] = (W)(B)*s; if (*s == '\n') { b[0] = '\r'; b[1] = 0; pr(b); b[0] = '\n'; } b[1] = 0; pr(b); } }
static void hx(U v) { char b[20]; int n = 0; for (int i = 15; i >= 0; i--) b[n++] = "0123456789abcdef"[(v >> (4 * i)) & 15]; b[n] = 0; pa(b); }
static U bs(int off) { return ST->bs->f[(off - 24) / 8]; }
static U rt(int off) { return ST->rt->f[(off - 24) / 8]; }
static void ucs(const char* a, W* w) { while ((*w++ = (W)(B)*a++)); }
static const G gv = {{0x61,0xdf,0xe4,0x8b,0xca,0x93,0xd2,0x11,0xaa,0x0d,0x00,0xe0,0x98,0x03,0x2b,0x8c}};
static const G gs = {{0xcb,0xb2,0x19,0xd7,0x3a,0x3d,0x96,0x45,0xa3,0xbc,0xda,0xd0,0x0e,0x67,0x65,0x6f}};
static const G sfs = {{0x22,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const G lig = {{0xa1,0x31,0x1b,0x5b,0x62,0x95,0xd2,0x11,0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static void* root;
static B* lies(const char* name, D* len) {
    W w[64]; ucs(name, w); void* f = 0;
    U (*op)(void*, void**, W*, U, U) = (void*)(*(U*)((B*)root + 8));
    if (op(root, &f, w, 1, 0)) return 0;
    U (*setp)(void*, U) = (void*)(*(U*)((B*)f + 56)); U (*getp)(void*, U*) = (void*)(*(U*)((B*)f + 48));
    U (*rd)(void*, U*, void*) = (void*)(*(U*)((B*)f + 32));
    U sz = 0; setp(f, ~0ull); getp(f, &sz); setp(f, 0);
    B* buf = 0; U (*ap)(D, U, void**) = (void*)bs(64); ap(2, sz + 16, (void**)&buf);
    U n = sz; rd(f, &n, buf); *len = (D)n; return buf;
}
static U getvar(const char* nm, const G* g, B* out, U* sz) {
    W w[32]; ucs(nm, w); D at; U (*gv_)(W*, const G*, D*, U*, void*) = (void*)rt(72); return gv_(w, g, &at, sz, out);
}
U efi_main(void* img, struct ST* st) {
    ST = st; B v[8]; U sz = 8;
    pa("SBTEST\n");
    U r = getvar("SecureBoot", &gv, v, &sz); pa("SecureBoot="); hx(r ? 99 : v[0]); pa("\n");
    sz = 8; r = getvar("SetupMode", &gv, v, &sz); pa("SetupMode="); hx(r ? 99 : v[0]); pa("\n");
    void* li = 0; U (*hp)(void*, const G*, void**) = (void*)bs(152); hp(img, &lig, &li); void* dev = ((void**)li)[3];
    void* sf = 0; hp(dev, &sfs, &sf); U (*ov)(void*, void**) = (void*)(*(U*)((B*)sf + 8)); ov(sf, &root);
    /* LoadOptions: Zeichenfolge aus 16-Bit-Zeichen: "cmd:datei cmd:datei ..." */
    W* opt = (W*)((void**)li)[7]; char tok[16][48]; int nt = 0, k = 0;
    for (; opt && *opt; opt++) { if (*opt == ' ') { if (k) { tok[nt][k] = 0; nt++; k = 0; } } else if (nt < 16 && k < 47) tok[nt][k++] = (char)*opt; }
    if (k) { tok[nt][k] = 0; nt++; }
    for (int i = 0; i < nt; i++) {
        char* t = tok[i]; char* c = t; while (*c && *c != ':') c++; if (!*c) continue; *c++ = 0; D len = 0;
        B* d = lies(c, &len);
        if (!d) { pa(c); pa(": nicht gefunden\n"); continue; }
        if (t[0]==0x6c && t[1]==0x6f && t[2]==0x61 && t[3]==0x64) {
            void* h = 0; U (*li2)(B, void*, void*, void*, U, void**) = (void*)bs(200);
            r = li2(0, img, 0, d, len, &h); pa("LoadImage "); pa(c); pa(" = "); hx(r); pa("\n");
        } else {
            B ap = 0; char* nm = t; if (*nm == '+') { ap = 1; nm++; }
            const G* g = (nm[0] == 'd' && nm[1] == 'b') ? &gs : &gv; W w[16]; ucs(nm, w); D at = 0x27 | (ap ? 0x40 : 0);
            U (*sv)(W*, const G*, D, U, void*) = (void*)rt(88); r = sv(w, g, at, len, d);
            pa("SetVariable "); pa(t); pa(" = "); hx(r); pa("\n");
            sz = 8; getvar("SecureBoot", &gv, v, &sz); pa(" SecureBoot="); hx(v[0]); sz = 8; getvar("SetupMode", &gv, v, &sz); pa(" SetupMode="); hx(v[0]); pa("\n");
        }
    }
    pa("ENDE\n");
    return 0;
}
