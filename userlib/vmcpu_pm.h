/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* vmcpu_pm.h - geschuetzter Modus, Paging, V86, Long Mode, Systembefehle (wird von vmcpu_exec.h eingebunden) */

static inline int vm_pe(vm_cpu* c) { return (int)(c->cr0 & 1u); }
static inline int vm_v86(vm_cpu* c) { return (c->eflags & VMF_VM) != 0; }
static inline int vm_iopl(vm_cpu* c) { return (int)((c->eflags >> 12) & 3u); }
static void vm_tlb_flush(vm_cpu* c) { for (int i = 0; i < VM_TLB_N; i++) c->tlb_tag[i] = 0; }
static inline void vm_mode(vm_cpu* c) { c->l64 = c->lma && c->s[VM_CS].lng; }

/* ================================================================ Paging */
#define VM_PA_MASK 0x000FFFFFFFFFF000ull
static uint64_t vm_walk(vm_cpu* c, uint64_t lin, int acc) {
    int wr = acc == 1, ex = acc == 2;
    int user = (c->cpl == 3) && !c->sup;
    int nxe = (c->efer & VM_EFER_NXE) != 0;
    uint32_t err = (user ? 4u : 0u) | (wr ? 2u : 0u) | (ex && nxe ? 16u : 0u);
    int wp = (c->cr0 & 0x10000u) != 0;
    uint64_t pa, uall = 1, wall = 1, nx = 0, d;
    if (c->lma || (c->cr4 & 0x20)) {                      /* 4 Stufen (Long Mode) oder PAE (3 Stufen) */
        static const int sh[4] = { 39, 30, 21, 12 };
        int pae3 = !c->lma, start = pae3 ? 1 : 0, lvl, leaf = 3;
        uint64_t table = pae3 ? (c->cr3 & 0xFFFFFFE0ull) : (c->cr3 & VM_PA_MASK);
        uint64_t eas[4] = { 0, 0, 0, 0 }, ents[4] = { 0, 0, 0, 0 };
        pa = 0;
        for (lvl = start; lvl < 4; lvl++) {
            uint64_t idx = (pae3 && lvl == 1) ? ((lin >> 30) & 3) : ((lin >> sh[lvl]) & 0x1FF);
            uint64_t ea = (table + idx * 8) & c->phys_mask, e = vm_pr(c, ea, 8);
            eas[lvl] = ea; ents[lvl] = e;
            if (!(e & 1)) { c->cr2 = lin; EXC_PF(c, err); }
            if (!(pae3 && lvl == 1)) { uall &= (e >> 2) & 1; wall &= (e >> 1) & 1; nx |= e >> 63; }
            if (lvl == 3) { pa = e & VM_PA_MASK; leaf = 3; break; }
            if ((lvl == 2 || (lvl == 1 && !pae3)) && (e & 0x80)) {
                uint64_t sm = lvl == 1 ? 0x3FFFFFFFull : 0x1FFFFFull;
                pa = (e & VM_PA_MASK & ~sm) | (lin & sm & ~0xFFFull); leaf = lvl; break;
            }
            table = e & VM_PA_MASK;
        }
        if (!nxe) nx = 0;
        if ((user && !uall) || (wr && !wall && (user || wp)) || (ex && nx)) { c->cr2 = lin; EXC_PF(c, err | 1); }
        for (lvl = start; lvl <= leaf; lvl++) {
            if (pae3 && lvl == 1) continue;
            uint64_t e = ents[lvl];
            uint64_t n = e | 0x20 | ((lvl == leaf && wr) ? 0x40ull : 0);
            if (n != e) vm_pw(c, eas[lvl], n, 8);
            ents[lvl] = n;
        }
        d = ents[leaf] & 0x40;
    } else {                                              /* 2 Stufen, 32 Bit */
        uint64_t pdea = ((c->cr3 & 0xFFFFF000ull) + ((lin >> 22) & 0x3FF) * 4) & c->phys_mask;
        uint32_t pde = (uint32_t)vm_pr(c, pdea, 4);
        if (!(pde & 1)) { c->cr2 = lin; EXC_PF(c, err); }
        uint32_t pte = 0; uint64_t ptea = 0;
        int big = (pde & 0x80) && (c->cr4 & 0x10);
        uint64_t u, w;
        if (big) { u = pde & 4; w = pde & 2; pa = (pde & 0xFFC00000u) | (lin & 0x003FF000u); }
        else {
            ptea = ((pde & 0xFFFFF000ull) + ((lin >> 12) & 0x3FF) * 4) & c->phys_mask;
            pte = (uint32_t)vm_pr(c, ptea, 4);
            if (!(pte & 1)) { c->cr2 = lin; EXC_PF(c, err); }
            u = pde & pte & 4; w = pde & pte & 2; pa = pte & 0xFFFFF000u;
        }
        if ((user && !u) || (wr && !w && (user || wp))) { c->cr2 = lin; EXC_PF(c, err | 1); }
        uall = u != 0; wall = w != 0; nx = 0;
        if (big) { uint32_t n = pde | 0x20 | (wr ? 0x40u : 0u); if (n != pde) vm_pw(c, pdea, n, 4); d = n & 0x40; }
        else {
            if (!(pde & 0x20)) vm_pw(c, pdea, pde | 0x20, 4);
            uint32_t n = pte | 0x20 | (wr ? 0x40u : 0u); if (n != pte) vm_pw(c, ptea, n, 4); d = n & 0x40;
        }
    }
    uint8_t fl = 4;
    if (uall) fl |= 1;
    if (d) { if (wall || !wp) fl |= 8; if (uall && wall) fl |= 2; }
    if (nx) fl |= 16;
    uint32_t i = (uint32_t)(lin >> 12) & (VM_TLB_N - 1);
    c->tlb_tag[i] = (lin >> 12) + 1; c->tlb_pg[i] = pa & ~0xFFFull; c->tlb_fl[i] = fl;
    return (pa & ~0xFFFull) | (lin & 0xFFF);
}

/* ================================================================ Deskriptoren */
/* liest den Deskriptor zu sel (GDT oder LDT); 0 = ausserhalb der Tabelle. top: nur bei 16-Byte-Systemdeskriptoren (Long Mode) */
static int vm_desc_read16(vm_cpu* c, uint16_t sel, uint32_t* lo, uint32_t* hi, uint32_t* top, uint64_t* addr, int bytes) {
    uint32_t idx = sel & 0xFFF8u, lim; uint64_t base;
    if (sel & 4) { if (!(c->ldt.acc & 0x80)) return 0; base = c->ldt.base; lim = c->ldt.limit; }
    else { base = c->gdt_base; lim = c->gdt_limit; }
    if ((uint64_t)idx + (uint64_t)bytes - 1 > lim) return 0;
    int os = c->sup; c->sup = 1;
    *lo = (uint32_t)vm_lr(c, base + idx, 4); *hi = (uint32_t)vm_lr(c, base + idx + 4, 4);
    if (bytes == 16 && top) *top = (uint32_t)vm_lr(c, base + idx + 8, 4);
    c->sup = os; *addr = base + idx;
    return 1;
}
static inline int vm_desc_read(vm_cpu* c, uint16_t sel, uint32_t* lo, uint32_t* hi, uint64_t* addr) {
    return vm_desc_read16(c, sel, lo, hi, 0, addr, 8);
}
static void vm_acc_set(vm_cpu* c, uint64_t addr, uint32_t hi) {
    if (hi & 0x100u) return;
    int os = c->sup; c->sup = 1;
    vm_lw(c, addr + 5, ((hi >> 8) | 1u) & 0xFF, 1);
    c->sup = os;
}
static void vm_seg_fill(vm_seg* s, uint16_t sel, uint32_t lo, uint32_t hi) {
    s->sel = sel;
    s->base = (lo >> 16) | ((uint64_t)(hi & 0xFFu) << 16) | (hi & 0xFF000000u);
    uint32_t lim = (lo & 0xFFFFu) | (hi & 0x000F0000u);
    if (hi & 0x00800000u) lim = (lim << 12) | 0xFFFu;
    s->limit = lim; s->acc = (uint8_t)((hi >> 8) & 0xFF); s->big = (uint8_t)((hi >> 22) & 1);
    uint8_t t = s->acc, fl = 0;
    s->lng = 0;
    if (t & 0x10) {
        if (t & 8) { fl = VM_FL_CODE; if (t & 2) fl |= VM_FL_R; if (t & 4) fl |= VM_FL_CONF; s->lng = (uint8_t)((hi >> 21) & 1); }
        else { fl = VM_FL_R; if (t & 2) fl |= VM_FL_W; if (t & 4) fl |= VM_FL_ED; }
    }
    s->fl = fl;
}
static void vm_seg_null(vm_seg* s, uint16_t sel) { s->sel = sel; s->base = 0; s->limit = 0; s->acc = 0; s->big = 0; s->fl = 0; s->lng = 0; }

