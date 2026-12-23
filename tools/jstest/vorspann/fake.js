// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
var jar=[], store={}, netzlog=[], setTimeout_=f=>Promise.resolve().then(f);
var protos;
var msgs=[];
function mk(t,tag,text){var p=t==1?(protos.tags[tag]||protos.el):t==3?protos.text:t==8?protos.komm:t==11?protos.frag:protos.doc; var n=Object.create(p); n.__t=t;n.__tag=tag||'';n.__a=[];n.__k=[];n.__p=null;n.__x=text||'';return n;}
function idx(n){return n.__p?n.__p.__k.indexOf(n):-1}
var doc=null, nextDue=-1, fokus=null;
var D={
 typ:n=>n&&(n.__t==1&&n.__tag=='#frag'?11:n.__t),tag:n=>n.__tag,eltern:n=>n.__p,erstes:n=>n.__k[0]||null,letztes:n=>n.__k[n.__k.length-1]||null,
 naechstes:n=>n.__p?n.__p.__k[idx(n)+1]||null:null, vorheriges:n=>n.__p&&idx(n)>0?n.__p.__k[idx(n)-1]:null,
 attr:(n,a)=>{var e=n.__a.find(x=>x[0]==a);return e?e[1]:null},
 attrset:(n,a,v)=>{var e=n.__a.find(x=>x[0]==a);if(e)e[1]=v;else n.__a.push([a,v])},
 attrdel:(n,a)=>{n.__a=n.__a.filter(x=>x[0]!=a)}, attrnr:(n,i)=>n.__a[i]||null,
 anhaengen:(e,k)=>{if(k.__p)D.loesen(k);k.__p=e;e.__k.push(k);return true},
 vor:(e,k,r)=>{if(k.__p)D.loesen(k);k.__p=e;if(!r)e.__k.push(k);else e.__k.splice(e.__k.indexOf(r),0,k);return true},
 loesen:k=>{if(k.__p){k.__p.__k.splice(idx(k),1);k.__p=null}},
 vorfahr:(a,n)=>{for(;n;n=n.__p)if(n===a)return true;return false}, klon:(n,d)=>mk(n.__t,n.__tag,n.__x),
 neuel:t=>mk(1,t), neutext:s=>mk(3,'',s), neukomm:s=>mk(8,'',s),
 text:n=>n.__t==3?n.__x:n.__k.map(D.text).join(''), textset:(n,s)=>{n.__k.forEach(k=>k.__p=null);n.__k=[];if(s)D.anhaengen(n,mk(3,'',s))},
 data:n=>n.__x, dataset:(n,s)=>{n.__x=s}, html:n=>'<html>', outer:n=>'<o>', htmlset:()=>{}, htmlein:()=>{}, schreiben:()=>{},
 passt:(n,s)=>s==n.__tag||(s[0]=='.'&&(D.attr(n,'class')||'').split(' ').includes(s.slice(1)))||(s[0]=='#'&&D.attr(n,'id')==s.slice(1)),
 suche:(n,s,f)=>{var r=[];(function w(x){for(var k of x.__k){if(k.__t==1&&(s=='*'||D.passt(k,s)))r.push(k);w(k)}})(n);return f?r.slice(0,1):r},
 id:(n,i)=>D.suche(n,'#'+i,1)[0]||null, dokfinden:t=>D.suche(doc,t,1)[0]||null,
 wert:n=>D.attr(n,'__v'), wertset:(n,s)=>{D.attrset(n,'__v',s);return true},haken:n=>0,hakenset:()=>{},sel:()=>0,selset:()=>{},istfeld:()=>true,iststeuer:()=>true,
 fokus:()=>fokus, fokusset:n=>{fokus=n}, reset:()=>{}, klick:()=>0, submit:()=>{}, nav:u=>msgs.push('NAV '+u), geom:()=>[0,0,10,10],
 msg:s=>{msgs.push(s);P('MSG',s)}, fehler:s=>{msgs.push('ERR '+s);P('ERR',s)}, now:()=>Date.now()%1e9, wall:()=>Date.now(), setnext:t=>{nextDue=t}, setprotos:p=>{protos=p}, url:()=>'http://example.com/a/b.html?x=1#h',
 cookie:()=>jar.join('; '), cookieset:z=>{var p=z.split(';')[0].trim(); var k=p.split('=')[0]; jar=jar.filter(x=>x.split('=')[0]!==k); jar.push(p)},
 lsget:(d,o)=>store[d+o]===undefined?null:store[d+o], lsset:(d,o,j)=>{store[d+o]=j;return true},
 utf8:b=>{var u=new Uint8Array(b),o='';for(var i=0;i<u.length;){var c=u[i++];if(c<128)o+=String.fromCharCode(c);else if(c>=240){o+=String.fromCodePoint(((c&7)<<18)|((u[i++]&63)<<12)|((u[i++]&63)<<6)|(u[i++]&63))}else if(c>=224){o+=String.fromCharCode(((c&15)<<12)|((u[i++]&63)<<6)|(u[i++]&63))}else o+=String.fromCharCode(((c&31)<<6)|(u[i++]&63));}return o},
 cvop:{init:0,resize:1,png:2}, cv:()=>false, netz:(id,m,u,k,body,fl)=>{netzlog.push([id,m,u,k,body?body.byteLength:0,fl]); if(u.indexOf('fail')>=0){setTimeout_(()=>__netz(id,0,'','',new ArrayBuffer(0),'kaputt'))}else{var t=new TextEncoder().encode('{"ok":true,"m":"'+m+'","ä":1}');setTimeout_(()=>__netz(id,200,u,'Content-Type: application/json\r\nX-Test: 1\r\nSet-Cookie: s=1\r\n',t.buffer,null))} return true}
};
