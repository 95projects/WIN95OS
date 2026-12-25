/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "smp.h"
#include "paket.h"
#include "rechte.h"
#include "elf.h"
#include "linux_abi.h"
#include "richtlinien.h"
#include "idt.h"
#include "gdt.h"
#include "vfs.h"
#include "task.h"
#include "userspace.h"
#include "pmm.h"
#include "heap.h"
#include "string.h"
#include "console.h"
#include "../include/boot_info.h"
#include "programme.h"

#define ELF_FENSTER_ANFANG 0x400000ULL
#define ELF_FENSTER_ENDE   0x600000ULL

/* Extern: BootInfo-Pointer (wird in kernel.c gesetzt) — fuer den
 * Abgesicherten/Offline-Modus-Check unten (Bootmanager-Schritt 5). */
extern struct boot_info* global_boot_info;

/*
 * ELF64 Loader
 *
 * 1. Datei öffnen und Header lesen
 * 2. Header validieren (Magic, Typ, Architektur)
 * 3. Neuen Adressraum erstellen
 * 4. PT_LOAD Segmente laden und mappen
 * 5. User-Stack einrichten
 * 6. Task erstellen die zum Entry Point springt
 */

int elf_validate(const struct elf64_header* hdr) {
    /* Magic Number prüfen */
    if (hdr->e_ident[0] != 0x7F ||
        hdr->e_ident[1] != 'E' ||
        hdr->e_ident[2] != 'L' ||
        hdr->e_ident[3] != 'F') {
        return -1;  /* Keine ELF-Datei */
    }

    /* 64-Bit? */
    if (hdr->e_ident[4] != 2) return -2;  /* Nicht 64-Bit */

    /* Little Endian? */
    if (hdr->e_ident[5] != 1) return -3;

    /* Executable? */
    if (hdr->e_type != ET_EXEC) return -4;

    /* x86_64? */
    if (hdr->e_machine != EM_X86_64) return -5;

    /* Hat Program Headers? */
    if (hdr->e_phnum == 0) return -6;

    return 0;
}

/* Trampoline: wird in der neuen Task aufgerufen, springt nach Ring 3 */
struct elf_start_info {
    uint64_t entry;
    uint64_t user_stack;
    uint64_t pml4;
    int ist_linux;
};

static uint64_t start_fs[TASK_MAX];
static uint64_t start_tls32[TASK_MAX][3];
static uint16_t start_gs32[TASK_MAX];
uint64_t elf_start_tls32[3]; uint16_t elf_start_gs32 = 0; int elf_start_tls32_ok = 0;   /* TLS-Deskriptoren fuer den naechsten 32-Bit-Thread/-fork */
static struct interrupt_frame* start_regs[TASK_MAX];   /* fork: vollstaendiger Registersatz des Kindes */
struct interrupt_frame* elf_start_regs = 0;
static struct elf_start_info start_infos[TASK_MAX];   /* je Task — eine gemeinsame Variable ueberschrieben sich bei zwei fast gleichzeitigen Starts (SMP) */

/* 0 = automatisch (SMP, Standard), 1 = alle Programme auf dem BSP. */
int elf_kern_modus = 0;