/* Segmentregister laden (CS im geschuetzten Modus laufen ueber die Spruenge) */
static void vm_segload(vm_cpu* c, int sg, uint16_t sel) {
    vm_seg* s = &c->s[sg];
    if (!vm_pe(c) || vm_v86(c)) {
        s->sel = sel; s->base = (uint32_t)sel << 4;
        s->fl = (uint8_t)(VM_FL_R | VM_FL_W | (sg == VM_CS ? VM_FL_CODE : 0));
        if (vm_v86(c)) { s->limit = 0xFFFF; s->big = 0; s->acc = sg == VM_CS ? 0xFB : 0xF3; if (sg == VM_CS) c->cpl = 3; }
        else if (sg == VM_CS) c->cpl = 0;
        if (sg == VM_CS) { s->lng = 0; c->l64 = 0; }
        return;
    }
    uint32_t serr = sel & 0xFFFCu, rpl = sel & 3u, lo, hi; uint64_t addr;
    if (!serr) {
        if (sg == VM_CS) EXC_GP(c, 0);
        if (sg == VM_SS && !(c->l64 && c->cpl != 3)) EXC_GP(c, 0);
        vm_seg_null(s, sel); return;
    }
    if (!vm_desc_read(c, sel, &lo, &hi, &addr)) EXC_GP(c, serr);
    uint8_t acc = (uint8_t)((hi >> 8) & 0xFF); uint32_t dpl = (uint32_t)(acc >> 5) & 3;
    if (!(acc & 0x10)) EXC_GP(c, serr);
    if (sg == VM_SS) {
        if ((acc & 8) || !(acc & 2) || rpl != (uint32_t)c->cpl || dpl != (uint32_t)c->cpl) EXC_GP(c, serr);
        if (!(acc & 0x80)) EXC_SS(c, serr);
    } else {
        if ((acc & 8) && !(acc & 2)) EXC_GP(c, serr);
        if (!((acc & 8) && (acc & 4))) { if (rpl > dpl || (uint32_t)c->cpl > dpl) EXC_GP(c, serr); }
        if (!(acc & 0x80)) EXC_NP(c, serr);
    }
    vm_acc_set(c, addr, hi);
    vm_seg_fill(s, sel, lo, hi | 0x100);
}

/* ================================================================ TSS, Stapelwechsel */
static void vm_tss_stack(vm_cpu* c, int ring, uint16_t* ss, uint32_t* sp) {
    uint32_t terr = c->tr.sel & 0xFFFCu;
    if (!(c->tr.acc & 0x80)) EXC_TS(c, terr);
    int is32 = (c->tr.acc & 8) != 0;
    uint32_t idx = is32 ? 4u + (uint32_t)ring * 8 : 2u + (uint32_t)ring * 4;
    if (idx + (is32 ? 7u : 3u) > c->tr.limit) EXC_TS(c, terr);
    int os = c->sup; c->sup = 1;
    if (is32) { *sp = (uint32_t)vm_lr(c, c->tr.base + idx, 4); *ss = (uint16_t)vm_lr(c, c->tr.base + idx + 4, 2); }
    else { *sp = (uint32_t)vm_lr(c, c->tr.base + idx, 2); *ss = (uint16_t)vm_lr(c, c->tr.base + idx + 2, 2); }
    c->sup = os;
}
/* 64-Bit-TSS: RSP0..2 (Offset 4 + 8*n) oder IST1..7 (Offset 0x24 + 8*(n-1)) */
static uint64_t vm_tss64_ptr(vm_cpu* c, uint32_t off) {
    if (!(c->tr.acc & 0x80) || off + 7 > c->tr.limit) EXC_TS(c, c->tr.sel & 0xFFFCu);
    int os = c->sup; c->sup = 1;
    uint64_t v = vm_lr(c, c->tr.base + off, 8);
    c->sup = os;
    return v;
}
static void vm_ss_new(vm_cpu* c, uint16_t ss, int newcpl, vm_seg* out, uint64_t* addr, uint32_t* hio) {
    uint32_t terr = ss & 0xFFFCu, lo, hi;
    if (!terr) EXC_TS(c, 0);
    if (!vm_desc_read(c, ss, &lo, &hi, addr)) EXC_TS(c, terr);
    uint8_t acc = (uint8_t)((hi >> 8) & 0xFF);
    if ((int)(ss & 3) != newcpl || (int)((acc >> 5) & 3) != newcpl || !(acc & 0x10) || (acc & 8) || !(acc & 2)) EXC_TS(c, terr);
    if (!(acc & 0x80)) EXC_SS(c, terr);
    vm_seg_fill(out, ss, lo, hi | 0x100); *hio = hi;
}
/* Wort auf einen noch nicht uebernommenen Stapel legen (sp wird fortgeschrieben) */
static void vm_fpush(vm_cpu* c, vm_seg* ss, uint64_t* sp, uint64_t v, int sz) {
    uint64_t s = *sp;
    uint64_t n = ss->big ? (uint32_t)(s - (uint64_t)sz) : (s & 0xFFFFFFFFFFFF0000ull) | ((s - (uint64_t)sz) & 0xFFFF);
    uint64_t off = ss->big ? n : (n & 0xFFFF);
    int bad;
    if (ss->fl & VM_FL_ED) { uint64_t max = ss->big ? 0xFFFFFFFFull : 0xFFFFull; bad = off <= ss->limit || off > max || (uint64_t)(sz - 1) > max - off; }
    else bad = off > ss->limit || (uint64_t)(sz - 1) > (uint64_t)ss->limit - off;
    if (bad) EXC_SS(c, 0);
    vm_lw(c, (uint32_t)(ss->base + off), v, sz);
    *sp = n;
}
static void vm_cs_set(vm_cpu* c, uint16_t sel, uint32_t lo, uint32_t hi, uint64_t addr, int newcpl, uint64_t eip) {
    vm_acc_set(c, addr, hi);
    vm_seg_fill(&c->s[VM_CS], (uint16_t)((sel & 0xFFFCu) | (uint32_t)newcpl), lo, hi | 0x100);
    c->cpl = newcpl; c->eip = eip;
    vm_mode(c);
}
/* Datensegmente, die fuer die neue (weniger privilegierte) Stufe nicht erlaubt sind, ungueltig machen */
static void vm_segs_pruefen(vm_cpu* c, int newcpl) {
    for (int i = 0; i < 6; i++) {
        if (i == VM_CS || i == VM_SS) continue;
        vm_seg* s = &c->s[i];
        if (!s->fl) continue;
        if ((s->fl & VM_FL_CODE) && (s->fl & VM_FL_CONF)) continue;
        if (((s->acc >> 5) & 3) < newcpl) vm_seg_null(s, 0);
    }
}

