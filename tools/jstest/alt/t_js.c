/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "js.h"
static char out[65536];
static void proto(const char* z) { strcat(out, z); strcat(out, "\n"); }
static unsigned long long zeit = 0;
static unsigned long long ms(void) { return zeit; }
static js_wirt W = { 0, 0, proto, ms };
static int fails = 0;
static void T(const char* src, const char* erwartet) {
    out[0] = 0; js_ctx* c = js_neu(&W);
    int ok = js_ausfuehren(c, src, js_undef());
    zeit += 1000; js_zeitgeber_faellig(c, zeit + 1000000);
    if (!ok) { strcat(out, "FEHLER: "); strcat(out, js_letzter_fehler(c)); strcat(out, "\n"); }
    if (strcmp(out, erwartet)) { printf("FAIL\n--- src:\n%s\n--- erwartet:\n%s--- erhalten:\n%s\n", src, erwartet, out); fails++; }
    js_frei(c);
}
int main(void) {
    T("console.log(1+2*3, 7/2, 7%3, -5, 10-3-2);", "7 3 1 -5 5\n");
    T("var s='ab'+'cd'; console.log(s, s.length, s.toUpperCase(), 'x'+1+2, 1+2+'x');", "abcd 4 ABCD x12 3x\n");
    T("function f(n){return n<2?n:f(n-1)+f(n-2);} console.log(f(15));", "610\n");
    T("var a=[3,1,2]; a.push(5); a.sort(); console.log(a.join('-'), a.length, a.indexOf(2));", "1-2-3-5 4 1\n");
    T("var o={a:1,b:'x',c:[1,2]}; o.d=o.a+1; console.log(JSON.stringify(o)); for(var k in o) console.log(k);", "{\"a\":1,\"b\":\"x\",\"c\":[1,2],\"d\":2}\na\nb\nc\nd\n");
    T("function mk(){var n=0;return function(){return ++n;};} var c=mk(); c();c(); console.log(c());", "3\n");
    T("var r=[1,2,3,4].map(x=>x*x).filter(x=>x>3); console.log(r);", "[4,9,16]\n");
    T("var x=5; var t=`wert ${x+1} ende`; console.log(t);", "wert 6 ende\n");
    T("try{ null.x }catch(e){ console.log('gefangen', e.name); } finally { console.log('fin'); }", "gefangen TypeError\nfin\n");
    T("try{ throw new Error('boom'); }catch(e){ console.log(e.message); }", "boom\n");
    T("switch(3){case 1:console.log('a');break;case 3:console.log('c');case 4:console.log('d');break;default:console.log('x');}", "c\nd\n");
    T("var i=0; while(true){ i++; if(i>5) break; if(i%2) continue; console.log(i);}", "2\n4\n");
    T("function P(n){this.n=n;} P.prototype.hi=function(){return 'hi '+this.n;}; var p=new P('Bob'); console.log(p.hi(), p instanceof P, typeof p, typeof P, typeof undefinedvar);", "hi Bob true object function undefined\n");
    T("console.log(parseInt('42px'), parseInt('ff',16), isNaN(parseInt('x')), Number('12')+1, String(5)+1, 0x10, 1e3);", "42 255 true 13 51 16 1000\n");
    T("console.log('a,b,c'.split(',').length, 'hello'.indexOf('l'), 'hello'.substring(1,3), 'hello'.slice(-2), ' x '.trim()+'|', 'aXbX'.replace('X','-'), 'abc'.charCodeAt(1));", "3 2 el lo x| a-bX 98\n");
    T("setTimeout(function(){console.log('spaeter');},10); console.log('zuerst');", "zuerst\nspaeter\n");
    T("var i=0; for(;;){}", "FEHLER: Das Skript hat das Rechenlimit erreicht und wurde beendet. (Zeile 1)\n");
    T("function r(n){return r(n+1);} r(0);", "FEHLER: Rekursion zu tief; das Skript wurde beendet. (Zeile 1)\n");
    T("var s=''; for(var i=0;i<100000;i++){ s+='xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx'; }", "FEHLER: Das Skript hat das Speicherlimit erreicht und wurde beendet.\n");
    T("var a = ;", "FEHLER: SyntaxError: unerwartetes Zeichen (Zeile 1)\n");
    T("foo.bar();", "FEHLER: ReferenceError: foo ist nicht definiert (Zeile 1)\n");
    T("var x = 1\nvar y = 2\nconsole.log(x+y)\n", "3\n");
    T("console.log(1<<3, -1>>>28, 5&3, 5|3, 5^3, ~5, 7>>1);", "8 15 1 7 6 -6 3\n");
    T("console.log(null==undefined, null===undefined, '5'==5, '5'===5, NaN==NaN, 0==='', typeof null);", "true false true false false false object\n");
    T("var o={f(){return 1;}, g:()=>2}; console.log(o.f()+o.g(), [1,2,3].reduce((a,b)=>a+b,0), Math.max(1,9,3), Math.min(4,2), Math.abs(-3), Math.pow(2,10), Math.sqrt(144));", "3 6 9 2 3 1024 12\n");
    T("var d=JSON.parse('{\"a\":[1,2,{\"b\":\"c\"}],\"n\":-3}'); console.log(d.a[2].b, d.n, d.a.length);", "c -3 3\n");
    T("function f(){ return arguments.length; } console.log(f(1,2,3)); console.log((function(){ return typeof this; }).call(5));", "3\nnumber\n");
    T("var a=[1,2,3,4,5]; a.splice(1,2,'x'); console.log(a.join(), a.slice(1,3).join(), a.reverse().join(), [5,1,10].sort(function(a,b){return a-b;}).join());", "1,x,4,5 x,4 5,4,x,1 1,5,10\n");
    T("var x = 10; { var y = x; } function g(){ return x + y; } console.log(g()); console.log(h()); function h(){ return 'hoch'; }", "20\nhoch\n");
    T("for (var v of [10,20]) console.log(v); var o={p:1,q:2}; for (var k in o) { console.log(k, o[k]); }", "10\n20\np 1\nq 2\n");
    T("label: ;", "FEHLER: SyntaxError: ; erwartet (Zeile 1)\n");
    T("function d(n){ return n==0 ? 0 : 1+d(n-1); } console.log(d(12));", "12\n");
    printf(fails ? "%d FEHLER\n" : "ALLES OK\n", fails);
    return fails != 0;
}