static void elf_trampoline(void) {
    /*
     * Wir sind in Ring 0 (Kernel-Task).
     * Jetzt wechseln wir nach Ring 3 über IRETQ.
     *
     * Stack-Layout für IRETQ:
     *   SS     (User Data Segment | RPL 3)
     *   RSP    (User-Stack-Pointer)
     *   RFLAGS (IF=1)
     *   CS     (User Code Segment | RPL 3)
     *   RIP    (Entry Point der ELF)
     */

    struct elf_start_info start_info = start_infos[task_current_id()];
    uint64_t entry = start_info.entry;
    /* -8: wie nach einem 'call' (ABI: beim Funktionseintritt ist rsp = 8 mod 16).
     * Ohne das sind Stack-Variablen von SSE-Code (movaps) um 8 verschoben -> #GP. */
    uint64_t user_rsp = start_info.ist_linux ? start_info.user_stack : start_info.user_stack - 8;   /* Linux: rsp zeigt exakt auf argc */

    /*
     * Kernel-Stack fuer Ring-0-Uebergaenge eintragen — MUSS vor
     * dem Sprung nach Ring 3 geschehen.
     *
     * Sobald wir in Ring 3 sind, holt sich die CPU bei jedem
     * Interrupt den Stack aus TSS.RSP0. Steht dort eine Null,
     * ist beim ersten Timer-Tick Schluss.
     */
    struct task* selbst = task_current();
    if (selbst && selbst->kernel_stack) {
        gdt_set_kernel_stack_fuer_kern(smp_eigener_kern_index(), selbst->kernel_stack);   /* DIESER Kern — nicht Kern 0 (ueberschrieb sonst die RSP0 des BSP) */
        selbst->cr3 = start_info.pml4;   /* fuer spaetere Wechsel merken */
    }
    if (start_info.ist_linux && selbst && start_fs[task_current_id()]) {
        selbst->fs_base = start_fs[task_current_id()];
    }

    /* Adressraum wechseln */
    __asm__ volatile("mov %0, %%cr3" : : "r"(start_info.pml4) : "memory");

    extern int linux_proz_ist32(void* g);
    int i32 = start_info.ist_linux && selbst && linux_proz_ist32(selbst->linux_proz);
    if (i32) {
        extern void gdt_tls32_laden(int, const uint64_t*);
        selbst->ist32 = 1;
        for (int q = 0; q < 3; q++) selbst->tls32_desc[q] = start_tls32[task_current_id()][q];
        selbst->tls32_gs = start_gs32[task_current_id()];
        gdt_tls32_laden(smp_eigener_kern_index(), selbst->tls32_desc);
    }
    volatile uint16_t gsel16 = i32 ? selbst->tls32_gs : 0;
    if (i32 && start_regs[task_current_id()]) {
        /* 32-Bit-fork-Kind */
        struct interrupt_frame fr = *start_regs[task_current_id()];
        kfree(start_regs[task_current_id()]); start_regs[task_current_id()] = 0;
        __asm__ volatile(
            "cli\n"
            "mov $0x43, %%ax\n mov %%ax, %%ds\n mov %%ax, %%es\n mov %%ax, %%fs\n mov %%ax, %%gs\n"
            "mov %[gsel], %%gs\n"
            "mov %[rahmen], %%rsp\n"
            "pop %%r15\n pop %%r14\n pop %%r13\n pop %%r12\n pop %%r11\n pop %%r10\n pop %%r9\n pop %%r8\n"
            "pop %%rbp\n pop %%rdi\n pop %%rsi\n pop %%rdx\n pop %%rcx\n pop %%rbx\n pop %%rax\n"
            "add $16, %%rsp\n"
            "iretq\n"
            : : [rahmen] "r"(&fr), [gsel] "m"(gsel16) : "rax", "memory");
    }
    {
        extern int windows_proz_ist32(void* w); extern uint64_t windows_thread_teb_deskriptor(void* w, uint64_t gs);
        if (selbst && selbst->win_proz && windows_proz_ist32(selbst->win_proz)) {
            /* 32-Bit-Windows (PE32): Kompatibilitaetsmodus, FS = 32-Bit-TEB (GDT-Eintrag 9, Selektor 0x4B) */
            extern void gdt_tls32_laden(int, const uint64_t*);
            selbst->win32 = 1;
            selbst->tls32_desc[0] = windows_thread_teb_deskriptor(selbst->win_proz, selbst->gs_base); selbst->tls32_desc[1] = 0; selbst->tls32_desc[2] = 0;
            gdt_tls32_laden(smp_eigener_kern_index(), selbst->tls32_desc);
            __asm__ volatile(
                "cli\n"
                "mov $0x43, %%ax\n mov %%ax, %%ds\n mov %%ax, %%es\n mov %%ax, %%gs\n mov $0x4B, %%ax\n mov %%ax, %%fs\n"
                "push $0x43\n push %%rdi\n push $0x202\n push $0x3B\n push %%rsi\n"
                "xor %%eax, %%eax\n xor %%ebx, %%ebx\n xor %%ecx, %%ecx\n xor %%edx, %%edx\n"
                "xor %%edi, %%edi\n xor %%esi, %%esi\n xor %%ebp, %%ebp\n"
                "xor %%r8d, %%r8d\n xor %%r9d, %%r9d\n xor %%r10d, %%r10d\n xor %%r11d, %%r11d\n"
                "xor %%r12d, %%r12d\n xor %%r13d, %%r13d\n xor %%r14d, %%r14d\n xor %%r15d, %%r15d\n"
                "iretq\n"
                : : "D"(start_info.user_stack), "S"(entry) : "rax", "rbx", "rcx", "rdx", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "memory");
        }
    }
    if (i32) {
        /* 32-Bit-Linux: Kompatibilitaetsmodus (CS 0x3B = 32-Bit-Code, SS/DS 0x43) */
        __asm__ volatile(
            "mov $0x43, %%ax\n mov %%ax, %%ds\n mov %%ax, %%es\n mov %%ax, %%fs\n mov %%ax, %%gs\n"
            "mov %[gsel], %%gs\n"
            "push $0x43\n push %%rdi\n push $0x202\n push $0x3B\n push %%rsi\n"
            "xor %%eax, %%eax\n xor %%ebx, %%ebx\n xor %%ecx, %%ecx\n xor %%edx, %%edx\n"
            "xor %%edi, %%edi\n xor %%esi, %%esi\n xor %%ebp, %%ebp\n"
            "xor %%r8d, %%r8d\n xor %%r9d, %%r9d\n xor %%r10d, %%r10d\n xor %%r11d, %%r11d\n"
            "xor %%r12d, %%r12d\n xor %%r13d, %%r13d\n xor %%r14d, %%r14d\n xor %%r15d, %%r15d\n"
            "iretq\n"
            : : "D"(user_rsp), "S"(entry), [gsel] "m"(gsel16) : "rax", "rbx", "rcx", "rdx", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "memory");
    }

    if (start_info.ist_linux && start_regs[task_current_id()]) {
        /* fork-Kind: alle Register wie im Elternprozess (rax = 0), Ruecksprung ueber einen nachgebauten Interrupt-Rahmen */
        struct interrupt_frame fr = *start_regs[task_current_id()];
        kfree(start_regs[task_current_id()]); start_regs[task_current_id()] = 0;
        uint32_t flo = (uint32_t)(selbst ? selbst->fs_base : 0), fhi = (uint32_t)((selbst ? selbst->fs_base : 0) >> 32);
        __asm__ volatile(
            "cli\n"
            "mov $0x23, %%ax\n mov %%ax, %%ds\n mov %%ax, %%es\n mov %%ax, %%fs\n mov %%ax, %%gs\n"
            "mov %[lo], %%eax\n mov %[hi], %%edx\n mov $0xC0000100, %%ecx\n wrmsr\n"
            "mov %[rahmen], %%rsp\n"
            "pop %%r15\n pop %%r14\n pop %%r13\n pop %%r12\n pop %%r11\n pop %%r10\n pop %%r9\n pop %%r8\n"
            "pop %%rbp\n pop %%rdi\n pop %%rsi\n pop %%rdx\n pop %%rcx\n pop %%rbx\n pop %%rax\n"
            "add $16, %%rsp\n"
            "iretq\n"
            : : [rahmen] "r"(&fr), [lo] "m"(flo), [hi] "m"(fhi) : "rax", "rcx", "rdx", "memory");
    }

    /* User Data Segment = 0x20 | 3 = 0x23 */
    /* User Code Segment = 0x18 | 3 = 0x1B */
    /* ACHTUNG: GDT-Reihenfolge muss stimmen!
     * In unserer GDT: Index 3 = User Code (0x18), Index 4 = User Data (0x20)
     * Für IRET: CS = 0x18 | 3 = 0x1B, SS = 0x20 | 3 = 0x23 */

    uint32_t fs_lo = (uint32_t)(selbst ? selbst->fs_base : 0), fs_hi = (uint32_t)((selbst ? selbst->fs_base : 0) >> 32);
    uint32_t gs_lo = (uint32_t)(selbst ? selbst->gs_base : 0), gs_hi = (uint32_t)((selbst ? selbst->gs_base : 0) >> 32);
    __asm__ volatile(
        "mov $0x23, %%ax\n"    /* User Data Segment */
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        "mov %[lo], %%eax\n mov %[hi], %%edx\n mov $0xC0000100, %%ecx\n wrmsr\n"   /* FS-Basis NACH dem Laden der Segmentregister (das setzt sie auf 0) */
        "mov %[glo], %%eax\n mov %[ghi], %%edx\n mov $0xC0000101, %%ecx\n wrmsr\n"   /* GS-Basis (Windows-TEB) */

        "push $0x23\n"         /* SS */
        "push %%rdi\n"        /* RSP */
        "push $0x202\n"       /* RFLAGS (IF=1) */
        "push $0x1B\n"        /* CS (User Code | RPL 3) */
        "push %%rsi\n"        /* RIP (Entry Point) */
        /* Alle Register nullen (wie der Linux-Kernel beim exec): rdx wird von glibc als atexit-Funktion (rtld_fini) gelesen -
         * ein Kernel-Restwert dort stuerzte jedes Linux-Programm beim Beenden ab. */
        "xor %%eax, %%eax\n xor %%ebx, %%ebx\n xor %%ecx, %%ecx\n xor %%edx, %%edx\n"
        "xor %%edi, %%edi\n xor %%esi, %%esi\n xor %%ebp, %%ebp\n"
        "xor %%r8d, %%r8d\n xor %%r9d, %%r9d\n xor %%r10d, %%r10d\n xor %%r11d, %%r11d\n"
        "xor %%r12d, %%r12d\n xor %%r13d, %%r13d\n xor %%r14d, %%r14d\n xor %%r15d, %%r15d\n"
        "iretq\n"
        :
        : "D"(user_rsp), "S"(entry), [lo] "m"(fs_lo), [hi] "m"(fs_hi), [glo] "m"(gs_lo), [ghi] "m"(gs_hi)
        : "rax", "rbx", "rcx", "rdx", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "memory"
    );

    /* Sollte nie hierher kommen */
    while (1) __asm__ volatile("hlt");
}