/* ================================================================ Aufgabenwechsel (32-Bit-TSS) */
/* reason: 0 JMP, 1 CALL/INT (Verkettung), 2 IRET (Ruecksprung) */
static void vm_task_switch(vm_cpu* c, uint16_t sel, int reason) {
    uint32_t lo, hi, serr = sel & 0xFFFCu; uint64_t addr;
    int os = c->sup; c->sup = 1;
    if (c->lma) EXC_GP(c, serr);
    if ((sel & 4) || !vm_desc_read(c, sel, &lo, &hi, &addr)) EXC_TS(c, serr);
    int t = (int)((hi >> 8) & 0x1F);
    if (t != (reason == 2 ? 0x0B : 0x09)) EXC_TS(c, serr);
    if (!(hi & 0x8000u)) EXC_NP(c, serr);
    vm_seg nt; vm_seg_fill(&nt, sel, lo, hi);
    if (nt.limit < 0x67) EXC_TS(c, serr);
    /* alten Zustand sichern */
    uint64_t ob = c->tr.base, oaddr; uint32_t olo, ohi;
    if (reason != 1 && vm_desc_read(c, c->tr.sel, &olo, &ohi, &oaddr)) vm_lw(c, oaddr + 5, ((ohi >> 8) & 0xFF) & ~2u, 1);
    uint32_t efl = c->eflags; if (reason == 2) efl &= ~VMF_NT;
    vm_lw(c, ob + 0x1C, (uint32_t)c->cr3, 4); vm_lw(c, ob + 0x20, (uint32_t)c->eip, 4); vm_lw(c, ob + 0x24, efl, 4);
    for (int i = 0; i < 8; i++) vm_lw(c, ob + 0x28 + (uint32_t)i * 4, (uint32_t)c->r[i], 4);
    for (int i = 0; i < 6; i++) vm_lw(c, ob + 0x48 + (uint32_t)i * 4, c->s[i].sel, 2);
    vm_lw(c, ob + 0x60, c->ldt.sel, 2);
    /* neuen Zustand lesen */
    uint32_t ncr3 = (uint32_t)vm_lr(c, nt.base + 0x1C, 4), neip = (uint32_t)vm_lr(c, nt.base + 0x20, 4), nfl = (uint32_t)vm_lr(c, nt.base + 0x24, 4);
    uint32_t nr[8]; uint16_t ns[6];
    for (int i = 0; i < 8; i++) nr[i] = (uint32_t)vm_lr(c, nt.base + 0x28 + (uint32_t)i * 4, 4);
    for (int i = 0; i < 6; i++) ns[i] = (uint16_t)vm_lr(c, nt.base + 0x48 + (uint32_t)i * 4, 2);
    uint16_t nldt = (uint16_t)vm_lr(c, nt.base + 0x60, 2);
    uint16_t oldsel = c->tr.sel;
    if (reason == 1) vm_lw(c, nt.base, oldsel, 2);
    if (reason != 2) vm_lw(c, addr + 5, ((hi >> 8) | 2u) & 0xFF, 1);
    c->tr = nt; c->tr.acc = (uint8_t)(c->tr.acc | 2);
    c->cr0 |= 8u;
    if (c->cr3 != ncr3 || vm_pg(c)) { c->cr3 = ncr3; vm_tlb_flush(c); }
    for (int i = 0; i < 8; i++) c->r[i] = nr[i];
    c->eflags = (nfl | 2u) | (reason == 1 ? VMF_NT : 0u);
    c->eip = neip;
    /* LDT */
    if (nldt & 0xFFFC) {
        uint32_t llo, lhi; uint64_t laddr;
        if ((nldt & 4) || !vm_desc_read(c, nldt, &llo, &lhi, &laddr) || ((lhi >> 8) & 0x1F) != 2) EXC_TS(c, nldt & 0xFFFCu);
        vm_seg_fill(&c->ldt, nldt, llo, lhi);
    } else vm_seg_null(&c->ldt, nldt);
    if (nfl & VMF_VM) {
        c->cpl = 3;
        for (int i = 0; i < 6; i++) vm_segload(c, i, ns[i]);
    } else {
        c->cpl = ns[VM_CS] & 3;
        uint32_t cs = ns[VM_CS], clo, chi, cerr = cs & 0xFFFCu; uint64_t caddr;
        if (!cerr || !vm_desc_read(c, (uint16_t)cs, &clo, &chi, &caddr)) EXC_TS(c, cerr);
        if ((((chi >> 8) & 0x18) != 0x18) || !(chi & 0x8000u)) EXC_TS(c, cerr);
        vm_acc_set(c, caddr, chi);
        vm_seg_fill(&c->s[VM_CS], (uint16_t)cs, clo, chi | 0x100);
        vm_mode(c);
        vm_segload(c, VM_SS, ns[VM_SS]);
        vm_segload(c, VM_ES, ns[VM_ES]); vm_segload(c, VM_DS, ns[VM_DS]);
        vm_segload(c, VM_FS, ns[VM_FS]); vm_segload(c, VM_GS, ns[VM_GS]);
    }
    c->sup = os;
}

/* ================================================================ Interrupts und Ausnahmen */
static void vm_intr_real(vm_cpu* c, int vec, uint64_t ret_eip) {
    uint32_t o = (uint32_t)vec * 4;
    uint64_t base = vm_pe(c) ? 0u : c->idt_base;      /* im V86-Betrieb des BIOS-Ersatzes: Vektortabelle bei 0 */
    if (!vm_pe(c) && o + 3 > c->idt_limit) EXC_GP(c, vec * 8 + 2);
    uint32_t fl = c->eflags & 0xFFFF;
    uint32_t ni = (uint32_t)vm_lr(c, base + o, 2), ncs = (uint32_t)vm_lr(c, base + o + 2, 2);
    vm_push(c, fl | 2, 2);
    vm_push(c, c->s[VM_CS].sel, 2);
    vm_push(c, ret_eip & 0xFFFF, 2);
    c->eflags &= ~(VMF_IF | VMF_TF | VMF_RF);
    vm_segload(c, VM_CS, (uint16_t)ncs);
    c->eip = ni;
}

