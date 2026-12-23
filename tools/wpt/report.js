// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
(function(){
  var S=['PASS','FAIL','TIMEOUT','NOTRUN','PRECONDITION_FAILED'];
  function z(s){return String(s==null?'':s).replace(/[\t\n\r]/g,' ');}
  add_completion_callback(function(tests, status){
    for (var i=0;i<tests.length;i++){ var t=tests[i]; console.log('W95WPT T '+S[t.status]+'\t'+z(t.name)+'\t'+z(t.message)); }
    console.log('W95WPT FERTIG '+['OK','ERROR','TIMEOUT','PRECONDITION_FAILED'][status.status]+' '+z(status.message));
  });
  setup({explicit_timeout:false, timeout_multiplier:1});
})();
