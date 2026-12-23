; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
bits 16
org 0x1000
  xor ax,ax
  mov ds,ax
  fninit
  fnstcw [0x700]
  fnstsw [0x702]
  ; 1: (3.5 + 1.25) * 2 -> int
  fld dword [c35]
  fadd dword [c125]
  fmul dword [c2]
  fistp dword [0x600]          ; 9.5 -> nearest even = 10
  ; 2: sqrt(2)^2 in double -> store
  fld1
  fadd st0,st0
  fsqrt
  fld st0
  fmulp st1,st0
  fstp qword [0x610]
  ; 3: pi stored as double and float
  fldpi
  fst qword [0x620]
  fstp dword [0x628]
  ; 4: sin(pi/6)
  fldpi
  fild word [six]
  fdivp st1,st0
  fsin
  fstp qword [0x630]
  ; 5: atan2(1,1)*4
  fld1
  fld1
  fpatan
  fild word [four]
  fmulp st1,st0
  fstp qword [0x640]
  ; 6: compare 1 < 2 -> fcom flags via fnstsw ax
  fld1
  fld dword [c2]
  fcompp
  fnstsw ax
  mov [0x650],ax              ; st0=2 > st1=1 -> C0=0,C3=0 : ax&0x4500=0
  fld dword [c2]
  fld1
  fcompp
  fnstsw ax
  mov [0x652],ax              ; st0=1 < 2 -> C0=1
  ; 7: fsub/fsubr reg forms
  fld dword [c35]             ; st1
  fld dword [c2]              ; st0 = 2, st1=3.5
  fsub st1,st0                ; DC E8?? st1 = 3.5-2 = 1.5 (fsub st(i),st0)
  fstp st0
  fstp qword [0x660]
  fld dword [c35]
  fld dword [c2]
  fsubr st1,st0               ; st1 = 2-3.5 = -1.5
  fstp st0
  fstp qword [0x668]
  ; 8: fnsave/frstor round trip and st values
  fld1
  fldpi
  fnsave [0x800]
  frstor [0x800]
  fstp qword [0x670]          ; pi
  fstp qword [0x678]          ; 1
  ; 9: fbstp
  fild word [c1234]
  fbstp [0x680]
  fbld [0x680]
  fistp dword [0x690]
  ; 10: fprem
  fld dword [c2]
  fld dword [c10]
  fprem
  fstp qword [0x6A0]
  fstp st0
  ; 11: rounding control: set truncation
  fldcw [cw_trunc]
  fld dword [c95]
  fistp dword [0x6B0]         ; 9.5 -> 9
  fnstcw [0x6B4]
  hlt
c35: dd 3.5
c125: dd 1.25
c2: dd 2.0
c10: dd 10.0
c95: dd 9.5
six: dw 6
four: dw 4
c1234: dw 1234
cw_trunc: dw 0x0F7F