/* Long Mode: 16-Byte-Gates, immer 64-Bit-Rahmen, optional IST */
static void vm_intr_64(vm_cpu* c, int vec, uint64_t ret_rip, int err, int has_err, int soft) {
    uint32_t verr = (uint32_t)vec * 8 + 2 + (soft ? 0u : 1u);
    if ((uint32_t)vec * 16 + 15 > c->idt_limit) EXC_GP(c, verr);
    int os = c->sup; c->sup = 1;
    uint64_t ga = c->idt_base + (uint64_t)vec * 16;
    uint32_t glo = (uint32_t)vm_lr(c, ga, 4), ghi = (uint32_t)vm_lr(c, ga + 4, 4), gtop = (uint32_t)vm_lr(c, ga + 8, 4);
    c->sup = os;
    int t = (int)((ghi >> 8) & 0x1F), gdpl = (int)((ghi >> 13) & 3);
    if (t != 0x0E && t != 0x0F) EXC_GP(c, verr);
    if (soft && c->cpl > gdpl) EXC_GP(c, verr);
    if (!(ghi & 0x8000u)) EXC_NP(c, verr);
    uint16_t tsel = (uint16_t)(glo >> 16);
    uint64_t off = (glo & 0xFFFFu) | (ghi & 0xFFFF0000u) | ((uint64_t)gtop << 32);
    int ist = (int)(ghi & 7);
    uint32_t terr = tsel & 0xFFFCu, tlo, thi; uint64_t taddr;
    if (!terr) EXC_GP(c, 0);
    if (!vm_desc_read(c, tsel, &tlo, &thi, &taddr)) EXC_GP(c, terr);
    uint8_t tacc = (uint8_t)((thi >> 8) & 0xFF); int tdpl = (tacc >> 5) & 3;
    if ((tacc & 0x18) != 0x18 || !((thi >> 21) & 1) || ((thi >> 22) & 1)) EXC_GP(c, terr);
    if (tdpl > c->cpl) EXC_GP(c, terr);
    if (!(tacc & 0x80)) EXC_NP(c, terr);
    int ncpl = (tacc & 4) ? c->cpl : tdpl;
    uint64_t rsp = c->r[VM_ESP];
    if (ist) rsp = vm_tss64_ptr(c, 0x24u + (uint32_t)(ist - 1) * 8);
    else if (ncpl < c->cpl) rsp = vm_tss64_ptr(c, 4u + (uint32_t)ncpl * 8);
    rsp &= ~0xFull;
    uint16_t oss = c->s[VM_SS].sel; uint64_t orsp = c->r[VM_ESP];
    uint32_t fl = c->eflags;
    c->sup = (ncpl < 3);
    uint64_t sp = rsp;
    vm_lw(c, sp - 8, oss, 8);        sp -= 8;
    vm_lw(c, sp - 8, orsp, 8);       sp -= 8;
    vm_lw(c, sp - 8, fl, 8);         sp -= 8;
    vm_lw(c, sp - 8, c->s[VM_CS].sel, 8); sp -= 8;
    vm_lw(c, sp - 8, ret_rip, 8);    sp -= 8;
    if (has_err) { vm_lw(c, sp - 8, (uint32_t)err, 8); sp -= 8; }
    c->sup = 0;
    c->r[VM_ESP] = sp;
    if (ncpl != c->cpl) vm_seg_null(&c->s[VM_SS], (uint16_t)ncpl);
    c->eflags &= ~(VMF_TF | VMF_NT | VMF_RF | VMF_VM);
    if (!(t & 1)) c->eflags &= ~VMF_IF;
    vm_cs_set(c, tsel, tlo, thi, taddr, ncpl, off);
}

static void vm_intr_pm(vm_cpu* c, int vec, uint64_t ret_eip, int err, int has_err, int soft) {
    if (c->lma) { vm_intr_64(c, vec, ret_eip, err, has_err, soft); return; }
    uint32_t verr = (uint32_t)vec * 8 + 2 + (soft ? 0u : 1u);
    if ((uint32_t)vec * 8 + 7 > c->idt_limit) EXC_GP(c, verr);
    int os = c->sup; c->sup = 1;
    uint32_t glo = (uint32_t)vm_lr(c, c->idt_base + (uint32_t)vec * 8, 4), ghi = (uint32_t)vm_lr(c, c->idt_base + (uint32_t)vec * 8 + 4, 4);
    c->sup = os;
    int t = (int)((ghi >> 8) & 0x1F), gdpl = (int)((ghi >> 13) & 3);
    if (t != 0x05 && t != 0x06 && t != 0x07 && t != 0x0E && t != 0x0F) EXC_GP(c, verr);
    if (soft && c->cpl > gdpl) EXC_GP(c, verr);
    if (!(ghi & 0x8000u)) EXC_NP(c, verr);
    if (t == 0x05) {                                           /* Task-Gate: Aufgabenwechsel */
        vm_task_switch(c, (uint16_t)(glo >> 16), 1);
        if (has_err) vm_push(c, (uint32_t)err, 4);
        return;
    }
    int g32 = (t & 8) != 0, sz = g32 ? 4 : 2;
    uint16_t tsel = (uint16_t)(glo >> 16); uint32_t off = (glo & 0xFFFFu) | (g32 ? (ghi & 0xFFFF0000u) : 0u);
    uint32_t terr = tsel & 0xFFFCu, tlo, thi; uint64_t taddr;
    if (!terr) EXC_GP(c, 0);
    if (!vm_desc_read(c, tsel, &tlo, &thi, &taddr)) EXC_GP(c, terr);
    uint8_t tacc = (uint8_t)((thi >> 8) & 0xFF); int tdpl = (tacc >> 5) & 3;
    if ((tacc & 0x18) != 0x18) EXC_GP(c, terr);
    if (tdpl > c->cpl) EXC_GP(c, terr);
    if (!(tacc & 0x80)) EXC_NP(c, terr);
    vm_seg tseg; vm_seg_fill(&tseg, tsel, tlo, thi);
    if (off > tseg.limit) EXC_GP(c, 0);
    int v86 = vm_v86(c);
    int inner = !(tacc & 4) && tdpl < c->cpl;
    if (v86 && tdpl != 0) EXC_GP(c, terr);
    uint32_t fl = c->eflags;
    if (inner || v86) {
        int ncpl = v86 ? 0 : tdpl;
        uint16_t nss; uint32_t nsp, sh; uint64_t sa; vm_seg ns;
        vm_tss_stack(c, ncpl, &nss, &nsp);
        vm_ss_new(c, nss, ncpl, &ns, &sa, &sh);
        uint64_t sp = nsp;
        c->sup = (ncpl < 3);
        if (v86) {
            vm_fpush(c, &ns, &sp, c->s[VM_GS].sel, sz); vm_fpush(c, &ns, &sp, c->s[VM_FS].sel, sz);
            vm_fpush(c, &ns, &sp, c->s[VM_DS].sel, sz); vm_fpush(c, &ns, &sp, c->s[VM_ES].sel, sz);
        }
        vm_fpush(c, &ns, &sp, c->s[VM_SS].sel, sz);
        vm_fpush(c, &ns, &sp, (uint32_t)c->r[VM_ESP], sz);
        vm_fpush(c, &ns, &sp, sz == 4 ? fl : (fl & 0xFFFF), sz);
        vm_fpush(c, &ns, &sp, c->s[VM_CS].sel, sz);
        vm_fpush(c, &ns, &sp, ret_eip, sz);
        if (has_err) vm_fpush(c, &ns, &sp, (uint32_t)err, sz);
        c->sup = 0;
        vm_acc_set(c, sa, sh);
        c->s[VM_SS] = ns; c->r[VM_ESP] = (uint32_t)sp;
        if (v86) {
            c->eflags &= ~VMF_VM;
            vm_seg_null(&c->s[VM_GS], 0); vm_seg_null(&c->s[VM_FS], 0); vm_seg_null(&c->s[VM_DS], 0); vm_seg_null(&c->s[VM_ES], 0);
        }
        vm_cs_set(c, tsel, tlo, thi, taddr, ncpl, off);
    } else {
        uint64_t sp = c->r[VM_ESP];
        vm_seg ss = c->s[VM_SS];
        c->sup = (c->cpl < 3);
        vm_fpush(c, &ss, &sp, sz == 4 ? fl : (fl & 0xFFFF), sz);
        vm_fpush(c, &ss, &sp, c->s[VM_CS].sel, sz);
        vm_fpush(c, &ss, &sp, ret_eip, sz);
        if (has_err) vm_fpush(c, &ss, &sp, (uint32_t)err, sz);
        c->sup = 0;
        c->r[VM_ESP] = (uint32_t)sp;
        vm_cs_set(c, tsel, tlo, thi, taddr, c->cpl, off);
    }
    c->eflags &= ~(VMF_TF | VMF_NT | VMF_RF | VMF_VM);
    if (!(t & 1)) c->eflags &= ~VMF_IF;
}

