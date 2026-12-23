; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; JavaScript-Vorspann der Service Worker (kernel/qjs_sw_prelude.js, erzeugt von tools/mkworker.py); wird von qjs_dom.c ausgefuehrt.
[BITS 64]
section .rodata
global qjs_sw_prelude_start
global qjs_sw_prelude_ende
qjs_sw_prelude_start:
    incbin "kernel/qjs_sw_prelude.js"
qjs_sw_prelude_ende:
    db 0

section .note.GNU-stack noalloc noexec nowrite progbits