int elf_task_starten_pin = -9;   /* Linux-Threads: Kern des Prozesses (-9 = Vorgabe) */
int      elf_start_geteilt = 0;  /* naechste Task teilt den Adressraum (Windows-Thread): bei Fehler nicht freigeben */
void*    elf_start_win = 0;      /* Windows-Prozess fuer die naechste Task (windows_abi.c) */
uint64_t elf_start_gs = 0;       /* GS-Basis (TEB) dafuer */
uint64_t elf_start_fs = 0;       /* FS-Basis (TLS) fuer den naechsten Linux-Thread */
static char start_args[TASK_MAX][264];
static const char* naechstes_arg = 0;
const char* w_cmd_roh = 0;   /* Kommandozeile fuer das naechste Windows-Programm (Shell: run <datei> <argumente>) */
static char prog_pfade[TASK_MAX][264];

/* ───── Rechte installierter Programme (siehe rechte.h) ───── */
struct task_rechte { uint8_t aktiv; uint32_t maske; char ordner[100]; char daten[72]; char arg[264]; };
static struct task_rechte g_rechte[TASK_MAX];

int elf_recht_hat(int task_id, unsigned recht) {
    if (task_id < 0 || task_id >= TASK_MAX) return 1;                /* Kernel-Aufruf ohne Programm */
    if (!g_rechte[task_id].aktiv) return 1;
    return (g_rechte[task_id].maske & recht) != 0;
}

