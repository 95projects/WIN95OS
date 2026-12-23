// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
(function(){
  var out={};
  var namen=Object.getOwnPropertyNames(window);
  namen.forEach(function(n){
    var v; try{v=window[n]}catch(e){return}
    if(typeof v==='function' && /^[A-Z]/.test(n) && v.prototype){
      var m=[]; try{ Object.getOwnPropertyNames(v.prototype).forEach(function(k){ if(k!=='constructor') m.push(k) }); }catch(e){}
      out[n]=m.sort();
    } else if (/^[a-z]/.test(n)) out['window.'+n]=1;
  });
  ['navigator','document','location','history','screen','performance','CSS','console','crypto'].forEach(function(o){
    try{ var x=window[o]; var ks=[]; for (var k in x) ks.push(k); Object.getOwnPropertyNames(Object.getPrototypeOf(x)||{}).forEach(function(k){ if(ks.indexOf(k)<0) ks.push(k) }); out['obj:'+o]=ks.sort(); }catch(e){}
  });
  return JSON.stringify(out);
})()