static void vm_intr_full(vm_cpu* c, int vec, uint64_t ret_eip, int err, int has_err, int soft) {
    if (!vm_pe(c)) vm_intr_real(c, vec, ret_eip);
    else vm_intr_pm(c, vec, ret_eip, err, has_err, soft);
}
#define vm_intr_deliver(c, vec, ret) vm_intr_full(c, vec, ret, 0, 0, 0)
void vm_cpu_int_real(vm_cpu* c, int vec) { vm_intr_real(c, vec, c->eip); }

static uint32_t vm_popf_mask(vm_cpu* c) {
    uint32_t m = 0x00004DD5u;
    if (!vm_pe(c) || c->cpl <= vm_iopl(c)) m |= VMF_IF;
    if (!vm_pe(c) || c->cpl == 0) m |= VMF_IOPL;
    if (c->gen >= 4) m |= VMF_AC;
    if (c->gen >= 5) m |= 0x00200000u;
    return m;
}

/* ================================================================ Spruenge, Rueckspruenge */
static inline void vm_far_set(vm_cpu* c, uint16_t sel, uint64_t eip) {
    if (eip > 0xFFFFu) EXC_GP(c, 0);   /* Real Mode / V86: Grenze des Code-Segments 64 KB */
    vm_segload(c, VM_CS, sel); c->eip = eip;
}
static inline void vm_jmp_near(vm_cpu* c, uint64_t t, int sz) {
    if (c->l64) {
        if (sz == 2) t &= 0xFFFF;
        uint64_t h = t >> 47; if (h != 0 && h != 0x1FFFF) EXC_GP(c, 0);
        c->eip = t; return;
    }
    if (sz == 2) t &= 0xFFFF; else t = (uint32_t)t;
    if (t > c->s[VM_CS].limit) EXC_GP(c, 0);
    c->eip = t;
}

/* JMP/CALL far im geschuetzten Modus (Code-Segment oder Aufruf-Gate) */
static void vm_xfer(vm_cpu* c, uint16_t sel, uint64_t off, int call, int sz) {
    uint32_t lo, hi, top = 0, serr = sel & 0xFFFCu; uint64_t addr;
    int rpl = sel & 3;
    if (!serr) EXC_GP(c, 0);
    if (!vm_desc_read(c, sel, &lo, &hi, &addr)) EXC_GP(c, serr);
    uint8_t acc = (uint8_t)((hi >> 8) & 0xFF); int dpl = (acc >> 5) & 3;
    if (acc & 0x10) {
        if (!(acc & 8)) EXC_GP(c, serr);
        if (acc & 4) { if (dpl > c->cpl) EXC_GP(c, serr); }
        else if (rpl > c->cpl || dpl != c->cpl) EXC_GP(c, serr);
        if (!(acc & 0x80)) EXC_NP(c, serr);
        vm_seg t; vm_seg_fill(&t, sel, lo, hi);
        if (c->lma && t.lng) {
            if (t.big) EXC_GP(c, serr);
            uint64_t h = off >> 47; if (h != 0 && h != 0x1FFFF) EXC_GP(c, 0);
        } else if (off > t.limit) EXC_GP(c, 0);
        if (call) { vm_push(c, c->s[VM_CS].sel, sz); vm_push(c, c->eip, sz); }
        vm_cs_set(c, sel, lo, hi, addr, c->cpl, off);
        return;
    }
    int t = acc & 0x1F;
    if (!c->lma && (t == 0x09 || t == 0x05)) {              /* TSS oder Task-Gate: Aufgabenwechsel */
        if (dpl < c->cpl || dpl < rpl) EXC_GP(c, serr);
        if (!(acc & 0x80)) EXC_NP(c, serr);
        vm_task_switch(c, t == 0x05 ? (uint16_t)(lo >> 16) : sel, call ? 1 : 0);
        return;
    }
    if (c->lma) {                                           /* 64-Bit-Aufruf-Gate (16 Byte) */
        if (t != 0x0C) EXC_GP(c, serr);
        if (dpl < c->cpl || dpl < rpl) EXC_GP(c, serr);
        if (!(acc & 0x80)) EXC_NP(c, serr);
        if (!vm_desc_read16(c, sel, &lo, &hi, &top, &addr, 16)) EXC_GP(c, serr);
        uint16_t tsel = (uint16_t)(lo >> 16);
        uint64_t goff = (lo & 0xFFFFu) | (hi & 0xFFFF0000u) | ((uint64_t)top << 32);
        uint32_t terr = tsel & 0xFFFCu, tlo, thi; uint64_t taddr;
        if (!terr) EXC_GP(c, 0);
        if (!vm_desc_read(c, tsel, &tlo, &thi, &taddr)) EXC_GP(c, terr);
        uint8_t tacc = (uint8_t)((thi >> 8) & 0xFF); int tdpl = (tacc >> 5) & 3, conf = (tacc & 4) != 0;
        if ((tacc & 0x18) != 0x18 || !((thi >> 21) & 1) || ((thi >> 22) & 1)) EXC_GP(c, terr);
        if (tdpl > c->cpl) EXC_GP(c, terr);
        if (!(tacc & 0x80)) EXC_NP(c, terr);
        if (!call) {
            if (conf ? tdpl > c->cpl : tdpl != c->cpl) EXC_GP(c, terr);
            vm_cs_set(c, tsel, tlo, thi, taddr, c->cpl, goff); return;
        }
        if (!conf && tdpl < c->cpl) {
            uint64_t nsp = vm_tss64_ptr(c, 4u + (uint32_t)tdpl * 8) & ~0xFull;
            uint16_t oss = c->s[VM_SS].sel; uint64_t orsp = c->r[VM_ESP], ocs = c->s[VM_CS].sel, oip = c->eip;
            c->sup = (tdpl < 3);
            vm_lw(c, nsp - 8, oss, 8); vm_lw(c, nsp - 16, orsp, 8); vm_lw(c, nsp - 24, ocs, 8); vm_lw(c, nsp - 32, oip, 8);
            c->sup = 0;
            c->r[VM_ESP] = nsp - 32;
            vm_seg_null(&c->s[VM_SS], (uint16_t)tdpl);
            vm_cs_set(c, tsel, tlo, thi, taddr, tdpl, goff);
            return;
        }
        vm_push(c, c->s[VM_CS].sel, 8); vm_push(c, c->eip, 8);
        vm_cs_set(c, tsel, tlo, thi, taddr, c->cpl, goff);
        return;
    }
    if (t != 0x04 && t != 0x0C) EXC_GP(c, serr);
    if (dpl < c->cpl || dpl < rpl) EXC_GP(c, serr);
    if (!(acc & 0x80)) EXC_NP(c, serr);
    int g32 = (t == 0x0C), gsz = g32 ? 4 : 2;
    uint16_t tsel = (uint16_t)(lo >> 16); uint32_t goff = (lo & 0xFFFFu) | (g32 ? (hi & 0xFFFF0000u) : 0u), cnt = hi & 0x1F;
    uint32_t terr = tsel & 0xFFFCu, tlo, thi; uint64_t taddr;
    if (!terr) EXC_GP(c, 0);
    if (!vm_desc_read(c, tsel, &tlo, &thi, &taddr)) EXC_GP(c, terr);
    uint8_t tacc = (uint8_t)((thi >> 8) & 0xFF); int tdpl = (tacc >> 5) & 3, conf = (tacc & 4) != 0;
    if ((tacc & 0x18) != 0x18) EXC_GP(c, terr);
    if (tdpl > c->cpl) EXC_GP(c, terr);
    if (!(tacc & 0x80)) EXC_NP(c, terr);
    vm_seg tseg; vm_seg_fill(&tseg, tsel, tlo, thi);
    if (goff > tseg.limit) EXC_GP(c, 0);
    if (!call) {
        if (conf ? tdpl > c->cpl : tdpl != c->cpl) EXC_GP(c, terr);
        vm_cs_set(c, tsel, tlo, thi, taddr, c->cpl, goff); return;
    }
    if (!conf && tdpl < c->cpl) {
        uint16_t nss; uint32_t nsp, sh; uint64_t sa; vm_seg ns;
        vm_tss_stack(c, tdpl, &nss, &nsp);
        vm_ss_new(c, nss, tdpl, &ns, &sa, &sh);
        uint32_t par[32]; uint64_t oldoff = vm_sp(c);
        for (uint32_t i = 0; i < cnt; i++) par[i] = (uint32_t)vm_rd(c, VM_SS, oldoff + i * (uint32_t)gsz, gsz);
        uint64_t sp = nsp;
        c->sup = (tdpl < 3);
        vm_fpush(c, &ns, &sp, c->s[VM_SS].sel, gsz);
        vm_fpush(c, &ns, &sp, (uint32_t)c->r[VM_ESP], gsz);
        for (uint32_t i = cnt; i > 0; i--) vm_fpush(c, &ns, &sp, par[i - 1], gsz);
        vm_fpush(c, &ns, &sp, c->s[VM_CS].sel, gsz);
        vm_fpush(c, &ns, &sp, c->eip, gsz);
        c->sup = 0;
        vm_acc_set(c, sa, sh);
        c->s[VM_SS] = ns; c->r[VM_ESP] = (uint32_t)sp;
        vm_cs_set(c, tsel, tlo, thi, taddr, tdpl, goff);
        return;
    }
    vm_push(c, c->s[VM_CS].sel, gsz); vm_push(c, c->eip, gsz);
    vm_cs_set(c, tsel, tlo, thi, taddr, c->cpl, goff);
}
static void vm_far_jump(vm_cpu* c, uint16_t sel, uint64_t off) {
    if (!vm_pe(c) || vm_v86(c)) { vm_far_set(c, sel, off); return; }
    vm_xfer(c, sel, off, 0, 0);
}
static void vm_far_call(vm_cpu* c, uint16_t sel, uint64_t off, int sz) {
    if (!vm_pe(c) || vm_v86(c)) {
        if (off > 0xFFFFu) EXC_GP(c, 0);
        vm_push(c, c->s[VM_CS].sel, sz); vm_push(c, c->eip, sz);
        vm_segload(c, VM_CS, sel); c->eip = off; return;
    }
    vm_xfer(c, sel, off, 1, sz);
}
static inline void vm_esp_add(vm_cpu* c, uint64_t n) { vm_set_sp(c, vm_sp(c) + n); }

