// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
var d=document, b=d.body; var out=[];
function ok(c,m){ if(!c) P('FAIL',m); else out.push(m) }
ok(b.tagName==='BODY','tagName'); ok(b instanceof HTMLElement && b instanceof HTMLBodyElement,'instanceof');
var div=d.createElement('div'); div.id='a'; div.className='x y'; b.appendChild(div);
ok(d.getElementById('a')===div,'byid'); ok(div.classList.contains('y'),'cl'); div.classList.add('z'); ok(div.className==='x y z','cl add'); ok(div.classList.toggle('x')===false,'toggle');
div.style.backgroundColor='red'; div.style.color='blue'; ok(div.getAttribute('style')==='background-color:red;color:blue;','style '+div.getAttribute('style')); ok(div.style.backgroundColor==='red','style get');
div.dataset.fooBar='1'; ok(div.getAttribute('data-foo-bar')==='1','dataset'); ok(div.dataset.fooBar==='1','dataset get');
var cnt=0; div.addEventListener('click',e=>{cnt++; ok(e.target===div,'target'); },false);
b.addEventListener('click',e=>{cnt+=10; ok(e.currentTarget===b,'cur')});
window.addEventListener('click',e=>{cnt+=100});
ok(__fire(div,'click',0)===0,'fire'); ok(cnt===111,'bubble '+cnt);
div.onclick=e=>{ return false }; 
d.addEventListener('click',()=>{});
var pe=false; div.setAttribute('onmouseover','event.preventDefault()'); ok(__fire(div,'mouseover',0)===1,'attr handler prevent');
div.setAttribute('onkeydown','window.__k=event.key'); __fire(div,'keydown',65); ok(window.__k==='A','key '+window.__k);
ok(new URL('../c?q=1#z','http://h.com/a/b/d.html').href==='http://h.com/a/c?q=1#z','url rel '+new URL('../c?q=1#z','http://h.com/a/b/d.html').href);
var u=new URL('https://u:p@Ex.com:8080/p/q?a=1&b=2#f'); ok(u.host==='ex.com:8080'&&u.searchParams.get('b')==='2'&&u.origin==='https://ex.com:8080','url parts');
u.searchParams.set('c','x y'); ok(u.search==='?a=1&b=2&c=x+y','sp '+u.search);
ok(location.pathname==='/a/b.html' && location.search==='?x=1','location');
localStorage.setItem('a','1'); localStorage.b='2'; ok(localStorage.length===2 && localStorage.getItem('b')==='2' && localStorage.a==='1','storage');
ok(btoa('Hello')==='SGVsbG8=' && atob('SGVsbG8=')==='Hello','b64');
ok(new TextDecoder().decode(new TextEncoder().encode('äö€😀'))==='äö€😀','utf8');
class A{ #x=1; get x(){return this.#x} } ok(new A().x===1,'private');
var tt=0; setTimeout(()=>{tt=1},0); ok(nextDue>=0,'timer scheduled'); __tick(Date.now()%1e9+100); ok(tt===1,'timer ran');
Promise.resolve(1).then(v=>{ ok(v===1,'promise'); });
(async()=>{ await null; ok(true,'async'); })();
ok([1,2,3].at(-1)===3 && Object.fromEntries([['a',1]]).a===1 && 'abc'.replaceAll('b','x')==='axc','es2022');
ok(/(?<y>\d{4})-(?<m>\d\d)/.exec('2020-05').groups.m==='05','regex named');
ok(structuredClone({a:[1,{b:2}]}).a[1].b===2,'sc');
ok(d.createDocumentFragment().nodeType===11,'frag');
ok(typeof requestAnimationFrame==='function' && typeof fetch==='function','misc');
var f=d.createElement('input'); b.appendChild(f); f.value='abc'; ok(f.value==='abc','value'); 
f.focus(); ok(d.activeElement===f,'activeElement'); 
d.cookie='a=1; path=/'; d.cookie='b=2'; ok(d.cookie==='a=1; b=2','cookie');
try{ null.x }catch(e){ ok(e instanceof TypeError,'typeerror') }
__geladen(); ok(d.readyState==='complete','ready');
d.cookie='a=1; path=/'; ok(d.cookie==='a=1; b=2'||d.cookie.indexOf('a=1')>=0,'cookie2');
var rd=0; fetch('/api?x=1',{method:'POST',body:JSON.stringify({a:1}),headers:{'Content-Type':'application/json','X-A':'b'}}).then(r=>{ ok(r.ok&&r.status===200&&r.headers.get('x-test')==='1'&&r.headers.get('set-cookie')===null&&r.url.indexOf('http://example.com/api')===0,'fetch resp'); return r.json() }).then(j=>{ ok(j.ok===true&&j.m==='POST'&&j['ä']===1,'fetch json'); rd++ });
fetch('/fail').then(()=>ok(false,'fail should reject'),e=>{ ok(e instanceof TypeError&&e.message==='Failed to fetch','fetch error'); rd++ });
var xh=new XMLHttpRequest(), st=[]; xh.onreadystatechange=()=>st.push(xh.readyState); xh.onload=()=>{ ok(xh.status===200&&JSON.parse(xh.responseText).m==='GET'&&xh.getResponseHeader('X-Test')==='1'&&st.join()==='1,2,3,4','xhr '+st.join()+' '+xh.status); rd++ }; xh.open('GET','/data.json'); xh.send();
var xj=new XMLHttpRequest(); xj.responseType='json'; xj.onload=()=>{ ok(xj.response&&xj.response.ok===true,'xhr json'); rd++ }; xj.open('GET','/d2.json'); xj.send();
ok(netzlog[0][1]==='POST'&&netzlog[0][3].indexOf('content-type: application/json')>=0&&netzlog[0][4]===7,'netz args '+JSON.stringify(netzlog[0]));
var fdd=new FormData(); fdd.append('a','1'); ok(fdd.get('a')==='1','formdata');
ok(new Blob(['ä']).size===2,'blob'); ok(new Intl.NumberFormat('de',{style:'currency',currency:'EUR'}).format(1234.5)==='1.234,50 €','intl '+new Intl.NumberFormat('de',{style:'currency',currency:'EUR'}).format(1234.5)); ok((1234567.891).toLocaleString('de')==='1.234.567,891','tls');
var tw=d.createTreeWalker(body,1), cn=0; while(tw.nextNode()) cn++; ok(cn>=1,'treewalker '+cn);
ok(typeof new DOMParser().parseFromString('<p>hi</p>','text/html').querySelector==='function','domparser');
var nest=f=>{var n=0;(function g(){ if(++n<12) Promise.resolve().then(g); else f(); })()}; nest(()=>{ ok(rd===4,'async net done '+rd); __flush(); ok(store['0http://example.com']===undefined,'ss'); P('NET '+rd); });
P(out.length+' ok');
