/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer userlib/vmcpu.h gegen SingleStepTests/80386 (v1_ex_real_mode), Textformat aus moo2txt.py */
#define VMCPU_IMPL
#include "vmcpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAMSZ 0x120000u
static uint8_t ram[RAMSZ];

static const char* RN[] = {"cr0","cr3","eax","ebx","ecx","edx","esi","edi","ebp","esp","cs","ds","es","fs","gs","ss","eip","eflags","dr6","dr7"};
typedef struct { int n; char key[24][8]; uint32_t val[24]; } regs_t;
typedef struct { uint32_t a; uint8_t v; } rb_t;

static int parse_regs(char* line, regs_t* r) {
    r->n = 0; char* p = strtok(line + 1, " \n");
    while (p) { char* e = strchr(p, '='); if (e) { *e = 0; strcpy(r->key[r->n], p); r->val[r->n++] = (uint32_t)strtoull(e + 1, 0, 10); } p = strtok(0, " \n"); }
    return r->n;
}
static int parse_ram(char* line, rb_t* b, int max) {
    int n = 0; char* p = strtok(line + 1, " \n");
    while (p && n < max) { char* e = strchr(p, ':'); if (e) { b[n].a = (uint32_t)strtoul(p, 0, 10); b[n].v = (uint8_t)strtoul(e + 1, 0, 10); n++; } p = strtok(0, " \n"); }
    return n;
}
static int regok(const char* k) {
    static const char* g[] = {"eax","ecx","edx","ebx","esp","ebp","esi","edi","eip","eflags","cr0","cr3","dr6","dr7"};
    for (int i = 0; i < 14; i++) if (!strcmp(k, g[i])) return 1;
    return 0;
}
static uint32_t rget(vm_cpu* c, const char* k) {
    static const char* g[] = {"eax","ecx","edx","ebx","esp","ebp","esi","edi"};
    for (int i = 0; i < 8; i++) if (!strcmp(k, g[i])) return (uint32_t)c->r[i];
    if (!strcmp(k, "eip")) return (uint32_t)c->eip;
    if (!strcmp(k, "eflags")) return c->eflags;
    if (!strcmp(k, "cr0")) return (uint32_t)c->cr0;
    if (!strcmp(k, "cr3")) return (uint32_t)c->cr3;
    if (!strcmp(k, "dr6")) return (uint32_t)c->dr[6];
    if (!strcmp(k, "dr7")) return (uint32_t)c->dr[7];
    return 0;
}
static void rset(vm_cpu* c, const char* k, uint32_t v) {
    static const char* g[] = {"eax","ecx","edx","ebx","esp","ebp","esi","edi"};
    for (int i = 0; i < 8; i++) if (!strcmp(k, g[i])) { c->r[i] = v; return; }
    if (!strcmp(k, "eip")) c->eip = v;
    else if (!strcmp(k, "eflags")) c->eflags = v;
    else if (!strcmp(k, "cr0")) c->cr0 = v;
    else if (!strcmp(k, "cr3")) c->cr3 = v;
    else if (!strcmp(k, "dr6")) c->dr[6] = v;
    else if (!strcmp(k, "dr7")) c->dr[7] = v;
}
static int segidx(const char* k) {
    if (!strcmp(k, "es")) return VM_ES; if (!strcmp(k, "cs")) return VM_CS; if (!strcmp(k, "ss")) return VM_SS;
    if (!strcmp(k, "ds")) return VM_DS; if (!strcmp(k, "fs")) return VM_FS; if (!strcmp(k, "gs")) return VM_GS;
    return -1;
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: vmcpu_test file.txt [flagmask-hex] [-v]\n"); return 2; }
    uint32_t fmask = 0x00000FD5u | 0x4000u | 0x3000u;   /* CF PF AF ZF SF TF IF DF OF IOPL NT */
    fmask = 0xFFFFFFFFu;
    if (argc > 2 && argv[2][0] != '-') fmask = (uint32_t)strtoul(argv[2], 0, 16);
    int verbose = argc > 3 || (argc > 2 && !strcmp(argv[2], "-v"));
    FILE* f = fopen(argv[1], "r"); if (!f) { perror("open"); return 2; }
    static char line[200000]; static rb_t iram[20000], fram[20000];
    static vm_cpu c;
    int total = 0, bad = 0, badreg = 0, badfl = 0, badram = 0, shown = 0; uint32_t flagdiff = 0;
    char name[256] = "";
    regs_t ir, fr; int ni = 0, nf = 0; int hasx = 0; uint32_t xnum = 0, xfa = 0;
    uint8_t bytes[32]; int nb = 0; (void)bytes; (void)nb;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == 'N') { sscanf(line, "N %*d %255s", name); hasx = 0; ni = nf = 0; ir.n = fr.n = 0; }
        else if (line[0] == 'B') { }
        else if (line[0] == 'I') parse_regs(line, &ir);
        else if (line[0] == 'R') ni = parse_ram(line, iram, 20000);
        else if (line[0] == 'F') parse_regs(line, &fr);
        else if (line[0] == 'G') nf = parse_ram(line, fram, 20000);
        else if (line[0] == 'X') sscanf(line, "X %u %u", &xnum, &xfa), hasx = 1;
        else if (line[0] == 'E') {
            total++;
            memset(ram, 0, RAMSZ);
            memset(&c, 0, sizeof c);
            c.gen = 3; vm_cpu_reset(&c);
            c.ram = ram; c.ram_size = RAMSZ; c.a20 = 1; c.phys_mask = 0xFFFFFFFFu; c.mmio_lo = c.mmio_hi = 0;
            for (int i = 0; i < ir.n; i++) {
                int s = segidx(ir.key[i]);
                if (s >= 0) { c.s[s].sel = (uint16_t)ir.val[i]; c.s[s].base = ir.val[i] << 4; c.s[s].limit = 0xFFFF; c.s[s].big = 0; c.s[s].acc = s == VM_CS ? 0x9B : 0x93; }
                else if (regok(ir.key[i])) rset(&c, ir.key[i], ir.val[i]);
            }
            for (int i = 0; i < ni; i++) if (iram[i].a < RAMSZ) ram[iram[i].a] = iram[i].v;
            c.idt_base = 0; c.idt_limit = 0x3FF;
            vm_cpu_schritt(&c);
            if (!c.halted && c.eip > c.s[VM_CS].limit) { vm_cpu_schritt(&c); }   /* HALT hinter der Grenze: Fetch-Ausnahme */
            if (!c.halted) c.eip += 1;
            /* Vergleich */
            int rm = 0, fm = 0, mm = 0; uint32_t fd = 0;
            for (int i = 0; i < fr.n; i++) {
                int s = segidx(fr.key[i]);
                if (s >= 0) { if (c.s[s].sel != (uint16_t)fr.val[i]) rm = 1; continue; }
                if (!regok(fr.key[i])) continue; uint32_t pv = rget(&c, fr.key[i]); uint32_t* p = &pv;
                if (!strcmp(fr.key[i], "eflags")) { uint32_t d = (*p ^ fr.val[i]); if (d & fmask) { fm = 1; fd |= d & fmask; } }
                else if (!strcmp(fr.key[i], "cr0") || !strcmp(fr.key[i], "dr6") || !strcmp(fr.key[i], "dr7") || !strcmp(fr.key[i], "cr3")) continue;
                else if (*p != fr.val[i]) rm = 1;
            }
            /* nicht angegebene Register muessen unveraendert sein */
            for (int i = 0; i < ir.n; i++) {
                int found = 0; for (int j = 0; j < fr.n; j++) if (!strcmp(fr.key[j], ir.key[i])) found = 1;
                if (found) continue;
                int s = segidx(ir.key[i]);
                if (s >= 0) { if (c.s[s].sel != (uint16_t)ir.val[i]) rm = 1; continue; }
                if (!strcmp(ir.key[i], "cr0") || !strcmp(ir.key[i], "dr6") || !strcmp(ir.key[i], "dr7") || !strcmp(ir.key[i], "cr3")) continue;
                if (!regok(ir.key[i])) continue; uint32_t pv = rget(&c, ir.key[i]); uint32_t* p = &pv;
                if (!strcmp(ir.key[i], "eflags")) { if ((*p ^ ir.val[i]) & fmask) { fm = 1; fd |= (*p ^ ir.val[i]) & fmask; } }
                else if (*p != ir.val[i]) rm = 1;
            }
            for (int i = 0; i < nf; i++) {
                uint32_t a = fram[i].a; if (a >= RAMSZ) continue;
                if (ram[a] != fram[i].v) {
                    if (hasx && (a == xfa || a == xfa + 1) && ((a == xfa ? ram[a] ^ fram[i].v : (ram[a] ^ fram[i].v) << 8) & ~fmask) == 0 ) continue;
                    if (hasx && (a == xfa || a == xfa + 1)) { uint32_t d = a == xfa ? (ram[a] ^ fram[i].v) : ((ram[a] ^ fram[i].v) << 8); if (d & fmask) { fm = 1; fd |= d & fmask; } continue; }
                    mm = 1;
                }
            }
            /* ungewollte Schreibzugriffe: alles, was weder im Anfangs- noch Endzustand steht, muss 0 sein */
            if (!mm) {
                static uint8_t chk[RAMSZ]; memset(chk, 0, RAMSZ);
                for (int i = 0; i < ni; i++) if (iram[i].a < RAMSZ) chk[iram[i].a] = 1;
                for (int i = 0; i < nf; i++) if (fram[i].a < RAMSZ) chk[fram[i].a] = 1;
                for (uint32_t a = 0; a < RAMSZ; a++) if (!chk[a] && ram[a]) { mm = 1; if (verbose && shown < 10) printf("  stray write @%x=%02x\n", a, ram[a]); break; }
            }
            if (rm || fm || mm) {
                bad++; if (rm) badreg++; if (fm) badfl++; if (mm) badram++; flagdiff |= fd;
                if (verbose && shown < 10) {
                    shown++;
                    printf("FAIL %s%s%s%s fd=%x exc=%d\n", name, rm ? " [reg]" : "", fm ? " [flags]" : "", mm ? " [ram]" : "", fd, hasx ? (int)xnum : -1);
                    for (int i = 0; i < fr.n; i++) { int ok = regok(fr.key[i]); int s = segidx(fr.key[i]);
                        uint32_t have = s >= 0 ? c.s[s].sel : (ok ? rget(&c, fr.key[i]) : 0);
                        if ((s >= 0 || ok) && have != fr.val[i]) printf("   %s want %08x have %08x\n", fr.key[i], fr.val[i], have); }
                    for (int i = 0; i < nf; i++) if (fram[i].a < RAMSZ && ram[fram[i].a] != fram[i].v) printf("   ram[%x] want %02x have %02x\n", fram[i].a, fram[i].v, ram[fram[i].a]);
                }
            }
        }
    }
    printf("%s: %d tests, %d bad (reg %d, flags %d [diff %x], ram %d)\n", argv[1], total, bad, badreg, badfl, flagdiff, badram);
    return bad ? 1 : 0;
}