/* gemeinsamer Teil von RETF und IRET im geschuetzten Modus: prueft das Ziel-CS, wechselt ggf. den Stapel.
   spo = Stapeloffset der Rueckkehr-EIP; pre = Byte bis zum ESP/SS-Paar (nach EIP, CS [, EFLAGS]); n = freizugebende Parameter */
static void vm_ret_pm(vm_cpu* c, int sz, uint64_t spo, uint32_t pre, uint32_t n, uint32_t* eflags_new, int iret) {
    uint64_t eip = vm_rd(c, VM_SS, spo, sz); uint32_t sel = (uint32_t)vm_rd(c, VM_SS, spo + (uint64_t)sz, sz) & 0xFFFF;
    if (sz == 2) eip &= 0xFFFF;
    uint32_t serr = sel & 0xFFFCu, rpl = sel & 3, lo, hi; uint64_t addr;
    if (!serr) EXC_GP(c, 0);
    if ((int)rpl < c->cpl) EXC_GP(c, serr);
    if (!vm_desc_read(c, (uint16_t)sel, &lo, &hi, &addr)) EXC_GP(c, serr);
    uint8_t acc = (uint8_t)((hi >> 8) & 0xFF); uint32_t dpl = (uint32_t)(acc >> 5) & 3;
    if ((acc & 0x18) != 0x18) EXC_GP(c, serr);
    if (acc & 4) { if (dpl > rpl) EXC_GP(c, serr); } else if (dpl != rpl) EXC_GP(c, serr);
    if (!(acc & 0x80)) EXC_NP(c, serr);
    vm_seg t; vm_seg_fill(&t, (uint16_t)sel, lo, hi);
    if (c->lma && t.lng) { if (t.big) EXC_GP(c, serr); }
    else if (eip > t.limit) EXC_GP(c, 0);
    uint32_t fl = c->eflags;
    if (iret) {                       /* Flags nach der Stufe VOR dem Wechsel */
        uint32_t m = 0x00004DD5u;
        if (c->cpl <= vm_iopl(c)) m |= VMF_IF;
        if (c->cpl == 0) m |= VMF_IOPL;
        if (c->gen >= 4) m |= VMF_AC;
        if (c->gen >= 5) m |= 0x00200000u;
        if (sz == 2) m &= 0xFFFF;
        fl = ((fl & ~m) | (*eflags_new & m)) | 2;
    }
    if ((int)rpl > c->cpl) {
        uint64_t o2 = spo + pre + n;
        uint64_t nesp = vm_rd(c, VM_SS, o2, sz); uint32_t nssv = (uint32_t)vm_rd(c, VM_SS, o2 + (uint64_t)sz, sz) & 0xFFFF;
        uint32_t nserr = nssv & 0xFFFCu, slo, shi; uint64_t saddr;
        if (!nserr) {
            if (!(c->lma && t.lng && rpl != 3)) EXC_GP(c, 0);
            vm_acc_set(c, addr, hi);
            vm_seg_fill(&c->s[VM_CS], (uint16_t)sel, lo, hi | 0x100);
            vm_seg_null(&c->s[VM_SS], (uint16_t)nssv);
        } else {
            if (!vm_desc_read(c, (uint16_t)nssv, &slo, &shi, &saddr)) EXC_GP(c, nserr);
            uint8_t sacc = (uint8_t)((shi >> 8) & 0xFF);
            if ((nssv & 3) != rpl || (uint32_t)((sacc >> 5) & 3) != rpl || !(sacc & 0x10) || (sacc & 8) || !(sacc & 2)) EXC_GP(c, nserr);
            if (!(sacc & 0x80)) EXC_SS(c, nserr);
            vm_acc_set(c, saddr, shi);
            vm_seg_fill(&c->s[VM_SS], (uint16_t)nssv, slo, shi | 0x100);
        }
        if (sz == 2) nesp &= 0xFFFF;
        vm_cs_set(c, (uint16_t)sel, lo, hi, addr, (int)rpl, eip);
        if (c->l64) c->r[VM_ESP] = nesp + n;
        else c->r[VM_ESP] = c->s[VM_SS].big ? (uint32_t)(nesp + n) : (nesp & 0xFFFF0000ull) | ((nesp + n) & 0xFFFF);
        vm_segs_pruefen(c, (int)rpl);
    } else {
        vm_esp_add(c, pre + n);
        vm_cs_set(c, (uint16_t)sel, lo, hi, addr, c->cpl, eip);
    }
    c->eflags = fl;
}

