/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#define VMCPU_IMPL
#include "vmcpu.h"
#include <stdio.h>
#include <string.h>
static uint8_t ram[0x100000]; static vm_cpu c;
static uint32_t R(uint32_t a) { uint32_t v; memcpy(&v, ram + a, 4); return v; }
int main(void) { FILE* f = fopen("vmcpu_dbg_test.bin", "rb"); fread(ram + 0x1000, 1, 0x800, f); fclose(f);
  c.gen = 6; vm_cpu_reset(&c); c.ram = ram; c.ram_size = sizeof ram; c.eip = 0x1000; vm_cpu_seg_real(&c, VM_CS, 0);
  for (int i = 0; i < 100000 && !c.halted && !c.shutdown; i++) vm_cpu_schritt(&c);
  printf("halted=%d shut=%d exc=%d eip=%x\n", c.halted, c.shutdown, c.exc_vec, (unsigned)c.eip);
  printf("handler-Zaehler=%u (erwartet 2)\n", R(0x4004));
  printf("[0x4008]=%x (erw. 77) dr6@bp2=%x (erw. FFFF0FF2)\n", R(0x4008), R(0x400C));
  printf("dr7=%x (erw. 404)\n", R(0x4010)); printf("ende=%x (erw. D0D0)\n", R(0x4014)); printf("letztes dr6 im Handler=%x\n", R(0x4020));
  return 0; }
