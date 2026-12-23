/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "js.h"
static void proto(const char* z) { (void)z; }
static unsigned long long ms(void) { return 0; }
static js_wirt W = { 0, 0, proto, ms };
static const char* seeds[] = {
 "function f(n){return n<2?n:f(n-1)+f(n-2);} var a=[1,2,3].map(x=>x*2); var o={a:1,b:[1,2]}; for(var k in o) a.push(k); console.log(JSON.stringify(o), `t${a.length}`);",
 "try{ var x=null; x.y=1; }catch(e){ console.log(e.message); } switch(2){case 2: break; default: ;} do { var i=(i||0)+1; } while(i<3);",
 "var s='abc'; s.split('').reverse().join(''); s.replace('a','b'); [3,1,2].sort(function(a,b){return b-a;}); JSON.parse('{\"a\":[1,{\"b\":2}]}'); setTimeout(function(){},5);",
 "var o={f(){return this;}}; o.f().f(); new Array(5).fill(1); (function(){ return arguments; })(1,2); typeof zzz; delete o.f; 'x' in o; o instanceof Object;",
};
int main(int argc, char** argv) {
    int n = argc > 1 ? atoi(argv[1]) : 20000; srand(argc > 2 ? atoi(argv[2]) : 1);
    for (int it = 0; it < n; it++) {
        const char* sd = seeds[rand() % 4]; char buf[1024]; strcpy(buf, sd); size_t l = strlen(buf);
        int m = 1 + rand() % 4;
        for (int k = 0; k < m; k++) { int p = rand() % (int)l; int w = rand() % 3;
            if (w == 0) buf[p] = (char)(32 + rand() % 95); else if (w == 1) { memmove(buf + p, buf + p + 1, l - p); l--; if (!l) break; } else { const char* t = "(){}[];,.=+-*/<>!?:`$\"'"; buf[p] = t[rand() % 24]; } }
        js_ctx* c = js_neu(&W); js_ausfuehren(c, buf, js_undef()); js_zeitgeber_faellig(c, 1000000); js_frei(c);
    }
    printf("fuzz ok %d\n", n); return 0;
}
