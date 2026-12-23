// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
(function(chr){
  var out={};
  Object.keys(chr).forEach(function(n){
    if(n.indexOf('window.')===0||n.indexOf('obj:')===0) return;
    var v; try{v=window[n]}catch(e){return}
    if(typeof v!=='function'||!v.prototype){return}
    var fehlt=[]; chr[n].forEach(function(k){ var ok=false; try{ ok = (k in v.prototype); }catch(e){ ok=true } if(!ok) fehlt.push(k) });
    if(fehlt.length) out[n]=fehlt;
  });
  var win=[]; Object.keys(chr).forEach(function(n){ if(n.indexOf('window.')===0 && !(n.slice(7) in window)) win.push(n.slice(7)) });
  out['#window']=win;
  var doc=[]; chr['obj:document'].forEach(function(k){ if(!(k in document)) doc.push(k) }); out['#document']=doc;
  var nav=[]; chr['obj:navigator'].forEach(function(k){ if(!(k in navigator)) nav.push(k) }); out['#navigator']=nav;
  return JSON.stringify(out);
})