int elf_eingeschraenkt(int task_id) {
    if (task_id < 0 || task_id >= TASK_MAX) return 0;
    return g_rechte[task_id].aktiv != 0;
}

/* Pfad pruefen: ohne "C:", mit '\\' beginnend, kein '/', kein ".." */
static int rpfad_norm(const char* in, char* out, int max) {
    if ((in[0] == 'C' || in[0] == 'c') && in[1] == ':') in += 2;
    if (in[0] != '\\') return 0;
    int n = 0;
    for (; in[n]; n++) {
        if (n >= max - 1 || in[n] == '/') return 0;
        out[n] = in[n];
    }
    out[n] = 0;
    for (int i = 0; i + 1 < n; i++)
        if (out[i] == '.' && out[i + 1] == '.' && (i == 0 || out[i - 1] == '\\') && (i + 2 >= n || out[i + 2] == '\\')) return 0;
    return 1;
}
static int rpfad_unter(const char* pfad, const char* wurzel) {
    int i = 0;
    for (; wurzel[i]; i++) {
        char a = pfad[i], b = wurzel[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (b >= 'a' && b <= 'z') b = (char)(b - 32);
        if (a != b) return 0;
    }
    return pfad[i] == 0 || pfad[i] == '\\';
}
static int rpfad_gleich(const char* a, const char* b) {
    while (*a && *b) {
        char x = *a++, y = *b++;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return 0;
    }
    return *a == *b;
}
int elf_pfad_erlaubt(int task_id, const char* pfad) {
    if (task_id < 0 || task_id >= TASK_MAX) return 1;
    struct task_rechte* r = &g_rechte[task_id];
    if (!r->aktiv || (r->maske & PKG_R_DATEIEN)) return 1;
    char p[300];
    int ok = rpfad_norm(pfad, p, sizeof p) &&
             (rpfad_unter(p, r->ordner) || rpfad_unter(p, r->daten) || (r->arg[0] && rpfad_gleich(p, r->arg)));
    if (!ok) {   /* der eigene TEMP-Ordner (C:\TEMP bzw. TEMP(B) des Benutzers) gehoert immer dazu, wie unter Windows */
        extern void temp_ordner_fuer(const char* programmpfad, char* out, int max);
        char t[160], tn[160]; temp_ordner_fuer(prog_pfade[task_id], t, sizeof t);
        ok = rpfad_norm(t, tn, sizeof tn) && rpfad_unter(p, tn);
    }
    if (!ok) console_printf("Rechte: %s darf %s nicht oeffnen (Recht Dateien fehlt)\n", prog_pfade[task_id], pfad);
    return ok;
}     /* Pfad der laufenden Programmdatei (fuer eigenstaendige MiniC-Programme) */

int elf_eigener_pfad_holen(int task_id, char* out, int max) {
    if (task_id < 0 || task_id >= TASK_MAX || max <= 0) return 0;
    int n = 0;
    while (prog_pfade[task_id][n] && n < max - 1) { out[n] = prog_pfade[task_id][n]; n++; }
    out[n] = 0;
    return n;
}

int elf_start_arg_holen(int task_id, char* out, int max) {
    if (task_id < 0 || task_id >= TASK_MAX || max <= 0) return 0;
    int n = 0;
    while (start_args[task_id][n] && n < max - 1) { out[n] = start_args[task_id][n]; n++; }
    out[n] = 0;
    return n;
}

int elf_task_starten(const char* name, const char* path, uint64_t entry, uint64_t user_stack, uint64_t* pml4, void* linux_proz) {

    /* 8. Kernel-Task erstellen die das Trampoline ausführt */
    /* Standard: Programme verteilen sich auf die Zusatzkerne (SMP). Mit
     * "progkern bsp" (Shell) laufen sie stattdessen alle auf dem BSP —
     * Rueckfallebene, falls ein Kern auf der Hardware Probleme macht.
     * Frueherer Text: Benutzerprogramme laufen immer auf dem BSP (Kern 0), NICHT auf
     * einem automatisch gewaehlten Zusatzkern. Grund (echte Hardware,
     * Chat vom 01.10.): auf Zusatzkernen wartet jede Yield-Runde auf
     * den lokalen APIC-Timer des Kerns (hlt) — dessen Takt ist nicht
     * kalibriert, die Folge waren 2-3 s weisse Fenster nach jedem Klick;
     * ausserdem liefen Programme auf manchen Kernen gar nicht an. Auf
     * dem BSP bekommt ein Programm in JEDER Schleife der Hauptschleife
     * Rechenzeit (task_yield) — der erprobte Weg. Rechenintensive
     * Hintergrundaufgaben (ScanDisk/Defrag) nutzen weiter die Zusatzkerne. */
    int task_id = task_create_ruhend(name, elf_trampoline, elf_task_starten_pin != -9 ? elf_task_starten_pin : (elf_kern_modus == 1) ? 0 : -2);
    if (task_id < 0) {
        console_printf("ELF: Task-Erstellung fehlgeschlagen\n");
        if (!elf_start_geteilt) userspace_destroy_address_space(pml4);
        elf_start_geteilt = 0;
        return ELF_ERR_TASK;
    }

    /* Adressraum der neuen Task zuordnen.
     * Frueher stand hier task_current() — das haette den AUFRUFER
     * erwischt, nicht die neue Task. Ueber die Task-Nummer geht es
     * richtig. */
    struct task* t = task_get_by_index(task_id);
    if (t) {
        t->cr3 = (uint64_t)pml4;
    }
    {   /* Startargument VOR dem Freigeben der Task eintragen */
        int n = 0;
        if (naechstes_arg) while (naechstes_arg[n] && n < 260) { start_args[task_id][n] = naechstes_arg[n]; n++; }
        start_args[task_id][n] = 0;
        n = 0;
        while (path[n] && n < 260) { prog_pfade[task_id][n] = path[n]; n++; }
        prog_pfade[task_id][n] = 0;
        /* Rechte: Programme aus C:\\PROGRAMME(Ix64) laufen eingeschraenkt, portable nicht */
        {
            struct task_rechte* r = &g_rechte[task_id];
            r->aktiv = 0; r->maske = 0; r->ordner[0] = 0; r->daten[0] = 0; r->arg[0] = 0;
            uint32_t m = 0;
            if (paket_rechte_fuer_pfad(path, &m, r->ordner, (int)sizeof r->ordner, r->daten, (int)sizeof r->daten)) {
                r->aktiv = 1; r->maske = m;
                char a[264];
                if (naechstes_arg && naechstes_arg[0] && rpfad_norm(naechstes_arg, a, sizeof a)) {
                    int k = 0; while (a[k] && k < 263) { r->arg[k] = a[k]; k++; } r->arg[k] = 0;
                }
            }
        }
    }
    start_infos[task_id].entry = entry;
    start_infos[task_id].ist_linux = (linux_proz != 0);
    start_fs[task_id] = elf_start_fs;
    if (elf_start_tls32_ok) { for (int q = 0; q < 3; q++) start_tls32[task_id][q] = elf_start_tls32[q]; start_gs32[task_id] = elf_start_gs32; elf_start_tls32_ok = 0; }
    else { for (int q = 0; q < 3; q++) start_tls32[task_id][q] = 0; start_gs32[task_id] = 0; }
    start_regs[task_id] = elf_start_regs; elf_start_regs = 0;
    start_infos[task_id].user_stack = user_stack;
    start_infos[task_id].pml4 = (uint64_t)pml4;
    if (t) t->linux_proz = linux_proz;
    if (t) { t->win_proz = elf_start_win; t->gs_base = elf_start_gs; }
    elf_start_win = 0; elf_start_gs = 0;
    task_freigeben(task_id);   /* erst JETZT darf ein Kern die Task greifen */

    console_printf("ELF: %s geladen, Entry @ %x, Task %d auf Kern %d\n",
                   name, (unsigned int)entry, task_id,
                   (t ? t->bevorzugter_kern : 0) < 0 ? 0 : (t ? t->bevorzugter_kern : 0));

    return task_id;
}

int elf_load_and_run_arg(const char* path, const char* name, const char* arg) {
    naechstes_arg = arg;
    int r = elf_load_and_run(path, name);
    naechstes_arg = 0;
    return r;
}

#include "windows_abi.h"
static int elf_endet_auf_exe(const char* p) {
    int n = 0; while (p[n]) n++;
    return n > 4 && p[n - 4] == '.' && (p[n - 3] | 32) == 'e' && (p[n - 2] | 32) == 'x' && (p[n - 1] | 32) == 'e';
}
/* Host-Pfad der zu oeffnenden Datei -> Befehlszeilen-Argument im Windows-Stil ("Z:\...", Z: = Laufwerk C: von Win95OS) */
static const char* windows_arg_aus_host(const char* a) {
    static char buf[300];
    if (!a || !a[0]) return 0;
    int o = 0; buf[o++] = '"'; buf[o++] = 'Z'; buf[o++] = ':';
    const char* q = a; if (q[1] == ':') q += 2;
    for (; *q && o < 295; q++) buf[o++] = *q;
    buf[o++] = '"'; buf[o] = 0;
    return buf;
}
/* Fest einkompilierte Programme (z.B. TELEFON.ELF in KERNEL.BIN): dieselbe Ladeschleife,
 * nur die Quelle ist ein Speicherbereich statt einer Datei (fd == ELF_FD_SPEICHER). */
#define ELF_FD_SPEICHER (-2)
static const uint8_t* mem_q = 0; static uint64_t mem_q_len = 0, mem_q_pos = 0;
static int q_read(int fd, void* buf, uint64_t n) {
    if (fd != ELF_FD_SPEICHER) return vfs_read(fd, buf, n);
    if (mem_q_pos >= mem_q_len) return 0;
    if (n > mem_q_len - mem_q_pos) n = mem_q_len - mem_q_pos;
    memcpy(buf, mem_q + mem_q_pos, n); mem_q_pos += n; return (int)n;
}
static void q_seek(int fd, uint64_t off, int wie) {
    if (fd != ELF_FD_SPEICHER) { vfs_seek(fd, off, wie); return; }
    mem_q_pos = off;
}
static void q_close(int fd) { if (fd != ELF_FD_SPEICHER) vfs_close(fd); }
static int elf_lauf(const char* path, const char* name, int speicher);
int elf_load_and_run(const char* path, const char* name) { return elf_lauf(path, name, 0); }
int elf_load_and_run_speicher(const void* daten, uint64_t laenge, const char* path, const char* name, const char* arg) {
    mem_q = (const uint8_t*)daten; mem_q_len = laenge; mem_q_pos = 0;
    naechstes_arg = arg;
    int r = elf_lauf(path, name, 1);
    naechstes_arg = 0;
    return r;
}
static int elf_lauf(const char* path, const char* name, int speicher) {
    /* Bootmanager-Schritt 5: im Abgesicherten Modus (1) und im
     * Offline-Modus (2) duerfen keine Benutzerprogramme starten — nur
     * Systemkomponenten. Bewusst HIER statt nur in programm_run_elf()
     * geprueft: desktop.c ruft elf_load_and_run() bei einer
     * ELF-Verknuepfung direkt auf, ohne ueber programm_run_elf() zu
     * gehen — dies hier ist der tatsaechlich einzige gemeinsame
     * Pruefpunkt fuer jeden Weg, ein ELF zu starten (Shell, Explorer,
     * "Ausfuehren", Desktop-Verknuepfungen, Systemsteuerung). */
    if (global_boot_info != 0 && global_boot_info->boot_modus != 0) {
        console_printf("ELF: im Abgesicherten/Offline-Modus blockiert: %s\n", path);
        return ELF_ERR_ABGESICHERT;
    }

    /* Gruppenrichtlinien: gesperrte Programme starten auf keinem Weg (gpedit.elf nie) */
    if (richtlinie_programm_gesperrt(name && name[0] ? name : path)) {
        console_printf("ELF: durch Richtlinie gesperrt: %s\n", path);
        return ELF_ERR_RICHTLINIE;
    }

    /* Linux-Paket (Laufzeit=Linux im Manifest): in die Linux-Laufzeit */
    if (!speicher) {
        char lw[120]; int lz = paket_laufzeit_fuer_pfad(path, lw, sizeof lw);
        if (lz == 1) {
            char ga[300]; ga[0] = 0;
            if (naechstes_arg && naechstes_arg[0]) {   /* Host-Pfad -> Gastpfad "/host/..." */
                /* In Anfuehrungszeichen: linux_starten zerlegt wie eine Shell, Dateinamen mit Leerzeichen bleiben ein Argument */
                const char* q = naechstes_arg; int o = 0;
                ga[o++] = '"';
                if (q[1] == ':') q += 2;
                if (*q == '\\') { const char* pre = "/host"; while (*pre) ga[o++] = *pre++; }
                for (; *q && o < 290; q++) { if (*q == '"') continue; ga[o++] = (*q == '\\') ? '/' : *q; }
                ga[o++] = '"';
                ga[o] = 0;
            }
            return linux_starten(path, ga, lw);
        }
        if (lz == 2) {   /* Windows-Paket (Laufzeit=Windows): PE64-Programm in der Windows-Schicht */
            uint32_t pm; char po[120], pd[100];
            paket_rechte_fuer_pfad(path, &pm, po, sizeof po, pd, sizeof pd);
            return windows_starten(path, w_cmd_roh ? w_cmd_roh : windows_arg_aus_host(naechstes_arg), pd);
        }
    }
    /* Einzelne .EXE (kein Paket): ebenfalls Windows-Schicht, eigene Welt unter C:\DATEN\<Name> */
    if (!speicher && elf_endet_auf_exe(path) && windows_ist_pe(path)) return windows_starten(path, w_cmd_roh ? w_cmd_roh : windows_arg_aus_host(naechstes_arg), 0);

    /* 1. Datei öffnen */
    int fd = speicher ? ELF_FD_SPEICHER : vfs_open(path);
    if (fd < 0 && !speicher) {
        console_printf("ELF: Datei nicht gefunden: %s\n", path);
        return ELF_ERR_NOT_FOUND;
    }

    /* 2. ELF-Header lesen */
    struct elf64_header header;
    int bytes = q_read(fd, &header, sizeof(header));
    if (bytes < (int)sizeof(header)) {
        console_printf("ELF: Header zu kurz\n");
        q_close(fd);
        return ELF_ERR_TOO_SHORT;
    }

    /* 3. Validieren */
    int err = elf_validate(&header);
    if (err != 0) {
        console_printf("ELF: Ungueltige Datei (Fehler %d)\n", err);
        q_close(fd);
        return ELF_ERR_INVALID;
    }

    /* Passt das Programm in sein Fenster? Nur 0x400000..0x5FFFFF bekommt je Programm eigene Seiten; alles ausserhalb
     * wuerde in den Kernel-Adressraum geschrieben. Geprueft, BEVOR eine Seite belegt wird. */
    for (int i = 0; i < header.e_phnum; i++) {
        struct elf64_phdr ph;
        q_seek(fd, header.e_phoff + i * header.e_phentsize, VFS_SEEK_SET);
        if (q_read(fd, &ph, sizeof(ph)) != (int)sizeof(ph)) { q_close(fd); return ELF_ERR_TOO_SHORT; }
        if (ph.p_type != PT_LOAD || ph.p_memsz == 0) continue;
        if (ph.p_vaddr < ELF_FENSTER_ANFANG || ph.p_memsz > ELF_FENSTER_ENDE - ELF_FENSTER_ANFANG ||
            ph.p_vaddr > ELF_FENSTER_ENDE - ph.p_memsz || ph.p_filesz > ph.p_memsz) {
            console_printf("ELF: %s passt nicht in das Programmfenster 0x400000..0x5FFFFF - abgelehnt\n", path);
            q_close(fd);
            programm_hinweis_open("Programm", "Das Programm liess sich nicht starten.", elf_fehlertext(ELF_ERR_ZU_GROSS), path);
            return ELF_ERR_ZU_GROSS;
        }
    }

    /* 4. Neuen Adressraum erstellen */
    uint64_t* pml4 = userspace_create_address_space();
    if (!pml4) {
        console_printf("ELF: Kein Speicher fuer Adressraum\n");
        q_close(fd);
        return ELF_ERR_NO_MEMORY;
    }

    /* 5. Program Headers lesen und Segmente laden */
    for (int i = 0; i < header.e_phnum; i++) {
        struct elf64_phdr phdr;

        /* Zum Program Header in der Datei springen */
        q_seek(fd, header.e_phoff + i * header.e_phentsize, VFS_SEEK_SET);
        q_read(fd, &phdr, sizeof(phdr));

        if (phdr.p_type != PT_LOAD) continue;
        if (phdr.p_memsz == 0) continue;

        /* Berechtigungen konvertieren */
        uint64_t flags = PAGE_USER;
        if (phdr.p_flags & PF_W) flags |= PAGE_WRITABLE;
        /* Wenn nicht ausführbar und NX unterstützt: NX setzen */
        if (!(phdr.p_flags & PF_X)) flags |= PAGE_NX;

        /*
         * Segment einhaengen und laden — seitenweise.
         *
         * ACHTUNG: Hier lag ein grober Fehler.
         *
         * Frueher wurde der Dateiinhalt mit
         *     memcpy((void*)phdr.p_vaddr, ...)
         * kopiert. Der Kernel laeuft aber in SEINEM Adressraum.
         * Dort zeigt virtuell 0x401000 per Identitaetsabbildung
         * auf PHYSISCH 0x401000 — nicht auf die Seite, die eben
         * mit pmm_alloc_page() belegt wurde.
         *
         * Folge: Der Programmcode landete irgendwo im
         * Kernelspeicher, und die Seiten des Programms blieben
         * leer. Das Programm fuehrte dann Muell aus.
         *
         * Jetzt wird fuer jede Seite ausgerechnet, welcher Teil
         * der Datei hineingehoert, und direkt an die physische
         * Adresse geschrieben.
         */
        uint64_t vaddr = phdr.p_vaddr & ~0xFFFULL;
        uint64_t vend  = (phdr.p_vaddr + phdr.p_memsz + 0xFFF) & ~0xFFFULL;

        uint64_t datei_start = phdr.p_vaddr;
        uint64_t datei_ende  = phdr.p_vaddr + phdr.p_filesz;

        for (uint64_t va = vaddr; va < vend; va += PAGE_SIZE) {
            uint64_t phys = (uint64_t)pmm_alloc_page();
            if (!phys) {
                console_printf("ELF: Kein Speicher\n");
                userspace_destroy_address_space(pml4);
                q_close(fd);
                return ELF_ERR_NO_MEMORY;
            }

            /* Seite nullen — deckt gleich den BSS-Bereich ab */
            memset((void*)phys, 0, PAGE_SIZE);

            userspace_map_page(pml4, va, phys, flags);

            /* Welcher Ausschnitt der Datei faellt in diese Seite? */
            uint64_t von = (va > datei_start) ? va : datei_start;
            uint64_t seitenende = va + PAGE_SIZE;
            uint64_t bis = (seitenende < datei_ende) ? seitenende : datei_ende;

            if (von < bis) {
                uint64_t laenge = bis - von;
                uint64_t offset = phdr.p_offset + (von - datei_start);
                uint64_t ziel   = phys + (von - va);

                q_seek(fd, offset, VFS_SEEK_SET);
                int gelesen = q_read(fd, (void*)ziel, laenge);
                if (gelesen < (int)laenge) {
                    console_printf("ELF: Segment unvollstaendig gelesen\n");
                }
            }
        }
    }

    q_close(fd);

    /* 6. User-Stack einrichten */
    userspace_setup_stack(pml4);

    return elf_task_starten(name, path, header.e_entry, USER_STACK_TOP, pml4, 0);
}

const char* elf_fehlertext(int code) {
    switch (code) {
        case ELF_ERR_NOT_FOUND:   return "Datei nicht gefunden.";
        case ELF_ERR_TOO_SHORT:   return "Datei zu klein - kein Programm.";
        case ELF_ERR_INVALID:     return "Kein gueltiges ELF64-Programm.";
        case ELF_ERR_NO_MEMORY:   return "Nicht genug Speicher.";
        case ELF_ERR_LOAD:        return "Programm liess sich nicht laden.";
        case ELF_ERR_ABGESICHERT: return "Abgesicherter Modus: keine Programme.";
        case ELF_ERR_TASK:        return "Keine freie Task (zu viele Programme?).";
        case ELF_ERR_RICHTLINIE:  return "Durch eine Richtlinie gesperrt.";
        case ELF_ERR_PE32:        return "32-Bit-Windows-Programm: die Windows-Schicht fuehrt nur x64 aus.";
        case ELF_ERR_PE_ANDERS:   return "Windows-Datei (DLL/andere Architektur): nicht startbar.";
        case ELF_ERR_WINDOWS:     return "Windows-Programm liess sich nicht laden (Konsolenprotokoll).";
        case ELF_ERR_ZU_GROSS:    return "Programm zu gross (Daten ueber 0x600000).";
        case ELF_ERR_DOTNET:      return "Dieses Programm braucht die .NET-Laufzeit, die nicht installiert ist. Sie gehoert nach C:\\Program Files\\dotnet und ist als ZIP-Datei von dotnet.microsoft.com erhaeltlich (.NET 8, Runtime, Windows x64).";
        default:                  return "Unbekannter Fehler.";
    }
}