static void vm_far_ret(vm_cpu* c, int sz, uint32_t n) {
    if (!vm_pe(c) || vm_v86(c)) {
        uint64_t t = vm_pop(c, sz); uint64_t sel = vm_pop(c, sz);
        vm_far_set(c, (uint16_t)sel, sz == 2 ? (t & 0xFFFF) : t);
        vm_esp_add(c, n);
        return;
    }
    vm_ret_pm(c, sz, vm_sp(c), 2u * (uint32_t)sz, n, 0, 0);
}

/* IRET/IRETD/IRETQ */
static void vm_iret(vm_cpu* c, int sz) {
    if (!vm_pe(c) || vm_v86(c)) {
        if (vm_v86(c) && vm_iopl(c) < 3) EXC_GP(c, 0);
        uint64_t t = vm_pop(c, sz), sel = vm_pop(c, sz), fl = vm_pop(c, sz);
        vm_far_set(c, (uint16_t)sel, sz == 2 ? (t & 0xFFFF) : t);
        uint32_t m = vm_popf_mask(c); if (sz == 2) m &= 0xFFFF;
        c->eflags = ((c->eflags & ~m) | ((uint32_t)fl & m)) | 2;
        return;
    }
    if (c->lma && sz == 8) {                                /* IRETQ: immer RIP, CS, RFLAGS, RSP, SS */
        uint64_t spo = vm_sp(c);
        uint64_t rip = vm_rd(c, VM_SS, spo, 8), rfl = vm_rd(c, VM_SS, spo + 16, 8), rsp = vm_rd(c, VM_SS, spo + 24, 8);
        uint32_t sel = (uint32_t)vm_rd(c, VM_SS, spo + 8, 8) & 0xFFFF, ssv = (uint32_t)vm_rd(c, VM_SS, spo + 32, 8) & 0xFFFF;
        uint32_t serr = sel & 0xFFFCu, rpl = sel & 3, lo, hi; uint64_t addr;
        if (!serr) EXC_GP(c, 0);
        if ((int)rpl < c->cpl) EXC_GP(c, serr);
        if (!vm_desc_read(c, (uint16_t)sel, &lo, &hi, &addr)) EXC_GP(c, serr);
        uint8_t acc = (uint8_t)((hi >> 8) & 0xFF); uint32_t dpl = (uint32_t)(acc >> 5) & 3;
        if ((acc & 0x18) != 0x18) EXC_GP(c, serr);
        if (acc & 4) { if (dpl > rpl) EXC_GP(c, serr); } else if (dpl != rpl) EXC_GP(c, serr);
        if (!(acc & 0x80)) EXC_NP(c, serr);
        int lng = (hi >> 21) & 1;
        if (lng && ((hi >> 22) & 1)) EXC_GP(c, serr);
        if (lng) { uint64_t h = rip >> 47; if (h != 0 && h != 0x1FFFF) EXC_GP(c, 0); }
        uint32_t serr2 = ssv & 0xFFFCu, slo = 0, shi = 0; uint64_t saddr = 0;
        int ssnull = !serr2;
        if (ssnull) { if (!(lng && rpl != 3)) EXC_GP(c, 0); }
        else {
            if (!vm_desc_read(c, (uint16_t)ssv, &slo, &shi, &saddr)) EXC_GP(c, serr2);
            uint8_t sacc = (uint8_t)((shi >> 8) & 0xFF);
            if ((ssv & 3) != rpl || (uint32_t)((sacc >> 5) & 3) != rpl || !(sacc & 0x10) || (sacc & 8) || !(sacc & 2)) EXC_GP(c, serr2);
            if (!(sacc & 0x80)) EXC_SS(c, serr2);
        }
        uint32_t m = 0x00004DD5u | VMF_AC | 0x00200000u;
        if (c->cpl <= vm_iopl(c)) m |= VMF_IF;
        if (c->cpl == 0) m |= VMF_IOPL;
        uint32_t fl = ((c->eflags & ~m) | ((uint32_t)rfl & m)) | 2;
        int oldcpl = c->cpl;
        if (ssnull) vm_seg_null(&c->s[VM_SS], (uint16_t)ssv);
        else { vm_acc_set(c, saddr, shi); vm_seg_fill(&c->s[VM_SS], (uint16_t)ssv, slo, shi | 0x100); }
        vm_cs_set(c, (uint16_t)sel, lo, hi, addr, (int)rpl, rip);
        c->r[VM_ESP] = c->l64 ? rsp : (c->s[VM_SS].big ? (uint32_t)rsp : (c->r[VM_ESP] & ~0xFFFFull) | (rsp & 0xFFFF));
        c->eflags = fl;
        if ((int)rpl > oldcpl) vm_segs_pruefen(c, (int)rpl);
        return;
    }
    if (c->eflags & VMF_NT) {                              /* Ruecksprung zwischen Aufgaben */
        int os = c->sup; c->sup = 1;
        uint16_t back = (uint16_t)vm_lr(c, c->tr.base, 2);
        c->sup = os;
        vm_task_switch(c, back, 2);
        return;
    }
    uint64_t spo = vm_sp(c);
    uint32_t fl = (uint32_t)vm_rd(c, VM_SS, spo + 2u * (uint32_t)sz, sz);
    if (sz == 4 && (fl & VMF_VM) && c->cpl == 0 && !c->lma) {          /* zurueck in den V86-Modus */
        uint64_t eip = vm_rd(c, VM_SS, spo, 4), cs = vm_rd(c, VM_SS, spo + 4, 4);
        uint64_t esp = vm_rd(c, VM_SS, spo + 12, 4), ss = vm_rd(c, VM_SS, spo + 16, 4);
        uint64_t es = vm_rd(c, VM_SS, spo + 20, 4), ds = vm_rd(c, VM_SS, spo + 24, 4);
        uint64_t fs = vm_rd(c, VM_SS, spo + 28, 4), gs = vm_rd(c, VM_SS, spo + 32, 4);
        c->eflags = (fl & (0x00077FD5u | (c->gen >= 5 ? 0x00200000u : 0u))) | 2 | VMF_VM;
        vm_segload(c, VM_ES, (uint16_t)es); vm_segload(c, VM_DS, (uint16_t)ds);
        vm_segload(c, VM_FS, (uint16_t)fs); vm_segload(c, VM_GS, (uint16_t)gs);
        vm_segload(c, VM_SS, (uint16_t)ss);
        vm_segload(c, VM_CS, (uint16_t)cs);
        c->r[VM_ESP] = (uint32_t)esp; c->eip = eip & 0xFFFF; c->cpl = 3;
        return;
    }
    vm_ret_pm(c, sz, spo, 3u * (uint32_t)sz, 0, &fl, 1);
}

/* ================================================================ E/A-Berechtigung */
static void vm_io_chk(vm_cpu* c, uint32_t port, int sz) {
    if (!vm_pe(c)) return;
    if (!vm_v86(c) && c->cpl <= vm_iopl(c)) return;
    if ((c->tr.acc & 0x8D) != 0x89 || c->tr.limit < 0x67) EXC_GP(c, 0);
    int os = c->sup; c->sup = 1;
    uint32_t o = (uint32_t)vm_lr(c, c->tr.base + 0x66, 2), byte = o + (port >> 3);
    if (byte + 1 > c->tr.limit) { c->sup = os; EXC_GP(c, 0); }
    uint32_t w = (uint32_t)vm_lr(c, c->tr.base + byte, 2);
    c->sup = os;
    if (w & (((1u << sz) - 1u) << (port & 7))) EXC_GP(c, 0);
}
static inline void vm_if_chk(vm_cpu* c) {       /* CLI/STI */
    if (vm_pe(c) && (vm_v86(c) ? vm_iopl(c) < 3 : c->cpl > vm_iopl(c))) EXC_GP(c, 0);
}

/* ================================================================ Systembefehle */
static void vm_cpu_zf(vm_cpu* c, int on) { c->eflags = (c->eflags & ~VMF_ZF) | (on ? VMF_ZF : 0u); }

static uint64_t* vm_msr(vm_cpu* c, uint32_t idx, int create) {
    for (int i = 0; i < c->msr_n; i++) if (c->msr_i[i] == idx) return &c->msr_v[i];
    if (!create || c->msr_n >= 24) return 0;
    c->msr_i[c->msr_n] = idx; c->msr_v[c->msr_n] = 0;
    return &c->msr_v[c->msr_n++];
}
static int vm_msr_ok(uint32_t idx) {
    switch (idx) {
    case 0x10: case 0x1B: case 0x3A: case 0x8B: case 0xFE: case 0x174: case 0x175: case 0x176: case 0x179: case 0x17A: case 0x17B:
    case 0x17: case 0x1A0: case 0xC0000103u: case 0x1D9: case 0x277: case 0x2FF: case 0xC0000080u: case 0xC0000081u: case 0xC0000082u: case 0xC0000083u: case 0xC0000084u:
    case 0xC0000100u: case 0xC0000101u: case 0xC0000102u:
        return 1;
    default: return (idx >= 0x200 && idx <= 0x20F) || (idx >= 0x250 && idx <= 0x259) || (idx >= 0x268 && idx <= 0x26F);
    }
}
static uint64_t vm_rdmsr(vm_cpu* c, uint32_t idx) {
    if (!vm_msr_ok(idx)) EXC_GP(c, 0);
    switch (idx) {
    case 0x10: { uint64_t* p = vm_msr(c, idx, 0); return c->tsc + (p ? *p : 0); }
    case 0x1A0: { uint64_t* p = vm_msr(c, idx, 0); return p ? *p : 1; }
    case 0x1B: { uint64_t* p = vm_msr(c, idx, 0); return p ? *p : 0xFEE00900ull; }
    case 0x174: return c->sysenter_cs;
    case 0x175: return c->sysenter_esp;
    case 0x176: return c->sysenter_eip;
    case 0xC0000080u: return c->efer;
    case 0xC0000081u: return c->star;
    case 0xC0000082u: return c->lstar;
    case 0xC0000083u: return c->cstar;
    case 0xC0000084u: return c->sfmask;
    case 0xC0000100u: return c->s[VM_FS].base;
    case 0xC0000101u: return c->s[VM_GS].base;
    case 0xC0000102u: return c->kgsbase;
    default: { uint64_t* p = vm_msr(c, idx, 0); return p ? *p : 0; }
    }
}
static void vm_wrmsr(vm_cpu* c, uint32_t idx, uint64_t v) {
    if (!vm_msr_ok(idx)) EXC_GP(c, 0);
    switch (idx) {
    case 0x10: { uint64_t* p = vm_msr(c, idx, 1); if (p) *p = v - c->tsc; return; }
    case 0x174: c->sysenter_cs = v & 0xFFFF; return;
    case 0x175: c->sysenter_esp = v; return;
    case 0x176: c->sysenter_eip = v; return;
    case 0xC0000080u: {
        uint64_t keep = c->efer & VM_EFER_LMA;
        if ((c->efer ^ v) & VM_EFER_LME) { if (vm_pg(c)) EXC_GP(c, 0); }
        c->efer = (v & (VM_EFER_SCE | VM_EFER_LME | VM_EFER_NXE)) | keep;
        vm_tlb_flush(c); return; }
    case 0xC0000081u: c->star = v; return;
    case 0xC0000082u: c->lstar = v; return;
    case 0xC0000083u: c->cstar = v; return;
    case 0xC0000084u: c->sfmask = v; return;
    case 0xC0000100u: c->s[VM_FS].base = v; return;
    case 0xC0000101u: c->s[VM_GS].base = v; return;
    case 0xC0000102u: c->kgsbase = v; return;
    default: { uint64_t* p = vm_msr(c, idx, 1); if (p) *p = v; return; }
    }
}

/* MOV nach CR0 mit Moduswechsel (Long Mode wird aktiv, wenn PG und LME zusammenkommen) */
static void vm_set_cr0(vm_cpu* c, uint64_t v) {
    if ((v & 0x80000000u) && !(v & 1)) EXC_GP(c, 0);
    uint64_t old = c->cr0;
    v &= (c->gen >= 4 ? 0xE005003Full : 0x8000000Full);
    if ((v & 0x80000000u) && !(old & 0x80000000u) && (c->efer & VM_EFER_LME)) {
        if (!(c->cr4 & 0x20)) EXC_GP(c, 0);
        c->efer |= VM_EFER_LMA; c->lma = 1;
    } else if (!(v & 0x80000000u) && (old & 0x80000000u) && c->lma) {
        if (c->l64) EXC_GP(c, 0);
        c->efer &= ~VM_EFER_LMA; c->lma = 0;
    }
    c->cr0 = v;
    vm_mode(c);
    if ((old ^ v) & 0x80010001u) vm_tlb_flush(c);
}

static void vm_arpl(vm_cpu* c) {
    if (!vm_pe(c) || vm_v86(c)) EXC_UD(c);
    vm_ea e; vm_modrm(c, &e);
    uint64_t d = vm_ea_get(c, &e, 2), s = vm_getreg(c, e.reg, 2);
    if ((d & 3) < (s & 3)) { vm_ea_put(c, &e, (d & ~3ull) | (s & 3), 2); vm_cpu_zf(c, 1); } else vm_cpu_zf(c, 0);
}

/* Berechtigungspruefung fuer LAR/LSL/VERR/VERW: 1 = darf angesehen werden */
static int vm_sel_ok(vm_cpu* c, uint16_t sel, uint32_t* lo, uint32_t* hi, uint64_t* addr) {
    if (!(sel & 0xFFFC)) return 0;
    if (!vm_desc_read(c, sel, lo, hi, addr)) return 0;
    uint8_t acc = (uint8_t)((*hi >> 8) & 0xFF); int dpl = (acc >> 5) & 3, rpl = sel & 3;
    if (!(acc & 0x10) || !((acc & 8) && (acc & 4))) {
        int eff = rpl > c->cpl ? rpl : c->cpl;
        if (dpl < eff) return 0;
    }
    return 1;
}
