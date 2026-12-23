/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Linux-Laufzeit, Stufe 1 (siehe LINUX_STATUS.md)
 *
 * Statisch gelinkte x86-64-Linux-ELF-Programme laufen als ganz normale Ring-3-Tasks mit eigenem Adressraum. Die CPU-Anweisung
 * "syscall" ist im Kern nicht freigeschaltet (EFER.SCE aus) und loest #UD aus; idt.c ruft dann linux_syscall_emulieren().
 * Das ist reine Uebersetzung (wie Wine/Proton), keine CPU-Emulation: der Programmcode laeuft nativ.
 *
 * Speicher: alles sofort belegt (kein Nachladen bei Seitenfehlern) -> einfach und robust; mmap(PROT_NONE) reserviert nur Adressen.
 */
#include "linux_abi.h"
#include "linux_ext.h"
#include "elf.h"
#include "task.h"
#include "vfs.h"
#include "timer.h"
#include "rtc.h"
#include "console.h"
#include "serial.h"
#include "userspace.h"
#include "pmm.h"
#include "heap.h"
#include "string.h"
#include "smp_lock.h"
#include "netdev.h"
#include "tcp.h"
#include "udp.h"
#include "dns.h"
#include "linux_snd.h"

int linux_seriell_spiegeln = 1;   /* 2 = zusaetzlich jeden Systemaufruf auf die serielle Schnittstelle (Fehlersuche) */
extern int elf_pfad_erlaubt(int task_id, const char* pfad);

/* Fehlernummern */
#define L_EPERM 1
#define L_ENOENT 2
#ifndef L_ENOSPC
#define L_ENOSPC 28
#endif
#ifndef L_EFBIG
#define L_EFBIG 27
#endif
#define L_EBADF 9
#define L_ENOMEM 12
#define L_EACCES 13
#define L_EFAULT 14
#define L_EEXIST 17
#define L_ENOTDIR 20
#define L_EISDIR 21
#define L_EINVAL 22
#define L_EMFILE 24
#define L_ENOTTY 25
#define L_ESPIPE 29
#define L_ERANGE 34
#define L_ENOSYS 38
#define L_EAGAIN 11
#define L_EPROTONOSUPPORT 93

#define LA_FDS 2048
enum { FD_FREI = 0, FD_TTY, FD_DATEI, FD_VERZ, FD_NULL, FD_ZERO, FD_ZUFALL, FD_PIPE, FD_SOCK, FD_EVENT, FD_EPOLL, FD_VIRT, FD_EXT, FD_SHM, FD_INPUT, FD_SIGNAL, FD_SND };   /* FD_SND: ALSA-Geraet (linux_snd.c) */   /* FD_SIGNAL: signalfd, Maske in zaehler */

#define PIPE_GROESSE 16384
struct la_fd;
struct la_vma { uint64_t a, e, fl; struct la_fd* f; uint64_t off; };
#define VMA_RESERVIERT (1ULL << 58)   /* Bereich mit PROT_NONE: belegt die Adressen, Zugriff ist ein Fehler (Bit fuer die Software, nie im Seiteneintrag) */   /* Bereich mit Nachladen bei Seitenfehlern (anonym oder Datei) */
#define LA_VMAS 4096   /* Steam (viele Threads, je Arena mprotect-Stuecke) kam an 1536 heran */
struct la_pipe { uint8_t buf[PIPE_GROESSE]; int rd, cnt, rdrs, wrs; struct la_fd* anh[16]; int anhn; int sender_pid; };   /* anh: per SCM_RIGHTS unterwegs befindliche Dateibeschreibungen */

struct la_shm;
struct la_fd {
    struct la_shm* shm;         /* FD_SHM: gemeinsames Speicherobjekt (memfd / MAP_SHARED) */
    uint8_t art;
    uint8_t dev;                /* 1 = /dev/fb0 (FD_SHM mit dem Bildspeicher) */
    uint8_t angehaengt;
    uint8_t hat_pend;
    int h;                      /* VFS-Handle */
    char pfad[160];             /* Host-Pfad (fuer fstat) */
    struct vfs_dirent pend;     /* getdents: schon gelesener, noch nicht ausgelieferter Eintrag */
    uint32_t pos_verz;
    int refs;                   /* offene Dateibeschreibung: von dup/fork geteilt */
    uint8_t nonblock, passcred, seq, wlc;   /* wlc: Client-Ende einer Verbindung zum Wayland-Kompositor (nur Diagnose) */   /* passcred: SO_PASSCRED gesetzt (Absender-Anmeldedaten mitliefern) */
    struct la_pipe *pin, *pout; /* Pipe-/Socketpaar-Enden */
    uint64_t zaehler, evsem;    /* eventfd */
    int nep; struct { int fd; uint32_t ev; uint64_t data; } ep[32];   /* epoll */
    /* Sockets */
    uint8_t dom, styp, sst;     /* Familie (1 UNIX, 2 INET), Typ (1 STREAM, 2 DGRAM), Zustand 0 neu / 1 gebunden / 2 lauscht / 3 verbunden */
    uint16_t lport, rport; uint8_t rip[4];
    int tcp, udp_slot, nbl, rxn, rxeof;
    char upfad[108];
    struct la_fd* bl[8];        /* Warteschlange eingehender Verbindungen (lauschender Socket) */
    struct la_udpq* uq;         /* UDP: Empfangswarteschlange */
    uint8_t* rx;                /* TCP: vorgelesene Bytes */
    struct lx* lx; uint32_t ino; uint64_t xpos; uint8_t xdir, xapp, xrd, xwr; char gp[160];   /* FD_EXT: Mount, Inode, Position, Ordner?, O_APPEND, Gastpfad (fuer dirfd) */
    char* vbuf; int vlen, vpos, vdir;   /* /proc, /sys, /etc: erzeugter Inhalt (vdir: Verzeichnisliste 'd|f|l' + Name + '\n') */
    struct lsnd* snd;           /* FD_SND */
};
/* Mount-Namensraum (Stand Nov 2026, fuer bubblewrap/pressure-vessel): Tabelle Ansichtspfad -> globaler Gastpfad.
   Laengstes passendes Praefix gewinnt, bei gleicher Laenge der spaetere Eintrag. Eintrag 0 ist immer "/". */
#define NS_MAX 40
struct la_ns { int refs, n; uint32_t zaehler; struct { char ansicht[128]; char global[200]; uint8_t art; } e[NS_MAX]; };   /* art: 0 bind, 1 tmpfs, 2 proc, 3 sysfs/devpts/... */
struct la_udpq { int n, rd; struct { uint8_t ip[4]; uint16_t port, len; uint8_t d[1472]; } p[8]; };

struct la_proz {
    uint8_t ist32;                 /* 32-Bit-Programm (Kompatibilitaetsmodus) */
    uint64_t kb_lo, kb_hi;         /* Kernel-Zwischenpuffer, der als gueltiger Zeiger gilt */
    uint64_t* pml4;
    uint64_t brk_start, brk, brk_ende;      /* brk_ende = bis hier belegt (seitenweise) */
    uint64_t mmap_next;
    uint64_t img_lo;               /* 32 Bit: niedrigste Adresse des Programmabbilds (mmap meidet [img_lo, brk_ende + Reserve)) */
    struct la_fd* fd[LA_FDS];
    uint8_t cloexec[LA_FDS];
    char wurzel[100];
    char app[120];
    char cwd[160];
    char exe[160];
    uint64_t epoch0;
    int pid;
    uint64_t zufall;
    int tty_win, task_id, aktiv;            /* Shell-Fenster, das als Terminal dient (-1 = keins) */
    char zeile[256]; int zlen;              /* Eingabezeile im Bearbeiten (gekochter Modus) */
    char fertig[1024]; int flen, fpos;      /* abgeschlossene Zeilen, noch nicht gelesen */
    int eof, liest_tty;
    int refs;                               /* Anzahl lebender Threads (Tasks), die diesen Prozess teilen */
    int threads[96]; int nthreads;
    uint8_t fkind;                 /* 1 = frisch geforkt, noch nie exec: der Adressraum gehoert nur diesem Prozess und wird beim exec vor dem Laden freigegeben (spart Arbeitsspeicher bei grossen Eltern, z.B. Chromium) */
    uint64_t clear_tid[TASK_MAX];           /* je Task: CLONE_CHILD_CLEARTID / set_tid_address */
    char hexe[200];                         /* Host-Pfad des Programms */
    /* Signale */
    uint64_t sa_h[65], sa_fl[65], sa_rest[65], sa_mask[65];   /* Handler (0 = Standard, 1 = ignorieren), Flags, Restorer, Maske */
    uint64_t pend;                          /* anstehende Signale (Bit n-1) */
    uint64_t sigblk[TASK_MAX], suspalt[TASK_MAX]; uint8_t suspflag[TASK_MAX];
    uint64_t alt_sp, alt_size; int alt_fl;
    uint64_t alarm_ende, alarm_iv;          /* ITIMER_REAL in Ticks */
    uint32_t t_if, t_of, t_cf, t_lf; uint8_t t_cc[19];   /* Terminal-Einstellungen (termios) */
    struct lx* lx;                          /* ext2-Wurzeldateisystem (0 = nur FAT32-Ordner) */
    int in32;                               /* >0: gerade in einem 32-Bit-Aufruf (Spur) */
    struct la_ns* ns;                       /* Mount-Namensraum (0 = keiner: Ansicht = global), siehe "Namensraeume" */
    struct la_vma vma[LA_VMAS]; int nvma;   /* Speicherbereiche, deren Seiten erst beim ersten Zugriff angelegt werden */
};
struct la_futex { uint64_t addr; int task; int geweckt; struct la_proz* g; uint64_t rip; uint64_t stk[28]; };
#define FW_N 512
static struct la_futex fw[FW_N];
static struct interrupt_frame* cur_frame;
#define LA_MAXPROZ 64
static struct la_proz* la_alle[LA_MAXPROZ];
struct la_pinfo { int pid, ppid, status, zustand; };   /* zustand: 0 frei, 1 lebt, 2 Zombie */
static struct la_pinfo ptab[LA_MAXPROZ * 2];
#define L_EINTR 4
static void proz_toeten(struct la_proz* o, int sig);
static int sig_ignorierend(int sig) { return sig == 17 || sig == 18 || sig == 19 || sig == 20 || sig == 21 || sig == 22 || sig == 23 || sig == 28; }   /* CHLD CONT STOP TSTP TTIN TTOU URG WINCH */
static void sig_pend(struct la_proz* g, int sig) {
    if (sig < 1 || sig > 64) return;
    uint64_t h = g->sa_h[sig];
    if (h == 1 && sig != 9) return;
    if (h == 0 && sig_ignorierend(sig)) {
        /* Standardmaessig ignorierte Signale (SIGCHLD ...) bleiben anstehend, solange sie blockiert sind (wie unter Linux;
           signalfd liest genau diese, z. B. bwrap fuer das Ende seines Kindprozesses). */
        int blockiert = (g->sigblk[g->task_id] >> (sig - 1)) & 1;
        for (int t = 0; t < g->nthreads && !blockiert; t++) blockiert = (g->sigblk[g->threads[t]] >> (sig - 1)) & 1;
        if (!blockiert) return;
    }
    __atomic_fetch_or(&g->pend, 1ULL << (sig - 1), __ATOMIC_SEQ_CST);
}
/* Niedrigste lieferbare Signalnummer fuer den laufenden Thread, 0 = keine. Standardaktion "beenden" wird hier gleich ausgefuehrt. */
static int sig_bereit(struct la_proz* g) {
    if (g->alarm_ende && timer_get_ticks() >= g->alarm_ende) { g->alarm_ende = g->alarm_iv ? timer_get_ticks() + g->alarm_iv : 0; sig_pend(g, 14); }
    for (;;) {
        uint64_t p = g->pend & ~g->sigblk[task_current_id()];
        if (!p) return 0;
        int sig = __builtin_ctzll(p) + 1;
        uint64_t h = g->sa_h[sig];
        if (h > 1) return sig;
        __atomic_fetch_and(&g->pend, ~(1ULL << (sig - 1)), __ATOMIC_SEQ_CST);
        if (h == 0 && !sig_ignorierend(sig)) proz_toeten(g, sig);
    }
}
static int sig_unterbr(void) {
    struct task* t = task_current();
    return t && t->linux_proz && sig_bereit(t->linux_proz);
}
extern void shell_linux_ausgabe(int win, const char* s, int n);
extern void shell_linux_prompt(int win);
extern int shell_fenster_id(void);

#define PG 4096ULL
#define MMAP_OBEN 0x00007E0000000000ULL
#define BRK_MAX   (16ULL * 1024 * 1024 * 1024)

/* ───── Hilfen ───── */

static void aus_zeichen(const char* s, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) {
        console_putchar(s[i]);
        if (linux_seriell_spiegeln) serial_debug_putc(s[i]);
    }
}
static void aus_tty(struct la_proz* g, const char* s, uint64_t n) {
    if (linux_seriell_spiegeln) for (uint64_t i = 0; i < n; i++) serial_debug_putc(s[i]);
    if (g && g->tty_win >= 0) shell_linux_ausgabe(g->tty_win, s, (int)n);
    else for (uint64_t i = 0; i < n; i++) console_putchar(s[i]);
}

static uint64_t seite_holen(struct la_proz* g, uint64_t va) { return userspace_virt_to_phys(g->pml4, va & ~(PG - 1)); }
static void fd_los(struct la_fd* f);
static uint64_t shm_seite(struct la_fd* f, uint64_t idx);

/* ───── Bereiche mit Nachladen (nur fuer Linux-Prozesse) ───── */
static int vma_finden(struct la_proz* g, uint64_t va) { for (int i = 0; i < g->nvma; i++) if (g->vma[i].a <= va && va < g->vma[i].e) return i; return -1; }
static void vma_voll_melden(struct la_proz* g) {   /* einmal je Prozess: Bereichstabelle voll (mmap/mprotect scheitern dann mit ENOMEM) */
    static int gemeldet_pid = -1;
    if (gemeldet_pid == g->pid) return;
    gemeldet_pid = g->pid; serial_debug_print("[linux] Bereichstabelle voll (LA_VMAS)\n");
}
static int vma_del(struct la_proz* g, uint64_t a, uint64_t e) {
    for (int i = 0; i < g->nvma; ) {
        struct la_vma* v = &g->vma[i];
        if (v->e <= a || v->a >= e) { i++; continue; }
        if (v->a >= a && v->e <= e) { if (v->f) fd_los(v->f); *v = g->vma[--g->nvma]; continue; }
        if (v->a < a && v->e > e) {
            if (g->nvma >= LA_VMAS) { vma_voll_melden(g); return -1; }
            struct la_vma r = *v; r.a = e; if (r.f) { r.f->refs++; r.off += e - v->a; }
            v->e = a; g->vma[g->nvma++] = r; i++; continue;
        }
        if (v->a < a) v->e = a; else { if (v->f) v->off += e - v->a; v->a = e; }
        i++;
    }
    return 0;
}
static int la_vorab(struct la_proz* g, uint64_t a, uint64_t e);
static int vma_add(struct la_proz* g, uint64_t a, uint64_t e, uint64_t fl, struct la_fd* f, uint64_t off) {
    if (g->ist32 && !(fl & VMA_RESERVIERT) && la_vorab(g, a, e) < 0) return -1;   /* 32 Bit: Seiten sofort sichern, nicht erst beim Zugriff */
    if (vma_del(g, a, e) < 0) return -1;
    if (!f) for (int i = 0; i < g->nvma; i++) if (!g->vma[i].f && g->vma[i].fl == fl && g->vma[i].e == a) { g->vma[i].e = e; return 0; }
    if (g->nvma >= LA_VMAS) { vma_voll_melden(g); return -1; }
    g->vma[g->nvma++] = (struct la_vma){ a, e, fl, f, off };
    if (f) f->refs++;
    return 0;
}
/* Programmseiten im niedrigen Adressbereich (< 1 GB) liegen ueber der Identitaetsabbildung des Kernels: die gleichnamige physische Seite
 * wird dafuer einmalig beansprucht (und bleibt es), damit der Kernel sie nie selbst benutzt. Hoeher gibt es keine Ueberlagerung. */
static uint8_t la_beansprucht[131072];   /* 4 GB / 4 KB / 8 */
/* 32 Bit: alle Seiten eines neuen Bereichs beim Anlegen beanspruchen. Vorher geschah das erst beim ersten Zugriff - zwischen mmap und Zugriff
 * konnte der Kernel die gleichnamige physische Seite schon vergeben haben (Steam stuerzte beim Entpacken ab: "Adresse belegt"). Jetzt
 * gibt es stattdessen ENOMEM, das Programme behandeln koennen. */
static int la_vorab(struct la_proz* g, uint64_t a, uint64_t e) {
    (void)g;
    uint64_t lim = pmm_niedrig_ende_adresse();
    for (uint64_t p = a & ~(PG - 1); p < e && p < lim; p += PG) {
        uint64_t i = p >> 12;
        if (la_beansprucht[i >> 3] & (1 << (i & 7))) continue;
        if (!pmm_seite_beanspruchen(p)) return -1;
        la_beansprucht[i >> 3] |= (uint8_t)(1 << (i & 7));
    }
    return 0;
}
static int la_map(struct la_proz* g, uint64_t va, uint64_t ph, uint64_t fl) {
    if (va < pmm_niedrig_ende_adresse() && va != ph) {
        uint64_t i = va >> 12;
        if (!(la_beansprucht[i >> 3] & (1 << (i & 7)))) {
            if (!pmm_seite_beanspruchen(va & ~0xFFFULL)) { console_printf("linux: Adresse %x gehoert dem Kernel\n", (unsigned)va); serial_debug_print("[linux] Adresse belegt: "); serial_debug_put_hex(va, 16); serial_debug_putc(10); return -1; }
            la_beansprucht[i >> 3] |= (uint8_t)(1 << (i & 7));
        }
    }
    userspace_map_page(g->pml4, va, ph, fl);
    return 0;
}
/* Gemeinsam beschreibbar abgebildete Dateien (MAP_SHARED + PROT_WRITE auf einer ext-Datei, z. B. Chromium-Speicherbereiche in /dev/shm):
 * alle Prozesse sehen dieselben Seiten; vorher bekam jeder eine eigene Kopie. Zurueckgeschrieben wird bei munmap/msync. */
static void hex64(uint64_t v);
#define VMA_DATEIGEM (1ULL << 57)
#define FC_N 32768
static struct { struct lx* lx; uint32_t ino; uint64_t idx, ph; } fc_tab[FC_N];
static uint64_t fc_seite(struct la_fd* f, uint64_t idx) {
    int frei = -1;
    for (int i = 0; i < FC_N; i++) {
        if (fc_tab[i].ph) { if (fc_tab[i].lx == f->lx && fc_tab[i].ino == f->ino && fc_tab[i].idx == idx) return fc_tab[i].ph; }
        else if (frei < 0) frei = i;
    }
    if (frei < 0) { static int gemeldet; if (!gemeldet++) { serial_debug_print("[fc] Seitencache voll ino "); hex64((uint64_t)f->ino); serial_debug_print(" idx "); hex64(idx); serial_debug_putc(10); } return 0; }
    uint64_t ph = (uint64_t)pmm_alloc_page(); if (!ph) return 0;
    memset((void*)ph, 0, PG);
    int64_t gl = lx_lesen(f->lx, f->ino, idx * PG, (void*)ph, PG);
    if (idx == 0) { serial_debug_print("[fc] neu ino "); hex64((uint64_t)f->ino); serial_debug_print(" gelesen "); hex64((uint64_t)gl); serial_debug_print(" kopf "); hex64(*(uint64_t*)ph); serial_debug_putc(10); }
    fc_tab[frei].lx = f->lx; fc_tab[frei].ino = f->ino; fc_tab[frei].idx = idx; fc_tab[frei].ph = ph;
    return ph;
}
void lx_seitencache_verwerfen(struct lx* lx, uint32_t ino) {   /* Inode wird freigegeben: seine Seiten gehoeren nicht mehr zu einer Datei (Nummern werden wiederverwendet) */
    for (int i = 0; i < FC_N; i++) if (fc_tab[i].ph && fc_tab[i].lx == lx && fc_tab[i].ino == ino) { if (fc_tab[i].idx == 0) { serial_debug_print("[fc] verworfen ino "); hex64((uint64_t)ino); serial_debug_putc(10); } pmm_free_page((void*)fc_tab[i].ph); fc_tab[i].ph = 0; }
}
/* Seiten der Datei im Bereich [von, bis) (Dateiversatz) zurueckschreiben */
static void fc_sichern(struct lx* lx, uint32_t ino, uint64_t von, uint64_t bis) {
    for (int i = 0; i < FC_N; i++) if (fc_tab[i].ph && fc_tab[i].lx == lx && fc_tab[i].ino == ino && (fc_tab[i].idx + 1) * PG > von && fc_tab[i].idx * PG < bis)
    {   /* nie ueber das Dateiende hinaus schreiben: sonst waechst die Datei auf eine ganze Seite (Nullen am Ende, Lesen liefert zu viel) */
        struct lx_stat st; uint64_t gr = (lx_stat(lx, ino, &st) == 0) ? st.size : 0; uint64_t a0 = fc_tab[i].idx * PG;
        if (a0 >= gr) continue;
        uint64_t n = gr - a0; if (n > PG) n = PG;
        lx_schreiben(lx, ino, a0, (void*)fc_tab[i].ph, n);
    }
}
/* Datei wird gekuerzt (ftruncate): was hinter dem neuen Ende in den gemeinsamen Seiten steht, wird genullt (die Seiten bleiben, sie sind evtl. noch eingeblendet).
 * Ohne das sieht ein erneutes Abbilden (z. B. SQLite -shm nach dem Kuerzen auf 0) die alten Daten. */
static void fc_kuerzen(struct lx* lx, uint32_t ino, uint64_t neu) {
    for (int i = 0; i < FC_N; i++) if (fc_tab[i].ph && fc_tab[i].lx == lx && fc_tab[i].ino == ino) {
        uint64_t s0 = fc_tab[i].idx * PG;
        if (s0 + PG <= neu) continue;
        uint64_t ab = neu > s0 ? neu - s0 : 0;
        memset((void*)(fc_tab[i].ph + ab), 0, PG - ab);
    }
}
/* Schreibzugriff ueber write()/pwrite() auf eine Datei, die gemeinsam abgebildet ist: die Seiten im Cache mitfuehren */
static void fc_nach_schreiben(struct lx* lx, uint32_t ino, uint64_t pos, const uint8_t* d, uint64_t n) {
    for (int i = 0; i < FC_N; i++) if (fc_tab[i].ph && fc_tab[i].lx == lx && fc_tab[i].ino == ino) {
        uint64_t s0 = fc_tab[i].idx * PG, s1 = s0 + PG; uint64_t a = pos > s0 ? pos : s0, e = pos + n < s1 ? pos + n : s1;
        if (a < e) memcpy((void*)(fc_tab[i].ph + (a - s0)), d + (a - pos), e - a);
    }
}
static int vma_fault(struct la_proz* g, uint64_t va) {
    va &= ~(PG - 1);
    if (seite_holen(g, va)) return 1;
    int i = vma_finden(g, va); if (i < 0) return 0;
    struct la_vma* v = &g->vma[i];
    if (v->fl & VMA_RESERVIERT) return 0;   /* PROT_NONE: nur Adressen vorgemerkt */
    if (v->f && v->f->art == FD_SHM) {   /* gemeinsamer Speicher: die Seite des Objekts einblenden */
        uint64_t sp = shm_seite(v->f, (v->off + (va - v->a)) / PG); if (!sp) return 0;
        return la_map(g, va, sp, v->fl | PAGE_GEMEINSAM) == 0;
    }
    if ((v->fl & VMA_DATEIGEM) && v->f && v->f->art == FD_EXT) {
        uint64_t sp = fc_seite(v->f, (v->off + (va - v->a)) / PG);
        if (sp) return la_map(g, va, sp, (v->fl & ~VMA_DATEIGEM) | PAGE_GEMEINSAM) == 0;
    }
    uint64_t ph = (uint64_t)pmm_alloc_page(); if (!ph) return 0;
    memset((void*)ph, 0, PG);
    if (v->f && v->f->art == FD_DATEI) {
        int64_t alt = vfs_tell(v->f->h);
        vfs_seek(v->f->h, (int64_t)(v->off + (va - v->a)), VFS_SEEK_SET);
        vfs_read(v->f->h, (void*)ph, PG);
        vfs_seek(v->f->h, alt, VFS_SEEK_SET);
    }
    else if (v->f && v->f->art == FD_EXT) lx_lesen(v->f->lx, v->f->ino, v->off + (va - v->a), (void*)ph, PG);
    if (la_map(g, va, ph, v->fl & ~VMA_DATEIGEM) != 0) { pmm_free_page((void*)ph); return 0; }
    return 1;
}
static uint64_t seite_sichern(struct la_proz* g, uint64_t va) { uint64_t p = seite_holen(g, va); if (p) return p; return vma_fault(g, va) ? seite_holen(g, va) : 0; }

static uint64_t prot_flags(int prot) {
    uint64_t f = PAGE_USER;
    if (prot & 2) f |= PAGE_WRITABLE;
    if (!(prot & 4)) f |= PAGE_NX;
    return f;
}

/* Seiten [va, va+len) belegen (genullt); schon vorhandene bleiben. 0 = ok */
static int seiten_belegen(struct la_proz* g, uint64_t va, uint64_t len, uint64_t flags) {
    uint64_t a = va & ~(PG - 1), e = (va + len + PG - 1) & ~(PG - 1);
    for (uint64_t p = a; p < e; p += PG) {
        if (seite_holen(g, p)) { userspace_protect_page(g->pml4, p, flags); continue; }
        uint64_t phys = (uint64_t)pmm_alloc_page();
        if (!phys) return -1;
        memset((void*)phys, 0, PG);
        if (la_map(g, p, phys, flags) != 0) { pmm_free_page((void*)phys); return -1; }
    }
    return 0;
}
static void seiten_freigeben(struct la_proz* g, uint64_t va, uint64_t len) {
    uint64_t a = va & ~(PG - 1), e = (va + len + PG - 1) & ~(PG - 1);
    for (uint64_t p = a; p < e; p += PG) if (seite_holen(g, p)) userspace_unmap_page(g->pml4, p);
}
/* In fremden Adressraum schreiben (beim Start, noch nicht aktiv): ueber die physischen Seiten */
static int poke(struct la_proz* g, uint64_t va, const void* d, uint64_t n) {
    const uint8_t* s = d;
    while (n) {
        uint64_t ph = seite_sichern(g, va);
        if (!ph) return -1;
        uint64_t off = va & (PG - 1), k = PG - off; if (k > n) k = n;
        memcpy((void*)(ph + off), s, k);
        va += k; s += k; n -= k;
    }
    return 0;
}

/* Zeiger aus dem Programm pruefen (alle Seiten abgebildet) */
static int ok_ptr(struct la_proz* g, uint64_t p, uint64_t n) {
    if (!n) return 1;
    if (g->kb_hi && p >= g->kb_lo && p + n <= g->kb_hi) return 1;
    if (p == 0 || p + n < p || p + n > 0x00007FFFFFFFFFFFULL) return 0;
    for (uint64_t a = p & ~(PG - 1); a < p + n; a += PG) if (!seite_sichern(g, a)) return 0;
    return 1;
}
/* wie ok_ptr, aber der Bereich muss beschreibbar sein (Linux: EFAULT bei Nur-Lese-Seiten; Chromium prueft das per getrlimit) */
static int ok_ptr_w(struct la_proz* g, uint64_t p, uint64_t n) {
    if (!ok_ptr(g, p, n)) return 0;
    if (!n || (g->kb_hi && p >= g->kb_lo && p + n <= g->kb_hi)) return 1;
    for (uint64_t a = p & ~(PG - 1); a < p + n; a += PG) { int i = vma_finden(g, a); if (i >= 0 && !(g->vma[i].fl & PAGE_WRITABLE)) return 0; }
    return 1;
}
static int ok_str(struct la_proz* g, uint64_t p, char* out, int max) {
    for (int i = 0; i < max; i++) {
        if (!ok_ptr(g, p + i, 1)) return -1;
        out[i] = *(const char*)(p + i);
        if (!out[i]) return i;
    }
    return -1;
}

/* ───── Pfade ───── */

/* Gastpfad -> normalisiert ("/a/b"), relativ zu cwd */
static void norm(const char* cwd, const char* in, char* out, int max) {
    char tmp[300]; int n = 0;
    if (in[0] != '/') { for (int i = 0; cwd[i] && n < 250; i++) tmp[n++] = cwd[i]; if (n && tmp[n-1] != '/') tmp[n++] = '/'; }
    for (int i = 0; in[i] && n < 298; i++) tmp[n++] = in[i];
    tmp[n] = 0;
    int o = 0; out[o++] = '/';
    int i = 0;
    while (tmp[i]) {
        while (tmp[i] == '/') i++;
        if (!tmp[i]) break;
        char seg[100]; int s = 0;
        while (tmp[i] && tmp[i] != '/' && s < 99) seg[s++] = tmp[i++];
        seg[s] = 0;
        if (s == 1 && seg[0] == '.') continue;
        if (s == 2 && seg[0] == '.' && seg[1] == '.') {
            if (o > 1) { o--; while (o > 1 && out[o-1] != '/') o--; if (o > 1) o--; }
            continue;
        }
        if (o > 1) { if (o < max - 1) out[o++] = '/'; }
        for (int k = 0; k < s && o < max - 1; k++) out[o++] = seg[k];
    }
    out[o] = 0;
}

static void ns_global(struct la_proz* g, const char* ansicht, char* out, int max);
static int ns_aus;
static void ns_kopie(char* d, const char* q, int max);
static void ns_norm(struct la_proz* g, const char* gast, char* out, int max);
/* Gastpfad -> Hostpfad (\...). Rueckgabe 0, 1 = /dev/null, 2 = /dev/zero, 3 = /dev/urandom, 4 = /dev/tty|console */
static int host_pfad(struct la_proz* g, const char* gast, char* out, int max) {
    char n[300]; ns_norm(g, gast, n, sizeof n);
    if (n[0] == '/' && n[1] == 'h' && n[2] == 'o' && n[3] == 's' && n[4] == 't' && (n[5] == '/' || n[5] == 0)) {   /* /host/... = ganzes Laufwerk C: (Rechte gelten weiter) */
        int o = 0;
        for (int i = 5; n[i] && o < max - 1; i++) out[o++] = n[i] == '/' ? '\\' : n[i];
        if (o == 0) out[o++] = '\\';
        out[o] = 0;
        return 0;
    }
    if (!strcmp(n, "/dev/null")) return 1;
    if (!strcmp(n, "/dev/zero") || !strcmp(n, "/dev/full")) return 2;   /* /dev/full: wie /dev/zero (Schreiben wird angenommen) */
    if (!strcmp(n, "/dev/urandom") || !strcmp(n, "/dev/random")) return 3;
    if (!strcmp(n, "/dev/tty") || !strcmp(n, "/dev/console")) return 4;
    if (!strcmp(n, "/dev/fb0")) return 5;
    if (!strcmp(n, "/dev/input/event0")) return 6;
    { int a = lsnd_pfad(n); if (a) return 6 + a; }   /* 7 /dev/snd/controlC0, 8 /dev/snd/pcmC0D0p */
    const char* wurzel = g->wurzel; const char* rest = n;
    if (n[0] == '/' && n[1] == 'a' && n[2] == 'p' && n[3] == 'p' && (n[4] == '/' || n[4] == 0)) { wurzel = g->app; rest = n + 4; }
    int o = 0;
    for (int i = 0; wurzel[i] && o < max - 1; i++) out[o++] = wurzel[i];
    for (int i = 0; rest[i] && o < max - 1; i++) out[o++] = rest[i] == '/' ? '\\' : rest[i];
    if (o == 0) out[o++] = '\\';
    out[o] = 0;
    return 0;
}

/* ───── Zeit ───── */

static uint64_t tage_ab_1970(int y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (uint64_t)(era * 146097 + (int64_t)doe - 719468);
}
uint64_t rtc_epoch(void) {
    struct rtc_time t; rtc_read(&t);
    return tage_ab_1970(t.year, t.month, t.day) * 86400ULL + t.hours * 3600ULL + t.minutes * 60ULL + t.seconds;
}
static uint64_t jetzt_ms(void) { return timer_get_ticks() * 10; }

static uint64_t zufall(struct la_proz* g) {
    uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    uint64_t x = g->zufall ^ (((uint64_t)hi << 32) | lo) ^ 0x9E3779B97F4A7C15ULL;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    g->zufall = x;
    return x * 0x2545F4914F6CDD1DULL;
}

/* ───── Dateien ───── */

static int fd_frei(struct la_proz* g, int ab) {
    for (int i = ab; i < LA_FDS; i++) if (!g->fd[i]) return i;
    return -1;
}
static struct la_fd* fd_hol(struct la_proz* g, int n) {
    if (n < 0 || n >= LA_FDS) return 0;
    return g->fd[n];
}
/* ext2-Mounts: je Wurzel (Basis) einmal gemountet, mit Zaehler (Prozesse und offene Dateien) */
struct lxm_e { char basis[100]; struct lx* l; int refs; };
static struct lxm_e lxm_tab[8];
static struct lx* lxm_hol(const char* basis) {
    for (int i = 0; i < 8; i++) if (lxm_tab[i].l && !strcmp(lxm_tab[i].basis, basis)) { lxm_tab[i].refs++; return lxm_tab[i].l; }
    for (int i = 0; i < 8; i++) if (!lxm_tab[i].l) {
        struct lx* l = lx_mount(basis);
        if (!l) return 0;
        {   /* /tmp ist unter Linux nach jedem Start leer: beim ersten Einhaengen seit dem Start leeren */
            static char geleert[8][100]; int schon = 0;
            for (int j = 0; j < 8; j++) if (geleert[j][0] && !strcmp(geleert[j], basis)) schon = 1;
            if (!schon) {
                for (int j = 0; j < 8; j++) if (!geleert[j][0]) { int k = 0; while (basis[k] && k < 99) { geleert[j][k] = basis[k]; k++; } geleert[j][k] = 0; break; }
                uint32_t tino = 0;
                if (lx_aufloesen(l, LX_ROOT, "/tmp", 1, &tino, 0, 0) == 0 && lx_ordner_leeren(l, tino, 0) > 0) lx_sync(l);
            }
        }
        int k = 0; while (basis[k] && k < 99) { lxm_tab[i].basis[k] = basis[k]; k++; } lxm_tab[i].basis[k] = 0;
        lxm_tab[i].l = l; lxm_tab[i].refs = 1;
        return l;
    }
    return 0;
}
static void lxm_ref(struct lx* l) { for (int i = 0; i < 8; i++) if (lxm_tab[i].l == l) { lxm_tab[i].refs++; return; } }
static void lxm_put(struct lx* l) { for (int i = 0; i < 8; i++) if (lxm_tab[i].l == l) { if (--lxm_tab[i].refs <= 0) { lx_umount(l); lxm_tab[i].l = 0; } return; } }

static struct la_fd* fd_neu(int art) {
    struct la_fd* f = kmalloc(sizeof *f);
    if (!f) return 0;
    memset(f, 0, sizeof *f);
    f->art = (uint8_t)art; f->refs = 1;
    return f;
}
static void sock_los(struct la_fd* f);
static void fd_los(struct la_fd* f);
/* Benannte Pipes (FIFO im ext2): ein gemeinsames Pipe-Objekt je Inode, solange jemand die FIFO offen hat */
#define FIFO_MAX 32
static struct { void* lx; uint32_t ino; struct la_pipe* p; } fifo_tab[FIFO_MAX];
static void pipe_los(struct la_pipe* p) {
    if (p->rdrs <= 0 && p->wrs <= 0) {
        for (int i = 0; i < FIFO_MAX; i++) if (fifo_tab[i].p == p) fifo_tab[i].p = 0;
        for (int i = 0; i < p->anhn; i++) fd_los(p->anh[i]); kfree(p);
    }
}
/* ───── Gemeinsamer Speicher (memfd_create, MAP_SHARED): Seiten gehoeren dem Objekt, Prozesse bekommen sie mit PAGE_GEMEINSAM eingeblendet ───── */
struct la_shm { uint64_t size, npg; uint64_t* pg; int refs, seals; };
static uint64_t shm_seite(struct la_fd* f, uint64_t idx) {
    struct la_shm* s = f->shm;
    if (!s) return 0;
    if (idx >= s->npg) {
        uint64_t nn = idx + 1 < s->npg * 2 ? s->npg * 2 : idx + 1; if (nn < 16) nn = 16;
        uint64_t* neu = kmalloc(nn * 8); if (!neu) return 0;
        memset(neu, 0, nn * 8); if (s->npg) memcpy(neu, s->pg, s->npg * 8);
        if (s->pg) kfree(s->pg);
        s->pg = neu; s->npg = nn;
    }
    if (!s->pg[idx]) { uint64_t ph = (uint64_t)pmm_alloc_page(); if (!ph) return 0; memset((void*)ph, 0, PG); s->pg[idx] = ph; }
    return s->pg[idx];
}
static struct la_fd* shm_neu(uint64_t size) {
    struct la_fd* f = fd_neu(FD_SHM); if (!f) return 0;
    f->shm = kmalloc(sizeof *f->shm); if (!f->shm) { kfree(f); return 0; }
    memset(f->shm, 0, sizeof *f->shm); f->shm->size = size; f->shm->refs = 1;
    return f;
}
static void shm_frei(struct la_fd* f) {
    if (!f->shm) return;
    if (--f->shm->refs > 0) { f->shm = 0; return; }   /* noch ein schreibgeschuetzter Zugriff (xrd) offen */
    for (uint64_t i = 0; i < f->shm->npg; i++) if (f->shm->pg[i]) pmm_free_page((void*)f->shm->pg[i]);
    if (f->shm->pg) kfree(f->shm->pg);
    kfree(f->shm); f->shm = 0;
}
static int64_t shm_rw(struct la_fd* f, uint64_t buf, uint64_t n, int schreiben) {
    struct la_shm* s = f->shm; uint64_t pos = f->xpos, getan = 0;
    if (schreiben) { if (pos + n > s->size) s->size = pos + n; } else { if (pos >= s->size) return 0; if (n > s->size - pos) n = s->size - pos; }
    while (getan < n) {
        uint64_t ph = shm_seite(f, (pos + getan) / PG); if (!ph) return getan ? (int64_t)getan : -L_ENOMEM;
        uint64_t o = (pos + getan) % PG, k = PG - o; if (k > n - getan) k = n - getan;
        if (schreiben) memcpy((void*)(ph + o), (void*)(buf + getan), k); else memcpy((void*)(buf + getan), (void*)(ph + o), k);
        getan += k;
    }
    f->xpos = pos + getan;
    return (int64_t)getan;
}
static void fd_los(struct la_fd* f) {
    if (--f->refs > 0) return;
    if (f->art == FD_SHM && !f->dev) shm_frei(f);
    if (f->art == FD_DATEI) vfs_close(f->h);
    else if (f->art == FD_EXT) { lx_unref(f->lx, f->ino); lxm_put(f->lx); }
    else if (f->art == FD_VERZ) vfs_closedir(f->h);
    if (f->pin) { f->pin->rdrs--; task_wecken(f->pin); task_wecken(f->pout ? f->pout : f->pin); pipe_los(f->pin); }
    if (f->pout) { f->pout->wrs--; task_wecken(f->pout); pipe_los(f->pout); }
    if (f->art == FD_SOCK) sock_los(f);
    if (f->art == FD_SND) lsnd_schliessen(f->snd);
    if (f->vbuf) kfree(f->vbuf);
    kfree(f);
}
static void la_schlafen(const void* kanal, uint64_t ticks) {
    task_warten_anmelden(kanal, ticks);
    task_warten_schlafen();
}
/* Rueckrufe fuer linux_snd.c */
static int ok_ptr(struct la_proz* g, uint64_t p, uint64_t n);
static int sig_unterbr(void);
static int lsnd_ok(void* g, uint64_t p, uint64_t n) { return ok_ptr((struct la_proz*)g, p, n); }
static int lsnd_warten(void* g) { (void)g; la_schlafen(&lsnd_warten, 1); return sig_unterbr(); }


/* ───── Virtuelles /proc, /sys und /etc-Ersatzdateien ───── */
static int strncmp(const char* a, const char* b, size_t n) { for (size_t i = 0; i < n; i++) { if (a[i] != b[i]) return (unsigned char)a[i] - (unsigned char)b[i]; if (!a[i]) return 0; } return 0; }
struct vsb { char* b; int n; };
static void vs(struct vsb* s, const char* t) { while (*t && s->n < 8190) s->b[s->n++] = *t++; }
static void vn(struct vsb* s, uint64_t v) { char t[24]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) { if (s->n < 8190) s->b[s->n++] = t[--k]; } }
struct vent { const char* pfad; const char* inhalt; int art; };   /* art: 0 Datei, 1 nur wenn die Datei im Gast-Wurzelordner fehlt, 2 Symlink, 3 Datei, beschreibbar (Schreiben wird angenommen) */
static int virt_schreibbar;
/* Diagnose fuer Haenger: welcher Thread steckt gerade in welchem Systemaufruf (Task-Nr. -> Nummer+1, Bit 15 = 32 Bit).
 * "echo 3 > /proc/sys/kernel/w95_spur" gibt die Liste auf der seriellen Konsole aus (dazu die Futex-Warteschlange). */
static char la_name[TASK_MAX][16];
static uint16_t la_im_aufruf[TASK_MAX]; static uint64_t la_im_arg[TASK_MAX];
static void la_aufrufe_zeigen(void);
static struct { uint8_t n; uint8_t ep; int16_t fd[12]; uint16_t ev[12]; } la_pi[TASK_MAX];   /* Diagnose: wartende fds je Task */
static int la_spur_ab;   /* Spur nur fuer Prozesse ab dieser Nummer: "echo p148 > /proc/sys/kernel/w95_spur" = alles ab pid 148 */
static int la_spur;   /* Diagnose: 1 = jeden Systemaufruf (mit Pfad) auf die serielle Konsole, 2 = nur fehlgeschlagene; "echo 1 > /proc/sys/kernel/w95_spur" */   /* von virt_gen gesetzt: gefundene Datei ist beschreibbar (art 3) */
static const struct vent vtab[] = {
    { "/proc/cpuinfo", "$cpuinfo", 0 }, { "/proc/meminfo", "$meminfo", 0 }, { "/proc/version", "Linux version 6.1.0-win95os (win95os@win95os) #1 SMP Win95OS\n", 0 },
    { "/proc/uptime", "$uptime", 0 }, { "/proc/loadavg", "0.00 0.00 0.00 1/64 100\n", 0 }, { "/proc/stat", "$gstat", 0 },
    { "/proc/mounts", "$mounts", 0 }, { "/proc/filesystems", "nodev\tproc\nnodev\ttmpfs\n\tvfat\n", 0 }, { "/proc/cmdline", "\n", 0 },
    { "/proc/sys/kernel/osrelease", "6.1.0-win95os\n", 0 }, { "/proc/sys/kernel/ostype", "Linux\n", 0 }, { "/proc/sys/kernel/hostname", "win95os\n", 0 },
    { "/proc/sys/kernel/pid_max", "32768\n", 0 }, { "/proc/sys/kernel/threads-max", "4096\n", 0 }, { "/proc/sys/kernel/random/boot_id", "6f1b5e3a-9c0d-4d7e-8a21-5b7c0f4e9d11\n", 0 },
    { "/proc/sys/kernel/yama/ptrace_scope", "1\n", 0 }, { "/proc/sys/kernel/unprivileged_userns_clone", "1\n", 0 }, { "/proc/sys/user/max_user_namespaces", "15000\n", 0 },
    { "/proc/sys/kernel/w95_spur", "0\n", 3 }, { "/proc/sys/kernel/overflowuid", "65534\n", 0 }, { "/proc/sys/kernel/overflowgid", "65534\n", 0 }, { "/proc/sys/fs/overflowuid", "65534\n", 0 }, { "/proc/sys/fs/overflowgid", "65534\n", 0 },
    { "/proc/sys/vm/max_map_count", "65530\n", 0 }, { "/proc/sys/vm/overcommit_memory", "0\n", 0 }, { "/proc/sys/vm/swappiness", "0\n", 0 },
    { "/proc/sys/fs/inotify/max_user_watches", "524288\n", 0 }, { "/proc/sys/fs/inotify/max_user_instances", "128\n", 0 }, { "/proc/sys/fs/inotify/max_queued_events", "16384\n", 0 }, { "/proc/sys/fs/file-max", "65536\n", 0 }, { "/proc/sys/fs/nr_open", "1048576\n", 0 }, { "/proc/sys/net/core/somaxconn", "128\n", 0 },
    { "/proc/@/maps", "$maps", 0 }, { "/proc/@/status", "$pstatus", 0 }, { "/proc/@/stat", "$pstat", 0 }, { "/proc/@/statm", "$pstatm", 0 },
    { "/proc/@/cmdline", "$pcmdline", 0 }, { "/proc/@/comm", "$comm", 0 }, { "/proc/@/environ", "", 0 }, { "/proc/@/mounts", "$mounts", 0 },
    { "/proc/@/mountinfo", "$mountinfo", 0 }, { "/proc/@/uid_map", "         0          0 4294967295\n", 3 }, { "/proc/@/gid_map", "         0          0 4294967295\n", 3 },
    { "/proc/@/setgroups", "allow\n", 3 }, { "/proc/@/ns/user", "user:[4026531837]", 2 }, { "/proc/@/ns/mnt", "mnt:[4026531841]", 2 }, { "/proc/@/ns/pid", "pid:[4026531836]", 2 },
    { "/proc/@/ns/cgroup", "cgroup:[4026531835]", 2 }, { "/proc/@/ns/ipc", "ipc:[4026531839]", 2 }, { "/proc/@/ns/net", "net:[4026531840]", 2 }, { "/proc/@/ns/uts", "uts:[4026531838]", 2 }, { "/proc/@/limits", "$limits", 0 }, { "/proc/@/oom_score_adj", "0\n", 0 },
    { "/proc/@/exe", "$exe", 2 }, { "/proc/@/cwd", "$cwd", 2 }, { "/proc/@/root", "/", 2 },
    { "/sys/devices/system/cpu/online", "$cpurange", 0 }, { "/sys/devices/system/cpu/possible", "$cpurange", 0 }, { "/sys/devices/system/cpu/present", "$cpurange", 0 },
    { "/sys/kernel/mm/transparent_hugepage/enabled", "always madvise [never]\n", 0 }, { "/sys/kernel/mm/transparent_hugepage/hpage_pmd_size", "2097152\n", 0 },
    { "/etc/passwd", "root:x:0:0:root:/root:/bin/sh\nwin95:x:1000:1000:Win95OS:/home/win95:/bin/sh\nnobody:x:65534:65534:nobody:/:/bin/false\n", 1 },
    { "/etc/group", "root:x:0:\nwin95:x:1000:\nnogroup:x:65534:\n", 1 }, { "/etc/hostname", "win95os\n", 1 },
    { "/etc/hosts", "127.0.0.1\tlocalhost\n127.0.1.1\twin95os\n", 1 }, { "/etc/resolv.conf", "nameserver 127.0.0.1\n", 1 },
    { "/etc/nsswitch.conf", "passwd: files\ngroup: files\nhosts: files dns\n", 1 }, { "/etc/machine-id", "6f1b5e3a9c0d4d7e8a215b7c0f4e9d11\n", 1 },
    { "/etc/os-release", "NAME=\"Win95OS\"\nID=win95os\nPRETTY_NAME=\"Win95OS Linux-Laufzeit\"\nVERSION_ID=\"1\"\n", 1 }, { "/etc/localtime", "", 1 },
    { "/etc/mtab", "rootfs / rootfs rw 0 0\n", 1 },
};
#define VTAB_N ((int)(sizeof vtab / sizeof vtab[0]))

static int virt_erlaubt_pfad(const char* n) {
    return (n[0] == '/' && n[1] == 'p' && n[2] == 'r' && n[3] == 'o' && n[4] == 'c' && (n[5] == '/' || n[5] == 0))
        || (n[0] == '/' && n[1] == 's' && n[2] == 'y' && n[3] == 's' && (n[4] == '/' || n[4] == 0));
}
static struct la_proz* proz_nach_pid(int pid);
static int vnamen_gleich(const char* a, const char* b, int len) { for (int i = 0; i < len; i++) if (a[i] != b[i]) return 0; return 1; }
/* Normalen Pfad auf die Tabellenform bringen: /proc/self, /proc/thread-self, /proc/<eigene pid> -> /proc/@ */
static int virt_kanon(struct la_proz* g, const char* n, char* out, int max) {
    int l = (int)strlen(n);
    if (l >= max - 2) return 0;
    strcpy(out, n);
    if (strncmp(n, "/proc/", 6)) return 1;
    const char* q = n + 6; int kl = 0;
    if (!strncmp(q, "self", 4) && (q[4] == 0 || q[4] == '/')) kl = 4;
    else if (!strncmp(q, "thread-self", 11) && (q[11] == 0 || q[11] == '/')) kl = 11;
    else if (q[0] >= '0' && q[0] <= '9') { int v = 0, k = 0; while (q[k] >= '0' && q[k] <= '9' && k < 9) v = v * 10 + (q[k++] - '0'); if ((v != g->pid && !proz_nach_pid(v)) || (q[k] && q[k] != '/')) return 0; kl = k; }   /* andere Prozesse: Naeherung mit den Angaben des Aufrufers (bwrap liest /proc/<kind>/ns) */
    if (kl) { out[6] = '@'; strcpy(out + 7, q + kl); }
    return 1;
}
static void virt_dyn(struct la_proz* g, const char* tok, struct vsb* s) {
    int ncpu = smp_kern_anzahl(); if (ncpu < 1) ncpu = 1;
    if (!strcmp(tok, "$cpurange")) { vn(s, 0); if (ncpu > 1) { vs(s, "-"); vn(s, (uint64_t)ncpu - 1); } vs(s, "\n"); }
    else if (!strcmp(tok, "$cpuinfo")) {
        for (int i = 0; i < ncpu; i++) {
            vs(s, "processor\t: "); vn(s, (uint64_t)i); vs(s, "\nvendor_id\t: Win95OS\ncpu family\t: 6\nmodel\t\t: 1\nmodel name\t: Win95OS x86-64 CPU\ncpu MHz\t\t: 2000.000\ncache size\t: 1024 KB\n");
            vs(s, "physical id\t: 0\nsiblings\t: "); vn(s, (uint64_t)ncpu); vs(s, "\ncore id\t\t: "); vn(s, (uint64_t)i); vs(s, "\ncpu cores\t: "); vn(s, (uint64_t)ncpu);
            vs(s, "\nfpu\t\t: yes\nflags\t\t: fpu tsc msr pae cx8 apic sep cmov pat clflush mmx fxsr sse sse2 syscall nx lm\nbogomips\t: 4000.00\nclflush size\t: 64\naddress sizes\t: 40 bits physical, 48 bits virtual\n\n");
        }
    }
    else if (!strcmp(tok, "$meminfo")) {
        uint64_t fr = pmm_free_pages() * 4, tot = fr + 262144;
        vs(s, "MemTotal:       "); vn(s, tot); vs(s, " kB\nMemFree:        "); vn(s, fr); vs(s, " kB\nMemAvailable:   "); vn(s, fr);
        vs(s, " kB\nBuffers:        0 kB\nCached:         0 kB\nSwapCached:     0 kB\nSwapTotal:      0 kB\nSwapFree:       0 kB\nHugePages_Total:       0\nHugepagesize:       2048 kB\n");
    }
    else if (!strcmp(tok, "$uptime")) { uint64_t t = timer_get_ticks(); vn(s, t / 100); vs(s, "."); vn(s, (t / 10) % 10); vn(s, t % 10); vs(s, " "); vn(s, t / 100); vs(s, ".00\n"); }
    else if (!strcmp(tok, "$gstat")) {
        for (int i = -1; i < ncpu; i++) { vs(s, "cpu"); if (i >= 0) vn(s, (uint64_t)i); vs(s, " 0 0 0 0 0 0 0 0 0 0\n"); }
        vs(s, "btime "); vn(s, g->epoch0); vs(s, "\nprocesses 100\nprocs_running 1\n");
    }
    else if (!strcmp(tok, "$maps")) {
        const char* hx = "0123456789abcdef";
        struct { uint64_t a, b; const char* p; const char* n; } r[3] = {
            { g->brk_start, g->brk_ende, "rw-p", "[heap]" },
            { USER_STACK_TOP - 2048 * PG, USER_STACK_TOP, "rw-p", "[stack]" }, { 0, 0, 0, 0 } };
        for (int i = 0; i < 2; i++) {
            if (r[i].b <= r[i].a) continue;
            for (int w = 0; w < 2; w++) { uint64_t v = w ? r[i].b : r[i].a; int st = 0; for (int k = 15; k >= 0; k--) { int d = (int)((v >> (k * 4)) & 15); if (d || st || k < 8) { st = 1; if (s->n < 8190) s->b[s->n++] = hx[d]; } } vs(s, w ? " " : "-"); }
            vs(s, r[i].p); vs(s, " 00000000 00:00 0                          "); vs(s, r[i].n); vs(s, "\n");
        }
    }
    else if (!strcmp(tok, "$pstatus")) {
        int nt = g->nthreads; struct la_pinfo* pi = 0; for (int i = 0; i < LA_MAXPROZ * 2; i++) if (ptab[i].zustand && ptab[i].pid == g->pid) pi = &ptab[i];
        vs(s, "Name:\t"); { const char* nm = g->exe; for (const char* q = g->exe; *q; q++) if (*q == '/') nm = q + 1; vs(s, nm); }
        vs(s, "\nState:\tR (running)\nTgid:\t"); vn(s, (uint64_t)g->pid); vs(s, "\nPid:\t"); vn(s, (uint64_t)g->pid); vs(s, "\nPPid:\t"); vn(s, pi ? (uint64_t)pi->ppid : 1);
        vs(s, "\nUid:\t1000\t1000\t1000\t1000\nGid:\t1000\t1000\t1000\t1000\nThreads:\t"); vn(s, (uint64_t)nt);
        vs(s, "\nVmSize:\t  65536 kB\nVmRSS:\t  16384 kB\nSigPnd:\t0000000000000000\nSigBlk:\t0000000000000000\nCapEff:\t0000000000000000\n");
    }
    else if (!strcmp(tok, "$pstat")) {
        struct la_pinfo* pi = 0; for (int i = 0; i < LA_MAXPROZ * 2; i++) if (ptab[i].zustand && ptab[i].pid == g->pid) pi = &ptab[i];
        vn(s, (uint64_t)g->pid); vs(s, " ("); { const char* nm = g->exe; for (const char* q = g->exe; *q; q++) if (*q == '/') nm = q + 1; vs(s, nm); }
        vs(s, ") R "); vn(s, pi ? (uint64_t)pi->ppid : 1); vs(s, " "); vn(s, (uint64_t)g->pid); vs(s, " "); vn(s, (uint64_t)g->pid);
        vs(s, " 0 -1 0 0 0 0 0 0 0 0 0 20 0 "); vn(s, (uint64_t)g->nthreads); vs(s, " 0 0 67108864 4096 18446744073709551615 0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n");
    }
    else if (!strcmp(tok, "$pstatm")) vs(s, "16384 4096 0 0 0 0 0\n");
    else if (!strcmp(tok, "$pcmdline")) { vs(s, g->exe); if (s->n < 8190) s->b[s->n++] = 0; }
    else if (!strcmp(tok, "$comm")) { const char* nm = g->exe; for (const char* q = g->exe; *q; q++) if (*q == '/') nm = q + 1; vs(s, nm); vs(s, "\n"); }
    else if (!strcmp(tok, "$limits")) vs(s, "Limit                     Soft Limit           Hard Limit           Units\nMax open files            1024                 1048576              files\nMax stack size            524288               unlimited            bytes\n");
    else if (!strcmp(tok, "$mountinfo") || !strcmp(tok, "$mounts")) {
        int info = tok[2] == 'o' && tok[6] == 'i';
        int n = g->ns ? g->ns->n : 1;
        for (int i = 0; i < n; i++) {
            const char* mp = g->ns ? g->ns->e[i].ansicht : "/";
            int art = g->ns ? g->ns->e[i].art : 0;
            const char* fs = art == 1 ? "tmpfs" : art == 2 ? "proc" : art == 3 ? "sysfs" : (i == 0 ? "ext2" : "ext2");
            if (info) { vn(s, (uint64_t)(20 + i)); vs(s, " "); vn(s, i ? 20 : 1); vs(s, " 0:"); vn(s, (uint64_t)(30 + i)); vs(s, " / "); vs(s, mp); vs(s, " rw,relatime - "); vs(s, fs); vs(s, " "); vs(s, fs); vs(s, " rw\n"); }
            else { vs(s, fs); vs(s, " "); vs(s, mp); vs(s, " "); vs(s, fs); vs(s, " rw,relatime 0 0\n"); }
        }
    }
    else if (!strcmp(tok, "$exe")) vs(s, g->exe);
    else if (!strcmp(tok, "$cwd")) vs(s, g->cwd);
}
/* 0 = nicht vorhanden, 1 = Datei, 2 = Verzeichnis, 3 = Symlink. Inhalt (Datei/Link) bzw. Liste ("d|f|l"+Name+'\n') in s. fallback: auch /etc-Ersatzdateien. */
static int virt_gen(struct la_proz* g, const char* n, struct vsb* s, int fallback) {
    char k[300];
    if (!virt_kanon(g, n, k, sizeof k)) return 0;
    int l = (int)strlen(k);
    while (l > 1 && k[l - 1] == '/') k[--l] = 0;
    if (!strcmp(k, "/proc") || !strcmp(k, "/sys") || (fallback && !strcmp(k, "/etc"))) { /* Verzeichnis, unten */ }
    /* /proc/@/fd: dynamisch */
    if (!strcmp(k, "/proc/@/task")) { vs(s, "d.\n"); vs(s, "d"); vn(s, (uint64_t)g->pid); vs(s, "\n"); return 2; }   /* Chromium prueft st_nlink == 3 (ein Thread) */
    if (!strcmp(k, "/proc/@/fd")) { vs(s, "d.\n"); for (int i = 0; i < LA_FDS; i++) if (g->fd[i] && g->fd[i] != (struct la_fd*)1) { vs(s, "l"); vn(s, (uint64_t)i); vs(s, "\n"); } return 2; }
    if (!strncmp(k, "/proc/@/fd/", 11)) {
        int v = 0; const char* q = k + 11; if (!*q) return 0; while (*q >= '0' && *q <= '9') v = v * 10 + (*q++ - '0');
        if (*q || v >= LA_FDS || !g->fd[v] || g->fd[v] == (struct la_fd*)1) return 0;
        struct la_fd* f = g->fd[v];
        if (f->art == FD_PIPE) vs(s, "pipe:[1]"); else if (f->art == FD_SOCK) vs(s, "socket:[1]"); else if (f->art == FD_EVENT) vs(s, "anon_inode:[eventfd]"); else if (f->art == FD_EPOLL) vs(s, "anon_inode:[eventpoll]");
        else if (f->art == FD_EXT || f->art == FD_VIRT || (f->gp[0] && f->art != FD_PIPE && f->art != FD_SOCK)) vs(s, f->gp[0] ? f->gp : "/");   /* Pfad in der Ansicht des Prozesses (bwrap prueft damit Bind-Ziele) */
        else if (f->art == FD_TTY) vs(s, "/dev/tty"); else if (f->art == FD_NULL) vs(s, "/dev/null"); else if (f->art == FD_ZERO) vs(s, "/dev/zero"); else if (f->art == FD_ZUFALL) vs(s, "/dev/urandom");
        else { const char* p = f->pfad; int wl = (int)strlen(g->wurzel); if (!strncmp(p, g->wurzel, (size_t)wl)) { p += wl; if (!*p) vs(s, "/"); } else vs(s, "/host"); for (; *p; p++) { if (s->n < 8190) s->b[s->n++] = *p == '\\' ? '/' : *p; } }
        return 3;
    }
    for (int i = 0; i < VTAB_N; i++) {
        if (vtab[i].art == 1 && !fallback) continue;
        if (!strcmp(vtab[i].pfad, k)) {
            const char* c = vtab[i].inhalt;
            if (c[0] == '$') virt_dyn(g, c, s); else vs(s, c);
            virt_schreibbar = vtab[i].art == 3;
            return vtab[i].art == 2 ? 3 : 1;
        }
    }
    /* Verzeichnis: alle Tabelleneintraege darunter */
    int found = 0;
    for (int i = 0; i < VTAB_N; i++) {
        if (vtab[i].art == 1 && !fallback) continue;
        const char* p = vtab[i].pfad;
        if (strncmp(p, k, (size_t)l) || p[l] != '/') continue;
        found = 1;
        const char* c = p + l + 1; int cl = 0; while (c[cl] && c[cl] != '/') cl++;
        char t = c[cl] ? 'd' : (vtab[i].art == 2 ? 'l' : 'f');
        int dup = 0;
        for (int j = 0; j < s->n; ) { if (vnamen_gleich(s->b + j + 1, c, cl) && s->b[j + 1 + cl] == '\n') { dup = 1; break; } while (j < s->n && s->b[j] != '\n') j++; j++; }
        if (dup) continue;
        if (s->n + cl + 3 < 8190) { s->b[s->n++] = t; for (int q = 0; q < cl; q++) s->b[s->n++] = c[q]; s->b[s->n++] = '\n'; }
    }
    if (!strcmp(k, "/proc")) { found = 1; vs(s, "dself\ndthread-self\nd"); vn(s, (uint64_t)g->pid); vs(s, "\n"); }
    if (!strcmp(k, "/proc/@")) { found = 1; vs(s, "dfd\n"); }
    if (!found) return 0;
    return 2;
}
/* Ersetzt f durch eine virtuelle Datei/ein virtuelles Verzeichnis. 1 = erledigt, 0 = kein virtueller Pfad, <0 Fehler */
static int64_t virt_oeffnen(struct la_proz* g, const char* n, int flags, struct la_fd* f, int fallback) {
    struct vsb s; s.n = 0; s.b = kmalloc(8192);
    if (!s.b) return -L_ENOMEM;
    virt_schreibbar = 0;
    int r = virt_gen(g, n, &s, fallback);
    if (!r) { kfree(s.b); return 0; }
    int schreibbar = virt_schreibbar && r == 1;
    if (r == 3) {   /* Symlink geoeffnet: auf das Ziel zeigen lassen ist nicht moeglich -> wie leere Datei */
        s.n = 0;
    }
    if ((flags & 3) != 0 && r != 2 && !schreibbar) { kfree(s.b); return -L_EACCES; }
    s.b[s.n] = 0;
    f->art = FD_VIRT; f->vbuf = s.b; f->vlen = s.n; f->vpos = 0; f->vdir = (r == 2); f->dev = schreibbar ? 2 : 0;
    { int k = 0; while (n[k] && k < 159) { f->gp[k] = n[k]; f->pfad[k] = n[k]; k++; } f->gp[k] = 0; f->pfad[k] = 0; }   /* pfad: global (openat relativ), gp: Ansicht (l_open_in ueberschreibt) */
    return 1;
}

/* ───── Namensraeume (bubblewrap / Steams pressure-vessel) ─────
 * Benutzer-Namensraum: es gibt in der Linux-Schicht ohnehin nur einen Benutzer (UID 1000); CLONE_NEWUSER wird angenommen,
 * uid_map/gid_map/setgroups nehmen Schreiben an. PID-, Netz-, IPC-, UTS-Namensraum: angenommen, ohne Wirkung.
 * Mount-Namensraum: echte Tabelle je Prozessgruppe (struct la_ns), die beim Zugriff jeden Ansichtspfad in den globalen
 * Gastpfad uebersetzt (ns_global). Bind-Mounts merken das Ziel, tmpfs bekommt einen frischen Ordner unter
 * /tmp/.w95ns-<pid>-<n>, proc/sysfs/devpts zeigen auf /proc, /sys, /dev/pts. pivot_root baut die Tabelle neu auf.
 * Bewusste Vereinfachungen: absolute Symlinks innerhalb eines gebundenen Baums werden global aufgeloest; tmpfs-Ordner
 * bleiben nach dem Prozessende liegen (unter /tmp); keine Weitergabe von Mounts zwischen Namensraeumen (MS_SHARED/SLAVE
 * werden angenommen, wirken aber nicht). */
/* ns_aus: 1 = Pfad ist schon global (openat relativ zu einem /proc-Ordner) */
static void ns_global(struct la_proz* g, const char* ansicht, char* out, int max) {
    char tmp[300]; int k = 0;
    if (!g || !g->ns || ns_aus) { if (out != ansicht) { while (ansicht[k] && k < max - 1) { out[k] = ansicht[k]; k++; } out[k] = 0; } return; }
    struct la_ns* ns = g->ns; int best = 0, bl = -1;
    for (int i = 0; i < ns->n; i++) {
        const char* a = ns->e[i].ansicht; int l = (int)strlen(a);
        if (l == 1 && a[0] == '/') l = 0;
        if (l && (strncmp(ansicht, a, (size_t)l) || (ansicht[l] != '/' && ansicht[l] != 0))) continue;
        if (l >= bl) { bl = l; best = i; }
    }
    const char* gl = ns->e[best].global; const char* rest = ansicht + bl;
    while (gl[k] && k < 290) { tmp[k] = gl[k]; k++; }
    if (*rest) { if (k && tmp[k - 1] == '/' && rest[0] == '/') rest++; if (k && tmp[k - 1] != '/' && rest[0] != '/') tmp[k++] = '/'; while (*rest && k < 298) tmp[k++] = *rest++; }
    tmp[k] = 0;
    norm("/", tmp, out, max);
}
static void ns_norm(struct la_proz* g, const char* gast, char* out, int max) {
    char v[300]; norm(g->cwd, gast, v, sizeof v); ns_global(g, v, out, max);
    /* /dev/fd als Ordner (ls /dev/fd): wie /proc/self/fd. Einzelne /dev/fd/N oeffnet l_open vorher als dup(). */
    if (!strncmp(out, "/dev/fd", 7) && (out[7] == 0 || out[7] == '/')) { char t[300]; int k = 0; const char* a = "/proc/self/fd"; while (*a) t[k++] = *a++; for (int i = 7; out[i] && k < 298; i++) t[k++] = out[i]; t[k] = 0; ns_kopie(out, t, max); }
}
static void ns_los(struct la_ns* ns) { if (ns && --ns->refs <= 0) kfree(ns); }
/* Eigenen Mount-Namensraum anlegen (Kopie des bisherigen bzw. der globalen Sicht) */
static int ns_neu(struct la_proz* g) {
    struct la_ns* n = kmalloc(sizeof *n); if (!n) return -L_ENOMEM;
    if (g->ns) { memcpy(n, g->ns, sizeof *n); ns_los(g->ns); }
    else { memset(n, 0, sizeof *n); n->n = 1; n->e[0].ansicht[0] = '/'; n->e[0].global[0] = '/'; }
    n->refs = 1; g->ns = n;
    return 0;
}
static void ns_kopie(char* d, const char* q, int max) { int k = 0; while (q[k] && k < max - 1) { d[k] = q[k]; k++; } d[k] = 0; }
static int ns_eintrag(struct la_ns* ns, const char* ansicht, const char* global, int art) {
    if (ns->n >= NS_MAX) return -L_ENOMEM;
    ns_kopie(ns->e[ns->n].ansicht, ansicht, 128); ns_kopie(ns->e[ns->n].global, global, 200); ns->e[ns->n].art = (uint8_t)art; ns->n++;
    return 0;
}
/* Ordner (global) im ext2 anlegen, falls noetig samt Elternordner. 0 = ok */
static int ns_ordner(struct la_proz* g, const char* global) {
    if (!g->lx) { char hp[200]; if (host_pfad(g, global, hp, sizeof hp)) return -L_EACCES; return vfs_exists(hp) || vfs_mkdir(hp) >= 0 ? 0 : -L_EACCES; }
    uint32_t ino, par; char name[264];
    int r = lx_aufloesen(g->lx, LX_ROOT, global, 1, &ino, &par, name);
    if (r == 0) return 0;
    if (r != -L_ENOENT || !name[0] || !par) return r;
    return lx_mkdir(g->lx, par, name, 040777, 1000, 1000, &ino);
}
static int ns_ist_unter(const char* p, const char* basis, const char** rest) {
    int l = (int)strlen(basis);
    if (l == 1 && basis[0] == '/') { *rest = p; return 1; }
    if (strncmp(p, basis, (size_t)l) || (p[l] != '/' && p[l] != 0)) return 0;
    *rest = p[l] ? p + l : "/"; return 1;
}
#define MS_RDONLY_ 1
#define MS_REMOUNT_ 32
#define MS_BIND_ 4096
#define MS_MOVE_ 8192
static int64_t l_mount(struct la_proz* g, uint64_t quelle, uint64_t ziel, uint64_t typ, uint64_t flags) {
    char q[300], z[300], t[32], zv[300], qg[300];
    q[0] = t[0] = 0;
    if (ok_str(g, ziel, z, sizeof z) < 0) return -L_EFAULT;
    if (quelle && ok_str(g, quelle, q, sizeof q) < 0) return -L_EFAULT;
    if (typ && ok_str(g, typ, t, sizeof t) < 0) return -L_EFAULT;
    if (!g->ns) return -1;   /* EPERM: nur in einem eigenen Mount-Namensraum */
    norm(g->cwd, z, zv, sizeof zv);
    if (flags & MS_REMOUNT_) return 0;                                  /* nur Flags (ro, nosuid ...): angenommen */
    if (!(flags & (MS_BIND_ | MS_MOVE_)) && (flags & ((1 << 17) | (1 << 18) | (1 << 19) | (1 << 20)))) return 0;   /* Weitergabe-Art */
    if (flags & MS_MOVE_) {
        char qv[300]; norm(g->cwd, q, qv, sizeof qv);
        for (int i = g->ns->n - 1; i > 0; i--) if (!strcmp(g->ns->e[i].ansicht, qv)) { ns_kopie(g->ns->e[i].ansicht, zv, 128); return 0; }
        return -L_EINVAL;
    }
    if (flags & MS_BIND_) {
        ns_norm(g, q, qg, sizeof qg);
        return ns_eintrag(g->ns, zv, qg, 0);
    }
    if (!strcmp(t, "tmpfs")) {
        char gl[64]; int k = 0; const char* a = "/tmp/.w95ns-"; while (*a) gl[k++] = *a++;
        { uint64_t v = (uint64_t)g->pid; char d[12]; int m = 0; do { d[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) gl[k++] = d[--m]; }
        static uint32_t ns_tmp_lauf;   /* PIDs werden wiederverwendet: Zaehler ueber alle Prozesse + Zeit */
        gl[k++] = '-'; { uint64_t v = ((uint64_t)++ns_tmp_lauf << 20) ^ (timer_get_ticks() & 0xFFFFF); char d[24]; int m = 0; do { d[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) gl[k++] = d[--m]; }
        gl[k] = 0;
        { uint32_t ti, tp; char tn[264]; if (g->lx && lx_aufloesen(g->lx, LX_ROOT, gl, 0, &ti, &tp, tn) == 0) return -L_EEXIST; }
        int r = ns_ordner(g, gl); if (r < 0) return r;
        return ns_eintrag(g->ns, zv, gl, 1);
    }
    if (!strcmp(t, "proc")) return ns_eintrag(g->ns, zv, "/proc", 2);
    if (!strcmp(t, "sysfs") || !strcmp(t, "cgroup") || !strcmp(t, "cgroup2")) return ns_eintrag(g->ns, zv, !strcmp(t, "sysfs") ? "/sys" : "/sys/fs/cgroup", 3);
    if (!strcmp(t, "devpts")) return ns_eintrag(g->ns, zv, "/dev/pts", 3);
    if (!strcmp(t, "mqueue")) return ns_eintrag(g->ns, zv, "/dev/mqueue", 3);
    return -19;   /* ENODEV: unbekanntes Dateisystem */
}
static int64_t l_umount2(struct la_proz* g, uint64_t ziel) {
    char z[300], zv[300];
    if (ok_str(g, ziel, z, sizeof z) < 0) return -L_EFAULT;
    if (!g->ns) return -1;
    norm(g->cwd, z, zv, sizeof zv);
    if (!strcmp(zv, "/")) return 0;   /* nach pivot_root(".", "."): alte Wurzel liegt schon nicht mehr in der Tabelle */
    int gefunden = 0;
    /* den Mount und alles darunter entfernen (MNT_DETACH-artig) */
    for (int i = g->ns->n - 1; i > 0; i--) {
        const char* rest;
        if (ns_ist_unter(g->ns->e[i].ansicht, zv, &rest)) {
            if (!strcmp(g->ns->e[i].ansicht, zv)) gefunden = 1;
            for (int j = i; j < g->ns->n - 1; j++) g->ns->e[j] = g->ns->e[j + 1];
            g->ns->n--;
        }
    }
    return gefunden ? 0 : -L_EINVAL;
}
static int64_t l_pivot_root(struct la_proz* g, uint64_t neu, uint64_t alt) {
    char a[300], b[300], nv[300], av[300], ng[300];
    if (ok_str(g, neu, a, sizeof a) < 0 || ok_str(g, alt, b, sizeof b) < 0) return -L_EFAULT;
    if (!g->ns) return -1;
    norm(g->cwd, a, nv, sizeof nv); norm(g->cwd, b, av, sizeof av);
    const char* arel;
    if (!ns_ist_unter(av, nv, &arel)) return -L_EINVAL;   /* put_old muss unter new_root liegen */
    ns_global(g, nv, ng, sizeof ng);
    struct la_ns* alt_ns = kmalloc(sizeof *alt_ns); if (!alt_ns) return -L_ENOMEM;
    memcpy(alt_ns, g->ns, sizeof *alt_ns);
    struct la_ns* n = g->ns;
    n->n = 1; ns_kopie(n->e[0].ansicht, "/", 128); ns_kopie(n->e[0].global, ng, 200); n->e[0].art = 0;
    int stapel = !strcmp(arel, "/");   /* pivot_root(".", "."): alte Wurzel liegt ueber der neuen und wird gleich abgehaengt */
    /* alte Wurzel und ihre Mounts unter put_old (ausser bei "." "."). */
    if (!stapel) for (int i = 0; i < alt_ns->n; i++) {
        const char* rest;
        if (ns_ist_unter(alt_ns->e[i].ansicht, nv, &rest) && strcmp(alt_ns->e[i].ansicht, "/")) continue;   /* gehoert zur neuen Wurzel */
        char ziel[300]; int k = 0; const char* p = arel; while (*p && k < 250) ziel[k++] = *p++;
        const char* r2 = alt_ns->e[i].ansicht; if (!strcmp(r2, "/")) r2 = "";
        while (*r2 && k < 298) ziel[k++] = *r2++;
        ziel[k] = 0;
        ns_eintrag(n, ziel, alt_ns->e[i].global, alt_ns->e[i].art);
    }
    /* Mounts unterhalb der neuen Wurzel: umziehen */
    for (int i = 0; i < alt_ns->n; i++) {
        const char* rest;
        if (!strcmp(alt_ns->e[i].ansicht, nv) && i == 0) continue;
        if (!ns_ist_unter(alt_ns->e[i].ansicht, nv, &rest) || !strcmp(alt_ns->e[i].ansicht, nv) || (nv[1] == 0)) continue;
        ns_eintrag(n, rest, alt_ns->e[i].global, alt_ns->e[i].art);
    }
    kfree(alt_ns);
    /* Arbeitsordner mitnehmen */
    { const char* rest; char c[300];
      if (ns_ist_unter(g->cwd, nv, &rest)) ns_kopie(c, rest, sizeof c);
      else { int k = 0; const char* p = arel; while (*p && k < 250) c[k++] = *p++; const char* r2 = strcmp(g->cwd, "/") ? g->cwd : ""; while (*r2 && k < 298) c[k++] = *r2++; c[k] = 0; if (stapel) ns_kopie(c, "/", sizeof c); }
      ns_kopie(g->cwd, c, sizeof g->cwd); }
    return 0;
}
/* clone/unshare: Namensraum-Flags */
#define CL_NEWNS 0x20000ULL
#define CL_NEWALLE (0x20000ULL | 0x02000000ULL | 0x04000000ULL | 0x08000000ULL | 0x10000000ULL | 0x20000000ULL | 0x40000000ULL)
static int64_t l_unshare(struct la_proz* g, uint64_t flags) {
    if (flags & CL_NEWNS) { int r = ns_neu(g); if (r < 0) return r; }
    return 0;
}
static int64_t l_capget(struct la_proz* g, uint64_t kopf, uint64_t daten) {
    if (!ok_ptr(g, kopf, 8)) return -L_EFAULT;
    uint32_t* h = (uint32_t*)kopf;
    if (h[0] != 0x19980330 && h[0] != 0x20071026 && h[0] != 0x20080522) { h[0] = 0x20080522; return daten ? -L_EINVAL : 0; }
    if (daten) { int n = h[0] == 0x19980330 ? 12 : 24; if (!ok_ptr(g, daten, (uint64_t)n)) return -L_EFAULT; memset((void*)daten, 0, (size_t)n); }
    return 0;
}
static int anzeige_oeffnen(void);
static struct la_shm g_fb_shm;
static int64_t l_open_in(struct la_proz* g, const char* gast, int flags, struct la_fd* f) {
    char hp[200];
    { char vn_[300]; ns_norm(g, gast, vn_, sizeof vn_); if (virt_erlaubt_pfad(vn_)) { int64_t vr = virt_oeffnen(g, vn_, flags, f, 0);
        if (vr > 0) { char an[300]; norm(g->cwd, gast, an, sizeof an); int k = 0; while (an[k] && k < 159) { f->gp[k] = an[k]; k++; } f->gp[k] = 0; }   /* Ansicht (readlink /proc/self/fd/N) */
        if (vr) return vr < 0 ? vr : 0; return -L_ENOENT; } }
    int sp = host_pfad(g, gast, hp, sizeof hp);
    if (sp == 5) { int r = anzeige_oeffnen(); if (r < 0) return r; f->art = FD_SHM; f->dev = 1; f->shm = &g_fb_shm; return 0; }
    if (sp == 6) { int r = anzeige_oeffnen(); if (r < 0) return r; f->art = FD_INPUT; return 0; }
    if (sp == 7 || sp == 8) {   /* ALSA: nur fuer 64-Bit-Programme (32 Bit hat andere Strukturen) */
        if (g->ist32) return -L_ENOENT;
        int fe = 0; f->snd = lsnd_oeffnen(sp - 6, &fe); if (!f->snd) return fe ? fe : -L_ENOENT;
        f->art = FD_SND; f->nonblock = (flags & 04000) != 0; return 0;
    }
    if (sp) { f->art = sp == 1 ? FD_NULL : sp == 2 ? FD_ZERO : sp == 3 ? FD_ZUFALL : FD_TTY; return 0; }
    if (!elf_pfad_erlaubt(task_current_id(), hp)) return -L_EACCES;
    struct vfs_dirent e;
    int da = (vfs_stat(hp, &e) == 0);
    if (!da) { char vn_[300]; ns_norm(g, gast, vn_, sizeof vn_); if (vn_[1] == 'e' && vn_[2] == 't' && vn_[3] == 'c') { int64_t vr = virt_oeffnen(g, vn_, flags, f, 1); if (vr) return vr < 0 ? vr : 0; } }
    int dir = (hp[0] == '\\' && hp[1] == 0) || (da && (e.attributes & 0x10));
    if (dir) {
        int h = vfs_opendir(hp);
        if (h < 0) return -L_ENOENT;
        f->art = FD_VERZ; f->h = h;
    } else {
        if (flags & 0x10000) return da ? -L_ENOTDIR : -L_ENOENT;
        if (da && (flags & 0x80) && (flags & 0x40)) return -L_EEXIST;
        if (!da) {
            if (!(flags & 0x40)) return -L_ENOENT;
            if (vfs_create(hp) < 0) return -L_EACCES;
        } else if ((flags & 0x200) && (flags & 3)) {
            vfs_delete(hp);
            if (vfs_create(hp) < 0) return -L_EACCES;
        }
        int h = vfs_open(hp);
        if (h < 0) return -L_ENOENT;
        f->art = FD_DATEI; f->h = h;
        if (flags & 0x400) { f->angehaengt = 1; vfs_seek(h, 0, VFS_SEEK_END); }
    }
    int k = 0; while (hp[k] && k < 159) { f->pfad[k] = hp[k]; k++; } f->pfad[k] = 0;
    return 0;
}
/* /dev/fd/N, /proc/self/fd/N, /dev/stdin|stdout|stderr: dasselbe offene Objekt wie Deskriptor N (bash-Prozessersetzung
   "<(...)", Steams setup.sh). Wie dup(): gemeinsamer Zustand, auch fuer Pipes. -1 = kein solcher Pfad. */
static int fd_pfad_nummer(struct la_proz* g, const char* gast) {
    char n[300]; norm(g->cwd, gast, n, sizeof n);
    const char* z = 0;
    if (!memcmp(n, "/dev/fd/", 8)) z = n + 8;
    else if (!memcmp(n, "/proc/self/fd/", 14)) z = n + 14;
    else if (!strcmp(n, "/dev/stdin")) return 0;
    else if (!strcmp(n, "/dev/stdout")) return 1;
    else if (!strcmp(n, "/dev/stderr")) return 2;
    if (!z || !*z) return -1;
    int v = 0; for (; *z; z++) { if (*z < '0' || *z > '9' || v > 100000) return -1; v = v * 10 + (*z - '0'); }
    return v;
}
static int64_t l_open(struct la_proz* g, const char* gast, int flags) {
    int fn = fd_pfad_nummer(g, gast);
    if (fn >= 0) {
        struct la_fd* of = fd_hol(g, fn); if (!of) return -L_ENOENT;
        int nn = fd_frei(g, 0); if (nn < 0) return -L_EMFILE;
        if (of->art == FD_SHM && of->shm && (flags & 3) == 0) {   /* Chromium: Nur-Lese-Zugriff auf Speicherobjekt ueber /proc/self/fd/N (fcntl F_GETFL muss O_RDONLY melden) */
            struct la_fd* nf = fd_neu(FD_SHM); if (!nf) return -L_ENOMEM;
            nf->shm = of->shm; of->shm->refs++; nf->xrd = 1; g->fd[nn] = nf; g->cloexec[nn] = (flags & 0x80000) ? 1 : 0;
            return nn;
        }
        of->refs++; g->fd[nn] = of; g->cloexec[nn] = (flags & 0x80000) ? 1 : 0;
        return nn;
    }
    int n = fd_frei(g, 0);
    if (n < 0) return -L_EMFILE;
    struct la_fd* f = fd_neu(FD_FREI);
    if (!f) return -L_ENOMEM;
    if (flags & 0x800) f->nonblock = 1;
    int64_t r = l_open_in(g, gast, flags, f);
    if (r < 0) { kfree(f); return r; }
    if (!f->gp[0] && f->art != FD_PIPE && f->art != FD_SOCK) { char an[300]; norm(g->cwd, gast, an, sizeof an); int k = 0; while (an[k] && k < 159) { f->gp[k] = an[k]; k++; } f->gp[k] = 0; }
    g->fd[n] = f; g->cloexec[n] = (flags & 0x80000) ? 1 : 0;
    return n;
}


/* ───── Anzeige (/dev/fb0) und Eingabe (/dev/input/event0) ─────
 * Der Bildspeicher ist ein gemeinsames Speicherobjekt (mmap-bar); das Fenster "Linux-Anzeige" zeigt ihn.
 * Tastatur und Maus des Fensters kommen als Linux-Eingabeereignisse (Tasten, absolute Zeigerposition, Rad). */
#include "wm.h"
#include "mouse.h"
#include "framebuffer.h"
#define FB_W 800
#define FB_H 600
#define MOUSE_L 1
static uint8_t* g_fb_mem;
static int g_fb_win = -1;
struct ie { uint16_t t, c; int32_t v; };
static struct ie g_ie[2048];
static volatile uint32_t g_ie_w, g_ie_r;
static int g_ie_x, g_ie_y;
static uint8_t g_ie_tasten;   /* gedrueckte Maustasten (Bit0 links, 1 rechts, 2 Mitte) */
static void ie_put(uint16_t t, uint16_t c, int32_t v) {
    if (g_ie_w - g_ie_r >= 2048) return;
    struct ie* e = &g_ie[g_ie_w & 2047]; e->t = t; e->c = c; e->v = v;
    g_ie_w++;
    task_wecken((void*)&g_ie_w);
}
#define IE_SYN() ie_put(0, 0, 0)
static int ie_taste(unsigned char c, int* shift) {
    static const char r1[] = "1234567890-=", s1[] = "!@#$%^&*()_+";
    static const char r2[] = "qwertyuiop[]", s2[] = "QWERTYUIOP{}";
    static const char r3[] = "asdfghjkl;'", s3[] = "ASDFGHJKL:\"";
    static const char r4[] = "zxcvbnm,./", s4[] = "ZXCVBNM<>?";
    *shift = 0;
    for (int i = 0; r1[i]; i++) { if (c == (unsigned char)r1[i]) return 2 + i; if (c == (unsigned char)s1[i]) { *shift = 1; return 2 + i; } }
    for (int i = 0; r2[i]; i++) { if (c == (unsigned char)r2[i]) return 16 + i; if (c == (unsigned char)s2[i]) { *shift = 1; return 16 + i; } }
    for (int i = 0; r3[i]; i++) { if (c == (unsigned char)r3[i]) return 30 + i; if (c == (unsigned char)s3[i]) { *shift = 1; return 30 + i; } }
    for (int i = 0; r4[i]; i++) { if (c == (unsigned char)r4[i]) return 44 + i; if (c == (unsigned char)s4[i]) { *shift = 1; return 44 + i; } }
    switch (c) {
        case '`': return 41; case '~': *shift = 1; return 41;
        case '\\': return 43; case '|': *shift = 1; return 43;
        case ' ': return 57; case '\t': return 15; case '\n': case '\r': return 28; case 8: return 14; case 27: return 1;
        case 0x1C: return 103; case 0x1D: return 108; case 0x1E: return 105; case 0x1F: return 106;
        case 0x01: return 102; case 0x02: return 107; case 0x03: return 110; case 0x7F: return 111;
        case 0x0B: return 104; case 0x0C: return 109;   /* Bild auf / ab */
    }
    if (c >= 0x0E && c <= 0x19 && c != 0x0B && c != 0x0C) { int n = c - 0x0E; return n < 10 ? 59 + n : 87 + (n - 10); }   /* F1..F12 */
    return 0;
}
static void ie_taste_senden(int code, int shift, int strg) {
    if (strg) { ie_put(1, 29, 1); IE_SYN(); }
    if (shift) { ie_put(1, 42, 1); IE_SYN(); }
    ie_put(1, (uint16_t)code, 1); IE_SYN();
    ie_put(1, (uint16_t)code, 0); IE_SYN();
    if (shift) { ie_put(1, 42, 0); IE_SYN(); }
    if (strg) { ie_put(1, 29, 0); IE_SYN(); }
}
static void anzeige_tasten(int pos) {
    static const struct { uint8_t bit, mb; uint16_t code; } tb[3] = { {1, MOUSE_LEFT, 0x110}, {2, MOUSE_RIGHT, 0x111}, {4, MOUSE_MIDDLE, 0x112} };
    uint8_t neu = 0;
    for (int i = 0; i < 3; i++) if (mouse_button_held(tb[i].mb)) neu |= tb[i].bit;
    if (!pos) neu &= g_ie_tasten;   /* ausserhalb des Fensters: nur Loslassen melden */
    for (int i = 0; i < 3; i++) if ((neu ^ g_ie_tasten) & tb[i].bit) { ie_put(1, tb[i].code, (neu & tb[i].bit) ? 1 : 0); IE_SYN(); }
    g_ie_tasten = neu;
}
static void anzeige_paint(int win, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)win;
    if (!g_fb_mem) return;
    uint32_t cw = w < FB_W ? w : FB_W, ch = h < FB_H ? h : FB_H;
    if (cw == FB_W) fb_puffer_kopieren((int32_t)x, (int32_t)y, (const uint32_t*)g_fb_mem, FB_W, ch);
    else for (uint32_t r = 0; r < ch; r++) fb_puffer_kopieren((int32_t)x, (int32_t)y + (int32_t)r, (const uint32_t*)(g_fb_mem + (size_t)r * FB_W * 4), cw, 1);
}
static void anzeige_event(int win, int typ, int p1, int p2) {
    int32_t ox, oy; wm_client_offset(win, &ox, &oy);
    switch (typ) {
        case WM_EVENT_CLOSE: wm_destroy_window(win); g_fb_win = -1; break;
        case WM_EVENT_MOVE: case WM_EVENT_CLICK: case WM_EVENT_RKLICK: {
            int x = p1 - ox, y = p2 - oy;
            if (x < 0) x = 0; if (y < 0) y = 0; if (x >= FB_W) x = FB_W - 1; if (y >= FB_H) y = FB_H - 1;
            if (x != g_ie_x || y != g_ie_y) { g_ie_x = x; g_ie_y = y; ie_put(3, 0, x); ie_put(3, 1, y); IE_SYN(); }
            anzeige_tasten(1);
            break;
        }
        case WM_EVENT_SCROLL: ie_put(2, 8, -p1); IE_SYN(); break;
        case WM_EVENT_KEY: return;   /* Tasten kommen roh ueber linux_anzeige_roh */
        case 0x7777: {
            unsigned char c = (unsigned char)p1; int strg = p2 & 1, sh = 0, code;
            if (strg && c >= 1 && c <= 26 && c != 8 && c != 9 && c != 10 && c != 13) c = (unsigned char)(c + 96);
            code = ie_taste(c, &sh);
            if (code) ie_taste_senden(code, sh || (p2 & 2), strg);
            break;
        }
    }
}
static uint8_t g_roh_unten[256]; static int g_zeiger_form = -1;
int linux_anzeige_zeigerform(void) { return g_zeiger_form; }
/* Set-1-Scancode (| 0x100 erweitert) -> Linux-KEY_*; Loslassen wird gemeldet, solange die Taste als gedrueckt gilt, auch ohne Fokus */
void linux_anzeige_roh(int key, int down, int fokus) {
    if (g_fb_win < 0) return;
    int ext = (key & 0x100) != 0, c = key & 0x7F, ev = c;
    if (ext) switch (c) { case 0x1C: ev = 96; break; case 0x1D: ev = 97; break; case 0x35: ev = 98; break; case 0x38: ev = 100; break; case 0x47: ev = 102; break; case 0x48: ev = 103; break; case 0x49: ev = 104; break; case 0x4B: ev = 105; break; case 0x4D: ev = 106; break; case 0x4F: ev = 107; break; case 0x50: ev = 108; break; case 0x51: ev = 109; break; case 0x52: ev = 110; break; case 0x53: ev = 111; break; case 0x5B: ev = 125; break; case 0x5C: ev = 126; break; case 0x5D: ev = 127; break; default: return; }
    if (down) { if (!fokus) return; int wdh = g_roh_unten[ev & 255]; g_roh_unten[ev & 255] = 1; ie_put(1, (uint16_t)ev, wdh ? 2 : 1); IE_SYN(); }
    else if (g_roh_unten[ev & 255]) { g_roh_unten[ev & 255] = 0; ie_put(1, (uint16_t)ev, 0); IE_SYN(); }
}
int linux_anzeige_ist(int win) { return win >= 0 && win == g_fb_win; }
int linux_anzeige_mods(int win) { return linux_anzeige_ist(win); }
void linux_anzeige_tick(void) { if (g_fb_win >= 0) anzeige_tasten(0); }
static int anzeige_oeffnen(void) {
    if (!g_fb_mem) {
        g_fb_mem = pmm_alloc_pages_ab((FB_W * FB_H * 4 + 4095) / 4096, 0x1000000ULL);
        if (!g_fb_mem) return -L_ENOMEM;
        uint64_t np = (FB_W * FB_H * 4 + 4095) / 4096;
        g_fb_shm.pg = kmalloc(np * 8); if (!g_fb_shm.pg) { g_fb_mem = 0; return -L_ENOMEM; }
        for (uint64_t i = 0; i < np; i++) g_fb_shm.pg[i] = (uint64_t)g_fb_mem + i * 4096;
        g_fb_shm.npg = np; g_fb_shm.size = FB_W * FB_H * 4;
        memset(g_fb_mem, 0, FB_W * FB_H * 4);
    }
    if (g_fb_win < 0) {
        int w = wm_create_window("Linux-Anzeige", 60, 40, FB_W + 10, FB_H + 28, 0);
        if (w < 0) return -L_ENOMEM;
        g_fb_win = w;
        wm_set_paint_callback(w, anzeige_paint);
        wm_set_event_callback(w, anzeige_event);
        wm_focus_window(w);
    }
    return 0;
}
static void put32(uint32_t* p, int i, uint32_t v) { p[i] = v; }
static int64_t anzeige_ioctl(struct la_proz* g, struct la_fd* f, uint64_t cmd, uint64_t a) {
    if (f->art == FD_SHM) {   /* /dev/fb0 */
        if (cmd == 0x4600 || cmd == 0x4601) {   /* FBIOGET/PUT_VSCREENINFO */
            if (cmd == 0x4601) return 0;
            if (!ok_ptr(g, a, 160)) return -L_EFAULT;
            uint32_t* v = (uint32_t*)a; memset(v, 0, 160);
            put32(v, 0, FB_W); put32(v, 1, FB_H); put32(v, 2, FB_W); put32(v, 3, FB_H); put32(v, 6, 32);
            put32(v, 8, 16); put32(v, 9, 8);    /* rot: Offset 16, Laenge 8 */
            put32(v, 11, 8); put32(v, 12, 8);   /* gruen */
            put32(v, 14, 0); put32(v, 15, 8);   /* blau */
            put32(v, 17, 24); put32(v, 18, 0);  /* transp (Laenge 0 = X8R8G8B8) */
            put32(v, 22, 0xFFFFFFFFu); put32(v, 23, 0xFFFFFFFFu);
            put32(v, 28, 0); put32(v, 29, 0);
            return 0;
        }
        if (cmd == 0x4602) {   /* FBIOGET_FSCREENINFO */
            uint8_t* o = (uint8_t*)a;
            if (!ok_ptr(g, a, 80)) return -L_EFAULT;
            memset(o, 0, 80); memcpy(o, "Win95OS fb", 11);
            if (g->ist32) { *(uint32_t*)(o + 20) = FB_W * FB_H * 4; *(uint32_t*)(o + 24) = 0; *(uint32_t*)(o + 32) = 2; *(uint32_t*)(o + 44) = FB_W * 4; }
            else { *(uint32_t*)(o + 24) = FB_W * FB_H * 4; *(uint32_t*)(o + 28) = 0; *(uint32_t*)(o + 36) = 2; *(uint32_t*)(o + 48) = FB_W * 4; }
            return 0;
        }
        if (cmd == 0x4EF1 && g_fb_win >= 0) {   /* Win95OS: Zeiger an (x | y<<16) im Anzeigebild setzen (fuer gefangene Maus) */
            int32_t cx = 0, cy = 0; uint32_t cw = 0, ch = 0; int x = (int)(a & 0xFFFF), y = (int)((a >> 16) & 0xFFFF);
            wm_get_client_rect(g_fb_win, &cx, &cy, &cw, &ch);
            uint8_t b = (mouse_button_held(MOUSE_LEFT) ? MOUSE_LEFT : 0) | (mouse_button_held(MOUSE_RIGHT) ? MOUSE_RIGHT : 0) | (mouse_button_held(MOUSE_MIDDLE) ? MOUSE_MIDDLE : 0);
            mouse_position_inject(cx + x, cy + y, b); return 0;
        }
        if (cmd == 0x4EF0) { g_zeiger_form = (int)a; return 0; }   /* Win95OS: Zeigerform ueber dem Anzeigefenster (-1 Vorgabe, 0..13 Form, 99 unsichtbar) */
        if (cmd == 0x4606 || cmd == 0x4611 || cmd == 0x4620 || cmd == 0x40044620 || cmd == 0x4604 || cmd == 0x4605) return 0;
        return -L_ENOTTY;
    }
    /* /dev/input/event0 */
    if (((cmd >> 8) & 0xFF) != 'E') return -L_ENOTTY;
    int nr = (int)(cmd & 0xFF); uint64_t len = (cmd >> 16) & 0x3FFF;
    if (nr == 0x01) { if (!ok_ptr(g, a, 4)) return -L_EFAULT; *(uint32_t*)a = 0x010001; return 0; }
    if (nr == 0x02) { if (!ok_ptr(g, a, 8)) return -L_EFAULT; memset((void*)a, 0, 8); ((uint16_t*)a)[0] = 6; ((uint16_t*)a)[1] = 1; ((uint16_t*)a)[2] = 1; return 0; }
    if (nr == 0x06 || nr == 0x07 || nr == 0x08) { if (!ok_ptr(g, a, len)) return -L_EFAULT; const char* s = nr == 0x06 ? "Win95OS Eingabe" : ""; size_t l = strlen(s) + 1; if (l > len) l = len; memcpy((void*)a, s, l); return (int64_t)l; }
    if (nr == 0x90) return 0;   /* EVIOCGRAB */
    if (nr >= 0x20 && nr < 0x40) {   /* EVIOCGBIT */
        if (!ok_ptr(g, a, len)) return -L_EFAULT;
        uint8_t* b = (uint8_t*)a; memset(b, 0, len); int ev = nr - 0x20;
        if (ev == 0) { if (len) b[0] = 0x0F; }
        else if (ev == 1) { for (int k = 1; k < 128 && (uint64_t)(k / 8) < len; k++) b[k / 8] |= 1 << (k % 8); for (int k = 0x110; k <= 0x112 && (uint64_t)(k / 8) < len; k++) b[k / 8] |= 1 << (k % 8); }
        else if (ev == 2) { if (len > 1) b[1] |= 1; }
        else if (ev == 3) { if (len) b[0] = 3; }
        return (int64_t)len;
    }
    if (nr >= 0x40 && nr < 0x80) {   /* EVIOCGABS */
        if (!ok_ptr(g, a, 24)) return -L_EFAULT;
        int32_t* v = (int32_t*)a; memset(v, 0, 24); v[0] = nr == 0x40 ? g_ie_x : g_ie_y; v[2] = nr == 0x40 ? FB_W - 1 : FB_H - 1; return 0;
    }
    return -L_ENOTTY;
}
static int64_t anzeige_lesen(struct la_proz* g, struct la_fd* f, uint64_t buf, uint64_t n) {
    (void)g;
    uint64_t es = g->ist32 ? 16 : 24;
    if (n < es) return -L_EINVAL;
    uint64_t k = 0;
    for (;;) {
        while (k + es <= n && g_ie_r != g_ie_w) {
            struct ie* e = &g_ie[g_ie_r & 2047]; uint64_t t = timer_get_ticks(); uint8_t* o = (uint8_t*)(buf + k);
            if (g->ist32) { ((uint32_t*)o)[0] = (uint32_t)(t / 1000); ((uint32_t*)o)[1] = (uint32_t)((t % 1000) * 1000); o += 8; }
            else { ((uint64_t*)o)[0] = t / 1000; ((uint64_t*)o)[1] = (t % 1000) * 1000; o += 16; }
            ((uint16_t*)o)[0] = e->t; ((uint16_t*)o)[1] = e->c; ((int32_t*)o)[1] = e->v;
            g_ie_r++; k += es;
        }
        if (k) return (int64_t)k;
        if (f->nonblock) return -L_EAGAIN;
        la_schlafen((void*)&g_ie_w, 10);
        if (sig_unterbr()) return -L_EINTR;
    }
}

/* ───── Pipes, Socketpaare, eventfd, poll/epoll ───── */
static int64_t pipe_lesen(struct la_fd* f, uint64_t buf, uint64_t n) {
    struct la_pipe* p = f->pin;
    if (!p) return -L_EBADF;
    for (;;) {
        if (p->cnt >= 4 && f->seq) {   /* eine ganze Nachricht liefern, Rest verwerfen (wie SEQPACKET) */
            uint32_t L = 0;
            for (int i = 0; i < 4; i++) L |= (uint32_t)p->buf[(p->rd + i) % PIPE_GROESSE] << (8 * i);
            p->rd = (p->rd + 4) % PIPE_GROESSE; p->cnt -= 4;
            uint32_t k = L < n ? L : (uint32_t)n;
            if (L > n) { serial_debug_print("[linux] Nachricht abgeschnitten: "); hex64(L); serial_debug_putc(' '); hex64((uint64_t)n); serial_debug_putc('\n'); }
            for (uint32_t i = 0; i < k; i++) ((uint8_t*)buf)[i] = p->buf[(p->rd + (int)i) % PIPE_GROESSE];
            p->rd = (p->rd + (int)L) % PIPE_GROESSE; p->cnt -= (int)L;
            task_wecken(p);
            return (int64_t)k;
        }
        if (p->cnt > 0 && !f->seq) {
            uint64_t k = n < (uint64_t)p->cnt ? n : (uint64_t)p->cnt;
            for (uint64_t i = 0; i < k; i++) ((uint8_t*)buf)[i] = p->buf[(p->rd + (int)i) % PIPE_GROESSE];
            p->rd = (p->rd + (int)k) % PIPE_GROESSE; p->cnt -= (int)k;
            task_wecken(p);
            return (int64_t)k;
        }
        if (p->wrs <= 0) return 0;
        if (f->nonblock) return -L_EAGAIN;
        la_schlafen(p, 10);
        if (sig_unterbr()) return -L_EINTR;
    }
}
static int64_t pipe_schreiben(struct la_fd* f, uint64_t buf, uint64_t n) {
    struct la_pipe* p = f->pout;
    if (!p) return -L_EBADF;
    if (f->seq) {   /* eine Nachricht: Laenge + Inhalt zusammen, ganz oder gar nicht */
        if (n + 4 > PIPE_GROESSE) return -90;
        for (;;) {
            if (p->rdrs <= 0) return -32;
            if (PIPE_GROESSE - p->cnt >= (int)n + 4) break;
            if (f->nonblock) return -L_EAGAIN;
            la_schlafen(p, 10);
            if (sig_unterbr()) return -L_EINTR;
        }
        for (int i = 0; i < 4; i++) p->buf[(p->rd + p->cnt + i) % PIPE_GROESSE] = (uint8_t)(n >> (8 * i));
        p->cnt += 4;
        for (uint64_t i = 0; i < n; i++) p->buf[(p->rd + p->cnt + (int)i) % PIPE_GROESSE] = ((const uint8_t*)buf)[i];
        p->cnt += (int)n;
        task_wecken(p);
        return (int64_t)n;
    }
    uint64_t fertig = 0;
    while (fertig < n) {
        if (p->rdrs <= 0) return fertig ? (int64_t)fertig : -32;   /* EPIPE */
        int frei = PIPE_GROESSE - p->cnt;
        if (frei > 0) {
            uint64_t k = n - fertig < (uint64_t)frei ? n - fertig : (uint64_t)frei;
            for (uint64_t i = 0; i < k; i++) p->buf[(p->rd + p->cnt + (int)i) % PIPE_GROESSE] = ((const uint8_t*)buf)[fertig + i];
            p->cnt += (int)k; fertig += k;
            task_wecken(p);
            continue;
        }
        if (f->nonblock) return fertig ? (int64_t)fertig : -L_EAGAIN;
        la_schlafen(p, 10);
        if (sig_unterbr()) return fertig ? (int64_t)fertig : -L_EINTR;
    }
    return (int64_t)fertig;
}
static int sock_bereit(struct la_fd* f);
/* Ereignisse: 1 IN, 4 OUT, 8 ERR, 0x10 HUP */
static int fd_bereit(struct la_proz* g, struct la_fd* f) {
    int r = 0;
    switch (f->art) {
        case FD_TTY: r = 4; if (g->fpos < g->flen || g->eof) r |= 1; break;
        case FD_PIPE: case FD_SOCK:
            if (f->art == FD_SOCK && f->dom && !f->pin && !f->pout) return sock_bereit(f);
            if (f->pin) { if (f->pin->cnt > 0) r |= 1; else if (f->pin->wrs <= 0) r |= 0x11; }
            if (f->pout) { if (f->pout->rdrs <= 0) r |= (f->art == FD_SOCK ? 0x10 : 8); else if (f->pout->cnt < PIPE_GROESSE) r |= 4; }
            break;
        case FD_EVENT: r = 4; if (f->zaehler) r |= 1; break;
        case FD_INPUT: r = g_ie_r != g_ie_w ? 1 : 0; break;
        case FD_SND: r = lsnd_bereit(f->snd); break;
        case FD_SIGNAL: r = (g->pend & f->zaehler) ? 1 : 0; break;
        default: r = 5; break;
    }
    return r;
}
static int64_t l_poll_gemeinsam(struct la_proz* g, uint64_t fds, uint64_t nfds, int64_t ms) {
    if (nfds > 256 || !ok_ptr(g, fds, nfds * 8)) return -L_EFAULT;
    uint64_t frist = ms < 0 ? 0 : timer_get_ticks() + ((uint64_t)ms + 9) / 10;
    { int t_ = task_current_id(); if (t_ >= 0 && t_ < TASK_MAX) { la_pi[t_].ep = 0; la_pi[t_].n = (uint8_t)(nfds > 12 ? 12 : nfds); for (int i = 0; i < la_pi[t_].n; i++) { la_pi[t_].fd[i] = (int16_t)*(int32_t*)(fds + (uint64_t)i * 8); la_pi[t_].ev[i] = (uint16_t)*(int16_t*)(fds + (uint64_t)i * 8 + 4); } } }
    for (;;) {
        int n = 0;
        for (uint64_t i = 0; i < nfds; i++) {
            int32_t fd = *(int32_t*)(fds + i * 8); int16_t ev = *(int16_t*)(fds + i * 8 + 4); int16_t rev = 0;
            struct la_fd* f = fd < 0 ? 0 : fd_hol(g, fd);
            if (fd >= 0 && !f) rev = 0x20;
            else if (f) { int b = fd_bereit(g, f); rev = (int16_t)((b & (ev | 8 | 0x10))); }
            *(int16_t*)(fds + i * 8 + 6) = rev;
            if (rev) n++;
        }
        if (n) return n;
        if (ms == 0) return 0;
        if (ms > 0 && timer_get_ticks() >= frist) return 0;
        la_schlafen(g, 1);
        if (sig_unterbr()) return -L_EINTR;
    }
}
static int64_t l_select(struct la_proz* g, int nfds, uint64_t rd, uint64_t wr, uint64_t ex, int64_t ms) {
    if (nfds < 0 || nfds > 1024) return -L_EINVAL;
    uint64_t frist = ms < 0 ? 0 : timer_get_ticks() + ((uint64_t)ms + 9) / 10;
    uint8_t ein[128], aus[128];
    int bytes = (nfds + 7) / 8;
    if (rd && !ok_ptr(g, rd, bytes)) return -L_EFAULT;
    if (wr && !ok_ptr(g, wr, bytes)) return -L_EFAULT;
    uint8_t r0[128], w0[128]; memset(r0, 0, sizeof r0); memset(w0, 0, sizeof w0);
    if (rd) memcpy(r0, (void*)rd, (size_t)bytes);
    if (wr) memcpy(w0, (void*)wr, (size_t)bytes);
    (void)ein; (void)aus;
    for (;;) {
        int n = 0; uint8_t r1[128], w1[128]; memset(r1, 0, sizeof r1); memset(w1, 0, sizeof w1);
        for (int fd = 0; fd < nfds; fd++) {
            int wr_ = (r0[fd >> 3] >> (fd & 7)) & 1, ww = (w0[fd >> 3] >> (fd & 7)) & 1;
            if (!wr_ && !ww) continue;
            struct la_fd* f = fd_hol(g, fd);
            if (!f) return -L_EBADF;
            int b = fd_bereit(g, f);
            if (wr_ && (b & 0x19)) { r1[fd >> 3] |= (uint8_t)(1 << (fd & 7)); n++; }
            if (ww && (b & 4)) { w1[fd >> 3] |= (uint8_t)(1 << (fd & 7)); n++; }
        }
        if (n || ms == 0 || (ms > 0 && timer_get_ticks() >= frist)) {
            if (rd) memcpy((void*)rd, r1, (size_t)bytes);
            if (wr) memcpy((void*)wr, w1, (size_t)bytes);
            if (ex && ok_ptr(g, ex, bytes)) memset((void*)ex, 0, (size_t)bytes);
            return n;
        }
        la_schlafen(g, 1);
        if (sig_unterbr()) return -L_EINTR;
    }
}
static int64_t l_epoll_wait(struct la_proz* g, int epfd, uint64_t evs, int maxev, int64_t ms) {
    struct la_fd* e = fd_hol(g, epfd);
    if (!e || e->art != FD_EPOLL || maxev <= 0) return -L_EINVAL;
    if (!ok_ptr(g, evs, (uint64_t)maxev * 12)) return -L_EFAULT;
    uint64_t frist = ms < 0 ? 0 : timer_get_ticks() + ((uint64_t)ms + 9) / 10;
    { int t_ = task_current_id(); if (t_ >= 0 && t_ < TASK_MAX) { la_pi[t_].ep = 1; la_pi[t_].n = (uint8_t)(e->nep > 12 ? 12 : e->nep); for (int i = 0; i < la_pi[t_].n; i++) { la_pi[t_].fd[i] = (int16_t)e->ep[i].fd; la_pi[t_].ev[i] = (uint16_t)e->ep[i].ev; } } }
    for (;;) {
        int n = 0;
        for (int i = 0; i < e->nep && n < maxev; i++) {
            struct la_fd* f = fd_hol(g, e->ep[i].fd);
            if (!f) continue;
            int b = fd_bereit(g, f) & ((int)e->ep[i].ev | 8 | 0x10);
            if (b) { uint8_t* o = (uint8_t*)(evs + (uint64_t)n * 12); *(uint32_t*)o = (uint32_t)b; *(uint64_t*)(o + 4) = e->ep[i].data; n++; }
        }
        if (n || ms == 0 || (ms > 0 && timer_get_ticks() >= frist)) return n;
        la_schlafen(g, 1);
        if (sig_unterbr()) return -L_EINTR;
    }
}
static int64_t l_pipe(struct la_proz* g, uint64_t out, int flags) {
    if (!ok_ptr(g, out, 8)) return -L_EFAULT;
    int a = fd_frei(g, 0); if (a < 0) return -L_EMFILE;
    g->fd[a] = (struct la_fd*)1;   /* reservieren */
    int b = fd_frei(g, 0); g->fd[a] = 0; if (b < 0) return -L_EMFILE;
    struct la_pipe* p = kmalloc(sizeof *p);
    struct la_fd* r = fd_neu(FD_PIPE); struct la_fd* w = fd_neu(FD_PIPE);
    if (!p || !r || !w) { if (p) kfree(p); if (r) kfree(r); if (w) kfree(w); return -L_ENOMEM; }
    memset(p, 0, sizeof *p); p->rdrs = 1; p->wrs = 1;
    r->pin = p; w->pout = p;
    if (flags & 0x800) r->nonblock = w->nonblock = 1;
    g->fd[a] = r; g->fd[b] = w;
    g->cloexec[a] = g->cloexec[b] = (flags & 0x80000) ? 1 : 0;
    ((int32_t*)out)[0] = a; ((int32_t*)out)[1] = b;
    return 0;
}
static int64_t l_socketpair(struct la_proz* g, uint64_t typ, uint64_t out) {
    if (!ok_ptr(g, out, 8)) return -L_EFAULT;
    int a = fd_frei(g, 0); if (a < 0) return -L_EMFILE;
    g->fd[a] = (struct la_fd*)1;
    int b = fd_frei(g, 0); g->fd[a] = 0; if (b < 0) return -L_EMFILE;
    struct la_pipe* p1 = kmalloc(sizeof *p1); struct la_pipe* p2 = kmalloc(sizeof *p2);
    struct la_fd* x = fd_neu(FD_SOCK); struct la_fd* y = fd_neu(FD_SOCK);
    if (!p1 || !p2 || !x || !y) { if (p1) kfree(p1); if (p2) kfree(p2); if (x) kfree(x); if (y) kfree(y); return -L_ENOMEM; }
    memset(p1, 0, sizeof *p1); memset(p2, 0, sizeof *p2);
    p1->rdrs = p1->wrs = p2->rdrs = p2->wrs = 1;
    x->pin = p1; x->pout = p2; y->pin = p2; y->pout = p1;
    if ((typ & 0xF) == 5 || (typ & 0xF) == 2) x->seq = y->seq = 1;
    if (typ & 0x800) x->nonblock = y->nonblock = 1;
    g->fd[a] = x; g->fd[b] = y; g->cloexec[a] = g->cloexec[b] = 0;
    ((int32_t*)out)[0] = a; ((int32_t*)out)[1] = b;
    return 0;
}

static int64_t l_write(struct la_proz* g, int fdn, uint64_t buf, uint64_t n);

/* ───── Sockets: AF_UNIX (benannt), AF_INET auf dem eigenen TCP/UDP-Stapel, Loopback (127.x) im Kernel ───── */
#define L_EAFNOSUPPORT 97
#define L_EADDRINUSE 98
#define L_ENETUNREACH 101
#define L_ENOTCONN 107
#define L_ETIMEDOUT 110
#define L_ECONNREFUSED 111
#define L_EMSGSIZE 90
#define L_ENOTSOCK 88
static struct la_fd* la_lis[32];            /* gebundene/lauschende Sockets (UNIX-Pfad oder Loopback-Port) */
static struct la_fd* udp_slots[4];
static uint16_t eph_port = 40000;

static void udp_zustellen(int sl, const uint8_t ip[4], uint16_t port, const uint8_t* d, uint16_t len) {
    struct la_fd* f = udp_slots[sl];
    if (!f || !f->uq || f->uq->n >= 8 || len > 1472) return;
    int i = (f->uq->rd + f->uq->n) % 8;
    memcpy(f->uq->p[i].ip, ip, 4); f->uq->p[i].port = port; f->uq->p[i].len = len; memcpy(f->uq->p[i].d, d, len);
    f->uq->n++;
    task_wecken(f);
}
static void udp_h0(const uint8_t* ip, uint16_t p, const uint8_t* d, uint16_t l) { udp_zustellen(0, ip, p, d, l); }
static void udp_h1(const uint8_t* ip, uint16_t p, const uint8_t* d, uint16_t l) { udp_zustellen(1, ip, p, d, l); }
static void udp_h2(const uint8_t* ip, uint16_t p, const uint8_t* d, uint16_t l) { udp_zustellen(2, ip, p, d, l); }
static void udp_h3(const uint8_t* ip, uint16_t p, const uint8_t* d, uint16_t l) { udp_zustellen(3, ip, p, d, l); }
static udp_handler_fn const udp_hs[4] = { udp_h0, udp_h1, udp_h2, udp_h3 };

static void sock_los(struct la_fd* f) {
    for (int i = 0; i < 32; i++) if (la_lis[i] == f) la_lis[i] = 0;
    if (f->uq) { if (f->udp_slot >= 0 && f->udp_slot < 4 && udp_slots[f->udp_slot] == f) { udp_slots[f->udp_slot] = 0; udp_port_freigeben(f->lport); } kfree(f->uq); }
    if (f->rx) kfree(f->rx);
    if (f->tcp > 0) tcp_schliessen(f->tcp - 1, 100);
    for (int i = 0; i < f->nbl; i++) if (f->bl[i]) fd_los(f->bl[i]);
}
static void sock_tcp_fuellen(struct la_fd* f) {
    if (f->tcp <= 0 || f->rxn > 0 || f->rxeof) return;
    if (!f->rx) { f->rx = kmalloc(2048); if (!f->rx) return; }
    int r = tcp_lesen(f->tcp - 1, f->rx, 2048);
    if (r > 0) f->rxn = r; else if (r < 0) f->rxeof = 1;
}
static int sock_bereit(struct la_fd* f) {
    int r = 0;
    if (f->sst == 2) return f->nbl > 0 ? 1 : 0;
    if (f->uq) { r = 4; if (f->uq->n > 0) r |= 1; return r; }
    if (f->tcp > 0) {
        sock_tcp_fuellen(f);
        if (f->rxn > 0) r |= 1;
        if (f->rxeof) r |= 0x11;
        if (tcp_ist_offen(f->tcp - 1)) r |= 4;
        return r;
    }
    return 8;
}
static struct la_fd* lis_finden(int dom, uint16_t port, const char* pfad) {
    for (int i = 0; i < 32; i++) {
        struct la_fd* l = la_lis[i];
        if (!l || l->dom != dom) continue;
        if (dom == 2 ? l->lport == port : strcmp(l->upfad, pfad) == 0) return l;
    }
    return 0;
}
static int lis_eintragen(struct la_fd* f) { for (int i = 0; i < 32; i++) if (!la_lis[i]) { la_lis[i] = f; return 0; } return -1; }

/* sockaddr lesen. dom 2: ip/port; dom 1: pfad */
static int sa_lesen(struct la_proz* g, struct la_fd* f, uint64_t a, uint64_t len, uint8_t ip[4], uint16_t* port, char* pfad) {
    if (!ok_ptr(g, a, len) || len < 2) return -L_EFAULT;
    uint16_t fam = *(uint16_t*)a;
    if (f->dom == 2) {
        if (fam != 2 || len < 8) return -L_EAFNOSUPPORT;
        uint8_t* b = (uint8_t*)a;
        *port = (uint16_t)((b[2] << 8) | b[3]); memcpy(ip, b + 4, 4);
        return 0;
    }
    if (fam != 1) return -L_EAFNOSUPPORT;
    int n = (int)len - 2; if (n > 107) n = 107;
    for (int i = 0; i < n; i++) pfad[i] = ((char*)a)[2 + i];
    pfad[n] = 0;
    if (n > 0 && pfad[0] == 0 && n > 1) { pfad[0] = '@'; for (int i = 1; i < n; i++) if (!pfad[i]) { pfad[i] = 0; break; } }
    return 0;
}
static void sa_schreiben(struct la_proz* g, struct la_fd* f, uint64_t a, uint64_t lp, const uint8_t ip[4], uint16_t port, const char* pfad) {
    if (!a || !lp || !ok_ptr(g, lp, 4)) return;
    uint32_t cap = *(uint32_t*)lp; uint8_t tmp[110]; uint32_t n;
    memset(tmp, 0, sizeof tmp);
    if (f->dom == 2) { *(uint16_t*)tmp = 2; tmp[2] = (uint8_t)(port >> 8); tmp[3] = (uint8_t)port; memcpy(tmp + 4, ip, 4); n = 16; }
    else { *(uint16_t*)tmp = 1; n = 2; if (pfad && pfad[0]) { int k = 0; while (pfad[k] && k < 107) { tmp[2 + k] = (uint8_t)pfad[k]; k++; } n = 2 + (uint32_t)k + 1; } }
    uint32_t c = n < cap ? n : cap;
    if (ok_ptr(g, a, c)) memcpy((void*)a, tmp, c);
    *(uint32_t*)lp = n;
}


/* ---- AF_NETLINK / NETLINK_ROUTE (Stand Dez 2026): nur Abfragen RTM_GETLINK / GETADDR / GETROUTE, damit getifaddrs()
 * (Node os.networkInterfaces, Chromium NetworkChangeNotifier) funktioniert. Zwei Schnittstellen: lo und eth0 (10.0.2.15/24). */
static int nl_attr(uint8_t* b, int o, int typ, const void* d, int len) {
    *(uint16_t*)(b + o) = (uint16_t)(4 + len); *(uint16_t*)(b + o + 2) = (uint16_t)typ;
    memcpy(b + o + 4, d, (size_t)len); int tot = (4 + len + 3) & ~3; for (int i = 4 + len; i < tot; i++) b[o + i] = 0; return o + tot;
}
static int nl_kopf(uint8_t* b, int o, int typ, int flags, uint32_t seq, uint32_t pid) {
    *(uint32_t*)(b + o) = 0; *(uint16_t*)(b + o + 4) = (uint16_t)typ; *(uint16_t*)(b + o + 6) = (uint16_t)flags;
    *(uint32_t*)(b + o + 8) = seq; *(uint32_t*)(b + o + 12) = pid; return o + 16;
}
static void nl_antwort(struct la_fd* f, const uint8_t* req, uint64_t n) {
    if (n < 16 || !f->rx) return;
    uint16_t typ = *(const uint16_t*)(req + 4); uint32_t seq = *(const uint32_t*)(req + 8), pid = f->ino;
    uint8_t* b = f->rx; int o = 0; f->rxn = 0;
    static const char* nm[2] = { "lo", "eth0" };
    if (typ == 18) {   /* RTM_GETLINK -> RTM_NEWLINK je Schnittstelle */
        for (int i = 0; i < 2; i++) {
            int st = o; o = nl_kopf(b, o, 16, 2, seq, pid);
            memset(b + o, 0, 16); *(uint16_t*)(b + o + 2) = i ? 1 : 772; *(int32_t*)(b + o + 4) = i + 1; *(uint32_t*)(b + o + 8) = i ? 0x1043 : 0x49; *(uint32_t*)(b + o + 12) = 0xFFFFFFFF; o += 16;
            uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 }, z[6] = {0}, bc[6] = { 255, 255, 255, 255, 255, 255 }; uint32_t mtu = i ? 1500 : 65536;
            o = nl_attr(b, o, 3, nm[i], (int)strlen(nm[i]) + 1);
            o = nl_attr(b, o, 1, i ? mac : z, 6); o = nl_attr(b, o, 2, i ? bc : z, 6); o = nl_attr(b, o, 4, &mtu, 4);
            *(uint32_t*)(b + st) = (uint32_t)(o - st);
        }
    } else if (typ == 22) {   /* RTM_GETADDR -> RTM_NEWADDR (IPv4) */
        for (int i = 0; i < 2; i++) {
            int st = o; o = nl_kopf(b, o, 20, 2, seq, pid);
            b[o] = 2; b[o + 1] = i ? 24 : 8; b[o + 2] = 0; b[o + 3] = i ? 0 : 254; *(uint32_t*)(b + o + 4) = (uint32_t)(i + 1); o += 8;
            uint8_t ad[4] = { (uint8_t)(i ? 10 : 127), (uint8_t)(i ? 0 : 0), (uint8_t)(i ? 2 : 0), (uint8_t)(i ? 15 : 1) }, br[4] = { 10, 0, 2, 255 };
            o = nl_attr(b, o, 1, ad, 4); o = nl_attr(b, o, 2, ad, 4); o = nl_attr(b, o, 3, nm[i], (int)strlen(nm[i]) + 1);
            if (i) o = nl_attr(b, o, 4, br, 4);
            *(uint32_t*)(b + st) = (uint32_t)(o - st);
        }
    }
    o = nl_kopf(b, o, 3, 2, seq, pid); *(int32_t*)(b + o) = 0; o += 4; *(uint32_t*)(b + o - 20) = 20;   /* NLMSG_DONE */
    f->rxn = o;
}
static int64_t nl_lesen(struct la_fd* f, uint64_t buf, uint64_t n, uint64_t a, uint64_t lp) {
    if (f->rxn <= 0) return -L_EAGAIN;
    uint64_t k = n < (uint64_t)f->rxn ? n : (uint64_t)f->rxn; memcpy((void*)buf, f->rx, k); f->rxn = 0;
    if (a && lp) { uint32_t* pl = (uint32_t*)lp; if (*pl >= 12) { uint8_t* sa = (uint8_t*)a; memset(sa, 0, 12); *(uint16_t*)sa = 16; *pl = 12; } }
    return (int64_t)k;
}
static int64_t l_socket(struct la_proz* g, int dom, int typ, int proto) {
    if (dom == 16) {
        if (proto != 0 && proto != 15 && proto != 9) return -L_EPROTONOSUPPORT;
        int n = fd_frei(g, 0); if (n < 0) return -L_EMFILE;
        struct la_fd* f = fd_neu(FD_SOCK); if (!f) return -L_ENOMEM;
        f->dom = 16; f->styp = (uint8_t)(typ & 0xF); f->udp_slot = -1; f->ino = (uint32_t)g->pid; f->rx = kmalloc(2048); if (!f->rx) { kfree(f); return -L_ENOMEM; }
        if (typ & 0x800) f->nonblock = 1;
        g->fd[n] = f; g->cloexec[n] = (typ & 0x80000) ? 1 : 0; return n;
    }
    if (dom != 1 && dom != 2) return -L_EAFNOSUPPORT;
    int t = typ & 0xF;
    if (t != 1 && t != 2 && !(t == 5 && dom == 1)) return -L_EINVAL;
    int n = fd_frei(g, 0); if (n < 0) return -L_EMFILE;
    struct la_fd* f = fd_neu(FD_SOCK); if (!f) return -L_ENOMEM;
    f->dom = (uint8_t)dom; f->styp = (uint8_t)t; f->udp_slot = -1;
    if (typ & 0x800) f->nonblock = 1;
    g->fd[n] = f; g->cloexec[n] = (typ & 0x80000) ? 1 : 0;
    return n;
}
static int udp_binden(struct la_fd* f, uint16_t port) {
    int sl = -1; for (int i = 0; i < 4; i++) if (!udp_slots[i]) { sl = i; break; }
    if (sl < 0) return -L_ENOMEM;
    if (!port) port = eph_port++;
    if (!f->uq) { f->uq = kmalloc(sizeof *f->uq); if (!f->uq) return -L_ENOMEM; memset(f->uq, 0, sizeof *f->uq); }
    if (!udp_port_registrieren(port, udp_hs[sl])) { kfree(f->uq); f->uq = 0; return -L_EADDRINUSE; }
    udp_slots[sl] = f; f->udp_slot = sl; f->lport = port; f->sst = f->sst ? f->sst : 1;
    return 0;
}
static int64_t l_bind(struct la_proz* g, int fdn, uint64_t a, uint64_t len) {
    struct la_fd* f = fd_hol(g, fdn); if (!f) return -L_EBADF; if (f->art != FD_SOCK || !f->dom) return -L_ENOTSOCK;
    if (f->dom == 16) return 0;
    uint8_t ip[4] = {0}; uint16_t port = 0; char pf[110] = {0};
    int r = sa_lesen(g, f, a, len, ip, &port, pf); if (r < 0) return r;
    if (f->sst) return -L_EINVAL;
    if (f->dom == 1) {
        if (!pf[0]) return -L_EINVAL;
        if (lis_finden(1, 0, pf)) return -L_EADDRINUSE;
        strcpy(f->upfad, pf); f->sst = 1;
        if (lis_eintragen(f) < 0) return -L_ENOMEM;
        return 0;
    }
    if (f->styp == 2) return udp_binden(f, port);
    if (!port) port = eph_port++;
    if (lis_finden(2, port, 0)) return -L_EADDRINUSE;
    f->lport = port; f->sst = 1;
    if (lis_eintragen(f) < 0) return -L_ENOMEM;
    return 0;
}
static int64_t l_listen(struct la_proz* g, int fdn) {
    struct la_fd* f = fd_hol(g, fdn); if (!f) return -L_EBADF; if (f->art != FD_SOCK || !f->dom) return -L_ENOTSOCK;
    if (f->styp != 1 && f->styp != 5) return -95;   /* EOPNOTSUPP */
    if (f->sst == 0) {              /* nicht gebunden: bei INET einen Port vergeben */
        if (f->dom != 2) return -L_EINVAL;
        f->lport = eph_port++; if (lis_eintragen(f) < 0) return -L_ENOMEM;
    }
    f->sst = 2;
    return 0;
}
static void pipes_verbinden(struct la_fd* c, struct la_fd* s, struct la_pipe* p1, struct la_pipe* p2) {
    memset(p1, 0, sizeof *p1); memset(p2, 0, sizeof *p2);
    p1->rdrs = p1->wrs = p2->rdrs = p2->wrs = 1;
    c->pin = p1; c->pout = p2; s->pin = p2; s->pout = p1;
}
static int64_t l_connect(struct la_proz* g, int fdn, uint64_t a, uint64_t len) {
    struct la_fd* f = fd_hol(g, fdn); if (!f) return -L_EBADF; if (f->art != FD_SOCK || !f->dom) return -L_ENOTSOCK;
    uint8_t ip[4] = {0}; uint16_t port = 0; char pf[110] = {0};
    int r = sa_lesen(g, f, a, len, ip, &port, pf); if (r < 0) return r;
    if (f->sst == 3) return -106;   /* EISCONN */
    if (f->styp == 2) {
        if (f->dom == 1) return -L_ECONNREFUSED;
        memcpy(f->rip, ip, 4); f->rport = port; f->sst = 3;
        if (!f->uq) { int e = udp_binden(f, 0); if (e < 0) return e; }
        return 0;
    }
    int lokal = (f->dom == 1) || ip[0] == 127 || (ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0);
    if (lokal) {
        struct la_fd* l = lis_finden(f->dom, port, pf);
        if (!l || l->sst != 2) return f->dom == 1 && !l ? -L_ENOENT : -L_ECONNREFUSED;
        if (l->nbl >= 8) return -L_ECONNREFUSED;
        struct la_fd* sv = fd_neu(FD_SOCK);
        struct la_pipe* p1 = kmalloc(sizeof *p1); struct la_pipe* p2 = kmalloc(sizeof *p2);
        if (!sv || !p1 || !p2) { if (sv) kfree(sv); if (p1) kfree(p1); if (p2) kfree(p2); return -L_ENOMEM; }
        sv->dom = f->dom; sv->styp = f->styp == 5 ? 5 : 1; sv->sst = 3; sv->udp_slot = -1; sv->lport = port;
        pipes_verbinden(f, sv, p1, p2);
        if (f->styp == 5) f->seq = sv->seq = 1;
        if (f->dom == 1 && strstr(pf, "wayland")) { f->wlc = 1; serial_debug_print("[wl] verbunden pid "); serial_debug_put_hex((uint64_t)g->pid, 4); serial_debug_print(" fd "); serial_debug_put_hex((uint64_t)fdn, 4); serial_debug_print("\n"); }
        f->sst = 3; f->rport = port; if (f->dom == 2) { f->rip[0] = 127; f->rip[3] = 1; f->lport = eph_port++; }
        l->bl[l->nbl++] = sv;
        task_wecken(l);
        return 0;
    }
    struct netdev* dev = netdev_default();
    if (!dev) return -L_ENETUNREACH;
    int h = tcp_verbinden(dev, ip, port, 1000);
    if (h < 0) return -L_ECONNREFUSED;
    f->tcp = h + 1; f->sst = 3; memcpy(f->rip, ip, 4); f->rport = port; f->lport = eph_port++;
    return 0;
}
static int64_t l_accept(struct la_proz* g, int fdn, uint64_t a, uint64_t lp, int flags) {
    struct la_fd* f = fd_hol(g, fdn); if (!f) return -L_EBADF; if (f->art != FD_SOCK || f->sst != 2) return -L_EINVAL;
    while (f->nbl == 0) {
        if (f->nonblock) return -L_EAGAIN;
        la_schlafen(f, 10);
        if (sig_unterbr()) return -L_EINTR;
    }
    int n = fd_frei(g, 0); if (n < 0) return -L_EMFILE;
    struct la_fd* sv = f->bl[0];
    for (int i = 1; i < f->nbl; i++) f->bl[i - 1] = f->bl[i];
    f->nbl--;
    if (flags & 0x800) sv->nonblock = 1;
    g->fd[n] = sv; g->cloexec[n] = (flags & 0x80000) ? 1 : 0;
    uint8_t lip[4] = {127, 0, 0, 1};
    sa_schreiben(g, sv, a, lp, lip, 40000 + (uint16_t)n, "");
    return n;
}
/* DNS-Vermittler: glibc schickt Anfragen an einen Nameserver (ohne resolv.conf: 127.0.0.1:53). Wir beantworten A-Anfragen ueber dns_aufloesen(). */
static void dns_vermitteln(struct la_fd* f, const uint8_t* q, int n) {
    if (n < 17 || !f->uq || f->uq->n >= 8) return;
    char name[256]; int o = 12, k = 0;
    while (o < n && q[o]) { int l = q[o++]; if (l > 63 || o + l >= n) return; if (k) name[k++] = '.'; for (int i = 0; i < l && k < 250; i++) name[k++] = (char)q[o++]; }
    name[k] = 0; o++;
    if (o + 4 > n) return;
    int typ = (q[o] << 8) | q[o + 1]; int qend = o + 4;
    uint8_t ip[4] = {0}; int ok = 0;
    if (typ == 1) {
        if (!strcmp(name, "localhost")) { ip[0] = 127; ip[3] = 1; ok = 1; }
        else { struct netdev* dev = netdev_default(); ok = dev ? dns_aufloesen(dev, name, ip) : 0; }
    }
    uint8_t r[400]; if (qend + 16 > (int)sizeof r) return;
    memcpy(r, q, (size_t)qend);
    int nx = (typ == 1 && !ok);
    r[2] = 0x81; r[3] = nx ? 0x83 : 0x80; r[4] = 0; r[5] = 1; r[6] = 0; r[7] = (typ == 1 && ok) ? 1 : 0; r[8] = r[9] = r[10] = r[11] = 0;
    int w = qend;
    if (typ == 1 && ok) { r[w++] = 0xC0; r[w++] = 12; r[w++] = 0; r[w++] = 1; r[w++] = 0; r[w++] = 1; r[w++] = 0; r[w++] = 0; r[w++] = 0; r[w++] = 60; r[w++] = 0; r[w++] = 4; memcpy(r + w, ip, 4); w += 4; }
    uint8_t von[4] = {127, 0, 0, 1};
    udp_zustellen(f->udp_slot, von, 53, r, (uint16_t)w);
}
static int64_t dgram_senden(struct la_proz* g, struct la_fd* f, const uint8_t* d, uint64_t n, uint64_t a, uint64_t alen) {
    (void)g;
    uint8_t ip[4]; uint16_t port; char pf[110];
    if (a) { int r = sa_lesen(g, f, a, alen, ip, &port, pf); if (r < 0) return r; }
    else if (f->sst == 3) { memcpy(ip, f->rip, 4); port = f->rport; }
    else return -89;   /* EDESTADDRREQ */
    if (n > 1472) return -L_EMSGSIZE;
    if (!f->uq) { int e = udp_binden(f, 0); if (e < 0) return e; }
    if (port == 53) { dns_vermitteln(f, d, (int)n); return (int64_t)n; }
    if (ip[0] == 127) return -L_ECONNREFUSED;
    struct netdev* dev = netdev_default(); if (!dev) return -L_ENETUNREACH;
    if (!udp_senden(dev, ip, port, f->lport, d, (uint16_t)n)) return -L_ENETUNREACH;
    return (int64_t)n;
}
static int64_t sock_schreiben(struct la_proz* g, struct la_fd* f, uint64_t buf, uint64_t n) {
    if (f->uq) return dgram_senden(g, f, (const uint8_t*)buf, n, 0, 0);
    if (f->tcp <= 0) return -L_ENOTCONN;
    uint64_t fertig = 0;
    while (fertig < n) {
        if (!tcp_ist_offen(f->tcp - 1)) return fertig ? (int64_t)fertig : -32;
        uint64_t k = n - fertig > 1400 ? 1400 : n - fertig;
        int r = tcp_senden(f->tcp - 1, (const void*)(buf + fertig), (uint16_t)k, 500);
        if (r <= 0) return fertig ? (int64_t)fertig : -32;
        fertig += (uint64_t)r;
    }
    return (int64_t)fertig;
}
static int64_t sock_lesen_von(struct la_proz* g, struct la_fd* f, uint64_t buf, uint64_t n, int flags, uint64_t a, uint64_t lp) {
    int nb = f->nonblock || (flags & 0x40);
    if (f->uq) {
        while (f->uq->n == 0) { if (nb) return -L_EAGAIN; la_schlafen(f, 10); if (sig_unterbr()) return -L_EINTR; }
        int i = f->uq->rd;
        uint64_t k = n < f->uq->p[i].len ? n : f->uq->p[i].len;
        memcpy((void*)buf, f->uq->p[i].d, k);
        sa_schreiben(g, f, a, lp, f->uq->p[i].ip, f->uq->p[i].port, 0);
        if (!(flags & 2)) { f->uq->rd = (i + 1) % 8; f->uq->n--; }
        return (int64_t)k;
    }
    if (f->tcp <= 0) return -L_ENOTCONN;
    for (;;) {
        sock_tcp_fuellen(f);
        if (f->rxn > 0) {
            uint64_t k = n < (uint64_t)f->rxn ? n : (uint64_t)f->rxn;
            memcpy((void*)buf, f->rx, k);
            if (!(flags & 2)) { memmove(f->rx, f->rx + k, (size_t)f->rxn - k); f->rxn -= (int)k; }
            return (int64_t)k;
        }
        if (f->rxeof) return 0;
        if (nb) return -L_EAGAIN;
        la_schlafen(f, 2);
        if (sig_unterbr()) return -L_EINTR;
    }
}
static int64_t sock_lesen(struct la_proz* g, struct la_fd* f, uint64_t buf, uint64_t n, int flags) { return sock_lesen_von(g, f, buf, n, flags, 0, 0); }

static int64_t l_sendto(struct la_proz* g, int fdn, uint64_t buf, uint64_t n, int flags, uint64_t a, uint64_t alen) {
    (void)flags;
    struct la_fd* f = fd_hol(g, fdn); if (!f) return -L_EBADF; if (f->art != FD_SOCK) return -L_ENOTSOCK;
    if (!ok_ptr(g, buf, n)) return -L_EFAULT;
    if (f->dom == 16) { nl_antwort(f, (const uint8_t*)buf, n); return (int64_t)n; }
    if (f->uq || (f->dom == 2 && f->styp == 2)) return dgram_senden(g, f, (const uint8_t*)buf, n, a, alen);
    return l_write(g, fdn, buf, n);
}
static int64_t l_recvfrom(struct la_proz* g, int fdn, uint64_t buf, uint64_t n, int flags, uint64_t a, uint64_t lp) {
    struct la_fd* f = fd_hol(g, fdn); if (!f) return -L_EBADF; if (f->art != FD_SOCK) return -L_ENOTSOCK;
    if (!ok_ptr(g, buf, n)) return -L_EFAULT;
    if (f->dom == 16) return nl_lesen(f, buf, n, a, lp);
    if (f->dom && !f->pin && !f->pout) return sock_lesen_von(g, f, buf, n, flags, a, lp);
    if (flags & 0x40) { if (!f->nonblock) { f->nonblock = 1; int64_t r = pipe_lesen(f, buf, n); f->nonblock = 0; return r; } }
    return pipe_lesen(f, buf, n);
}
struct la_iov { uint64_t base, len; };
struct la_msghdr { uint64_t name; uint32_t namelen, pad; uint64_t iov, iovlen, ctl, ctllen; uint32_t flags, pad2; };
static int64_t l_sendmsg(struct la_proz* g, int fdn, uint64_t mp, int flags) {
    if (!ok_ptr(g, mp, sizeof(struct la_msghdr))) return -L_EFAULT;
    struct la_msghdr* m = (struct la_msghdr*)mp;
    if (m->iovlen > 64 || !ok_ptr(g, m->iov, m->iovlen * 16)) return -L_EINVAL;
    struct la_iov* v = (struct la_iov*)m->iov;
    struct la_fd* f = fd_hol(g, fdn); if (!f) return -L_EBADF; if (f->art != FD_SOCK) return -L_ENOTSOCK;
    if (f->uq || (f->dom == 2 && f->styp == 2)) {
        uint8_t tmp[1472]; uint64_t t = 0;
        for (uint64_t i = 0; i < m->iovlen; i++) { if (!ok_ptr(g, v[i].base, v[i].len)) return -L_EFAULT; if (t + v[i].len > sizeof tmp) return -L_EMSGSIZE; memcpy(tmp + t, (void*)v[i].base, v[i].len); t += v[i].len; }
        return dgram_senden(g, f, tmp, t, m->name, m->namelen);
    }
    int64_t sum = 0;
    if (f->pout) f->pout->sender_pid = g->pid;   /* fuer SCM_CREDENTIALS beim Empfaenger */
    if (f->seq && f->pout) {   /* alle iov als EINE Nachricht senden */
        uint64_t t = 0;
        for (uint64_t i = 0; i < m->iovlen; i++) { if (!ok_ptr(g, v[i].base, v[i].len)) return -L_EFAULT; t += v[i].len; }
        uint8_t* tmp = kmalloc(t ? t : 1); if (!tmp) return -L_ENOMEM;
        uint64_t o = 0; for (uint64_t i = 0; i < m->iovlen; i++) { memcpy(tmp + o, (void*)v[i].base, v[i].len); o += v[i].len; }
        int64_t r = t ? pipe_schreiben(f, (uint64_t)tmp, t) : 0; kfree(tmp);
        if (r < 0) return r; sum = r;
    } else
    for (uint64_t i = 0; i < m->iovlen; i++) {
        if (!v[i].len) continue;
        int64_t r = l_sendto(g, fdn, v[i].base, v[i].len, flags, 0, 0);
        if (r < 0) return sum ? sum : r;
        sum += r; if ((uint64_t)r < v[i].len) break;
    }
    if (m->ctl && m->ctllen >= 16 && ok_ptr(g, m->ctl, m->ctllen)) {   /* SCM_RIGHTS: Dateideskriptoren mitschicken */
        uint8_t* c = (uint8_t*)m->ctl;
        uint64_t cl = *(uint64_t*)c; int lvl = *(int32_t*)(c + 8), typ = *(int32_t*)(c + 12);
        if (lvl == 1 && typ == 1 && cl >= 20 && cl <= m->ctllen) {
            if (!f->pout) return -L_EINVAL;
            int nf = (int)((cl - 16) / 4);
            for (int i = 0; i < nf && f->pout->anhn < 16; i++) {
                struct la_fd* x = fd_hol(g, ((int32_t*)(c + 16))[i]);
                if (!x) return sum ? sum : -L_EBADF;
                x->refs++; f->pout->anh[f->pout->anhn++] = x;
            }
            task_wecken(f->pout);
        }
    }
    return sum;
}
static int f0_cred(struct la_proz* g, int fdn) { struct la_fd* f = fd_hol(g, fdn); return f && f->passcred && f->pin && f->pin->sender_pid > 0; }
static int64_t l_recvmsg(struct la_proz* g, int fdn, uint64_t mp, int flags) {
    if (!ok_ptr(g, mp, sizeof(struct la_msghdr))) return -L_EFAULT;
    struct la_msghdr* m = (struct la_msghdr*)mp;
    if (m->iovlen > 64 || !ok_ptr(g, m->iov, m->iovlen * 16)) return -L_EINVAL;
    struct la_iov* v = (struct la_iov*)m->iov;
    uint64_t ctlcap = m->ctllen; m->ctllen = 0; m->flags = 0;
    int64_t sum = 0;
    for (uint64_t i = 0; i < m->iovlen; i++) {
        if (!v[i].len) continue;
        int64_t r;
        uint64_t lp = 0; uint32_t nl = m->namelen;
        if (i == 0 && m->name) { lp = (uint64_t)&nl; }
        r = l_recvfrom(g, fdn, v[i].base, v[i].len, sum ? (flags | 0x40) : flags, i == 0 ? m->name : 0, lp);
        if (i == 0 && m->name) m->namelen = nl;
        if (r < 0) return sum ? sum : r;
        sum += r; if ((uint64_t)r < v[i].len) break;
        struct la_fd* f = fd_hol(g, fdn); if (f && (f->uq || f->seq)) break;   /* Datagramm: ein Stueck */
    }
    if (sum > 0 && m->ctl && ctlcap >= 20) {   /* SCM_RIGHTS empfangen */
        struct la_fd* f = fd_hol(g, fdn);
        if (f && f->pin && f->pin->anhn > 0 && ok_ptr(g, m->ctl, ctlcap)) {
            int maxn = (int)((ctlcap - 16) / 4), n = 0;
            uint8_t* c = (uint8_t*)m->ctl;
            while (f->pin->anhn > 0 && n < maxn) {
                int nn = fd_frei(g, 0); if (nn < 0) break;
                struct la_fd* x = f->pin->anh[0];
                for (int i = 1; i < f->pin->anhn; i++) f->pin->anh[i - 1] = f->pin->anh[i];
                f->pin->anhn--;
                g->fd[nn] = x; g->cloexec[nn] = (flags & 0x40000000) ? 1 : 0;
                ((int32_t*)(c + 16))[n++] = nn;
            }
            if (n) { *(uint64_t*)c = 16 + 4 * (uint64_t)n; *(int32_t*)(c + 8) = 1; *(int32_t*)(c + 12) = 1; m->ctllen = (16 + 4 * (uint64_t)n + 7) & ~7ULL; }
            if (f->pin->anhn > 0) m->flags |= 8;   /* MSG_CTRUNC */
        }
    }
    if (sum > 0 && m->ctl && f0_cred(g, fdn) > 0) {   /* SCM_CREDENTIALS: Absender (pid, uid, gid) anhaengen */
        struct la_fd* f = fd_hol(g, fdn); uint64_t off = (m->ctllen + 7) & ~7ULL;
        if (off + 28 <= ctlcap && ok_ptr(g, m->ctl, ctlcap)) {
            uint8_t* c = (uint8_t*)m->ctl + off;
            *(uint64_t*)c = 28; *(int32_t*)(c + 8) = 1; *(int32_t*)(c + 12) = 2;
            *(int32_t*)(c + 16) = f->pin->sender_pid; *(uint32_t*)(c + 20) = 0; *(uint32_t*)(c + 24) = 0;
            m->ctllen = (off + 28 + 7) & ~7ULL;
        }
    }
    return sum;
}
static int64_t l_shutdown(struct la_proz* g, int fdn, int how) {
    struct la_fd* f = fd_hol(g, fdn); if (!f) return -L_EBADF; if (f->art != FD_SOCK) return -L_ENOTSOCK;
    if (f->sst != 3 && !f->pin) return -L_ENOTCONN;
    if ((how == 1 || how == 2) && f->pout) { struct la_pipe* p = f->pout; f->pout = 0; p->wrs--; task_wecken(p); pipe_los(p); }
    if ((how == 0 || how == 2) && f->pin) { struct la_pipe* p = f->pin; f->pin = 0; p->rdrs--; task_wecken(p); pipe_los(p); }
    return 0;
}
static int64_t l_sockname(struct la_proz* g, int fdn, uint64_t a, uint64_t lp, int peer) {
    struct la_fd* f = fd_hol(g, fdn); if (!f) return -L_EBADF; if (f->art != FD_SOCK) return -L_ENOTSOCK;
    if (f->dom == 16) { if (a && lp && ok_ptr(g, lp, 4) && ok_ptr(g, a, 12) && *(uint32_t*)lp >= 12) { memset((void*)a, 0, 12); *(uint16_t*)a = 16; if (!peer) *(uint32_t*)(a + 4) = f->ino; *(uint32_t*)lp = 12; } return 0; }
    if (peer && f->sst != 3) return -L_ENOTCONN;
    uint8_t ip[4] = {0};
    if (peer) { memcpy(ip, f->rip, 4); sa_schreiben(g, f, a, lp, ip, f->rport, ""); }
    else { if (f->dom == 2 && f->tcp > 0) ip[0] = 10; sa_schreiben(g, f, a, lp, ip, f->lport, f->upfad); }
    return 0;
}
static int64_t l_getsockopt(struct la_proz* g, int fdn, int lvl, int opt, uint64_t val, uint64_t lp) {
    struct la_fd* f = fd_hol(g, fdn); if (!f) return -L_EBADF; if (f->art != FD_SOCK) return -L_ENOTSOCK;
    if (!val || !lp || !ok_ptr(g, lp, 4)) return -L_EFAULT;
    int32_t v = 0;
    if (lvl == 1) { if (opt == 3) v = f->styp; else if (opt == 7 || opt == 8) v = 65536; else if (opt == 4) v = 0; }
    if (*(uint32_t*)lp >= 4 && ok_ptr(g, val, 4)) { *(int32_t*)val = v; *(uint32_t*)lp = 4; }
    return 0;
}

static int64_t sock_lesen(struct la_proz* g, struct la_fd* f, uint64_t buf, uint64_t n, int flags);
static int64_t sock_schreiben(struct la_proz* g, struct la_fd* f, uint64_t buf, uint64_t n);
static int64_t l_read(struct la_proz* g, int fdn, uint64_t buf, uint64_t n) {
    struct la_fd* f = fd_hol(g, fdn);
    if (!f) return -L_EBADF;
    if (!ok_ptr(g, buf, n)) return -L_EFAULT;
    switch (f->art) {
        case FD_TTY: {
            if (g->tty_win < 0) return 0;
            for (;;) {
                if (g->fpos < g->flen) {
                    int k = g->flen - g->fpos; if ((uint64_t)k > n) k = (int)n;
                    memcpy((void*)buf, g->fertig + g->fpos, (size_t)k);
                    g->fpos += k;
                    if (g->fpos >= g->flen) g->fpos = g->flen = 0;
                    g->liest_tty = 0;
                    return k;
                }
                if (g->eof) { g->eof = 0; g->liest_tty = 0; return 0; }
                g->liest_tty = 1;
                la_schlafen(g, 10);
                if (sig_unterbr()) { g->liest_tty = 0; return -L_EINTR; }
            }
        }
        case FD_INPUT: return anzeige_lesen(g, f, buf, n);
        case FD_SND: return -L_EINVAL;
        case FD_SHM: return shm_rw(f, buf, n, 0);
        case FD_NULL: return 0;
        case FD_ZERO: memset((void*)buf, 0, n); return (int64_t)n;
        case FD_ZUFALL: for (uint64_t i = 0; i < n; i++) ((uint8_t*)buf)[i] = (uint8_t)(zufall(g) >> 24); return (int64_t)n;
        case FD_VERZ: return -L_EISDIR;
        case FD_VIRT: { if (f->vdir) return -L_EISDIR; if (f->vpos >= f->vlen) return 0; uint64_t k = n < (uint64_t)(f->vlen - f->vpos) ? n : (uint64_t)(f->vlen - f->vpos); memcpy((void*)buf, f->vbuf + f->vpos, k); f->vpos += (int)k; return (int64_t)k; }
        case FD_PIPE: case FD_SOCK: if (f->art == FD_SOCK && f->dom && !f->pin && !f->pout) return sock_lesen(g, f, buf, n, 0); return pipe_lesen(f, buf, n);
        case FD_SIGNAL: {   /* struct signalfd_siginfo (128 Byte) je anstehendem Signal aus der Maske */
            if (n < 128) return -L_EINVAL;
            uint64_t tot = 0;
            for (;;) {
                uint64_t p = g->pend & f->zaehler;
                if (p) {
                    int sig = __builtin_ctzll(p) + 1;
                    __atomic_fetch_and(&g->pend, ~(1ULL << (sig - 1)), __ATOMIC_SEQ_CST);
                    uint8_t* si = (uint8_t*)(buf + tot); memset(si, 0, 128);
                    *(uint32_t*)si = (uint32_t)sig; *(int32_t*)(si + 8) = sig == 17 ? 1 : 0; *(uint32_t*)(si + 16) = 1000;
                    tot += 128;
                    if (tot + 128 > n || !(g->pend & f->zaehler)) return (int64_t)tot;
                    continue;
                }
                if (tot) return (int64_t)tot;
                if (f->nonblock) return -L_EAGAIN;
                la_schlafen(f, 2);
                if (sig_unterbr()) return -L_EINTR;
            }
        }
        case FD_EVENT: {
            if (n < 8) return -L_EINVAL;
            while (!f->zaehler) { if (f->nonblock) return -L_EAGAIN; la_schlafen(f, 10); if (sig_unterbr()) return -L_EINTR; }
            uint64_t v = f->evsem ? 1 : f->zaehler; f->zaehler -= v;
            *(uint64_t*)buf = v; task_wecken(f);
            return 8;
        }
        case FD_EXT: {
            if (f->xdir) return -L_EISDIR;
            if (!f->xrd) return -L_EBADF;
            uint64_t fertig = 0;
            while (fertig < n) {
                uint64_t k = n - fertig; if (k > 262144) k = 262144;
                fc_sichern(f->lx, f->ino, f->xpos, f->xpos + k);   /* Aenderungen aus gemeinsamen Abbildungen zuerst in die Datei */
                int64_t r = lx_lesen(f->lx, f->ino, f->xpos, (void*)(buf + fertig), k);
                if (r < 0) return fertig ? (int64_t)fertig : r;
                fertig += (uint64_t)r; f->xpos += (uint64_t)r;
                if ((uint64_t)r < k) break;
                if (fertig < n) { int lt = kernel_lock_ganz_freigeben(); task_yield(); kernel_lock_wieder_holen(lt); }
            }
            return (int64_t)fertig;
        }
        case FD_DATEI: {
            uint64_t fertig = 0;
            while (fertig < n) {
                uint64_t k = n - fertig; if (k > 16384) k = 16384;
                int r = vfs_read(f->h, (void*)(buf + fertig), (size_t)k);
                if (r < 0) return fertig ? (int64_t)fertig : -L_EACCES;
                fertig += (uint64_t)r;
                if ((uint64_t)r < k) break;
                if (fertig < n) { int lt = kernel_lock_ganz_freigeben(); task_yield(); kernel_lock_wieder_holen(lt); }
            }
            return (int64_t)fertig;
        }
    }
    return -L_EBADF;
}

static int64_t l_write(struct la_proz* g, int fdn, uint64_t buf, uint64_t n) {
    struct la_fd* f = fd_hol(g, fdn);
    if (!f) return -L_EBADF;
    if (!ok_ptr(g, buf, n)) return -L_EFAULT;
    switch (f->art) {
        case FD_TTY: aus_tty(g, (const char*)buf, n); return (int64_t)n;
        case FD_NULL: case FD_ZERO: case FD_ZUFALL: case FD_INPUT: return (int64_t)n;
        case FD_SND: { struct lsnd_ctx c = { g, f->nonblock, lsnd_ok, lsnd_warten }; return lsnd_schreiben(f->snd, buf, n, &c); }
        case FD_VERZ: return -L_EISDIR;
        case FD_PIPE: case FD_SOCK: if (f->art == FD_SOCK && f->dom && !f->pin && !f->pout) return sock_schreiben(g, f, buf, n); return pipe_schreiben(f, buf, n);
        case FD_EVENT: { if (n < 8) return -L_EINVAL; f->zaehler += *(uint64_t*)buf; task_wecken(f); return 8; }
        case FD_SHM: return shm_rw(f, buf, n, 1);
        case FD_VIRT: if (f->dev == 2) { if (!strcmp(f->pfad, "/proc/sys/kernel/w95_spur") && n) { char c0 = ((const char*)buf)[0]; if (c0 == 'p' || c0 == 'q' || c0 == 'r') { int v = 0; for (uint64_t i = 1; i < n && ((const char*)buf)[i] >= '0' && ((const char*)buf)[i] <= '9'; i++) v = v * 10 + (((const char*)buf)[i] - '0'); la_spur_ab = v; la_spur = c0 == 'q' ? 4 : c0 == 'r' ? 5 : 1; } else if (c0 == '3') la_aufrufe_zeigen(); else if (c0 == '4') { la_spur_ab = 0; la_spur = 4; } else la_spur = c0 == '1' ? 1 : c0 == '2' ? 2 : 0; } return (int64_t)n; } return -L_EBADF;   /* uid_map, gid_map, setgroups: angenommen (ein Benutzer) */
        case FD_EXT: {
            if (f->xdir) return -L_EISDIR;
            if (!f->xwr) return -L_EBADF;
            if (f->xapp) { struct lx_stat st; if (lx_stat(f->lx, f->ino, &st) == 0) f->xpos = st.size; }
            uint64_t fertig = 0;
            while (fertig < n) {
                uint64_t k = n - fertig; if (k > 262144) k = 262144;
                int64_t r = lx_schreiben(f->lx, f->ino, f->xpos, (const void*)(buf + fertig), k);
                if (r < 0) return fertig ? (int64_t)fertig : r;
                fc_nach_schreiben(f->lx, f->ino, f->xpos, (const uint8_t*)(buf + fertig), (uint64_t)r);
                fertig += (uint64_t)r; f->xpos += (uint64_t)r;
                if ((uint64_t)r < k) break;
                if (fertig < n) { int lt = kernel_lock_ganz_freigeben(); task_yield(); kernel_lock_wieder_holen(lt); }
            }
            return (int64_t)fertig;
        }
        case FD_DATEI: {
            if (f->angehaengt) vfs_seek(f->h, 0, VFS_SEEK_END);
            uint64_t fertig = 0;
            while (fertig < n) {
                uint64_t k = n - fertig; if (k > 16384) k = 16384;
                int r = vfs_write(f->h, (const void*)(buf + fertig), (size_t)k);
                if (r < 0) return fertig ? (int64_t)fertig : -L_EACCES;
                fertig += (uint64_t)r;
                if ((uint64_t)r < k) break;
                if (fertig < n) { int lt = kernel_lock_ganz_freigeben(); task_yield(); kernel_lock_wieder_holen(lt); }
            }
            return (int64_t)fertig;
        }
    }
    return -L_EBADF;
}

static void ext_stat_aus(uint8_t* st, const struct lx_stat* s) {
    memset(st, 0, 144);
    *(uint64_t*)(st + 0) = 0x801; *(uint64_t*)(st + 8) = s->ino; *(uint64_t*)(st + 16) = s->nlink;
    *(uint32_t*)(st + 24) = s->mode; *(uint32_t*)(st + 28) = s->uid; *(uint32_t*)(st + 32) = s->gid;
    *(int64_t*)(st + 48) = (int64_t)s->size; *(int64_t*)(st + 56) = 4096; *(int64_t*)(st + 64) = (int64_t)s->blocks512;
    *(int64_t*)(st + 72) = s->atime; *(int64_t*)(st + 88) = s->mtime; *(int64_t*)(st + 104) = s->ctime;
}
static void stat_fuellen(uint8_t* st, uint32_t mode, uint64_t size, uint64_t ino) {
    memset(st, 0, 144);
    *(uint64_t*)(st + 0) = 1;            /* st_dev */
    *(uint64_t*)(st + 8) = ino;
    *(uint64_t*)(st + 16) = 1;           /* nlink */
    *(uint32_t*)(st + 24) = mode;
    *(uint32_t*)(st + 28) = 1000; *(uint32_t*)(st + 32) = 1000;
    *(int64_t*)(st + 48) = (int64_t)size;
    *(int64_t*)(st + 56) = 4096;
    *(int64_t*)(st + 64) = (int64_t)((size + 511) / 512);
}

static int64_t l_fstat(struct la_proz* g, int fdn, uint64_t buf) {
    struct la_fd* f = fd_hol(g, fdn);
    if (!f) return -L_EBADF;
    if (!ok_ptr(g, buf, 144)) return -L_EFAULT;
    if (f->art == FD_SHM) { stat_fuellen((uint8_t*)buf, 0100600, f->shm->size, 777); return 0; }
    if (f->art == FD_EXT) { struct lx_stat st; int r = lx_stat(f->lx, f->ino, &st); if (r < 0) return r; ext_stat_aus((uint8_t*)buf, &st); return 0; }
    if (f->art == FD_DATEI || f->art == FD_VERZ) {
        struct vfs_dirent e; uint64_t size = 0; uint32_t mode = f->art == FD_VERZ ? 040755 : 0100644;
        if (vfs_stat(f->pfad, &e) == 0) { size = e.groesse; if (e.attributes & 0x10) mode = 040755; }
        stat_fuellen((uint8_t*)buf, mode, size, (uint64_t)(uintptr_t)f & 0xFFFFFF);
    } else if (f->art == FD_VIRT) stat_fuellen((uint8_t*)buf, f->vdir ? 040555 : 0100444, 0, 901);
    else if (f->art == FD_PIPE || f->art == FD_SOCK || f->art == FD_EVENT) stat_fuellen((uint8_t*)buf, f->art == FD_SOCK ? 0140777 : 010600, 0, 7);
    else stat_fuellen((uint8_t*)buf, 0020620, 0, 3);
    return 0;
}

static int virt_art(struct la_proz* g, const char* gast, int fallback, int* groesse) {
    char n[300]; ns_norm(g, gast, n, sizeof n);
    if (!virt_erlaubt_pfad(n) && !(fallback && n[1] == 'e' && n[2] == 't' && n[3] == 'c')) return 0;
    struct vsb s; s.n = 0; s.b = kmalloc(8192); if (!s.b) return 0;
    int r = virt_gen(g, n, &s, fallback);
    *groesse = (n[1] == 'e') ? s.n : 0;
    kfree(s.b);
    return r;
}
static int64_t l_stat(struct la_proz* g, const char* gast, uint64_t buf) {
    char hp[200];
    if (!ok_ptr(g, buf, 144)) return -L_EFAULT;
    { int fn = fd_pfad_nummer(g, gast); if (fn >= 0) return fd_hol(g, fn) ? l_fstat(g, fn, buf) : -L_ENOENT; }
    { int gr = 0; int va = virt_art(g, gast, 0, &gr); if (va) { stat_fuellen((uint8_t*)buf, va == 2 ? 040555 : va == 3 ? 0120777 : 0100444, (uint64_t)gr, 900 + (uint64_t)strlen(gast)); if (va == 2) { int gl = (int)strlen(gast); while (gl > 1 && gast[gl - 1] == '/') gl--; if (gl >= 5 && !memcmp(gast + gl - 5, "/task", 5)) *(uint64_t*)((uint8_t*)buf + 16) = 3; } return 0; }
      { char n[300]; ns_norm(g, gast, n, sizeof n); if (virt_erlaubt_pfad(n)) return -L_ENOENT; } }
    int sp = host_pfad(g, gast, hp, sizeof hp);
    if (sp) { stat_fuellen((uint8_t*)buf, 0020666, 0, 4); return 0; }
    if (hp[0] == '\\' && hp[1] == 0) { stat_fuellen((uint8_t*)buf, 040755, 0, 5); return 0; }
    struct vfs_dirent e;
    if (vfs_stat(hp, &e) != 0) { int gr = 0; int va = virt_art(g, gast, 1, &gr); if (va) { stat_fuellen((uint8_t*)buf, va == 2 ? 040555 : 0100444, (uint64_t)gr, 900 + (uint64_t)strlen(gast)); return 0; } return -L_ENOENT; }
    stat_fuellen((uint8_t*)buf, (e.attributes & 0x10) ? 040755 : 0100644, e.groesse, 100 + e.groesse);
    return 0;
}

static int64_t l_lseek(struct la_proz* g, int fdn, int64_t off, int wh) {
    struct la_fd* f = fd_hol(g, fdn);
    if (!f) return -L_EBADF;
    if (f->art == FD_SHM) { int64_t np = wh == 0 ? off : wh == 1 ? (int64_t)f->xpos + off : (int64_t)f->shm->size + off; if (np < 0) return -L_EINVAL; f->xpos = (uint64_t)np; return np; }
    if (f->art == FD_VIRT && !f->vdir) { int64_t np = wh == 0 ? off : wh == 1 ? f->vpos + off : f->vlen + off; if (np < 0) return -L_EINVAL; f->vpos = (int)np; return np; }
    if (f->art == FD_EXT) {
        int64_t np;
        if (f->xdir) { if (wh == 0 && off == 0) { f->xpos = 0; return 0; } return wh == 0 ? (f->xpos = (uint64_t)off, off) : -L_EINVAL; }
        if (wh == 0) np = off; else if (wh == 1) np = (int64_t)f->xpos + off;
        else if (wh == 2 || wh == 4) { struct lx_stat st; int r = lx_stat(f->lx, f->ino, &st); if (r < 0) return r; np = (wh == 2 ? (int64_t)st.size + off : (int64_t)st.size); if (wh == 4 && off > (int64_t)st.size) return -6; }
        else if (wh == 3) { struct lx_stat st; int r = lx_stat(f->lx, f->ino, &st); if (r < 0) return r; if (off >= (int64_t)st.size) return -6; np = off; }
        else return -L_EINVAL;
        if (np < 0) return -L_EINVAL;
        f->xpos = (uint64_t)np; return np;
    }
    if (f->art != FD_DATEI) return -L_ESPIPE;
    int r = vfs_seek(f->h, (int64_t)off, wh);
    if (r < 0) return -L_EINVAL;
    return vfs_tell(f->h);
}

static int64_t l_getdents(struct la_proz* g, int fdn, uint64_t buf, uint64_t n) {
    struct la_fd* f = fd_hol(g, fdn);
    if (f && f->art == FD_VIRT && f->vdir) {
        if (!ok_ptr(g, buf, n)) return -L_EFAULT;
        uint64_t o = 0;
        for (;;) {
            char nm[64]; int typ = 4; int idx = f->pos_verz;
            if (idx == 0) { strcpy(nm, "."); }
            else if (idx == 1) { strcpy(nm, ".."); }
            else {
                int j = 0, c = 0; while (j < f->vlen && c < idx - 2) { while (j < f->vlen && f->vbuf[j] != '\n') j++; j++; c++; }
                if (j >= f->vlen) break;
                typ = f->vbuf[j] == 'd' ? 4 : f->vbuf[j] == 'l' ? 10 : 8; j++;
                int k = 0; while (j < f->vlen && f->vbuf[j] != '\n' && k < 62) nm[k++] = f->vbuf[j++]; nm[k] = 0;
            }
            int nl = (int)strlen(nm); uint64_t rl = (19 + (uint64_t)nl + 1 + 7) & ~7ULL;
            if (o + rl > n) { if (o == 0) return -L_EINVAL; break; }
            uint8_t* d = (uint8_t*)(buf + o); memset(d, 0, rl);
            *(uint64_t*)d = 2000 + (uint64_t)idx; *(int64_t*)(d + 8) = idx + 1; *(uint16_t*)(d + 16) = (uint16_t)rl; d[18] = (uint8_t)typ; memcpy(d + 19, nm, (size_t)nl);
            o += rl; f->pos_verz++;
        }
        return (int64_t)o;
    }
    if (f && f->art == FD_EXT) {
        if (!f->xdir) return -L_ENOTDIR;
        if (!ok_ptr(g, buf, n)) return -L_EFAULT;
        uint64_t o = 0;
        for (;;) {
            char nm[264]; uint32_t ino; uint8_t typ; uint64_t p0 = f->xpos;
            int r = lx_verz_lesen(f->lx, f->ino, &f->xpos, nm, &ino, &typ);
            if (r <= 0) { if (r < 0 && !o) return r; break; }
            int nl = (int)strlen(nm); uint64_t rl = (19 + (uint64_t)nl + 1 + 7) & ~7ULL;
            if (o + rl > n) { f->xpos = p0; if (!o) return -L_EINVAL; break; }
            uint8_t* d = (uint8_t*)(buf + o); memset(d, 0, rl);
            *(uint64_t*)d = ino; *(int64_t*)(d + 8) = (int64_t)f->xpos; *(uint16_t*)(d + 16) = (uint16_t)rl; d[18] = typ; memcpy(d + 19, nm, (size_t)nl);
            o += rl;
        }
        return (int64_t)o;
    }
    if (!f || f->art != FD_VERZ) return -L_EBADF;
    if (!ok_ptr(g, buf, n)) return -L_EFAULT;
    uint64_t o = 0;
    for (;;) {
        if (!f->hat_pend) {
            if (f->pos_verz == 0) { memset(&f->pend, 0, sizeof f->pend); f->pend.name[0] = '.'; f->pend.attributes = 0x10; f->hat_pend = 1; f->pos_verz = 1; }
            else if (f->pos_verz == 1) { memset(&f->pend, 0, sizeof f->pend); f->pend.name[0] = '.'; f->pend.name[1] = '.'; f->pend.attributes = 0x10; f->hat_pend = 1; f->pos_verz = 2; }
            else {
                if (vfs_readdir(f->h, &f->pend) != 0) break;   /* 0 = Eintrag gelesen */
                if (f->pend.name[0] == '.' && (f->pend.name[1] == 0 || (f->pend.name[1] == '.' && f->pend.name[2] == 0))) continue;
                f->hat_pend = 1; f->pos_verz++;
            }
        }
        int nl = (int)strlen(f->pend.name);
        uint64_t rl = (19 + (uint64_t)nl + 1 + 7) & ~7ULL;
        if (o + rl > n) { if (o == 0) return -L_EINVAL; break; }
        uint8_t* d = (uint8_t*)(buf + o);
        memset(d, 0, rl);
        *(uint64_t*)d = 1000 + f->pos_verz;
        *(int64_t*)(d + 8) = (int64_t)f->pos_verz;
        *(uint16_t*)(d + 16) = (uint16_t)rl;
        d[18] = (f->pend.attributes & 0x10) ? 4 : 8;
        memcpy(d + 19, f->pend.name, (size_t)nl);
        o += rl; f->hat_pend = 0;
    }
    return (int64_t)o;
}

/* ───── Speicher ───── */

static int64_t l_brk(struct la_proz* g, uint64_t neu) {
    if (neu == 0 || neu < g->brk_start) return (int64_t)g->brk;
    if (neu - g->brk_start > BRK_MAX) return (int64_t)g->brk;
    uint64_t ziel = (neu + PG - 1) & ~(PG - 1);
    if (ziel > g->brk_ende) {
        /* nie ueber einen anderen Bereich wachsen (vma_add wuerde ihn sonst stillschweigend entfernen): wie Linux scheitert brk dann,
         * malloc nimmt mmap */
        for (int i = 0; i < g->nvma; i++) if (g->vma[i].a < ziel && g->vma[i].e > g->brk_ende && !(g->vma[i].a >= g->brk_start && g->vma[i].e <= g->brk_ende)) return (int64_t)g->brk;
        if (vma_add(g, g->brk_ende, ziel, PAGE_USER | PAGE_WRITABLE | PAGE_NX, 0, 0) != 0) return (int64_t)g->brk;
        g->brk_ende = ziel;
    }
    g->brk = neu;
    return (int64_t)neu;
}

/* Freie Adressen fuer mmap ohne MAP_FIXED. 64 Bit: von oben abwaerts (Raum genug). 32 Bit: der Raum unter 4 GB ist knapp und
 * jede Seite dort beansprucht die gleichnamige physische Seite (la_map) - frei gewordene Luecken werden wiederverwendet, und das
 * Programmabbild samt Heap (brk) wird nie ueberdeckt. Vorher lief die Adresse bei jedem mmap weiter nach unten und konnte in den
 * Heap geraten (Steam: "corrupted double-linked list" waehrend des Updates). */
/* Fester 32-Bit-Adressraum (Programmseite = gleichnamige physische Seite, siehe la_map): liegt der Kernel selbst in diesem Bereich
 * (er wird von der Firmware weit oben unter 4 GB abgelegt, bei 44 MB Kernel z. B. ab 0x76600000), kann der Stapel dort nicht liegen
 * ("Adresse belegt"). Dann rueckt der ganze Block (Stapel, Lader, mmap-Bereich) unter den Kernel. */
static uint64_t g_kern_von, g_kern_bis;
void linux_kernel_bereich(uint64_t von, uint64_t bis) { g_kern_von = von; g_kern_bis = bis; }
int pmm_bereich_frei(uint64_t phys, uint64_t len);
static uint64_t l32_oben(void) {
    static uint64_t fest;
    if (fest) return fest;
    uint64_t t = 0x78000000ULL;
    if (g_kern_von && g_kern_von < t && g_kern_bis > 0x6E000000ULL) t = g_kern_von & ~0xFFFFFULL;
    /* Von dort abwaerts den ersten Platz suchen, an dem Stapel (8 MB) und der Lader (1 MB, 130 MB tiefer) noch frei sind. */
    for (; t >= 0x28000000ULL; t -= 0x100000ULL)
        if (pmm_bereich_frei(t - 0x800000ULL, 0x800000ULL) && pmm_bereich_frei(t - 0x8200000ULL, 0x100000ULL)) break;
    if (t < 0x28000000ULL) t = 0x78000000ULL;
    fest = t;
    return t;
}
#define L32_INTERP_OBEN (l32_oben() - 0x8200000ULL)
#define L32_BRK_RESERVE (64ULL * 1024 * 1024)
/* 32 Bit: Seite = gleichnamige physische Seite. Eine Seite ist nutzbar, wenn sie schon beansprucht wurde (la_beansprucht), noch frei ist
 * oder im Kernel-Bereich gar nicht vom Allokator verwaltet wird. Liefert die hoechste unbrauchbare Seite im Bereich, sonst ~0. */
int pmm_seite_nutzbar(uint64_t phys);
static uint64_t la_bereich_schlecht(uint64_t a, uint64_t len) {
    uint64_t lim = pmm_niedrig_ende_adresse();
    for (uint64_t p = a + len; p > a; ) {
        p -= PG;
        if (p >= lim) continue;
        uint64_t i = p >> 12;
        if (la_beansprucht[i >> 3] & (1 << (i & 7))) continue;
        if (!pmm_seite_nutzbar(p)) return p;
    }
    return ~0ULL;
}
static uint64_t adr_suchen(struct la_proz* g, uint64_t len, int pruefen) {
    if (!g->ist32) { g->mmap_next -= len; return g->mmap_next; }
    uint64_t ende = L32_INTERP_OBEN, sperr_a = g->img_lo ? g->img_lo : g->brk_start, sperr_e = g->brk_ende + L32_BRK_RESERVE;
    for (int runde = 0; runde < 4096 && ende >= 0x00100000ULL + len; runde++) {
        uint64_t a = ende - len, kleinste = ende; int kol = 0;
        for (int i = 0; i < g->nvma; i++) if (g->vma[i].a < ende && g->vma[i].e > a) { kol = 1; if (g->vma[i].a < kleinste) kleinste = g->vma[i].a; }
        if (!kol && a < sperr_e && ende > sperr_a) { kol = 1; kleinste = sperr_a; }
        if (!kol && pruefen) { uint64_t sch = la_bereich_schlecht(a, len); if (sch != ~0ULL) { kol = 1; kleinste = sch; } }
        if (!kol) return a;
        ende = kleinste & ~(PG - 1);
    }
    return 0;
}
static int64_t l_mmap(struct la_proz* g, uint64_t addr, uint64_t len, int prot, int flags, int fdn, int64_t off) {
    if (!len) return -L_EINVAL;
    len = (len + PG - 1) & ~(PG - 1);
    int fest = (flags & 0x10) != 0, anon = (flags & 0x20) != 0;
    uint64_t a;
    if (fest) { if (addr & (PG - 1)) return -L_EINVAL; a = addr; seiten_freigeben(g, a, len); vma_del(g, a, a + len); }
    else { a = adr_suchen(g, len, prot != 0); if (!a) return -L_ENOMEM; }
    if (a + len > 0x00007FFFFFFFF000ULL) return -L_ENOMEM;
    struct la_fd* f = 0;
    struct la_fd* eigen = 0;
    if (!anon) { f = fd_hol(g, fdn); if (!f || (f->art != FD_DATEI && f->art != FD_EXT && f->art != FD_SHM)) return -L_EBADF; if (off & (PG - 1)) return -L_EINVAL; }
    else if ((flags & 3) == 1) { eigen = f = shm_neu(len); if (!f) return -L_ENOMEM; off = 0; }   /* anonym + MAP_SHARED: gemeinsamer Speicher */
    if (prot == 0) { if (eigen) fd_los(eigen); if (vma_add(g, a, a + len, PAGE_USER | PAGE_NX | VMA_RESERVIERT, 0, 0) != 0) return -L_ENOMEM; return (int64_t)a; }   /* nur Adressen vormerken (als Bereich, damit sie belegt bleiben) */
    if (f && f->art == FD_SHM && !eigen && (uint64_t)off + len > f->shm->size) { /* Linux: erlaubt (SIGBUS erst beim Zugriff) */ }
    uint64_t vfl = prot_flags(prot);
    if (f && f->art == FD_EXT && (flags & 3) == 1 && (prot & 2)) vfl |= VMA_DATEIGEM;   /* nur schreibbar gemeinsam; Nur-Lese-Dateien behalten eigene Kopien (mit Seitencache blieb der Renderer von VS Code stehen) */
    int vr = vma_add(g, a, a + len, vfl, f, (uint64_t)off);
    if (eigen) fd_los(eigen);
    if (vr != 0) return -L_ENOMEM;
    return (int64_t)a;
}

static int64_t l_munmap(struct la_proz* g, uint64_t addr, uint64_t len) {
    if (addr & (PG - 1)) return -L_EINVAL;
    len = (len + PG - 1) & ~(PG - 1);
    for (int i = 0; i < g->nvma; i++) { struct la_vma* v = &g->vma[i]; if ((v->fl & VMA_DATEIGEM) && v->f && v->e > addr && v->a < addr + len) { uint64_t a0 = v->a > addr ? v->a : addr, e0 = v->e < addr + len ? v->e : addr + len; fc_sichern(v->f->lx, v->f->ino, v->off + (a0 - v->a), v->off + (e0 - v->a)); } }
    vma_del(g, addr, addr + len);
    seiten_freigeben(g, addr, len);
    return 0;
}

static int64_t l_mprotect(struct la_proz* g, uint64_t addr, uint64_t len, int prot) {
    if (addr & (PG - 1)) return -L_EINVAL;
    uint64_t e = (addr + len + PG - 1) & ~(PG - 1);
    uint64_t fl = prot_flags(prot);
    if (prot == 0) {
        vma_del(g, addr, e); vma_add(g, addr, e, PAGE_USER | PAGE_NX | VMA_RESERVIERT, 0, 0);   /* Adressen bleiben belegt */
        /* Bekannte Grenze: vorhandene Seiten behalten PAGE_USER (lesbar, nicht schreibbar). Ohne PAGE_USER saehen
         * userspace.c (Freigeben, virt_to_phys, fork) sie nicht mehr als Benutzerseiten: Speicherleck und Datenverlust. */
        for (uint64_t p = addr; p < e; p += PG) if (seite_holen(g, p)) userspace_protect_page(g->pml4, p, fl);
        return 0;
    }
    /* vorhandene Bereiche (auch Dateien) im Abschnitt merken, neu mit den neuen Rechten eintragen; Luecken werden anonym */
    struct la_vma piece[48]; int np = 0;
    uint64_t cur = addr;
    while (cur < e) {
        int i = vma_finden(g, cur);
        if (np >= 46) return -L_ENOMEM;
        if (i >= 0) {
            struct la_vma* v = &g->vma[i];
            uint64_t pe = v->e < e ? v->e : e;
            piece[np] = (struct la_vma){ cur, pe, fl | (v->fl & VMA_DATEIGEM), v->f, v->off + (cur - v->a) };
            if (v->f) v->f->refs++;
            np++; cur = pe;
        } else {
            uint64_t nx = e;
            for (int k = 0; k < g->nvma; k++) if (g->vma[k].a > cur && g->vma[k].a < nx) nx = g->vma[k].a;
            piece[np++] = (struct la_vma){ cur, nx, fl, 0, 0 };
            cur = nx;
        }
    }
    int fehler = 0;
    vma_del(g, addr, e);
    for (int i = 0; i < np; i++) { if (vma_add(g, piece[i].a, piece[i].e, fl, piece[i].f, piece[i].off) != 0) fehler = 1; if (piece[i].f) fd_los(piece[i].f); }
    for (uint64_t p = addr; p < e; p += PG) if (seite_holen(g, p)) userspace_protect_page(g->pml4, p, fl);
    return fehler ? -L_ENOMEM : 0;
}

static int64_t l_mremap(struct la_proz* g, uint64_t alt, uint64_t altlen, uint64_t neulen, int flags) {
    altlen = (altlen + PG - 1) & ~(PG - 1); neulen = (neulen + PG - 1) & ~(PG - 1);
    if (neulen <= altlen) { if (neulen < altlen) { vma_del(g, alt + neulen, alt + altlen); seiten_freigeben(g, alt + neulen, altlen - neulen); } return (int64_t)alt; }
    if (!(flags & 1)) {   /* nicht verschieben: nur wenn dahinter frei ist */
        uint64_t x = alt + altlen;
        for (uint64_t q = x; q < alt + neulen; q += PG) if (vma_finden(g, q) >= 0 || seite_holen(g, q)) return -L_ENOMEM;   /* der ganze neue Teil muss frei sein, nicht nur die erste Seite */
        int i = vma_finden(g, alt + altlen - 1); if (i < 0) return -L_ENOMEM;
        if (g->vma[i].f) return -L_ENOMEM;
        if (vma_add(g, alt + altlen, alt + neulen, g->vma[i].fl, 0, 0) != 0) return -L_ENOMEM;
        return (int64_t)alt;
    }
    int i = vma_finden(g, alt);
    uint64_t fl = i >= 0 ? g->vma[i].fl : (PAGE_USER | PAGE_WRITABLE | PAGE_NX);
    struct la_fd* vf = i >= 0 ? g->vma[i].f : 0; uint64_t voff = i >= 0 ? g->vma[i].off + (alt - g->vma[i].a) : 0;
    if (vf) vf->refs++;
    uint64_t a = adr_suchen(g, neulen, 1); if (!a) { if (vf) fd_los(vf); return -L_ENOMEM; }
    int r = vma_add(g, a, a + neulen, fl & ~VMA_RESERVIERT, vf, voff);
    if (vf) fd_los(vf);
    if (r != 0) return -L_ENOMEM;
    for (uint64_t p = 0; p < altlen; p += PG) {
        uint64_t ph = seite_holen(g, alt + p);
        if (ph) { uint64_t np = seite_sichern(g, a + p); if (!np) return -L_ENOMEM; memcpy((void*)np, (void*)ph, PG); }
    }
    vma_del(g, alt, alt + altlen);
    seiten_freigeben(g, alt, altlen);
    return (int64_t)a;
}

/* ───── Systemaufruf-Verteiler ───── */

#define SYS_read 0
#define SYS_write 1
#define SYS_open 2
#define SYS_close 3
#define SYS_stat 4
#define SYS_fstat 5
#define SYS_lstat 6
#define SYS_poll 7
#define SYS_lseek 8
#define SYS_mmap 9
#define SYS_mprotect 10
#define SYS_munmap 11
#define SYS_brk 12
#define SYS_rt_sigaction 13
#define SYS_rt_sigprocmask 14
#define SYS_ioctl 16
#define SYS_pread64 17
#define SYS_readv 19
#define SYS_writev 20
#define SYS_access 21
#define SYS_sched_yield 24
#define SYS_mremap 25
#define SYS_madvise 28
#define SYS_dup 32
#define SYS_dup2 33
#define SYS_nanosleep 35
#define SYS_getpid 39
#define SYS_exit 60
#define SYS_uname 63
#define SYS_fcntl 72
#define SYS_getcwd 79
#define SYS_chdir 80
#define SYS_rename 82
#define SYS_mkdir 83
#define SYS_rmdir 84
#define SYS_unlink 87
#define SYS_readlink 89
#define SYS_umask 95
#define SYS_gettimeofday 96
#define SYS_getrlimit 97
#define SYS_sysinfo 99
#define SYS_getuid 102
#define SYS_getgid 104
#define SYS_geteuid 107
#define SYS_getegid 108
#define SYS_getppid 110
#define SYS_sigaltstack 131
#define SYS_arch_prctl 158
#define SYS_gettid 186
#define SYS_time 201
#define SYS_futex 202
#define SYS_getdents64 217
#define SYS_set_tid_address 218
#define SYS_clock_gettime 228
#define SYS_clock_getres 229
#define SYS_clock_nanosleep 230
#define SYS_exit_group 231
#define SYS_tgkill 234
#define SYS_openat 257
#define SYS_mkdirat 258
#define SYS_newfstatat 262
#define SYS_unlinkat 263
#define SYS_readlinkat 267
#define SYS_faccessat 269
#define SYS_set_robust_list 273
#define SYS_prlimit64 302
#define SYS_getrandom 318
#define SYS_rseq 334


/* ───── Threads und Futex ───── */
static void hex64(uint64_t v);
static int futex_wecken(struct la_proz* g, uint64_t addr, int n) {
    int c = 0;
    for (int i = 0; i < FW_N && c < n; i++)
        if (fw[i].addr == addr && fw[i].g == g && !fw[i].geweckt) { fw[i].geweckt = 1; task_wecken(&fw[i]); c++; }
    return c;
}
static int64_t futex_warten(struct la_proz* g, uint64_t addr, uint32_t val, uint64_t zeit, int absolut) {
    if (!ok_ptr(g, addr, 4)) return -L_EFAULT;
    if (*(volatile uint32_t*)addr != val) return -L_EAGAIN;
    int i = -1;
    for (int k = 0; k < FW_N; k++) if (!fw[k].addr) { i = k; break; }
    if (i < 0) return -L_EAGAIN;
    fw[i].addr = addr; fw[i].task = task_current_id(); fw[i].geweckt = 0; fw[i].g = g;
    fw[i].rip = 0; for (int q = 0; q < 28; q++) fw[i].stk[q] = 0;
    if (cur_frame && la_spur >= 8) {   /* Diagnose (nur bei Spur >= 8, sonst zu teuer): wo im Programm wird gewartet (Rueckkehradressen im Hauptprogramm auf dem Stapel) */
        fw[i].rip = cur_frame->rip; int m = 0;
        for (int q = 0; q < 600 && m < 28; q++) { uint64_t sp = cur_frame->rsp + (uint64_t)q * 8; if (!ok_ptr(g, sp, 8)) break; uint64_t v = *(uint64_t*)sp;
            if (v >= 0x555555554000ULL + 8 && v < 0x555570000000ULL && ok_ptr(g, v - 6, 6)) { uint8_t* c = (uint8_t*)(v - 6); if (c[1] == 0xE8 || (c[0] == 0xFF && c[1] == 0x15) || (c[4] == 0xFF && (c[5] & 0xF8) == 0xD0)) fw[i].stk[m++] = v; } }
    }
    uint64_t frist = 0;   /* Tick, bei dem die Zeit um ist; 0 = unbegrenzt */
    if (zeit) {
        if (!ok_ptr(g, zeit, 16)) { fw[i].addr = 0; return -L_EFAULT; }
        uint64_t ms = ((uint64_t*)zeit)[0] * 1000 + ((uint64_t*)zeit)[1] / 1000000;
        /* absolut 1: CLOCK_REALTIME (FUTEX_CLOCK_REALTIME), 2: CLOCK_MONOTONIC (WAIT_BITSET ohne dieses Bit, z. B. Bedingungsvariablen
         * mit pthread_condattr_setclock(CLOCK_MONOTONIC)). Vorher galt immer die Weltzeit: Fristen nach der Startzeit lagen dann
         * "in der Vergangenheit" und das Warten endete sofort mit ETIMEDOUT (Steam: "Thread failed to initialize"). */
        if (absolut) { uint64_t jetzt = (absolut == 1 ? g->epoch0 * 1000 : 0) + jetzt_ms(); ms = ms > jetzt ? ms - jetzt : 0; }
        frist = timer_get_ticks() + (ms + 9) / 10;
    }
    int64_t r = 0;
    for (;;) {
        uint64_t lim = 50;
        if (frist) { uint64_t jt = timer_get_ticks(); if (jt >= frist) { r = -110; break; } if (frist - jt < lim) lim = frist - jt; }
        task_warten_anmelden(&fw[i], lim);
        if (fw[i].geweckt) { task_warten_abmelden(); break; }
        task_warten_schlafen();
        if (fw[i].geweckt) break;
        if (sig_unterbr()) { r = -L_EINTR; break; }
    }
    fw[i].addr = 0; fw[i].g = 0;
    return r;
}

static int64_t l_fork(struct la_proz* g, uint64_t flags, uint64_t stack, uint64_t ptid, uint64_t ctid);
static int64_t l_execve(struct la_proz* g, uint64_t pfad, uint64_t argv, uint64_t envp);
static int exec_gemacht;
extern int elf_task_starten_pin;   /* elf.c: Kern fuer den naechsten Start (-9 = Vorgabe) */
extern uint64_t elf_start_fs;

static int64_t l_clone(struct la_proz* g, uint64_t flags, uint64_t stack, uint64_t ptid, uint64_t ctid, uint64_t tls) {
    if (!(flags & 0x10000)) return l_fork(g, flags, stack, ptid, ctid);   /* kein CLONE_THREAD: neuer Prozess (CLONE_VM|CLONE_VFORK wie bei posix_spawn wird als fork behandelt) */
    if (g->nthreads >= 96 || !stack) return -L_EAGAIN;
    struct task* me = task_current();
    elf_start_fs = (flags & 0x80000) ? tls : 0;
    elf_task_starten_pin = me->bevorzugter_kern >= 0 ? me->bevorzugter_kern : 0;   /* alle Threads eines Prozesses auf demselben Kern (TLB-Abgleich) */
    g->refs++;
    int id = elf_task_starten("linux-thread", g->hexe, cur_frame->rip + (g->ist32 ? 0 : 2), stack, g->pml4, g);
    elf_task_starten_pin = -9; elf_start_fs = 0;
    if (id < 0) { g->refs--; return -L_EAGAIN; }
    g->threads[g->nthreads++] = id;
    g->sigblk[id] = g->sigblk[task_current_id()]; g->suspflag[id] = 0; la_name[id][0] = 0;
    int tid = 100 + id;
    if ((flags & 0x100000) && ok_ptr(g, ptid, 4)) *(uint32_t*)ptid = (uint32_t)tid;
    if ((flags & 0x1000000) && ok_ptr(g, ctid, 4)) *(uint32_t*)ctid = (uint32_t)tid;
    if (flags & 0x200000) g->clear_tid[id] = ctid;
    return tid;
}

/* Nur dieser Thread endet */
static void thread_ende(struct la_proz* g) {
    int id = task_current_id();
    uint64_t ct = g->clear_tid[id];
    if (ct && ok_ptr(g, ct, 4)) { *(uint32_t*)ct = 0; futex_wecken(g, ct, 1 << 30); }
    for (int i = 0; i < g->nthreads; i++) if (g->threads[i] == id) { g->threads[i] = g->threads[--g->nthreads]; break; }
    task_exit();
}


/* ───── Prozesstabelle (wait4/kill) ───── */
static struct la_pinfo* pinfo_finden(int pid) { for (int i = 0; i < LA_MAXPROZ * 2; i++) if (ptab[i].zustand && ptab[i].pid == pid) return &ptab[i]; return 0; }
static void pinfo_neu(int pid, int ppid) {
    struct la_pinfo* p = pinfo_finden(pid);
    if (!p) for (int i = 0; i < LA_MAXPROZ * 2; i++) if (!ptab[i].zustand) { p = &ptab[i]; break; }
    if (!p) return;
    p->pid = pid; p->ppid = ppid; p->status = 0; p->zustand = 1;
}
static void pinfo_ende(int pid, int status) {
    struct la_pinfo* p = pinfo_finden(pid);
    if (!p || p->zustand != 1) return;
    for (int i = 0; i < LA_MAXPROZ * 2; i++) if (ptab[i].zustand && ptab[i].ppid == pid) { if (ptab[i].zustand == 2) ptab[i].zustand = 0; else ptab[i].ppid = 0; }   /* Waisen: Zombies weg, Lebende ohne Elternteil */
    if (p->ppid >= 100) {
        p->zustand = 2; p->status = status; task_wecken(ptab);
        for (int i = 0; i < LA_MAXPROZ; i++) if (la_alle[i] && la_alle[i]->aktiv && la_alle[i]->pid == p->ppid) sig_pend(la_alle[i], 17);
    }
    else p->zustand = 0;
}
static int64_t l_wait4(struct la_proz* g, int64_t pid, uint64_t status, int opt) {
    for (;;) {
        int kinder = 0;
        for (int i = 0; i < LA_MAXPROZ * 2; i++) {
            struct la_pinfo* p = &ptab[i];
            if (!p->zustand || p->ppid != g->pid) continue;
            if (pid > 0 && p->pid != pid) continue;
            kinder++;
            if (p->zustand == 2) {
                int r = p->pid;
                if (status) { if (!ok_ptr(g, status, 4)) return -L_EFAULT; *(int32_t*)status = p->status; }
                p->zustand = 0;
                return r;
            }
        }
        if (!kinder) return -10;   /* ECHILD */
        if (opt & 1) return 0;     /* WNOHANG */
        la_schlafen(ptab, 20);
        if (sig_unterbr()) return -L_EINTR;
    }
}
/* waitid(idtyp, id, siginfo*, optionen): P_ALL 0, P_PID 1; WNOHANG 1, WEXITED 4, WNOWAIT 0x01000000 (Kind bleibt abholbar) */
static int64_t l_waitid(struct la_proz* g, int typ, int64_t id, uint64_t info, int opt) {
    if (typ != 0 && typ != 1) return -L_EINVAL;
    if (info && !ok_ptr(g, info, 128)) return -L_EFAULT;
    for (;;) {
        int kinder = 0;
        for (int i = 0; i < LA_MAXPROZ * 2; i++) {
            struct la_pinfo* p = &ptab[i];
            if (!p->zustand || p->ppid != g->pid) continue;
            if (typ == 1 && p->pid != id) continue;
            kinder++;
            if (p->zustand == 2) {
                if (info) {
                    uint8_t* si = (uint8_t*)info; memset(si, 0, 128);
                    int st = p->status, sig = st & 0x7F;
                    *(int32_t*)(si + 0) = 17;                                     /* si_signo = SIGCHLD */
                    *(int32_t*)(si + 8) = sig ? 2 : 1;                            /* si_code: CLD_KILLED / CLD_EXITED */
                    *(int32_t*)(si + 16) = p->pid; *(uint32_t*)(si + 20) = 1000;
                    *(int32_t*)(si + 24) = sig ? sig : (st >> 8) & 0xFF;          /* si_status */
                }
                if (!(opt & 0x01000000)) p->zustand = 0;
                return 0;
            }
        }
        if (!kinder) return -10;
        if (opt & 1) { if (info) memset((void*)info, 0, 128); return 0; }
        la_schlafen(ptab, 20);
        if (sig_unterbr()) return -L_EINTR;
    }
}
static void proz_toeten(struct la_proz* o, int sig) {
    pinfo_ende(o->pid, sig & 127);
    int ich = task_current_id(), selbst = 0;
    for (int t = 0; t < o->nthreads; t++) { if (o->threads[t] == ich) selbst = 1; else task_kill(o->threads[t]); }
    if (selbst) task_exit();
    else task_kill(o->task_id);
}
static struct la_proz* proz_nach_pid(int pid) {
    for (int i = 0; i < LA_MAXPROZ; i++) if (la_alle[i] && la_alle[i]->aktiv && la_alle[i]->pid == pid) return la_alle[i];
    return 0;
}
static int64_t sig_senden(struct la_proz* g, struct la_proz* o, int sig) {
    if (sig == 0) return 0;
    if (sig < 0 || sig > 64) return -L_EINVAL;
    if (sig != 9 && o->sa_h[sig] > 1) { sig_pend(o, sig); return 0; }
    if (sig != 9 && o->sa_h[sig] == 1) return 0;
    if (sig_ignorierend(sig)) return 0;
    (void)g;
    proz_toeten(o, sig);
    return 0;
}
static int64_t l_kill(struct la_proz* g, int pid, int sig) {
    if (pid == 0) pid = g->pid;
    if (pid < 0) pid = -pid;
    struct la_proz* o = proz_nach_pid(pid);
    if (!o) return -3;   /* ESRCH */
    return sig_senden(g, o, sig);
}
static void ende(struct la_proz* g, int code) {
    if (linux_seriell_spiegeln) { serial_debug_print("[linux] pid "); serial_debug_put_hex((uint64_t)g->pid, 4); serial_debug_print(" Ende Code "); serial_debug_put_hex((uint64_t)(code & 0xFFFF), 4); serial_debug_print("\n"); }
    { int ich = task_current_id(); for (int i = 0; i < g->nthreads; i++) if (g->threads[i] != ich) { int t = g->threads[i]; g->threads[i] = -1; task_kill(t); } }
    if (code & 255) {
        char z[48]; int n = 0;
        const char* t = "\n[Linux-Programm beendet, Code ";
        while (*t) z[n++] = *t++;
        int c = code & 255; if (c >= 100) z[n++] = (char)('0' + c / 100); if (c >= 10) z[n++] = (char)('0' + (c / 10) % 10); z[n++] = (char)('0' + c % 10);
        z[n++] = ']'; z[n++] = '\n'; z[n] = 0;
        aus_tty(g, z, (uint64_t)n);
    } else if (linux_seriell_spiegeln) serial_debug_print("\n[linux] Programm beendet, Code 0\n");
    pinfo_ende(g->pid, (code & 255) << 8);
    task_exit();
}



/* ───── Signale ───── */
struct la_uc { uint64_t flags, link, ss_sp; int32_t ss_fl, pad; uint64_t ss_size; uint64_t gr[23]; uint64_t fpp; uint64_t res[8]; uint64_t mask; };
/* xs: zusaetzlich der ganze XSAVE-Zustand (obere YMM-Haelften), falls freigeschaltet - ein Handler, der AVX benutzt (glibc), darf
 * sonst den unterbrochenen Code verfaelschen. Nicht Teil des Linux-Formats (fpstate zeigt weiter auf fx); 64-Byte-ausgerichtet
 * innerhalb von xs benutzt. fx wird beim Zurueckkehren danach geladen, damit Aenderungen des Handlers an fx weiter gelten. */
#define LA_XS_BYTES (TASK_FPU_BYTES + 64)
static inline uint8_t* la_xs(uint8_t* xs) { return (uint8_t*)(((uint64_t)xs + 63) & ~63ULL); }
/* Der Bereich liegt im Programmspeicher: vor xrstor pruefen, was sonst eine Schutzverletzung im Kernel ausloesen wuerde
 * (unbekannte Zustandsbits, kompaktes Format, belegte Reserve, ungueltiges MXCSR). Ungueltig: nur fx laden. */
static int la_xs_gueltig(const uint8_t* x) {
    extern int g_fpu_xsave;
    if (!g_fpu_xsave) return 0;
    uint64_t bv = *(const uint64_t*)(x + 512), comp = *(const uint64_t*)(x + 520);
    if ((bv & ~7ULL) || comp) return 0;
    for (int i = 528; i < 576; i++) if (x[i]) return 0;
    if (*(const uint32_t*)(x + 24) & 0xFFFF0000u) return 0;
    return 1;
}
struct la_sf { uint64_t ret; struct la_uc uc; uint8_t info[128]; uint8_t pad[16]; uint8_t fx[512]; uint8_t xs[LA_XS_BYTES]; } __attribute__((packed));
#define SIGFREI ((1ULL << 8) | (1ULL << 18))
/* 32-Bit-Signalrahmen (rt_sigframe_ia32) */
struct la_sf32 { uint32_t ret; int32_t sig; uint32_t pinfo, puc;
    uint8_t info[128];
    uint32_t uc_flags, uc_link, ss_sp; int32_t ss_fl; uint32_t ss_size;
    uint16_t gs, gsh, fs, fsh, es, esh, ds, dsh;
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax, trapno, err, eip;
    uint16_t cs, csh; uint32_t eflags, esp_at_signal; uint16_t ss, ssh; uint32_t fpstate, oldmask, cr2;
    uint64_t sigmask;
    uint8_t fx[512]; uint8_t xs[LA_XS_BYTES]; } __attribute__((packed));
static int sig_bauen32(struct la_proz* g, struct interrupt_frame* f, int sig, int code, uint64_t addr, uint64_t cr2) {
    uint64_t h = g->sa_h[sig], fl = g->sa_fl[sig];
    int id = task_current_id();
    if (!(fl & 0x04000000)) return 0;                    /* kein Restorer */
    uint64_t top = (uint32_t)f->rsp - 128;
    int aufalt = g->alt_size && (uint32_t)f->rsp >= g->alt_sp && (uint32_t)f->rsp < g->alt_sp + g->alt_size;
    if ((fl & 0x08000000) && g->alt_size && !(g->alt_fl & 2) && !aufalt) top = g->alt_sp + g->alt_size;
    uint64_t base = ((top - sizeof(struct la_sf32) - 32) & ~0xFULL) - 4;   /* (esp+4) % 16 == 0 beim Eintritt in den Handler */
    if (!ok_ptr(g, base, sizeof(struct la_sf32))) return 0;
    struct la_sf32* sf = (struct la_sf32*)base;
    memset(sf, 0, sizeof *sf);
    sf->ret = (uint32_t)g->sa_rest[sig]; sf->sig = sig; sf->pinfo = (uint32_t)(uint64_t)sf->info; sf->puc = (uint32_t)(uint64_t)&sf->uc_flags;
    sf->ss_sp = (uint32_t)g->alt_sp; sf->ss_size = (uint32_t)g->alt_size; sf->ss_fl = aufalt ? 1 : (g->alt_size ? g->alt_fl : 2);
    sf->gs = sf->fs = sf->es = sf->ds = 0x43; sf->cs = 0x3B; sf->ss = 0x43;
    sf->edi = (uint32_t)f->rdi; sf->esi = (uint32_t)f->rsi; sf->ebp = (uint32_t)f->rbp; sf->esp = (uint32_t)f->rsp; sf->ebx = (uint32_t)f->rbx;
    sf->edx = (uint32_t)f->rdx; sf->ecx = (uint32_t)f->rcx; sf->eax = (uint32_t)f->rax; sf->trapno = (uint32_t)f->int_no; sf->err = (uint32_t)f->err_code;
    sf->eip = (uint32_t)f->rip; sf->eflags = (uint32_t)f->rflags; sf->esp_at_signal = (uint32_t)f->rsp; sf->cr2 = (uint32_t)cr2;
    sf->fpstate = (uint32_t)(uint64_t)sf->fx;
    sf->sigmask = g->suspflag[id] ? g->suspalt[id] : g->sigblk[id];
    __asm__ volatile("fxsave %0" : "=m"(*(uint8_t(*)[512])sf->fx) :: "memory");
    if (g_fpu_xsave) fpu_xsave_ins(la_xs(sf->xs));
    *(int32_t*)(sf->info + 0) = sig; *(int32_t*)(sf->info + 8) = code;
    if (code == 0) { *(int32_t*)(sf->info + 12) = g->pid; *(int32_t*)(sf->info + 16) = 1000; } else *(uint32_t*)(sf->info + 12) = (uint32_t)addr;
    g->sigblk[id] |= g->sa_mask[sig];
    if (!(fl & 0x40000000)) g->sigblk[id] |= 1ULL << (sig - 1);
    g->sigblk[id] &= ~SIGFREI;
    g->suspflag[id] = 0;
    if (fl & 0x80000000ULL) g->sa_h[sig] = 0;
    f->rip = (uint32_t)h; f->rsp = base; f->rax = 0;
    f->rflags = (f->rflags & ~0x500ULL) | 0x202;
    return 1;
}
static int64_t l_sigreturn32(struct la_proz* g, struct interrupt_frame* f, int abzug) {
    uint64_t base = (uint32_t)f->rsp - (uint64_t)abzug;
    if (!ok_ptr(g, base, sizeof(struct la_sf32))) proz_toeten(g, 11);
    struct la_sf32* sf = (struct la_sf32*)base;
    f->rdi = sf->edi; f->rsi = sf->esi; f->rbp = sf->ebp; f->rsp = sf->esp; f->rbx = sf->ebx; f->rdx = sf->edx; f->rcx = sf->ecx; f->rax = sf->eax; f->rip = sf->eip;
    f->rflags = (sf->eflags & 0xDD5) | 0x202;
    g->sigblk[task_current_id()] = sf->sigmask & ~SIGFREI;
    if (la_xs_gueltig(la_xs(sf->xs))) fpu_xrstor_aus(la_xs(sf->xs));
    __asm__ volatile("fxrstor %0" :: "m"(*(uint8_t(*)[512])sf->fx) : "memory");
    exec_gemacht = 1;
    return 0;
}
static int sig_bauen(struct la_proz* g, struct interrupt_frame* f, int sig, int code, uint64_t addr, uint64_t cr2) {
    if (g->ist32) return sig_bauen32(g, f, sig, code, addr, cr2);
    uint64_t h = g->sa_h[sig], fl = g->sa_fl[sig];
    int id = task_current_id();
    if (!(fl & 0x04000000)) return 0;                    /* kein Restorer */
    uint64_t top = f->rsp - 128;
    int aufalt = g->alt_size && f->rsp >= g->alt_sp && f->rsp < g->alt_sp + g->alt_size;
    if ((fl & 0x08000000) && g->alt_size && !(g->alt_fl & 2) && !aufalt) top = g->alt_sp + g->alt_size;
    uint64_t base = ((top - sizeof(struct la_sf) - 16) & ~0xFULL) + 8;
    if (!ok_ptr(g, base, sizeof(struct la_sf))) return 0;
    struct la_sf* sf = (struct la_sf*)base;
    memset(sf, 0, sizeof *sf);
    sf->ret = g->sa_rest[sig];
    sf->uc.ss_sp = g->alt_sp; sf->uc.ss_size = g->alt_size; sf->uc.ss_fl = aufalt ? 1 : (g->alt_size ? g->alt_fl : 2);
    uint64_t* r = sf->uc.gr;
    r[0] = f->r8; r[1] = f->r9; r[2] = f->r10; r[3] = f->r11; r[4] = f->r12; r[5] = f->r13; r[6] = f->r14; r[7] = f->r15;
    r[8] = f->rdi; r[9] = f->rsi; r[10] = f->rbp; r[11] = f->rbx; r[12] = f->rdx; r[13] = f->rax; r[14] = f->rcx; r[15] = f->rsp; r[16] = f->rip;
    r[17] = f->rflags; r[18] = f->cs & 0xFFFF; /* echter Benutzer-Selektor, damit iretq (.NET RtlRestoreContext) ihn wieder laden kann */ r[19] = f->err_code; r[20] = f->int_no; r[22] = cr2;
    sf->uc.fpp = (uint64_t)sf->fx;
    sf->uc.mask = g->suspflag[id] ? g->suspalt[id] : g->sigblk[id];
    __asm__ volatile("fxsave %0" : "=m"(*(uint8_t(*)[512])sf->fx) :: "memory");
    if (g_fpu_xsave) fpu_xsave_ins(la_xs(sf->xs));
    *(int32_t*)(sf->info + 0) = sig; *(int32_t*)(sf->info + 8) = code;
    if (code == 0) { *(int32_t*)(sf->info + 16) = g->pid; *(int32_t*)(sf->info + 20) = 1000; } else *(uint64_t*)(sf->info + 16) = addr;
    g->sigblk[id] |= g->sa_mask[sig];
    if (!(fl & 0x40000000)) g->sigblk[id] |= 1ULL << (sig - 1);
    g->sigblk[id] &= ~SIGFREI;
    g->suspflag[id] = 0;
    if (fl & 0x80000000ULL) g->sa_h[sig] = 0;
    f->rip = h; f->rsp = base; f->rdi = (uint64_t)sig; f->rsi = (uint64_t)sf->info; f->rdx = (uint64_t)&sf->uc; f->rax = 0;
    f->rflags = (f->rflags & ~0x500ULL) | 0x202;
    return 1;
}
static int64_t l_sigreturn(struct la_proz* g, struct interrupt_frame* f) {
    uint64_t base = f->rsp - 8;
    if (!ok_ptr(g, base, sizeof(struct la_sf))) proz_toeten(g, 11);
    struct la_sf* sf = (struct la_sf*)base;
    uint64_t* r = sf->uc.gr;
    f->r8 = r[0]; f->r9 = r[1]; f->r10 = r[2]; f->r11 = r[3]; f->r12 = r[4]; f->r13 = r[5]; f->r14 = r[6]; f->r15 = r[7];
    f->rdi = r[8]; f->rsi = r[9]; f->rbp = r[10]; f->rbx = r[11]; f->rdx = r[12]; f->rax = r[13]; f->rcx = r[14]; f->rsp = r[15]; f->rip = r[16];
    f->rflags = (r[17] & 0xDD5) | 0x202;
    g->sigblk[task_current_id()] = sf->uc.mask & ~SIGFREI;
    if (la_xs_gueltig(la_xs(sf->xs))) fpu_xrstor_aus(la_xs(sf->xs));
    __asm__ volatile("fxrstor %0" :: "m"(*(uint8_t(*)[512])sf->fx) : "memory");
    exec_gemacht = 1;
    return 0;
}
static int sig_restart_erlaubt(uint64_t nr) { return nr == 0 || nr == 1 || nr == 20 || nr == 43 || nr == 44 || nr == 45 || nr == 46 || nr == 47 || nr == 61 || nr == 202 || nr == 288 || nr == 299; }
/* Nach jedem Systemaufruf: ein lieferbares Signal an den Handler uebergeben. nr0 >= 0: kam aus einem Systemaufruf, r = Ergebnis. 
 * Liefert 1, wenn das Registerbild fertig gesetzt ist. */
static int sig_zustellen(struct la_proz* g, struct interrupt_frame* f, int64_t nr0, int64_t r) {
    kernel_lock();
    int sig = sig_bereit(g);
    kernel_unlock();
    if (!sig) return 0;
    __atomic_fetch_and(&g->pend, ~(1ULL << (sig - 1)), __ATOMIC_SEQ_CST);
    if (nr0 >= 0) {
        if (r == -L_EINTR && (g->sa_fl[sig] & 0x10000000) && sig_restart_erlaubt((uint64_t)nr0)) { f->rax = (uint64_t)nr0; }
        else { f->rax = (uint64_t)r; f->rip += 2; }
        f->rcx = f->rip; f->r11 = f->rflags;
    }
    if (!sig_bauen(g, f, sig, 0, 0, 0)) { kernel_lock(); proz_toeten(g, 11); }
    return 1;
}
/* aus idt.c: Seitenfehler in einem Linux-Programm auf einer noch nicht angelegten Seite eines Bereichs -> Seite anlegen. 1 = behoben. */
int linux_seitenfehler(struct interrupt_frame* f, uint64_t cr2) {
    struct task* t = task_current();
    if (!t || !t->linux_proz || (f->cs & 3) != 3) return 0;
    struct la_proz* g = t->linux_proz;
    if (cr2 >= 0x00007FFFFFFFF000ULL) return 0;
    if ((f->err_code & 1) && seite_holen(g, cr2)) return 0;   /* echte Schutzverletzung (Seite gehoert dem Programm); sonst Kernel-Identitaetsseite im Programmbereich */
    kernel_lock();
    int r = vma_fault(g, cr2);
    kernel_unlock();
    return r;
}
/* aus idt.c: Ausnahme in einem Linux-Programm. 1 = an einen SIGSEGV/SIGILL/...-Handler uebergeben. */
int linux_signal_fehler(struct interrupt_frame* f, int vec, uint64_t cr2) {
    struct task* t = task_current();
    if (!t || !t->linux_proz || (f->cs & 3) != 3) return 0;
    struct la_proz* g = t->linux_proz;
    int sig = vec == 0 ? 8 : vec == 6 ? 4 : vec == 3 ? 5 : vec == 17 ? 7 : (vec == 13 || vec == 14) ? 11 : 0;
    if (!sig || g->sa_h[sig] <= 1 || (g->sigblk[task_current_id()] & (1ULL << (sig - 1)))) return 0;
    return sig_bauen(g, f, sig, vec == 14 ? 1 : (vec == 0 || vec == 6 || vec == 17) ? 1 : 0x80, cr2, cr2);  /* FPE_INTDIV / ILL_ILLOPC / BUS_ADRALN, wie bei Linux (.NET unterscheidet daran) */
}
static int64_t l_sigaction(struct la_proz* g, int sig, uint64_t act, uint64_t oact) {
    if (sig < 1 || sig > 64) return -L_EINVAL;
    if (oact) { if (!ok_ptr(g, oact, 32)) return -L_EFAULT; uint64_t* o = (uint64_t*)oact; o[0] = g->sa_h[sig]; o[1] = g->sa_fl[sig]; o[2] = g->sa_rest[sig]; o[3] = g->sa_mask[sig]; }
    if (act) {
        if (sig == 9 || sig == 19) return -L_EINVAL;
        if (!ok_ptr(g, act, 32)) return -L_EFAULT;
        uint64_t* a = (uint64_t*)act;
        g->sa_h[sig] = a[0]; g->sa_fl[sig] = a[1]; g->sa_rest[sig] = a[2]; g->sa_mask[sig] = a[3] & ~SIGFREI;
        if (a[0] == 1 || (a[0] == 0 && sig_ignorierend(sig))) __atomic_fetch_and(&g->pend, ~(1ULL << (sig - 1)), __ATOMIC_SEQ_CST);
    }
    return 0;
}
static int64_t l_sigprocmask(struct la_proz* g, int how, uint64_t set, uint64_t oset) {
    uint64_t* b = &g->sigblk[task_current_id()];
    if (oset) { if (!ok_ptr(g, oset, 8)) return -L_EFAULT; *(uint64_t*)oset = *b; }
    if (set) {
        if (!ok_ptr(g, set, 8)) return -L_EFAULT;
        uint64_t m = *(uint64_t*)set;
        if (how == 0) *b |= m; else if (how == 1) *b &= ~m; else if (how == 2) *b = m; else return -L_EINVAL;
        *b &= ~SIGFREI;
    }
    return 0;
}
static int64_t l_sigsuspend(struct la_proz* g, uint64_t mp) {
    if (!ok_ptr(g, mp, 8)) return -L_EFAULT;
    int id = task_current_id();
    g->suspalt[id] = g->sigblk[id]; g->suspflag[id] = 1;
    g->sigblk[id] = *(uint64_t*)mp & ~SIGFREI;
    while (!sig_bereit(g)) la_schlafen(g, 5);
    return -L_EINTR;
}
static int64_t l_tgkill(struct la_proz* g, int tgid, int tid, int sig) {
    struct la_proz* o = proz_nach_pid(tgid);
    if (!o) { for (int i = 0; i < LA_MAXPROZ && !o; i++) if (la_alle[i] && la_alle[i]->aktiv) for (int t = 0; t < la_alle[i]->nthreads; t++) if (la_alle[i]->threads[t] + 100 == tid) o = la_alle[i]; }
    if (!o) return -3;
    return sig_senden(g, o, sig);
}
static int64_t l_alarm(struct la_proz* g, uint64_t ticks, uint64_t iv) {
    uint64_t jetzt = timer_get_ticks();
    uint64_t rest = g->alarm_ende > jetzt ? g->alarm_ende - jetzt : 0;
    g->alarm_ende = ticks ? jetzt + ticks : 0; g->alarm_iv = iv;
    return (int64_t)rest;
}

/* ───── ext2-Wurzeldateisystem (nur wenn neben der Wurzel ein Image <Wurzel>.000 liegt) ───── */
#define L_ENOSYS 38
static int ext_vor(const char* n, const char* p) { size_t l = strlen(p); return !strncmp(n, p, l) && (n[l] == '/' || n[l] == 0); }
/* Pfade, die nie ins ext2 gehen: /proc, /sys, /host (ganzes Laufwerk), /app (Programmordner) und die Standard-Geraete */
static int ext_umgehen(const char* n) {
    return ext_vor(n, "/proc") || ext_vor(n, "/sys") || ext_vor(n, "/host") || ext_vor(n, "/app") ||
           !strcmp(n, "/dev/null") || !strcmp(n, "/dev/zero") || !strcmp(n, "/dev/full") || !strcmp(n, "/dev/urandom") || !strcmp(n, "/dev/random") || !strcmp(n, "/dev/tty") || !strcmp(n, "/dev/console") || !strcmp(n, "/dev/fb0") || ext_vor(n, "/dev/input") || ext_vor(n, "/dev/snd") ||
           ext_vor(n, "/dev/fd") || !strcmp(n, "/dev/stdin") || !strcmp(n, "/dev/stdout") || !strcmp(n, "/dev/stderr");   /* -> fd_pfad_nummer */
}
/* 1 = ext2 (raw = Pfad fuer lx_aufloesen, nrm = normalisiert), 0 = bisheriger Weg, <0 Fehler */
static int ext_ziel(struct la_proz* g, int dirfd, const char* p, char* raw, char* nrm) {
    if (!g->lx) return 0;
    const char* base = g->cwd;
    if (p[0] != '/' && dirfd != -100) {
        struct la_fd* d = fd_hol(g, dirfd);
        if (!d) return -L_EBADF;
        if (d->art == FD_EXT) { if (!d->xdir) return -L_ENOTDIR; base = d->gp; }
        else if (d->art == FD_VERZ || d->art == FD_VIRT) return 0;
        else return -L_ENOTDIR;
    }
    int o = 0;
    if (p[0] != '/') { for (int i = 0; base[i] && o < 200; i++) raw[o++] = base[i]; if (o == 0 || raw[o - 1] != '/') raw[o++] = '/'; }
    for (int i = 0; p[i] && o < 510; i++) raw[o++] = p[i];
    raw[o] = 0;
    norm("/", raw, nrm, 300);
    /* nrm bleibt der Pfad in der Ansicht des Prozesses (cwd, Dateipfade fuer dirfd); raw wird der globale Pfad */
    char gl[300]; ns_global(g, nrm, gl, sizeof gl);
    { int k = 0; while (gl[k] && k < 510) { raw[k] = gl[k]; k++; } raw[k] = 0; }
    return (ext_umgehen(gl) || ext_umgehen(nrm)) ? 0 : 1;   /* Sonderpfade (/dev/fd, /proc ...) auch in der Ansicht */
}
static void ext_zeit_jetzt(struct la_proz* g, int64_t* t) { *t = (int64_t)(g->epoch0 + timer_get_ticks() / 100); }

static int64_t ext_open(struct la_proz* g, const char* raw, const char* nrm, int flags, uint32_t mode) {
    int n = fd_frei(g, 0);
    if (n < 0) return -L_EMFILE;
    struct la_fd* f = fd_neu(FD_FREI);
    if (!f) return -L_ENOMEM;
    uint32_t ino = 0, par = 0; char name[264];
    int r = lx_aufloesen(g->lx, LX_ROOT, raw, !((flags & 0x20000) || ((flags & 0x40) && (flags & 0x80))), &ino, &par, name);
    if (r == -L_ENOENT && (flags & 0x40) && name[0] && par) {
        r = lx_erzeugen(g->lx, par, name, 0100000 | (mode & 07777 & ~022u), 1000, 1000, &ino);
        if (r < 0) { kfree(f); return r; }
    } else if (r == -L_ENOENT && nrm[1] == 'e' && nrm[2] == 't' && nrm[3] == 'c') {
        int64_t vr = virt_oeffnen(g, nrm, flags, f, 1);
        if (vr < 0) { kfree(f); return vr; }
        if (vr) { if (flags & 0x800) f->nonblock = 1; g->fd[n] = f; g->cloexec[n] = (flags & 0x80000) ? 1 : 0; return n; }
        kfree(f); return -L_ENOENT;
    } else if (r < 0) { kfree(f); return r; }
    else if ((flags & 0x40) && (flags & 0x80)) { kfree(f); return -L_EEXIST; }
    struct lx_stat st; r = lx_stat(g->lx, ino, &st);
    if (r < 0) { kfree(f); return r; }
    int dir = (st.mode & 0170000) == 040000;
    if ((st.mode & 0170000) == 010000 && !(flags & 0x200000)) {   /* FIFO: Pipe-Ende(n); O_RDWR = beide. Oeffnen blockiert nie (Vereinfachung) */
        struct la_pipe* p = 0; int frei = -1;
        for (int i = 0; i < FIFO_MAX; i++) { if (fifo_tab[i].p && fifo_tab[i].lx == (void*)g->lx && fifo_tab[i].ino == ino) { p = fifo_tab[i].p; break; } if (!fifo_tab[i].p && frei < 0) frei = i; }
        if (!p) {
            if (frei < 0) { kfree(f); return -L_ENOMEM; }
            p = kmalloc(sizeof *p); if (!p) { kfree(f); return -L_ENOMEM; }
            memset(p, 0, sizeof *p); fifo_tab[frei].lx = g->lx; fifo_tab[frei].ino = ino; fifo_tab[frei].p = p;
        }
        f->art = FD_PIPE;
        if ((flags & 3) != 1) { f->pin = p; p->rdrs++; }
        if ((flags & 3) != 0) { f->pout = p; p->wrs++; }
        if (flags & 0x800) f->nonblock = 1;
        { int k = 0; while (nrm[k] && k < 159) { f->gp[k] = nrm[k]; k++; } f->gp[k] = 0; }
        g->fd[n] = f; g->cloexec[n] = (flags & 0x80000) ? 1 : 0;
        return n;
    }
    if ((flags & 0x10000) && !dir) { kfree(f); return -L_ENOTDIR; }
    if (dir && ((flags & 3) || (flags & 0x200))) { kfree(f); return -L_EISDIR; }
    if (!dir && (flags & 0x200) && (flags & 3)) { lx_kuerzen(g->lx, ino, 0); fc_kuerzen(g->lx, ino, 0); }
    f->art = FD_EXT; f->lx = g->lx; f->ino = ino; f->xdir = (uint8_t)dir; f->xapp = (flags & 0x400) != 0;
    f->xrd = (flags & 3) != 1; f->xwr = (flags & 3) != 0;
    if (flags & 0x200000) f->xrd = f->xwr = 0;   /* O_PATH */
    if (flags & 0x800) f->nonblock = 1;
    { int k = 0; while (nrm[k] && k < 159) { f->gp[k] = nrm[k]; k++; } f->gp[k] = 0; }
    lx_ref(g->lx, ino); lxm_ref(g->lx);
    g->fd[n] = f; g->cloexec[n] = (flags & 0x80000) ? 1 : 0;
    return n;
}
/* Programmdatei im ext2 pruefen und die ersten Bytes lesen (fuer execve) */
static int ext_kopf(struct la_proz* g, const char* raw, char* kopf, int* kn) {
    uint32_t ino; struct lx_stat st;
    int r = lx_aufloesen(g->lx, LX_ROOT, raw, 1, &ino, 0, 0);
    if (r < 0) return r;
    if ((r = lx_stat(g->lx, ino, &st)) < 0) return r;
    if ((st.mode & 0170000) == 040000) return -L_EACCES;
    if (!(st.mode & 0111)) return -L_EACCES;
    int64_t k = lx_lesen(g->lx, ino, 0, kopf, 127);
    *kn = k < 0 ? 0 : (int)k;
    return 0;
}
static void ext_statx_aus(uint8_t* b, const struct lx_stat* s) {
    memset(b, 0, 256);
    *(uint32_t*)(b + 0) = 0x7FF; *(uint32_t*)(b + 4) = 4096; *(uint32_t*)(b + 16) = s->nlink;
    *(uint32_t*)(b + 20) = s->uid; *(uint32_t*)(b + 24) = s->gid; *(uint16_t*)(b + 28) = (uint16_t)s->mode;
    *(uint64_t*)(b + 32) = s->ino; *(uint64_t*)(b + 40) = s->size; *(uint64_t*)(b + 48) = s->blocks512;
    *(int64_t*)(b + 64) = s->atime; *(int64_t*)(b + 96) = s->ctime; *(int64_t*)(b + 112) = s->mtime;
    *(uint32_t*)(b + 136) = 8; *(uint32_t*)(b + 140) = 1;
}
static int ext_x_ok(const struct lx_stat* s, int mode) {
    if ((mode & 1) && (s->mode & 0170000) != 040000 && !(s->mode & 0111)) return -L_EACCES;
    return 0;
}
static int64_t ext_utimes(struct la_proz* g, uint32_t ino, int64_t a, int64_t m) { return lx_zeiten(g->lx, ino, a, m); }
static int64_t ext_zeitspec(struct la_proz* g, uint32_t ino, uint64_t ts) {
    int64_t a, m, jetzt; ext_zeit_jetzt(g, &jetzt);
    if (!ts) return ext_utimes(g, ino, jetzt, jetzt);
    if (!ok_ptr(g, ts, 32)) return -L_EFAULT;
    int64_t as = ((int64_t*)ts)[0], an = ((int64_t*)ts)[1], ms = ((int64_t*)ts)[2], mn = ((int64_t*)ts)[3];
    a = an == 0x3FFFFFFF ? jetzt : an == 0x3FFFFFFE ? -1 : as;
    m = mn == 0x3FFFFFFF ? jetzt : mn == 0x3FFFFFFE ? -1 : ms;
    return ext_utimes(g, ino, a, m);
}
/* 1 = der ext2-Zweig hat den Aufruf erledigt (Ergebnis in *res), 0 = bisheriger Weg */
static int ext_syscall(struct la_proz* g, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, int64_t* res) {
    char ps[300], ps2[300], raw[512], raw2[512], nrm[300], nrm2[300];
    struct lx* l = g->lx; (void)a6;
    int dirfd = -100; uint64_t pp = 0, pp2 = 0, dirfd2 = (uint64_t)-100; int p2 = 0;
    /* welche Argumente sind Pfade? */
    switch (nr) {
        case 2: case 85: case 4: case 6: case 21: case 83: case 84: case 87: case 89: case 90: case 92: case 94: case 76: case 80: case 137: case 235: case 132: case 88: case 133: pp = a1; break;
        case 257: case 262: case 269: case 439: case 259: case 258: case 263: case 267: case 268: case 260: case 332: case 280: case 266: dirfd = (int)a1; pp = a2; break;
        case 82: case 86: pp = a1; pp2 = a2; p2 = 1; break;
        case 264: case 316: dirfd = (int)a1; pp = a2; dirfd2 = a3; pp2 = a4; p2 = 1; break;
        case 265: dirfd = (int)a1; pp = a2; dirfd2 = a3; pp2 = a4; p2 = 1; break;
        case 17: case 18: case 77: case 91: case 93: case 81: case 138: case 285: case 73: case 74: case 75: case 306: break;
        default: return 0;
    }
    if (nr == 88) { /* symlink(ziel, linkpfad): erster Pfad ist nur Text */ pp = a2; }
    if (nr == 266) { pp = a3; dirfd = (int)a2; }
    if (nr == 280 && !a2) pp = 0;
    int z = 0;
    uint32_t ino = 0, par = 0; char name[264]; int r; name[0] = 0;
    if (pp) {
        if (ok_str(g, pp, ps, sizeof ps) < 0) { *res = -L_EFAULT; return 1; }
        if (nr == 262 && ps[0] == 0) return 0;
        if (ps[0] == 0 && nr == 332) {
            if (!(a3 & 0x1000)) { *res = -L_ENOENT; return 1; }
            struct la_fd* f = fd_hol(g, dirfd); if (!f) { *res = -L_EBADF; return 1; }
            if (f->art != FD_EXT) return 0;
            struct lx_stat st; if (!ok_ptr(g, a5, 256)) { *res = -L_EFAULT; return 1; }
            r = lx_stat(l, f->ino, &st); if (r < 0) { *res = r; return 1; }
            ext_statx_aus((uint8_t*)a5, &st); *res = 0; return 1;
        }
        z = ext_ziel(g, dirfd, ps, raw, nrm);
        if (z < 0) { *res = z; return 1; }
        if (!z) { if (nr == 332) { *res = -L_ENOSYS; return 1; } return 0; }
        if (ps[0] == 0) { *res = -L_ENOENT; return 1; }
    } else if (nr == 2 || nr == 85 || nr == 4 || nr == 6) return 0;
    if (p2) {
        if (ok_str(g, pp2, ps2, sizeof ps2) < 0) { *res = -L_EFAULT; return 1; }
        int z2 = ext_ziel(g, (int)dirfd2, ps2, raw2, nrm2);
        if (z2 < 0) { *res = z2; return 1; }
        if (z2 != z) { *res = -18; return 1; }   /* EXDEV: zwischen ext2 und FAT32 */
        if (ps2[0] == 0) { *res = -L_ENOENT; return 1; }
    }
    if (nr == 280 && !pp) goto fdteil;
    switch (nr) {
        case 2: *res = ext_open(g, raw, nrm, (int)a2, (uint32_t)a3); return 1;
        case 257: *res = ext_open(g, raw, nrm, (int)a3, (uint32_t)a4); return 1;
        case 85: *res = ext_open(g, raw, nrm, 0x241, (uint32_t)a2); return 1;
        case 4: case 6: case 262: case 332: {
            int nofolge = nr == 6 || (nr == 262 && (a4 & 0x100)) || (nr == 332 && (a3 & 0x100));
            uint64_t ub = nr == 262 ? a3 : nr == 332 ? a5 : a2;
            r = lx_aufloesen(l, LX_ROOT, raw, !nofolge, &ino, 0, 0);
            if (r < 0) { *res = r; return 1; }
            struct lx_stat st; r = lx_stat(l, ino, &st);
            if (r < 0) { *res = r; return 1; }
            if (!ok_ptr(g, ub, nr == 332 ? 256 : 144)) { *res = -L_EFAULT; return 1; }
            if (nr == 332) ext_statx_aus((uint8_t*)ub, &st); else ext_stat_aus((uint8_t*)ub, &st);
            *res = 0; return 1;
        }
        case 21: case 269: case 439: {
            int md = (int)(nr == 21 ? a2 : a3);
            r = lx_aufloesen(l, LX_ROOT, raw, 1, &ino, 0, 0);
            if (r < 0) { if (r == -L_ENOENT && nrm[1] == 'e' && nrm[2] == 't' && nrm[3] == 'c') { int gr = 0; if (virt_art(g, nrm, 1, &gr)) { *res = 0; return 1; } } *res = r; return 1; }
            struct lx_stat st; r = lx_stat(l, ino, &st); *res = r < 0 ? r : ext_x_ok(&st, md); return 1;
        }
        case 89: case 267: {
            uint64_t b = nr == 89 ? a2 : a3, ml = nr == 89 ? a3 : a4;
            r = lx_aufloesen(l, LX_ROOT, raw, 0, &ino, 0, 0);
            if (r < 0) { *res = r; return 1; }
            if (ml > 4095) ml = 4095;
            char* t = kmalloc(4096); if (!t) { *res = -L_ENOMEM; return 1; }
            r = lx_readlink(l, ino, t, (uint32_t)ml);
            if (r >= 0) { if (!ok_ptr(g, b, (uint64_t)r)) r = -L_EFAULT; else memcpy((void*)b, t, (size_t)r); }
            kfree(t); *res = r; return 1;
        }
        case 133: case 259: {   /* mknod/mknodat: FIFO und gewoehnliche Datei; Geraeteknoten nicht (EPERM) */
            uint32_t md = (uint32_t)(nr == 133 ? a2 : a3), typ = md & 0170000;
            if (typ != 010000 && typ != 0 && typ != 0100000 && typ != 0140000) { *res = -1; return 1; }
            r = lx_aufloesen(l, LX_ROOT, raw, 0, &ino, &par, name);
            if (r == 0) { *res = -L_EEXIST; return 1; }
            if (r != -L_ENOENT || !name[0]) { *res = r; return 1; }
            if (typ == 0 || typ == 0100000) { *res = lx_erzeugen(l, par, name, 0100000 | (md & 0777 & ~022u), 1000, 1000, &ino); return 1; }
            *res = lx_knoten(l, par, name, typ | (md & 0777 & ~022u), 1000, 1000, &ino); return 1;
        }
        case 83: case 258: {
            uint32_t md = (uint32_t)(nr == 83 ? a2 : a3);
            r = lx_aufloesen(l, LX_ROOT, raw, 0, &ino, &par, name);
            if (r == 0) { *res = -L_EEXIST; return 1; }
            if (r != -L_ENOENT || !name[0]) { *res = r; return 1; }
            *res = lx_mkdir(l, par, name, 040000 | (md & 0777 & ~022u), 1000, 1000, &ino); return 1;
        }
        case 84: case 87: case 263: {
            int rd = nr == 84 || (nr == 263 && (a3 & 0x200));
            r = lx_aufloesen(l, LX_ROOT, raw, 0, &ino, &par, name);
            if (r < 0) { *res = r; return 1; }
            if (name[0] == 0 || !strcmp(name, ".") || !strcmp(name, "..")) { *res = rd ? -L_EINVAL : -L_EISDIR; return 1; }
            *res = rd ? lx_rmdir(l, par, name) : lx_unlink(l, par, name); return 1;
        }
        case 82: case 264: case 316: {
            uint32_t oi, op, ni, np; char on[264], nn[264];
            r = lx_aufloesen(l, LX_ROOT, raw, 0, &oi, &op, on);
            if (r < 0) { *res = r; return 1; }
            int r2 = lx_aufloesen(l, LX_ROOT, raw2, 0, &ni, &np, nn);
            if (r2 == 0 && nr == 316 && (a5 & 1)) { *res = -L_EEXIST; return 1; }
            if (r2 < 0 && r2 != -L_ENOENT) { *res = r2; return 1; }
            if (nr == 316 && (a5 & ~1ULL)) { *res = -L_EINVAL; return 1; }
            *res = lx_rename(l, op, on, np, nn); return 1;
        }
        case 88: case 266: {
            char tz[1100];
            if (ok_str(g, a1, tz, sizeof tz) < 0) { *res = -L_EFAULT; return 1; }
            r = lx_aufloesen(l, LX_ROOT, raw, 0, &ino, &par, name);
            if (r == 0) { *res = -L_EEXIST; return 1; }
            if (r != -L_ENOENT || !name[0]) { *res = r; return 1; }
            *res = lx_symlink(l, par, name, tz, 1000, 1000, &ino); return 1;
        }
        case 86: case 265: {
            r = lx_aufloesen(l, LX_ROOT, raw, nr == 265 && (a5 & 0x400), &ino, 0, 0);
            if (r < 0) { *res = r; return 1; }
            uint32_t ni2; int r2 = lx_aufloesen(l, LX_ROOT, raw2, 0, &ni2, &par, name);
            if (r2 == 0) { *res = -L_EEXIST; return 1; }
            if (r2 != -L_ENOENT) { *res = r2; return 1; }
            *res = lx_link(l, par, name, ino); return 1;
        }
        case 90: case 268: case 92: case 94: case 260: case 76: case 235: case 132: case 280: case 137: case 80: {
            int folge = !((nr == 94) || (nr == 260 && (a5 & 0x100)) || (nr == 280 && (a4 & 0x100)));
            r = lx_aufloesen(l, LX_ROOT, raw, folge, &ino, 0, 0);
            if (r < 0) { *res = r; return 1; }
            if (nr == 90 || nr == 268) *res = lx_chmod(l, ino, (uint32_t)((nr == 90 ? a2 : a3) & 07777));
            else if (nr == 92 || nr == 94 || nr == 260) { uint64_t u = nr == 260 ? a3 : a2, gg = nr == 260 ? a4 : a3; *res = lx_chown(l, ino, (uint32_t)u == 0xFFFFFFFFu ? -1 : (int64_t)(uint32_t)u, (uint32_t)gg == 0xFFFFFFFFu ? -1 : (int64_t)(uint32_t)gg); }
            else if (nr == 76) { *res = lx_kuerzen(l, ino, a2); if (*res == 0) fc_kuerzen(l, ino, a2); }
            else if (nr == 280) *res = ext_zeitspec(g, ino, a3);
            else if (nr == 235 || nr == 132) {
                int64_t a, m, j; ext_zeit_jetzt(g, &j);
                if (!a2) { a = m = j; }
                else if (nr == 235) { if (!ok_ptr(g, a2, 32)) { *res = -L_EFAULT; return 1; } a = ((int64_t*)a2)[0]; m = ((int64_t*)a2)[2]; }
                else { if (!ok_ptr(g, a2, 16)) { *res = -L_EFAULT; return 1; } a = ((int64_t*)a2)[0]; m = ((int64_t*)a2)[1]; }
                *res = ext_utimes(g, ino, a, m);
            }
            else if (nr == 137) goto statfs_fertig;
            else { /* chdir */
                struct lx_stat st; r = lx_stat(l, ino, &st);
                if (r < 0) { *res = r; return 1; }
                if ((st.mode & 0170000) != 040000) { *res = -L_ENOTDIR; return 1; }
                int k = 0; while (nrm[k] && k < 159) { g->cwd[k] = nrm[k]; k++; } g->cwd[k] = 0;
                *res = 0;
            }
            return 1;
        }
        default: break;
    }
    /* ab hier: Aufrufe auf Dateinummern */
fdteil:
    {
        struct la_fd* f = fd_hol(g, (int)a1);
        if (!f) { if (nr == 73 || nr == 74 || nr == 75 || nr == 306) { *res = 0; return 1; } *res = -L_EBADF; return 1; }
        if (f->art != FD_EXT) {
            if (nr == 74 || nr == 75 || nr == 73 || nr == 306) { *res = 0; return 1; }
            return 0;
        }
        ino = f->ino;
        switch (nr) {
            case 17: case 18: {   /* pread64 / pwrite64 */
                if (f->xdir) { *res = -L_EISDIR; return 1; }
                uint64_t alt = f->xpos; f->xpos = a4;
                int ap = f->xapp; f->xapp = 0;
                *res = nr == 17 ? l_read(g, (int)a1, a2, a3) : l_write(g, (int)a1, a2, a3);
                f->xpos = alt; f->xapp = (uint8_t)ap; return 1;
            }
            case 280: *res = ext_zeitspec(g, ino, a3); return 1;
            case 77: if (!f->xwr) { *res = -L_EINVAL; return 1; } fc_sichern(l, ino, 0, a2); *res = lx_kuerzen(l, ino, a2); if (*res == 0) fc_kuerzen(l, ino, a2); return 1;
            case 91: *res = lx_chmod(l, ino, (uint32_t)(a2 & 07777)); return 1;
            case 93: *res = lx_chown(l, ino, (uint32_t)a2 == 0xFFFFFFFFu ? -1 : (int64_t)(uint32_t)a2, (uint32_t)a3 == 0xFFFFFFFFu ? -1 : (int64_t)(uint32_t)a3); return 1;
            case 81: {
                if (!f->xdir) { *res = -L_ENOTDIR; return 1; }
                int k = 0; while (f->gp[k] && k < 159) { g->cwd[k] = f->gp[k]; k++; } g->cwd[k] = 0; *res = 0; return 1;
            }
            case 285: {
                struct lx_stat st; r = lx_stat(l, ino, &st);
                if (r < 0) { *res = r; return 1; }
                if (a2 & ~1ULL) { *res = -95; return 1; }   /* EOPNOTSUPP: Loecher bohren usw. */
                if (!(a2 & 1) && a3 + a4 > st.size) r = lx_kuerzen(l, ino, a3 + a4);
                *res = r; return 1;
            }
            case 73: case 74: case 75: case 306: *res = 0; return 1;
            case 138: goto statfs_fertig;
            default: return 0;
        }
    }
statfs_fertig: {
        uint64_t ub = nr == 137 ? a2 : a2, bl, fr, in, inf;
        if (!ok_ptr(g, ub, 120)) { *res = -L_EFAULT; return 1; }
        r = lx_statfs(l, &bl, &fr, &in, &inf);
        if (r < 0) { *res = r; return 1; }
        memset((void*)ub, 0, 120);
        *(uint64_t*)(ub + 0) = 0xEF53; *(uint64_t*)(ub + 8) = 4096; *(uint64_t*)(ub + 16) = bl; *(uint64_t*)(ub + 24) = fr; *(uint64_t*)(ub + 32) = fr;
        *(uint64_t*)(ub + 40) = in; *(uint64_t*)(ub + 48) = inf; *(uint64_t*)(ub + 64) = 255; *(uint64_t*)(ub + 72) = 4096;
        *res = 0; return 1;
    }
}

/* ───── System-V-Semaphoren (semget/semop/semtimedop/semctl), Nov 2026 -- Steam (32 Bit ueber ipc(117)) ─────
 * Systemweite Tabelle wie bei Linux. semop ist alles-oder-nichts; wer warten muss, schlaeft auf der Satz-Adresse und wird
 * von jeder Aenderung geweckt. SEM_UNDO wird angenommen, aber beim Prozessende nicht zurueckgerechnet (dokumentiert). */
#define SEM_SAETZE 32
#define SEM_JE 64
static struct sem_satz { int used, key, n, gen; uint16_t mode; uint16_t wert[SEM_JE]; int pid[SEM_JE]; uint64_t otime, ctime; } g_sem[SEM_SAETZE];
static int64_t sem_get(int key, int n, int fl) {
    if (key != 0) for (int i = 0; i < SEM_SAETZE; i++) if (g_sem[i].used && g_sem[i].key == key) {
        if ((fl & 01000) && (fl & 02000)) return -L_EEXIST;                      /* IPC_CREAT | IPC_EXCL */
        if (n > g_sem[i].n) return -L_EINVAL;
        return i + SEM_SAETZE * g_sem[i].gen;
    }
    if (key != 0 && !(fl & 01000)) return -L_ENOENT;
    if (n < 1 || n > SEM_JE) return -L_EINVAL;
    for (int i = 0; i < SEM_SAETZE; i++) if (!g_sem[i].used) {
        int gen = g_sem[i].gen;
        memset(&g_sem[i], 0, sizeof g_sem[i]);
        g_sem[i].used = 1; g_sem[i].key = key; g_sem[i].n = n; g_sem[i].gen = gen; g_sem[i].mode = (uint16_t)(fl & 0777); g_sem[i].ctime = timer_get_ticks() / 100;
        return i + SEM_SAETZE * gen;
    }
    return -L_ENOSPC;
}
static struct sem_satz* sem_hol(int64_t id) {
    if (id < 0) return 0;
    int i = (int)(id % SEM_SAETZE), gen = (int)(id / SEM_SAETZE);
    return (g_sem[i].used && g_sem[i].gen == gen) ? &g_sem[i] : 0;
}
static int64_t sem_op(struct la_proz* g, int64_t id, uint64_t ops, uint64_t n, int64_t frist_ticks) {
    if (n < 1 || n > 64) return -L_EINVAL;
    if (!ok_ptr(g, ops, n * 6)) return -L_EFAULT;
    uint64_t ende = frist_ticks >= 0 ? timer_get_ticks() + (uint64_t)frist_ticks : 0;
    for (;;) {
        struct sem_satz* z = sem_hol(id); if (!z) return -L_EINVAL;   /* auch: waehrend des Wartens entfernt (EIDRM) */
        const uint8_t* o = (const uint8_t*)ops; int geht = 1, nowait = 0;
        for (uint64_t k = 0; k < n; k++) {
            uint16_t num = *(const uint16_t*)(o + k * 6); int16_t op = *(const int16_t*)(o + k * 6 + 2); int16_t fl = *(const int16_t*)(o + k * 6 + 4);
            if (num >= z->n) return -L_EFBIG;
            if (fl & 04000) nowait = 1;
            if ((op == 0 && z->wert[num] != 0) || (op < 0 && (int)z->wert[num] < -op)) geht = 0;
        }
        if (geht) {
            for (uint64_t k = 0; k < n; k++) {
                uint16_t num = *(const uint16_t*)(o + k * 6); int16_t op = *(const int16_t*)(o + k * 6 + 2);
                int v = (int)z->wert[num] + op; if (v > 32767) return -L_ERANGE;
                z->wert[num] = (uint16_t)v; z->pid[num] = g->pid;
            }
            z->otime = timer_get_ticks() / 100;
            task_wecken(z);
            return 0;
        }
        if (nowait) return -L_EAGAIN;
        if (ende && timer_get_ticks() >= ende) return -L_EAGAIN;
        la_schlafen(z, 10);
        if (sig_unterbr()) return -L_EINTR;
    }
}
/* semctl: arg = Wert des union semun (int oder Zeiger); ist32 = 32-Bit-Layout von semid_ds */
static int64_t sem_ctl(struct la_proz* g, int64_t id, int num, int cmd, uint64_t arg, int ist32) {
    cmd &= ~0x100;   /* IPC_64 */
    if (cmd == 19 || cmd == 3) return 0;   /* SEM_INFO / IPC_INFO: nichts zu melden */
    struct sem_satz* z = sem_hol(id); if (!z) return -L_EINVAL;
    switch (cmd) {
        case 0: z->used = 0; z->gen++; task_wecken(z); return 0;                 /* IPC_RMID */
        case 1: return 0;                                                         /* IPC_SET */
        case 2: case 18: {                                                        /* IPC_STAT / SEM_STAT */
            uint64_t gr = ist32 ? 72 : 104; if (!ok_ptr(g, arg, gr)) return -L_EFAULT;
            uint8_t* b = (uint8_t*)arg; memset(b, 0, gr);
            *(int32_t*)b = z->key; *(uint16_t*)(b + (ist32 ? 20 : 20)) = z->mode;
            if (ist32) { *(uint32_t*)(b + 36) = (uint32_t)z->otime; *(uint32_t*)(b + 44) = (uint32_t)z->ctime; *(uint32_t*)(b + 52) = (uint32_t)z->n; }
            else { *(uint64_t*)(b + 48) = z->otime; *(uint64_t*)(b + 56) = z->ctime; *(uint64_t*)(b + 64) = (uint64_t)z->n; }
            return cmd == 18 ? id : 0; }
        case 11: if (num < 0 || num >= z->n) return -L_EINVAL; return z->pid[num];   /* GETPID */
        case 12: if (num < 0 || num >= z->n) return -L_EINVAL; return z->wert[num];  /* GETVAL */
        case 14: case 15: return 0;                                                   /* GETNCNT / GETZCNT */
        case 13: if (!ok_ptr(g, arg, (uint64_t)z->n * 2)) return -L_EFAULT; memcpy((void*)arg, z->wert, (size_t)z->n * 2); return 0;   /* GETALL */
        case 16: if (num < 0 || num >= z->n) return -L_EINVAL; if ((int)arg < 0 || (int)arg > 32767) return -L_ERANGE;
                 z->wert[num] = (uint16_t)arg; z->pid[num] = g->pid; z->ctime = timer_get_ticks() / 100; task_wecken(z); return 0;   /* SETVAL */
        case 17: if (!ok_ptr(g, arg, (uint64_t)z->n * 2)) return -L_EFAULT; memcpy(z->wert, (const void*)arg, (size_t)z->n * 2);
                 z->ctime = timer_get_ticks() / 100; task_wecken(z); return 0;                                                       /* SETALL */
    }
    return -L_EINVAL;
}

static int64_t dispatch(struct la_proz* g, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    char s[300], s2[300];
    if (nr == 29 || nr == 30 || nr == 31 || nr == 67) {   /* System-V-Speicher: shmget / shmat / shmctl / shmdt (Grundlage fuer MIT-SHM) */
        static struct { int used, key; struct la_fd* f; } sv[64];
        if (nr == 29) {
            int key = (int)a1;
            if (key != 0) for (int i = 0; i < 64; i++) if (sv[i].used && sv[i].key == key) return i + 1;
            if (key != 0 && !(a3 & 01000)) return -L_ENOENT;
            for (int i = 0; i < 64; i++) if (!sv[i].used) {
                struct la_fd* f = shm_neu((a2 + PG - 1) & ~(PG - 1)); if (!f) return -L_ENOMEM;
                sv[i].used = 1; sv[i].key = key; sv[i].f = f; return i + 1;
            }
            return -L_ENOMEM;
        }
        if (nr == 30) {
            int i = (int)a1 - 1; if (i < 0 || i >= 64 || !sv[i].used) return -L_EINVAL;
            int n = fd_frei(g, 0); if (n < 0) return -L_EMFILE;
            sv[i].f->refs++; g->fd[n] = sv[i].f;
            int64_t r = l_mmap(g, a2, sv[i].f->shm->size, (a3 & 010000) ? 1 : 3, 1 | (a2 ? 0x10 : 0), n, 0);
            g->fd[n] = 0; fd_los(sv[i].f);
            return r;
        }
        if (nr == 67) {
            int v = vma_finden(g, a1); if (v < 0) return -L_EINVAL;
            uint64_t b = g->vma[v].a, e = g->vma[v].e; return l_munmap(g, b, e - b);
        }
        { int i = (int)a1 - 1; if (i < 0 || i >= 64 || !sv[i].used) return -L_EINVAL;
          if (a2 == 0) { fd_los(sv[i].f); sv[i].used = 0; sv[i].f = 0; return 0; }   /* IPC_RMID (Abbildungen behalten ihre Verweise) */
          if (a2 == 2 || a2 == 13) { if (!ok_ptr(g, a3, 112)) return -L_EFAULT; memset((void*)a3, 0, 112); *(uint64_t*)(a3 + 48) = sv[i].f->shm->size; return 0; }   /* IPC_STAT / SHM_STAT */
          return 0; }
    }
    if (nr == 64) return sem_get((int)a1, (int)a2, (int)a3);
    if (nr == 65) return sem_op(g, (int64_t)(int32_t)a1, a2, a3, -1);
    if (nr == 220) {   /* semtimedop(id, ops, n, timespec*) */
        int64_t fr = -1;
        if (a4) { if (!ok_ptr(g, a4, 16)) return -L_EFAULT; fr = (int64_t)(*(uint64_t*)a4 * 100 + *(uint64_t*)(a4 + 8) / 10000000ULL); }
        return sem_op(g, (int64_t)(int32_t)a1, a2, a3, fr);
    }
    if (nr == 66) return sem_ctl(g, (int64_t)(int32_t)a1, (int)a2, (int)a3, a4, g->in32 > 0);
    if (nr == 319) {   /* memfd_create(name, flags) */
        if ((a2 & ~0xFFFF001FULL) != 0) return -L_EINVAL;   /* Chromium prueft mit ungueltigen Flags: EINVAL = unterstuetzt */
        int n = fd_frei(g, 0); if (n < 0) return -L_EMFILE;
        struct la_fd* f = shm_neu(0); if (!f) return -L_ENOMEM;
        g->fd[n] = f; g->cloexec[n] = (a2 & 1) != 0; return n;
    }
    if (nr == 77 || nr == 17 || nr == 18 || nr == 285 || nr == 73 || nr == 74) {   /* ftruncate / pread / pwrite / fallocate / flock / fsync auf gemeinsamem Speicher */
        struct la_fd* f = fd_hol(g, (int)a1);
        if (f && f->art == FD_SHM) {
            if (nr == 77) { if (a2 < f->shm->size) { for (uint64_t i = (a2 + PG - 1) / PG; i < f->shm->npg; i++) if (f->shm->pg[i]) { pmm_free_page((void*)f->shm->pg[i]); f->shm->pg[i] = 0; } } f->shm->size = a2; return 0; }
            if (nr == 17 || nr == 18) { uint64_t alt = f->xpos; f->xpos = a4; int64_t r = shm_rw(f, a2, a3, nr == 18); f->xpos = alt; return r; }
            if (nr == 285) { if (a3 + a4 > f->shm->size) f->shm->size = a3 + a4; return 0; }
            return 0;
        }
    }
    if (g->lx) { int64_t er; if (ext_syscall(g, nr, a1, a2, a3, a4, a5, a6, &er)) return er; }
    switch (nr) {
        case 157: {
            int t_ = task_current_id();
            if (a1 == 15 && ok_ptr(g, a2, 1) && t_ >= 0 && t_ < TASK_MAX) { int n = 0; for (; n < 15; n++) { char c = ((char*)a2)[n]; if (!c) break; la_name[t_][n] = c; } la_name[t_][n] = 0; }
            else if (a1 == 16 && ok_ptr(g, a2, 16)) { memset((void*)a2, 0, 16); if (t_ >= 0 && t_ < TASK_MAX && la_name[t_][0]) strcpy((char*)a2, la_name[t_]); else strcpy((char*)a2, "linux"); }
            return 0; }   /* prctl: Namen, PDEATHSIG ... einfach annehmen */
        case 140: return 20;   /* getpriority: Nice 0 (Rohwert 20) */
        case 74: case 75: case 162: case 221: case 141: case 144: case 142: return 0;   /* fsync/fdatasync/sync/fadvise: nichts zu tun */
        case SYS_read: return l_read(g, (int)a1, a2, a3);
        case SYS_write: return l_write(g, (int)a1, a2, a3);
        case SYS_open:
            if (ok_str(g, a1, s, sizeof s) < 0) return -L_EFAULT;
            return l_open(g, s, (int)a2);
        case SYS_openat:
            if (ok_str(g, a2, s, sizeof s) < 0) return -L_EFAULT;
            if (s[0] != '/' && (int)a1 != -100) {   /* relativ zu einem /proc- oder /sys-Ordner (bwrap: openat(/proc, "self") -> openat(self, "uid_map")) */
                struct la_fd* d = fd_hol(g, (int)a1);
                if (d && d->art == FD_VIRT && d->vdir && d->pfad[0]) {
                    char s3[300]; int k = 0; for (; d->pfad[k] && k < 200; k++) s3[k] = d->pfad[k];
                    if (k && s3[k - 1] != '/') s3[k++] = '/';
                    for (int q = 0; s[q] && k < 298; q++) s3[k++] = s[q];
                    s3[k] = 0;
                    ns_aus = 1;   /* der Ordner wurde global geoeffnet: nicht noch einmal uebersetzen */
                    int64_t r = l_open(g, s3, (int)a3); ns_aus = 0; return r;
                }
            }
            return l_open(g, s, (int)a3);
        case SYS_close: { struct la_fd* f = fd_hol(g, (int)a1); if (!f) return -L_EBADF;
            if (f->wlc) { serial_debug_print("[wl] close pid "); serial_debug_put_hex((uint64_t)g->pid, 4); serial_debug_print(" fd "); serial_debug_put_hex(a1, 4); serial_debug_print(" refs "); serial_debug_put_hex((uint64_t)f->refs, 4); serial_debug_print("\n"); }
            g->fd[a1] = 0; fd_los(f); return 0; }
        case SYS_stat: case SYS_lstat:
            if (ok_str(g, a1, s, sizeof s) < 0) return -L_EFAULT;
            return l_stat(g, s, a2);
        case SYS_newfstatat:
            if (ok_str(g, a2, s, sizeof s) < 0) return -L_EFAULT;
            if (s[0] == 0 && (a4 & 0x1000)) return l_fstat(g, (int)a1, a3);
            if (s[0] != '/' && (int)a1 != -100) {   /* relativ zu einem /proc- oder /sys-Ordner */
                struct la_fd* d = fd_hol(g, (int)a1);
                if (d && d->art == FD_VIRT && d->vdir && d->pfad[0]) {
                    char s3[300]; int k = 0; for (; d->pfad[k] && k < 200; k++) s3[k] = d->pfad[k];
                    if (k && s3[k - 1] != '/') s3[k++] = '/';
                    for (int q = 0; s[q] && k < 298; q++) s3[k++] = s[q];
                    s3[k] = 0;
                    ns_aus = 1;
                    int64_t r = l_stat(g, s3, a3); ns_aus = 0; return r;
                }
            }
            return l_stat(g, s, a3);
        case SYS_fstat: return l_fstat(g, (int)a1, a2);
        case SYS_lseek: return l_lseek(g, (int)a1, (int64_t)a2, (int)a3);
        case SYS_pread64: {
            struct la_fd* f = fd_hol(g, (int)a1);
            if (!f || f->art != FD_DATEI) return -L_EBADF;
            int64_t alt = vfs_tell(f->h);
            vfs_seek(f->h, (int64_t)a4, VFS_SEEK_SET);
            int64_t r = l_read(g, (int)a1, a2, a3);
            vfs_seek(f->h, alt, VFS_SEEK_SET);
            return r;
        }
        case SYS_readv: case SYS_writev: {
            if (!ok_ptr(g, a2, a3 * 16)) return -L_EFAULT;
            int64_t sum = 0;
            if (nr == SYS_writev) { struct la_fd* sf = fd_hol(g, (int)a1); if (sf && sf->seq && sf->pout) {
                uint64_t t = 0; for (uint64_t i = 0; i < a3; i++) t += ((uint64_t*)a2)[i * 2 + 1];
                uint8_t* tmp = kmalloc(t ? t : 1); if (!tmp) return -L_ENOMEM;
                uint64_t o = 0; for (uint64_t i = 0; i < a3; i++) { uint64_t l = ((uint64_t*)a2)[i * 2 + 1]; if (!ok_ptr(g, ((uint64_t*)a2)[i * 2], l)) { kfree(tmp); return -L_EFAULT; } memcpy(tmp + o, (void*)((uint64_t*)a2)[i * 2], l); o += l; }
                int64_t r = t ? pipe_schreiben(sf, (uint64_t)tmp, t) : 0; kfree(tmp); return r; } }
            for (uint64_t i = 0; i < a3; i++) {
                uint64_t b = ((uint64_t*)a2)[i * 2], l = ((uint64_t*)a2)[i * 2 + 1];
                int64_t r = nr == SYS_readv ? l_read(g, (int)a1, b, l) : l_write(g, (int)a1, b, l);
                if (r < 0) return sum ? sum : r;
                sum += r;
                if ((uint64_t)r < l) break;
            }
            return sum;
        }
        case SYS_getdents64: return l_getdents(g, (int)a1, a2, a3);
        case SYS_access: case SYS_faccessat: {
            uint64_t p = nr == SYS_access ? a1 : a2;
            if (ok_str(g, p, s, sizeof s) < 0) return -L_EFAULT;
            uint8_t st[144];
            char hp[200];
            { int gr = 0; if (virt_art(g, s, 0, &gr)) return 0; char nn[300]; ns_norm(g, s, nn, sizeof nn); if (virt_erlaubt_pfad(nn)) return -L_ENOENT; }
            if (host_pfad(g, s, hp, sizeof hp)) return 0;
            struct vfs_dirent e;
            if ((hp[0] == '\\' && hp[1] == 0) || vfs_stat(hp, &e) == 0) { (void)st; return 0; }
            { int gr = 0; if (virt_art(g, s, 1, &gr)) return 0; }
            return -L_ENOENT;
        }
        case SYS_mmap: return l_mmap(g, a1, a2, (int)a3, (int)a4, (int)a5, (int64_t)a6);
        case SYS_mprotect: return l_mprotect(g, a1, a2, (int)a3);
        case SYS_munmap: return l_munmap(g, a1, a2);
        case 26: { for (int i = 0; i < g->nvma; i++) { struct la_vma* v = &g->vma[i]; if ((v->fl & VMA_DATEIGEM) && v->f && v->e > a1 && v->a < a1 + a2) fc_sichern(v->f->lx, v->f->ino, v->off, v->off + (v->e - v->a)); } return 0; }   /* msync */
        case SYS_mremap: return l_mremap(g, a1, a2, a3, (int)a4);
        case SYS_madvise: {
            if (a3 == 4 || a3 == 8) {   /* DONTNEED/FREE: anonyme Seiten zurueckgeben, beim naechsten Zugriff wieder null */
                uint64_t x = a1 & ~(PG - 1), y = (a1 + a2 + PG - 1) & ~(PG - 1);
                for (uint64_t p = x; p < y; p += PG) { int i = vma_finden(g, p); if (i >= 0 && !g->vma[i].f && seite_holen(g, p)) userspace_unmap_page(g->pml4, p); }
            }
            return 0;
        }
        case SYS_brk: return l_brk(g, a1);
        case SYS_rt_sigaction: return l_sigaction(g, (int)a1, a2, a3);
        case SYS_rt_sigprocmask: return l_sigprocmask(g, (int)a1, a2, a3);
        case 15: return l_sigreturn(g, cur_frame);
        case 34: while (!sig_bereit(g)) la_schlafen(g, 5); return -L_EINTR;
        case 37: { int64_t r = l_alarm(g, a1 * 100, 0); return (r + 99) / 100; }
        case 36: { if (a2 && ok_ptr(g, a2, 32)) { memset((void*)a2, 0, 32); uint64_t j = timer_get_ticks(); uint64_t rest = g->alarm_ende > j ? g->alarm_ende - j : 0; ((uint64_t*)a2)[2] = rest / 100; ((uint64_t*)a2)[3] = (rest % 100) * 10000; ((uint64_t*)a2)[0] = g->alarm_iv / 100; ((uint64_t*)a2)[1] = (g->alarm_iv % 100) * 10000; } return 0; }
        case 38: {
            if (a1 != 0) return 0;
            uint64_t* n = (uint64_t*)a2;
            if (a3 && ok_ptr(g, a3, 32)) { uint64_t j = timer_get_ticks(); uint64_t rest = g->alarm_ende > j ? g->alarm_ende - j : 0; memset((void*)a3, 0, 32); ((uint64_t*)a3)[0] = g->alarm_iv / 100; ((uint64_t*)a3)[1] = (g->alarm_iv % 100) * 10000; ((uint64_t*)a3)[2] = rest / 100; ((uint64_t*)a3)[3] = (rest % 100) * 10000; }
            if (n && ok_ptr(g, a2, 32)) l_alarm(g, n[2] * 100 + n[3] / 10000 + ((n[2] || n[3]) && !(n[2] * 100 + n[3] / 10000) ? 1 : 0), n[0] * 100 + n[1] / 10000);
            return 0;
        }
        case 127: { if (!ok_ptr(g, a1, 8)) return -L_EFAULT; *(uint64_t*)a1 = g->pend & g->sigblk[task_current_id()]; return 0; }
        case 128: return -L_EAGAIN;
        case 203: return 0;
        case 204: { int nc = smp_kern_anzahl(); if (nc < 1) nc = 1; if (a2 < 8 || !ok_ptr(g, a3, a2)) return -L_EINVAL; memset((void*)a3, 0, a2); uint64_t m = nc >= 64 ? ~0ULL : (1ULL << nc) - 1; *(uint64_t*)a3 = m; return 8; }
        case 129: return l_kill(g, (int)a1, (int)a2);
        case 130: return l_sigsuspend(g, a1);
        case 200: return l_tgkill(g, 0, (int)a1, (int)a2);
        case SYS_sigaltstack: {
            if (a2 && ok_ptr(g, a2, 24)) { uint64_t* o = (uint64_t*)a2; o[0] = g->alt_sp; ((int32_t*)o)[2] = g->alt_size ? g->alt_fl : 2; o[2] = g->alt_size; }
            if (a1) { if (!ok_ptr(g, a1, 24)) return -L_EFAULT; uint64_t* n = (uint64_t*)a1; g->alt_sp = n[0]; g->alt_fl = ((int32_t*)n)[2]; g->alt_size = (g->alt_fl & 2) ? 0 : n[2]; }
            return 0;
        }
        case SYS_ioctl: {
            struct la_fd* f = fd_hol(g, (int)a1);
            if (!f) return -L_EBADF;
            if (f->art == FD_INPUT || (f->art == FD_SHM && f->dev)) return anzeige_ioctl(g, f, a2, a3);
            if (f->art == FD_SND && ((a2 >> 8) & 0xFF) != 0x54) { struct lsnd_ctx c = { g, f->nonblock, lsnd_ok, lsnd_warten }; return lsnd_ioctl(f->snd, a2, a3, &c); }
            /* fuer jede Art von Deskriptor (Sockets!): FIONBIO wie fcntl(O_NONBLOCK), FIOCLEX/FIONCLEX wie FD_CLOEXEC.
             * Python (socket.socket) und Steam (CreateBoundSocket) brachen vorher mit ENOTTY ab. */
            if (a2 == 0x5421) { if (!ok_ptr(g, a3, 4)) return -L_EFAULT; f->nonblock = *(int32_t*)a3 != 0; return 0; }   /* FIONBIO */
            if (a2 == 0x5451 || a2 == 0x5450) { g->cloexec[a1] = a2 == 0x5451; return 0; }                              /* FIOCLEX / FIONCLEX */
            if (a2 == 0x5452) return 0;                                                                                  /* FIOASYNC: angenommen */
            if (f->art != FD_TTY) return -L_ENOTTY;
            if (a2 == 0x5401) { if (!ok_ptr(g, a3, 36)) return -L_EFAULT; memset((void*)a3, 0, 36);   /* TCGETS: kernel-termios = 36 Byte */
                ((uint32_t*)a3)[0] = g->t_if; ((uint32_t*)a3)[1] = g->t_of; ((uint32_t*)a3)[2] = g->t_cf; ((uint32_t*)a3)[3] = g->t_lf; memcpy((uint8_t*)a3 + 17, g->t_cc, 19); return 0; }
            if (a2 == 0x5402 || a2 == 0x5403 || a2 == 0x5404) {   /* TCSETS / TCSETSW / TCSETSF */
                if (!ok_ptr(g, a3, 36)) return -L_EFAULT;
                g->t_if = ((uint32_t*)a3)[0]; g->t_of = ((uint32_t*)a3)[1]; g->t_cf = ((uint32_t*)a3)[2]; g->t_lf = ((uint32_t*)a3)[3]; memcpy(g->t_cc, (uint8_t*)a3 + 17, 19);
                if (a2 == 0x5404) { g->flen = g->fpos = g->zlen = 0; }
                return 0;
            }
            if (a2 == 0x5413) { if (!ok_ptr(g, a3, 8)) return -L_EFAULT; ((uint16_t*)a3)[0] = 25; ((uint16_t*)a3)[1] = 80; ((uint16_t*)a3)[2] = 0; ((uint16_t*)a3)[3] = 0; return 0; }   /* TIOCGWINSZ */
            if (a2 == 0x540F || a2 == 0x5429) { if (!ok_ptr(g, a3, 4)) return -L_EFAULT; *(int32_t*)a3 = g->pid; return 0; }   /* TIOCGPGRP / TIOCGSID */
            if (a2 == 0x541B) { if (!ok_ptr(g, a3, 4)) return -L_EFAULT; *(int32_t*)a3 = g->flen - g->fpos; return 0; }   /* FIONREAD */
            if (a2 == 0x5410 || a2 == 0x540E || a2 == 0x5414 || a2 == 0x540B || a2 == 0x540A || a2 == 0x5409) return 0;   /* TIOCSPGRP, TIOCSCTTY, TIOCSWINSZ, TCFLSH, TCXONC, TCSBRK */
            return -L_ENOTTY;
        }
        case SYS_fcntl: {
            struct la_fd* f = fd_hol(g, (int)a1);
            if (!f) return -L_EBADF;
            if (a2 == 0 || a2 == 1030) { int n = fd_frei(g, (int)a3); if (n < 0) return -L_EMFILE; f->refs++; g->fd[n] = f; g->cloexec[n] = a2 == 1030; return n; }
            if (a2 == 1033 || a2 == 1034) {   /* F_ADD_SEALS / F_GET_SEALS: nur fuer memfd */
                if (f->art != FD_SHM || !f->shm || f->dev == 1) return -L_EINVAL;
                if (a2 == 1034) return f->shm->seals;
                if (f->shm->seals & 1) return -1;   /* F_SEAL_SEAL gesetzt: EPERM */
                f->shm->seals |= (int)(a3 & 0x3F); return 0;
            }
            if (a2 == 5) { if (ok_ptr(g, a3, 32)) *(uint16_t*)a3 = 2; return 0; }   /* F_GETLK: frei */
            if (a2 == 6 || a2 == 7 || a2 == 36 || a2 == 37 || a2 == 38) return 0;   /* F_SETLK/SETLKW/OFD: immer erfolgreich (ein Nutzer) */
            if (a2 == 1) return g->cloexec[a1];
            if (a2 == 2) { g->cloexec[a1] = a3 & 1; return 0; }
            if (a2 == 3) {   /* F_GETFL: Zugriffsart je nach Objekt (Chromium/Perfetto pruefen sie) */
                int acc = 2;
                if (f->art == FD_SHM) acc = f->xrd ? 0 : 2;
                else if (f->art == FD_EXT) acc = (f->xrd && f->xwr) ? 2 : f->xwr ? 1 : 0;
                else if (f->art == FD_VIRT) acc = f->dev == 2 ? 2 : 0;   /* /proc, /sys, /etc: nur lesbar (Chromium prueft /proc/<pid>/statm auf O_RDONLY, sonst Absturz) */
                else if (f->art == FD_PIPE) acc = (f->pin && !f->pout) ? 0 : (f->pout && !f->pin) ? 1 : 2;
                if (la_spur) { serial_debug_print("[getfl pid "); hex64((uint64_t)g->pid); serial_debug_print(" fd "); hex64(a1); serial_debug_print(" art "); hex64(f->art); serial_debug_print(" xrd "); hex64(f->xrd); serial_debug_print(" xwr "); hex64(f->xwr); serial_debug_print(" acc "); hex64((uint64_t)acc); serial_debug_print(" "); serial_debug_print(f->pfad); serial_debug_print(" | "); serial_debug_print(f->gp); serial_debug_print("]\n"); }
                return acc | (f->nonblock ? 0x800 : 0);
            }
            if (a2 == 4) { f->nonblock = (a3 & 0x800) != 0; return 0; }
            return -L_EINVAL;
        }
        case SYS_dup: { struct la_fd* f = fd_hol(g, (int)a1); if (!f) return -L_EBADF; int n = fd_frei(g, 0); if (n < 0) return -L_EMFILE; f->refs++; g->fd[n] = f; g->cloexec[n] = 0; return n; }
        case SYS_dup2: case 292: {
            struct la_fd* f = fd_hol(g, (int)a1); if (!f) return -L_EBADF;
            if (a2 >= LA_FDS) return -L_EBADF;
            if (a1 == a2) return nr == 292 ? -L_EINVAL : (int64_t)a2;
            struct la_fd* alt = g->fd[a2]; f->refs++; g->fd[a2] = f; g->cloexec[a2] = (nr == 292 && (a3 & 0x80000)) ? 1 : 0;
            if (alt) fd_los(alt);
            return (int64_t)a2;
        }
        case 22: return l_pipe(g, a1, 0);
        case 293: return l_pipe(g, a1, (int)a2);
        case 53: return l_socketpair(g, a2, a4);
        case 41: return l_socket(g, (int)a1, (int)a2, (int)a3);
        case 42: return l_connect(g, (int)a1, a2, a3);
        case 43: return l_accept(g, (int)a1, a2, a3, 0);
        case 288: return l_accept(g, (int)a1, a2, a3, (int)a4);
        case 44: return l_sendto(g, (int)a1, a2, a3, (int)a4, a5, a6);
        case 45: return l_recvfrom(g, (int)a1, a2, a3, (int)a4, a5, a6);
        case 46: case 47: {
            int64_t r = nr == 46 ? l_sendmsg(g, (int)a1, a2, (int)a3) : l_recvmsg(g, (int)a1, a2, (int)a3);
            if (r < 0 && r != -L_EAGAIN && linux_seriell_spiegeln) { serial_debug_print(nr == 46 ? "[linux] sendmsg Fehler pid " : "[linux] recvmsg Fehler pid "); serial_debug_put_hex((uint64_t)g->pid, 4); serial_debug_print(" fd "); serial_debug_put_hex((uint64_t)a1, 4); serial_debug_print(" err "); serial_debug_put_hex((uint64_t)(-r), 4); serial_debug_print(" flags "); serial_debug_put_hex(a3, 8); serial_debug_print("\n"); }
            return r;
        }
        case 307: {   /* sendmmsg */
            if (a3 > 16 || !ok_ptr(g, a2, a3 * 64)) return -L_EFAULT;
            int n = 0;
            for (uint64_t i = 0; i < a3; i++) { int64_t r = l_sendmsg(g, (int)a1, a2 + i * 64, (int)a4); if (r < 0) return n ? n : r; *(uint32_t*)(a2 + i * 64 + 56) = (uint32_t)r; n++; }
            return n;
        }
        case 48: return l_shutdown(g, (int)a1, (int)a2);
        case 49: return l_bind(g, (int)a1, a2, a3);
        case 50: return l_listen(g, (int)a1);
        case 51: return l_sockname(g, (int)a1, a2, a3, 0);
        case 52: return l_sockname(g, (int)a1, a2, a3, 1);
        case 54: { struct la_fd* sf = fd_hol(g, (int)a1); if (!sf) return -L_EBADF; if (sf->art != FD_SOCK) return -L_ENOTSOCK; if ((int)a2 == 1 && (int)a3 == 16 && ok_ptr(g, a4, 4)) sf->passcred = *(int32_t*)a4 != 0; return 0; }
        case 55: return l_getsockopt(g, (int)a1, (int)a2, (int)a3, a4, a5);
        case 40: case 326: {   /* sendfile(out,in,off*,n) / copy_file_range(in,off_in*,out,off_out*,n,flags) */
            int fi, fo; uint64_t *poi = 0, *poo = 0, n;
            if (nr == 40) { fo = (int)a1; fi = (int)a2; poi = a3 ? (uint64_t*)a3 : 0; n = a4; if (poi && !ok_ptr(g, a3, 8)) return -L_EFAULT; }
            else { fi = (int)a1; fo = (int)a3; poi = a2 ? (uint64_t*)a2 : 0; poo = a4 ? (uint64_t*)a4 : 0; n = a5; if ((poi && !ok_ptr(g, a2, 8)) || (poo && !ok_ptr(g, a4, 8))) return -L_EFAULT; }
            if (!fd_hol(g, fi) || !fd_hol(g, fo)) return -L_EBADF;
            if (n > 0x7FFFF000ULL) n = 0x7FFFF000ULL;
            int64_t sv_i = 0, sv_o = 0;
            if (poi) { sv_i = l_lseek(g, fi, 0, 1); if (sv_i < 0) return sv_i; int64_t q = l_lseek(g, fi, (int64_t)*poi, 0); if (q < 0) return q; }
            if (poo) { sv_o = l_lseek(g, fo, 0, 1); if (sv_o < 0) return sv_o; int64_t q = l_lseek(g, fo, (int64_t)*poo, 0); if (q < 0) return q; }
            uint8_t* kb = kmalloc(65536); if (!kb) return -L_ENOMEM;
            uint64_t tot = 0; int64_t err = 0;
            g->kb_lo = (uint64_t)kb; g->kb_hi = g->kb_lo + 65536;
            while (tot < n) {
                uint64_t c = n - tot; if (c > 65536) c = 65536;
                int64_t r = l_read(g, fi, (uint64_t)kb, c);
                if (r < 0) { err = r; break; } if (r == 0) break;
                int64_t done = 0;
                while (done < r) { int64_t w = l_write(g, fo, (uint64_t)kb + done, (uint64_t)(r - done)); if (w <= 0) { err = w ? w : -5; break; } done += w; }
                tot += (uint64_t)done; if (err || done < r) break;
            }
            g->kb_lo = g->kb_hi = 0; kfree(kb);
            if (poi) { *poi += tot; l_lseek(g, fi, sv_i, 0); }
            if (poo) { *poo += tot; l_lseek(g, fo, sv_o, 0); }
            return tot ? (int64_t)tot : err;
        }
        case 98: { if (!ok_ptr(g, a2, 144)) return -L_EFAULT; memset((void*)a2, 0, 144); return 0; }   /* getrusage (Nullwerte) */
        case 435: return -L_ENOSYS;   /* clone3: glibc faellt auf clone zurueck */
        case 253: case 294: {   /* inotify_init(1): meldet nie etwas (Dateien aendern sich nur durch Linux-Programme selbst) */
            int n = fd_frei(g, 0); if (n < 0) return -L_EMFILE;
            struct la_fd* f = fd_neu(FD_EVENT); if (!f) return -L_ENOMEM;
            f->nonblock = (nr == 294 && (a1 & 0x800)) != 0; g->fd[n] = f; g->cloexec[n] = nr == 294 && (a1 & 0x80000); return n;
        }
        case 254: return 1;   /* inotify_add_watch: Watch-Nummer */
        case 255: return 0;   /* inotify_rm_watch */
        case 282: case 289: {   /* signalfd(fd, maske*, groesse[, flags]) */
            if (!ok_ptr(g, a2, 8)) return -L_EFAULT;
            uint64_t m = *(uint64_t*)a2 & ~((1ULL << 8) | (1ULL << 18));   /* SIGKILL, SIGSTOP nie */
            if ((int)a1 != -1) { struct la_fd* f = fd_hol(g, (int)a1); if (!f || f->art != FD_SIGNAL) return -L_EINVAL; f->zaehler = m; return (int)a1; }
            int n = fd_frei(g, 0); if (n < 0) return -L_EMFILE;
            struct la_fd* f = fd_neu(FD_SIGNAL); if (!f) return -L_ENOMEM;
            f->zaehler = m; f->nonblock = (nr == 289 && (a4 & 0x800)) != 0;
            g->fd[n] = f; g->cloexec[n] = (nr == 289 && (a4 & 0x80000)) != 0; return n;
        }
        case 284: case 290: {
            if (nr == 290 && (a2 & ~(uint64_t)(0x80000 | 0x800 | 1)) != 0) return -L_EINVAL;
            int n = fd_frei(g, 0); if (n < 0) return -L_EMFILE;
            struct la_fd* f = fd_neu(FD_EVENT); if (!f) return -L_ENOMEM;
            f->zaehler = a1; f->evsem = (nr == 290 && (a2 & 1)); f->nonblock = (nr == 290 && (a2 & 0x800)) != 0;
            g->fd[n] = f; g->cloexec[n] = (nr == 290 && (a2 & 0x80000)) != 0; return n;
        }
        case 291: case 213: {
            int n = fd_frei(g, 0); if (n < 0) return -L_EMFILE;
            struct la_fd* f = fd_neu(FD_EPOLL); if (!f) return -L_ENOMEM;
            g->fd[n] = f; g->cloexec[n] = nr == 291 && (a1 & 0x80000); return n;
        }
        case 233: {   /* epoll_ctl(epfd, op, fd, event*) */
            struct la_fd* e = fd_hol(g, (int)a1);
            if (!e || e->art != FD_EPOLL || !fd_hol(g, (int)a3)) return -L_EBADF;
            int idx = -1; for (int i = 0; i < e->nep; i++) if (e->ep[i].fd == (int)a3) idx = i;
            if (a2 == 2) { if (idx < 0) return -2; e->ep[idx] = e->ep[--e->nep]; return 0; }
            if (!ok_ptr(g, a4, 12)) return -L_EFAULT;
            uint32_t ev = *(uint32_t*)a4; uint64_t dat = *(uint64_t*)(a4 + 4);
            if (a2 == 1) { if (idx >= 0) return -L_EEXIST; if (e->nep >= 32) return -L_ENOMEM; e->ep[e->nep].fd = (int)a3; e->ep[e->nep].ev = ev; e->ep[e->nep].data = dat; e->nep++; return 0; }
            if (a2 == 3) { if (idx < 0) return -2; e->ep[idx].ev = ev; e->ep[idx].data = dat; return 0; }
            return -L_EINVAL;
        }
        case 232: case 281: return l_epoll_wait(g, (int)a1, a2, (int)a3, (int32_t)a4);
        case SYS_poll: return l_poll_gemeinsam(g, a1, a2, (int32_t)a3);
        case 271: {   /* ppoll(fds, n, timespec*, sigmask, size) */
            int64_t ms = -1;
            if (a3) { if (!ok_ptr(g, a3, 16)) return -L_EFAULT; ms = (int64_t)(((uint64_t*)a3)[0] * 1000 + ((uint64_t*)a3)[1] / 1000000); }
            return l_poll_gemeinsam(g, a1, a2, ms);
        }
        case 23: case 270: {   /* select / pselect6 */
            int64_t ms = -1;
            if (a5) {
                if (!ok_ptr(g, a5, 16)) return -L_EFAULT;
                ms = nr == 23 ? (int64_t)(((uint64_t*)a5)[0] * 1000 + ((uint64_t*)a5)[1] / 1000) : (int64_t)(((uint64_t*)a5)[0] * 1000 + ((uint64_t*)a5)[1] / 1000000);
            }
            return l_select(g, (int)a1, a2, a3, a4, ms);
        }
        case SYS_getcwd: {
            uint64_t l = strlen(g->cwd) + 1;
            if (l > a2) return -L_ERANGE;
            if (!ok_ptr(g, a1, l)) return -L_EFAULT;
            memcpy((void*)a1, g->cwd, l);
            return (int64_t)l;
        }
        case SYS_chdir: {
            if (ok_str(g, a1, s, sizeof s) < 0) return -L_EFAULT;
            char n[300]; norm(g->cwd, s, n, sizeof n);
            char hp[200]; struct vfs_dirent e;
            if (host_pfad(g, n, hp, sizeof hp)) return -L_ENOTDIR;
            if (!(hp[0] == '\\' && hp[1] == 0) && !(vfs_stat(hp, &e) == 0 && (e.attributes & 0x10))) return -L_ENOENT;
            int k = 0; while (n[k] && k < 159) { g->cwd[k] = n[k]; k++; } g->cwd[k] = 0;
            return 0;
        }
        case SYS_mkdir: case SYS_mkdirat: {
            if (ok_str(g, nr == SYS_mkdir ? a1 : a2, s, sizeof s) < 0) return -L_EFAULT;
            char hp[200]; if (host_pfad(g, s, hp, sizeof hp)) return -L_EEXIST;
            if (!elf_pfad_erlaubt(task_current_id(), hp)) return -L_EACCES;
            if (vfs_exists(hp)) return -L_EEXIST;
            return vfs_mkdir(hp) < 0 ? -L_EACCES : 0;
        }
        case SYS_unlink: case SYS_rmdir: case SYS_unlinkat: {
            if (ok_str(g, nr == SYS_unlinkat ? a2 : a1, s, sizeof s) < 0) return -L_EFAULT;
            char hp[200]; if (host_pfad(g, s, hp, sizeof hp)) return -L_EACCES;
            if (!elf_pfad_erlaubt(task_current_id(), hp)) return -L_EACCES;
            if (!vfs_exists(hp)) return -L_ENOENT;
            return vfs_delete(hp) < 0 ? -L_EACCES : 0;
        }
        case SYS_rename: {
            if (ok_str(g, a1, s, sizeof s) < 0 || ok_str(g, a2, s2, sizeof s2) < 0) return -L_EFAULT;
            char h1[200], h2[200]; if (host_pfad(g, s, h1, sizeof h1) || host_pfad(g, s2, h2, sizeof h2)) return -L_EACCES;
            if (!elf_pfad_erlaubt(task_current_id(), h1) || !elf_pfad_erlaubt(task_current_id(), h2)) return -L_EACCES;
            const char* nm = h2; for (const char* q = h2; *q; q++) if (*q == '\\') nm = q + 1;
            return vfs_rename(h1, nm) < 0 ? -L_EACCES : 0;
        }
        case SYS_readlink: case SYS_readlinkat: {
            uint64_t p = nr == SYS_readlink ? a1 : a2, b = nr == SYS_readlink ? a2 : a3, l = nr == SYS_readlink ? a3 : a4;
            if (ok_str(g, p, s, sizeof s) < 0) return -L_EFAULT;
            char n[300]; ns_norm(g, s, n, sizeof n);
            struct vsb vb; vb.n = 0; vb.b = kmalloc(8192); if (!vb.b) return -L_ENOMEM;
            int vr = virt_erlaubt_pfad(n) ? virt_gen(g, n, &vb, 0) : 0;
            if (!vr && !virt_erlaubt_pfad(n)) {   /* Geraete (/dev/null ...) und FAT-Dateien: vorhanden, aber kein Symlink */
                char hp[200]; struct vfs_dirent e; int sp = host_pfad(g, s, hp, sizeof hp);
                if (sp || (hp[0] == '\\' && hp[1] == 0) || vfs_stat(hp, &e) == 0) vr = 1;
            }
            if (vr != 3) { kfree(vb.b); return vr ? -L_EINVAL : -L_ENOENT; }
            uint64_t k = (uint64_t)vb.n; if (k > l) k = l;
            if (!ok_ptr(g, b, k)) { kfree(vb.b); return -L_EFAULT; }
            memcpy((void*)b, vb.b, k); kfree(vb.b);
            return (int64_t)k;
        }
        case SYS_getpid: return g->pid;
        case SYS_gettid: return 100 + task_current_id();
        case SYS_getuid: case SYS_geteuid: case SYS_getgid: case SYS_getegid: return 1000;
        case SYS_umask: return 022;
        case SYS_uname: {
            if (!ok_ptr(g, a1, 390)) return -L_EFAULT;
            char* u = (char*)a1; memset(u, 0, 390);
            strcpy(u, "Linux"); strcpy(u + 65, "win95os"); strcpy(u + 130, "6.1.0-win95os"); strcpy(u + 195, "#1 Win95OS"); strcpy(u + 260, "x86_64"); strcpy(u + 325, "(none)");
            return 0;
        }
        case SYS_arch_prctl: {
            struct task* t = task_current();
            if (a1 == 0x1002) { t->fs_base = a2; __asm__ volatile("wrmsr" : : "c"(0xC0000100u), "a"((uint32_t)a2), "d"((uint32_t)(a2 >> 32))); return 0; }
            if (a1 == 0x1003) { if (!ok_ptr(g, a2, 8)) return -L_EFAULT; *(uint64_t*)a2 = t->fs_base; return 0; }
            return -L_EINVAL;
        }
        case SYS_set_tid_address: g->clear_tid[task_current_id()] = a1; return 100 + task_current_id();
        case 56: return l_clone(g, a1, a2, a3, a4, a5);
        case 57: case 58: return l_fork(g, 17, 0, 0, 0);
        case 59: return l_execve(g, a1, a2, a3);
        case 61: return l_wait4(g, (int32_t)a1, a2, (int)a3);
        case 247: return l_waitid(g, (int)a1, (int64_t)(int32_t)a2, a3, (int)a4);
        case 436: {   /* close_range(erstes, letztes, flags): CLOSE_RANGE_CLOEXEC (4) markiert nur */
            uint32_t von = (uint32_t)a1, bis = (uint32_t)a2;
            if (von > bis) return -L_EINVAL;
            for (uint32_t i = von; i <= bis && i < LA_FDS; i++) {
                if (!g->fd[i]) continue;
                if (a3 & 4) g->cloexec[i] = 1; else dispatch(g, 3, i, 0, 0, 0, 0, 0);
            }
            return 0;
        }
        case 332: {   /* statx ausserhalb des ext2 (Geraete, /proc, FAT): ueber newfstatat und Umbau */
            uint8_t kb[160]; uint64_t lo = g->kb_lo, hi = g->kb_hi;
            g->kb_lo = (uint64_t)kb; g->kb_hi = (uint64_t)kb + sizeof kb;
            int64_t r = dispatch(g, 262, a1, a2, (uint64_t)kb, a3 & 0x1100, 0, 0);
            g->kb_lo = lo; g->kb_hi = hi;
            if (r < 0) return r;
            if (!ok_ptr(g, a5, 256)) return -L_EFAULT;
            uint8_t* b = (uint8_t*)a5; memset(b, 0, 256);
            *(uint32_t*)(b + 0) = 0x7FF; *(uint32_t*)(b + 4) = (uint32_t)*(uint64_t*)(kb + 56);
            *(uint32_t*)(b + 16) = (uint32_t)*(uint64_t*)(kb + 16); *(uint32_t*)(b + 20) = *(uint32_t*)(kb + 28); *(uint32_t*)(b + 24) = *(uint32_t*)(kb + 32);
            *(uint16_t*)(b + 28) = (uint16_t)*(uint32_t*)(kb + 24); *(uint64_t*)(b + 32) = *(uint64_t*)(kb + 8);
            *(uint64_t*)(b + 40) = *(uint64_t*)(kb + 48); *(uint64_t*)(b + 48) = *(uint64_t*)(kb + 64);
            *(int64_t*)(b + 64) = *(int64_t*)(kb + 72); *(uint32_t*)(b + 72) = (uint32_t)*(uint64_t*)(kb + 80);
            *(int64_t*)(b + 96) = *(int64_t*)(kb + 104); *(uint32_t*)(b + 104) = (uint32_t)*(uint64_t*)(kb + 112);
            *(int64_t*)(b + 112) = *(int64_t*)(kb + 88); *(uint32_t*)(b + 120) = (uint32_t)*(uint64_t*)(kb + 96);
            { uint64_t rd = *(uint64_t*)(kb + 40), dv = *(uint64_t*)(kb + 0);
              *(uint32_t*)(b + 128) = (uint32_t)((rd >> 8) & 0xFFF); *(uint32_t*)(b + 132) = (uint32_t)(rd & 0xFF);
              *(uint32_t*)(b + 136) = (uint32_t)((dv >> 8) & 0xFFF); *(uint32_t*)(b + 140) = (uint32_t)(dv & 0xFF); }
            return 0;
        }
        case 439: return dispatch(g, 269, a1, a2, a3, 0, 0, 0);   /* faccessat2 (ausserhalb des ext2) */
        case 133: case 259: return -1;   /* mknod ausserhalb des ext2: EPERM */
        case 62: return l_kill(g, (int32_t)a1, (int)a2);
        case 109: case 111: case 112: case 121: case 124: return g->pid;       /* getpgid/getpgrp/getsid ... */
        case 118: case 120: {   /* getresuid/getresgid: real=effective=saved=1000 */
            for (int i = 0; i < 3; i++) { uint64_t pp = i == 0 ? a1 : i == 1 ? a2 : a3; if (!ok_ptr(g, pp, 4)) return -L_EFAULT; *(uint32_t*)pp = 1000; }
            return 0;
        }
        case 143: if (a2 && ok_ptr(g, a2, 4)) *(uint32_t*)a2 = 0; return 0;   /* sched_getparam */
        case 145: return 0;   /* sched_getscheduler: SCHED_OTHER */
        case 146: case 147: return 0;   /* sched_get_priority_max/min */
        case 105: case 106: case 114: case 115: case 116: case 117: case 119: case 122: case 123: case 126: return 0;   /* set*id, getgroups, capset ... */
        case 137: case 138: {   /* statfs/fstatfs: ext2-Wurzel mit reichlich freiem Platz (Chromium/Mojo prueft das Dateisystem von /dev/shm) */
            uint64_t bp = a2; if (!ok_ptr(g, bp, 120)) return -L_EFAULT;
            uint64_t* q = (uint64_t*)bp; memset(q, 0, 120);
            q[0] = 0xEF53; q[1] = 4096; q[2] = 1000000; q[3] = 600000; q[4] = 600000; q[5] = 200000; q[6] = 150000; q[8] = 255; q[9] = 4096;
            return 0;
        }
        case 125: return l_capget(g, a1, a2);
        case 165: return l_mount(g, a1, a2, a3, a4);
        case 166: return l_umount2(g, a1);
        case 155: return l_pivot_root(g, a1, a2);
        case 272: return l_unshare(g, a1);
        case 308: return -L_EINVAL;   /* setns */
        case 110: { struct la_pinfo* p = pinfo_finden(g->pid); return p && p->ppid ? p->ppid : 1; }
        case 108 + 1000: return 0;
        case SYS_set_robust_list: return 0;
        case SYS_rseq: return -L_ENOSYS;
        case SYS_futex: {
            int op = (int)a2 & 127;
            if (op == 1 || op == 10) return futex_wecken(g, a1, (int)(int32_t)a3);
            if (op == 0) return futex_warten(g, a1, (uint32_t)a3, a4, 0);
            if (op == 9) return futex_warten(g, a1, (uint32_t)a3, a4, (a2 & 256) ? 1 : 2);
            if (op == 3 || op == 4) {   /* REQUEUE / CMP_REQUEUE: a3 = aufwecken, a4 = umhaengen, a5 = Ziel, a6 = erwarteter Wert */
                if (op == 4 && ok_ptr(g, a1, 4) && *(uint32_t*)a1 != (uint32_t)a6) return -L_EAGAIN;
                int w = futex_wecken(g, a1, (int)(int32_t)a3), u = 0;
                for (int i = 0; i < FW_N && u < (int)(int32_t)a4; i++) if (fw[i].addr == a1 && fw[i].g == g && !fw[i].geweckt) { fw[i].addr = a5; u++; }
                return w + u;
            }
            if (op == 5) {   /* WAKE_OP: *uaddr2 veraendern, a3 Wartende an uaddr wecken, bei erfuellter Bedingung a4 an uaddr2 */
                if (!ok_ptr(g, a5, 4)) return -L_EFAULT;
                uint32_t v3 = (uint32_t)a6, wop = (v3 >> 28) & 7, cmp = (v3 >> 24) & 15;
                int32_t oparg = (int32_t)(v3 << 8) >> 20, cmparg = (int32_t)(v3 << 20) >> 20;
                if (v3 & 0x80000000u) oparg = (oparg >= 0 && oparg < 32) ? (1 << oparg) : 0;   /* FUTEX_OP_OPARG_SHIFT */
                volatile uint32_t* u2 = (volatile uint32_t*)a5; int32_t alt = (int32_t)*u2;
                switch (wop) { case 0: *u2 = (uint32_t)oparg; break; case 1: *u2 = (uint32_t)(alt + oparg); break;
                               case 2: *u2 = (uint32_t)(alt | oparg); break; case 3: *u2 = (uint32_t)(alt & ~oparg); break;
                               case 4: *u2 = (uint32_t)(alt ^ oparg); break; default: return -L_ENOSYS; }
                int ja = 0;
                switch (cmp) { case 0: ja = alt == cmparg; break; case 1: ja = alt != cmparg; break; case 2: ja = alt < cmparg; break;
                               case 3: ja = alt <= cmparg; break; case 4: ja = alt > cmparg; break; case 5: ja = alt >= cmparg; break; default: return -L_ENOSYS; }
                int w = futex_wecken(g, a1, (int)(int32_t)a3);
                if (ja) w += futex_wecken(g, a5, (int)(int32_t)a4);
                return w;
            }
            if (op == 6 || op == 8) {   /* LOCK_PI / TRYLOCK_PI: Wort = Besitzer-TID | 0x80000000 (Wartende); ohne Prioritaetsvererbung */
                if (!ok_ptr(g, a1, 4)) return -L_EFAULT;
                volatile uint32_t* w = (volatile uint32_t*)a1; uint32_t ich = (uint32_t)(100 + task_current_id());
                for (;;) {
                    uint32_t v = *w;
                    if (!(v & 0x3FFFFFFFu)) {
                        int andere = 0; for (int i = 0; i < FW_N; i++) if (fw[i].addr == a1 && fw[i].g == g && !fw[i].geweckt) andere = 1;
                        *w = ich | (andere ? 0x80000000u : 0) | (v & 0x40000000u);
                        return 0;
                    }
                    if ((v & 0x3FFFFFFFu) == ich) return -35;   /* EDEADLK */
                    if (op == 8) return -L_EAGAIN;
                    *w = v | 0x80000000u;
                    int64_t r = futex_warten(g, a1, v | 0x80000000u, a4, 1);
                    if (r == -110 || r == -L_EINTR) return r;
                }
            }
            if (op == 7) {   /* UNLOCK_PI */
                if (!ok_ptr(g, a1, 4)) return -L_EFAULT;
                volatile uint32_t* w = (volatile uint32_t*)a1; uint32_t ich = (uint32_t)(100 + task_current_id());
                if ((*w & 0x3FFFFFFFu) != ich) return -1;   /* EPERM */
                *w = 0;
                futex_wecken(g, a1, 1);
                return 0;
            }
            if (linux_seriell_spiegeln) { serial_debug_print("[linux] futex-Op fehlt: "); hex64((uint64_t)op); serial_debug_putc('\n'); }
            return -L_ENOSYS;
        }
        case SYS_tgkill: return l_tgkill(g, (int)a1, (int)a2, (int)a3);
        case SYS_time: {
            uint64_t t = g->epoch0 + jetzt_ms() / 1000;
            if (a1) { if (!ok_ptr(g, a1, 8)) return -L_EFAULT; *(uint64_t*)a1 = t; }
            return (int64_t)t;
        }
        case SYS_gettimeofday: {
            uint64_t ms = jetzt_ms();
            if (a1) { if (!ok_ptr(g, a1, 16)) return -L_EFAULT; ((uint64_t*)a1)[0] = g->epoch0 + ms / 1000; ((uint64_t*)a1)[1] = (ms % 1000) * 1000; }
            return 0;
        }
        case SYS_clock_gettime: {
            if (!ok_ptr(g, a2, 16)) return -L_EFAULT;
            uint64_t ms = jetzt_ms();
            uint64_t sec = (a1 == 0 || a1 == 5 || a1 == 8) ? g->epoch0 + ms / 1000 : ms / 1000;
            ((uint64_t*)a2)[0] = sec; ((uint64_t*)a2)[1] = (ms % 1000) * 1000000ULL;
            return 0;
        }
        case SYS_clock_getres: if (a2) { if (!ok_ptr(g, a2, 16)) return -L_EFAULT; ((uint64_t*)a2)[0] = 0; ((uint64_t*)a2)[1] = 10000000ULL; } return 0;
        case SYS_nanosleep: case SYS_clock_nanosleep: {
            uint64_t p = nr == SYS_nanosleep ? a1 : a3;
            if (!ok_ptr(g, p, 16)) return -L_EFAULT;
            uint64_t ms = ((uint64_t*)p)[0] * 1000 + ((uint64_t*)p)[1] / 1000000;
            if (nr == SYS_clock_nanosleep && (a2 & 1)) {   /* TIMER_ABSTIME: Weltzeit nur fuer die REALTIME-Uhren, sonst Zeit seit dem Start */
                uint64_t jetzt = ((a1 == 0 || a1 == 5 || a1 == 8 || a1 == 11) ? g->epoch0 * 1000 : 0) + jetzt_ms(); ms = ms > jetzt ? ms - jetzt : 0; }
            uint64_t ticks = (ms + 9) / 10, start = timer_get_ticks();
            for (;;) {
                uint64_t jt = timer_get_ticks();
                if (jt - start >= ticks) break;
                task_warten_anmelden(task_current(), ticks - (jt - start));
                int lt = kernel_lock_ganz_freigeben(); task_yield(); kernel_lock_wieder_holen(lt);
                task_warten_abmelden();
                if (sig_unterbr()) return -L_EINTR;
            }
            return 0;
        }
        case SYS_sched_yield: { int lt = kernel_lock_ganz_freigeben(); task_yield(); kernel_lock_wieder_holen(lt); return 0; }
        case SYS_getrlimit: case SYS_prlimit64: {
            uint64_t res = nr == SYS_getrlimit ? a1 : a2, out = nr == SYS_getrlimit ? a2 : a4;
            if (!out) return 0;
            if (!ok_ptr_w(g, out, 16)) return -L_EFAULT;
            uint64_t unendlich = ~0ULL;
            ((uint64_t*)out)[0] = res == 3 ? 8ULL << 20 : res == 7 ? LA_FDS : unendlich;   /* STACK 8 MB, NOFILE */
            ((uint64_t*)out)[1] = res == 3 ? unendlich : res == 7 ? LA_FDS : unendlich;
            return 0;
        }
        case SYS_sysinfo: {
            if (!ok_ptr(g, a1, 112)) return -L_EFAULT;
            memset((void*)a1, 0, 112);
            ((uint64_t*)a1)[0] = jetzt_ms() / 1000;
            uint64_t fr = pmm_free_pages() * 4096ULL;
            ((uint64_t*)a1)[1 + 1] = fr;   /* totalram-Naeherung */
            ((uint64_t*)a1)[3] = fr;       /* freeram */
            ((uint32_t*)a1)[0x68 / 4] = 1;
            return 0;
        }
        case SYS_getrandom: {
            if (!ok_ptr(g, a1, a2)) return -L_EFAULT;
            for (uint64_t i = 0; i < a2; i++) ((uint8_t*)a1)[i] = (uint8_t)(zufall(g) >> 24);
            return (int64_t)a2;
        }
        /* Speicher sperren: es gibt keine Auslagerung, also immer erfuellt (mlock/munlock/mlockall/munlockall/mlock2; .NET legt damit eine Hilfsseite an) */
        case 149: case 150: case 151: case 152: case 325: return 0;
        /* membarrier: nur die "private expedited"-Befehle (.NET-Laufzeit: FlushProcessWriteBuffers); der Schreibpuffer der anderen Kerne
         * wird per IPI (wie TLB-Shootdown, wartet auf alle Kerne) geleert. 0 = Abfrage, 1 = global, 8 = private, 16 = Anmeldung zu 8 */
        case 324: {
            extern void smp_tlb_shootdown(unsigned long long addr);
            if (a1 == 0) return 1 | 8 | 16;
            if (a1 == 16) return 0;
            if (a1 == 1 || a1 == 8) { smp_tlb_shootdown(~0ULL); return 0; }
            return -L_EINVAL;
        }
        case SYS_exit: if (g->nthreads > 1) thread_ende(g); ende(g, (int)a1); return 0;
        case SYS_exit_group: ende(g, (int)a1); return 0;
    }
    if (linux_seriell_spiegeln) {
        char z[40]; int n = 0; const char* t = "[linux] nicht umgesetzt: syscall ";
        while (*t) z[n++] = *t++;
        char r[8]; int rn = 0; uint64_t v = nr; do { r[rn++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (rn) z[n++] = r[--rn];
        z[n++] = '\n'; z[n] = 0;
        serial_debug_print(z);
    }
    return -L_ENOSYS;
}

static void hex64(uint64_t v) { const char* hx = "0123456789abcdef"; for (int i = 15; i >= 0; i--) serial_debug_putc(hx[(v >> (i * 4)) & 15]); }
int linux_syscall_emulieren(struct interrupt_frame* f) {
    if ((f->cs & 3) != 3) return 0;
    struct task* t = task_current();
    if (!t || !t->linux_proz) return 0;
    struct la_proz* g = t->linux_proz;
    if (!ok_ptr(g, f->rip, 2)) return 0;
    const uint8_t* c = (const uint8_t*)f->rip;
    if (c[0] != 0x0F || c[1] != 0x05) return 0;
    kernel_lock();
    cur_frame = f;
    uint64_t nr0 = f->rax;
    if (linux_seriell_spiegeln >= 3) { serial_debug_print("[E "); hex64(f->rax); serial_debug_putc(' '); hex64(f->rdi); serial_debug_putc(' '); hex64(f->rsi); serial_debug_print("]\n"); }
    uint64_t sp_a1 = f->rdi, sp_a2 = f->rsi;
    int tid_ = task_current_id(); if (tid_ >= 0 && tid_ < TASK_MAX) { la_im_aufruf[tid_] = (uint16_t)((nr0 & 0x7FFF) + 1); la_im_arg[tid_] = f->rdi; }
    int64_t r = dispatch(g, f->rax, f->rdi, f->rsi, f->rdx, f->r10, f->r8, f->r9);
    if (tid_ >= 0 && tid_ < TASK_MAX) la_im_aufruf[tid_] = 0;
    if ((la_spur == 4 || la_spur == 1) && !g->in32 && g->pid >= la_spur_ab && (nr0 == 9 || nr0 == 319 || nr0 == 77 || nr0 == 17 || nr0 == 18 || nr0 == 11 || nr0 == 10)) {   /* Speicher-Spur: mmap/memfd/ftruncate/pread/pwrite */
        serial_debug_print("[S "); hex64((uint64_t)g->pid); serial_debug_putc(' '); hex64(nr0); serial_debug_putc(' '); hex64(sp_a1); serial_debug_putc(' '); hex64(sp_a2); serial_debug_putc(' '); hex64(f->rdx); serial_debug_putc(' '); hex64(f->r10); serial_debug_putc(' '); hex64(f->r8); serial_debug_putc(' '); hex64(f->r9); serial_debug_print(" = "); hex64((uint64_t)r); serial_debug_print("]\n");
        if (nr0 == 9 && (f->r10 & 3) == 1 && (int)f->r8 >= 0 && (int)f->r8 < LA_FDS) {
            struct la_fd* sf = g->fd[(int)f->r8];
            if (sf && f->rsi >= 0x1000 && (f->rdx & 2)) {   /* beschreibbar geteilte Segmente: Inhalt beim Mappen zeigen */
                serial_debug_print("  [seg gr "); hex64(f->rsi); serial_debug_print(" art "); hex64(sf->art); serial_debug_print(" ino "); hex64(sf->ino); serial_debug_print(" shm "); hex64((uint64_t)sf->shm);
                uint64_t pgp = 0; if (sf->art == FD_SHM && sf->shm && sf->shm->pg) pgp = sf->shm->pg[0];
                else if (sf->art == FD_EXT) for (int q = 0; q < FC_N; q++) if (fc_tab[q].ph && fc_tab[q].lx == sf->lx && fc_tab[q].ino == sf->ino && fc_tab[q].idx == 0) pgp = fc_tab[q].ph;
                serial_debug_print(" seite0 "); hex64(pgp); serial_debug_print(" inhalt "); hex64(pgp ? *(uint64_t*)pgp : 0); serial_debug_putc(' '); hex64(pgp ? *(uint64_t*)(pgp + 8) : 0); serial_debug_print("]\n");
            }
            if (sf && sf->art != FD_SHM) { serial_debug_print("  [mmap-fd art "); hex64(sf->art); serial_debug_print(" ino "); hex64(sf->ino); serial_debug_print(" pfad "); serial_debug_print(sf->pfad); serial_debug_print(" gp "); serial_debug_print(sf->gp); serial_debug_print("]\n"); }
            if (sf && sf->art == FD_SHM && sf->shm) { struct la_shm* sh = sf->shm; serial_debug_print("  [shm obj "); hex64((uint64_t)sh); serial_debug_print(" size "); hex64(sh->size); serial_debug_print(" npg "); hex64(sh->npg); serial_debug_print(" pg0 "); hex64(sh->pg ? sh->pg[0] : 0); serial_debug_print(" kopf "); hex64(sh->pg && sh->pg[0] ? *(uint64_t*)sh->pg[0] : 0); serial_debug_print(" "); hex64(sh->pg && sh->pg[0] ? *(uint64_t*)(sh->pg[0] + 8) : 0); serial_debug_print("]\n"); }
        }
    }
    if (la_spur && la_spur != 4 && !g->in32 && g->pid >= la_spur_ab && (la_spur == 1 || r < 0 || (la_spur == 5 && nr0 != 0 && nr0 != 1 && nr0 != 3 && nr0 != 202 && nr0 != 228 && nr0 != 271 && nr0 != 45 && nr0 != 13 && nr0 != 14 && nr0 != 7 && nr0 != 232 && nr0 != 281 && nr0 != 9 && nr0 != 11 && nr0 != 10 && nr0 != 12 && nr0 != 28 && nr0 != 16 && nr0 != 218))) {
        char t[200]; int k = 0; const char* h = "0123456789abcdef";
        t[k++] = '['; { int v = g->pid; char d[8]; int m = 0; do { d[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) t[k++] = d[--m]; }
        t[k++] = ' '; for (int q = 8; q >= 0; q -= 4) t[k++] = h[(nr0 >> q) & 15];
        t[k++] = '='; { uint64_t v = (uint64_t)r; if (r < 0) { t[k++] = '-'; v = (uint64_t)(-r); } for (int q = 28; q >= 0; q -= 4) t[k++] = h[(v >> q) & 15]; }
        uint64_t pa = 0;
        switch (nr0) { case 2: case 4: case 6: case 21: case 59: case 80: case 82: case 83: case 84: case 85: case 87: case 88: case 89: case 90: case 133: case 137: case 161: case 166: pa = sp_a1; break;
                       case 165: case 257: case 258: case 262: case 263: case 266: case 267: case 268: case 269: case 332: case 439: pa = sp_a2; break; }
        if (pa) { char ps[160]; if (ok_str(g, pa, ps, sizeof ps) >= 0) { t[k++] = ' '; for (int q = 0; ps[q] && k < 190; q++) t[k++] = ps[q]; } }
        t[k++] = ']'; t[k++] = '\n'; t[k] = 0; serial_debug_print(t);
    }
    if (r == -32 && (nr0 == 1 || nr0 == 18 || nr0 == 20 || nr0 == 44 || nr0 == 46 || nr0 == 307)) {   /* EPIPE -> SIGPIPE */
        if (g->sa_h[13] == 0) proz_toeten(g, 13);
        else if (g->sa_h[13] > 1) sig_pend(g, 13);
    }
    kernel_unlock();
    if (r < 0 && linux_seriell_spiegeln && (nr0 == 9 || nr0 == 10 || nr0 == 11 || nr0 == 25 || nr0 == 28)) { serial_debug_print("[linux] Fehler nr "); hex64(nr0); serial_debug_putc(' '); hex64((uint64_t)r); serial_debug_putc(' '); hex64(f->rdi); serial_debug_putc(' '); hex64(f->rsi); serial_debug_putc(' '); hex64(f->rdx); serial_debug_putc(' '); hex64(f->r10); serial_debug_putc('\n'); }
    if (linux_seriell_spiegeln >= 2) {
        char z[64]; int n = 0; uint64_t v = f->rax; char q[24]; int qn = 0;
        z[n++] = '['; z[n++] = 'S'; z[n++] = ' ';
        do { q[qn++] = (char)('0' + v % 10); v /= 10; } while (v); while (qn) z[n++] = q[--qn];
        z[n++] = '='; z[n++] = '>'; z[n++] = ' ';
        const char* hx = "0123456789abcdef";
        for (int i = 15; i >= 0; i--) z[n++] = hx[((uint64_t)r >> (i * 4)) & 15];
        z[n++] = ']'; z[n++] = '\n'; z[n] = 0;
        serial_debug_print(z);
    }
    if (exec_gemacht) { exec_gemacht = 0; sig_zustellen(g, f, -1, 0); return 1; }   /* execve/sigreturn haben den Registersatz selbst gesetzt */
    if (sig_zustellen(g, f, (int64_t)nr0, r)) return 1;
    f->rax = (uint64_t)r;
    f->rcx = f->rip + 2;
    f->r11 = f->rflags;
    f->rip += 2;
    return 1;
}

static void la_aufrufe_zeigen(void) {
    serial_debug_print("[linux-aufrufe] Task pid Aufruf Arg1 (32 = i386-Nummer)\n");
    for (int i = 0; i < TASK_MAX; i++) {
        if (!la_im_aufruf[i]) continue;
        struct task* t = task_get_by_index(i); struct la_proz* g = t ? (struct la_proz*)t->linux_proz : 0;
        serial_debug_print("  "); hex64((uint64_t)i); serial_debug_putc(' '); hex64(g ? (uint64_t)g->pid : 0);
        serial_debug_print((la_im_aufruf[i] & 0x8000) ? " 32 " : " 64 "); hex64((uint64_t)((la_im_aufruf[i] & 0x7FFF) - 1));
        serial_debug_putc(' '); hex64(la_im_arg[i]); serial_debug_print(" ["); serial_debug_print(la_name[i][0] ? la_name[i] : "?"); serial_debug_putc(']');
        { int sc = (la_im_aufruf[i] & 0x7FFF) - 1; if ((sc == 7 || sc == 0xe8 || sc == 0x119 || sc == 0x10f) && la_pi[i].n) { serial_debug_print(la_pi[i].ep ? " ep:" : " poll:"); for (int q = 0; q < la_pi[i].n; q++) { serial_debug_putc(' '); hex64((uint64_t)(uint16_t)la_pi[i].fd[q]); serial_debug_putc('/'); hex64(la_pi[i].ev[q]); } } }
        serial_debug_putc('\n');
    }
    for (int k = 0; k < FW_N; k++) if (fw[k].addr) {
        serial_debug_print("  futex "); hex64(fw[k].addr); serial_debug_print(" Task "); hex64((uint64_t)fw[k].task);
        serial_debug_print(" pid "); hex64(fw[k].g ? (uint64_t)fw[k].g->pid : 0);
        if (fw[k].g && fw[k].g->pid >= 0x80) { serial_debug_print(" rip "); hex64(fw[k].rip); serial_debug_print(" stk"); for (int q = 0; q < 28 && fw[k].stk[q]; q++) { serial_debug_putc(' '); hex64(fw[k].stk[q]); } }
        serial_debug_putc('\n');
    }
    /* Diagnose: Pipes/Sockets mit wartenden Daten (ein Prozess, der darauf wartet, haette aufgeweckt werden muessen) */
    struct la_proz* gesehen[64]; int ng = 0;
    for (int i = 0; i < TASK_MAX; i++) {
        struct task* t = task_get_by_index(i); struct la_proz* g = t ? (struct la_proz*)t->linux_proz : 0;
        if (!g) continue;
        int schon = 0; for (int k = 0; k < ng; k++) if (gesehen[k] == g) schon = 1;
        if (schon || ng >= 64) continue;
        gesehen[ng++] = g;
        for (int k = 0; k < LA_FDS; k++) {
            struct la_fd* f = g->fd[k];
            if (!f || f == (struct la_fd*)1 || (f->art != FD_PIPE && f->art != FD_SOCK) || !f->pin || f->pin->cnt <= 0) continue;
            serial_debug_print("  daten pid "); hex64((uint64_t)g->pid); serial_debug_print(" fd "); hex64((uint64_t)k);
            serial_debug_print(" cnt "); hex64((uint64_t)f->pin->cnt); serial_debug_print(" seq "); hex64((uint64_t)f->seq);
            serial_debug_print(" art "); hex64((uint64_t)f->art); serial_debug_print(" refs "); hex64((uint64_t)f->refs);
            serial_debug_print(" nb "); hex64((uint64_t)f->nonblock); serial_debug_print(" sender "); hex64((uint64_t)f->pin->sender_pid);
            if (f->upfad[0]) { serial_debug_print(" pfad "); serial_debug_print(f->upfad); }
            serial_debug_putc('\n');
        }
    }
}

/* Absturzbericht eines Linux-Programms (serielle Schnittstelle): Register und Stack */
void linux_absturz_info(struct interrupt_frame* f) {
    struct task* t = task_current();
    if (!t || !t->linux_proz) return;
    struct la_proz* g = t->linux_proz;
    serial_debug_print("[linux-absturz] rax="); hex64(f->rax); serial_debug_print(" rbx="); hex64(f->rbx); serial_debug_print(" rcx="); hex64(f->rcx);
    serial_debug_print(" rdx="); hex64(f->rdx); serial_debug_print("\n  rsi="); hex64(f->rsi); serial_debug_print(" rdi="); hex64(f->rdi);
    serial_debug_print(" rbp="); hex64(f->rbp); serial_debug_print(" r12="); hex64(f->r12); serial_debug_print(" fs="); hex64(t->fs_base); serial_debug_print("\n  stack:");
    for (int i = 0; i < 16; i++) { if (!ok_ptr(g, f->rsp + i * 8, 8)) break; serial_debug_putc(' '); hex64(*(uint64_t*)(f->rsp + i * 8)); }
    serial_debug_putc('\n');
    {   /* Bereiche an der Fehleradresse (cr2) und an rbx/rdi: zeigt Ueberlappungen und Rechte */
        uint64_t cr2; __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
        uint64_t adr[3] = { cr2, f->rbx, f->rdi }; const char* nm[3] = { "  cr2 ", "  rbx ", "  rdi " };
        for (int j = 0; j < 3; j++) {
            serial_debug_print(nm[j]); hex64(adr[j]);
            int gef = 0;
            for (int i = 0; i < g->nvma; i++) if (adr[j] >= g->vma[i].a && adr[j] < g->vma[i].e) {
                serial_debug_print(" Bereich "); hex64(g->vma[i].a); serial_debug_putc('-'); hex64(g->vma[i].e); serial_debug_print(" fl "); hex64(g->vma[i].fl); gef = 1;
            }
            if (!gef) serial_debug_print(" (kein Bereich)");
            serial_debug_print(seite_holen(g, adr[j] & ~0xFFFULL) ? " Seite da\n" : " keine Seite\n");
        }
        serial_debug_print("  Bereiche: "); hex64((uint64_t)g->nvma); serial_debug_putc('\n');
    }
    /* Welche Datei liegt an rip? (Bereich, Dateiversatz der Fehlerstelle, Pfad) - ergibt mit objdump die Funktion */
    for (int i = 0; i < g->nvma; i++) {
        struct la_vma* v = &g->vma[i];
        if (f->rip < v->a || f->rip >= v->e || !v->f) continue;
        serial_debug_print("  rip in "); hex64(v->a); serial_debug_putc('-'); hex64(v->e); serial_debug_print(" Dateiversatz ");
        hex64(v->off + (f->rip - v->a)); serial_debug_putc(' '); serial_debug_print(v->f->pfad); serial_debug_putc('\n');
        break;
    }
}

/* ───── 32-Bit-Systemaufrufe (int 0x80): auf die 64-Bit-Umsetzung abbilden ───── */
int linux_proz_ist32(void* gp) { return gp && ((struct la_proz*)gp)->ist32; }

static void st64_zu_32(const uint8_t* s, uint8_t* d) {   /* struct stat (x86_64, 144 B) -> struct stat64 (i386, 96 B) */
    memset(d, 0, 96);
    *(uint64_t*)(d + 0) = *(const uint64_t*)(s + 0);        /* dev */
    *(uint32_t*)(d + 12) = (uint32_t)*(const uint64_t*)(s + 8);   /* __st_ino */
    *(uint32_t*)(d + 16) = *(const uint32_t*)(s + 24);      /* mode */
    *(uint32_t*)(d + 20) = (uint32_t)*(const uint64_t*)(s + 16);  /* nlink */
    *(uint32_t*)(d + 24) = *(const uint32_t*)(s + 28);      /* uid */
    *(uint32_t*)(d + 28) = *(const uint32_t*)(s + 32);      /* gid */
    *(uint64_t*)(d + 32) = *(const uint64_t*)(s + 40);      /* rdev */
    *(uint64_t*)(d + 44) = *(const uint64_t*)(s + 48);      /* size */
    *(uint32_t*)(d + 52) = (uint32_t)*(const uint64_t*)(s + 56);  /* blksize */
    *(uint64_t*)(d + 56) = *(const uint64_t*)(s + 64);      /* blocks */
    *(uint32_t*)(d + 64) = (uint32_t)*(const uint64_t*)(s + 72); *(uint32_t*)(d + 68) = (uint32_t)*(const uint64_t*)(s + 80);
    *(uint32_t*)(d + 72) = (uint32_t)*(const uint64_t*)(s + 88); *(uint32_t*)(d + 76) = (uint32_t)*(const uint64_t*)(s + 96);
    *(uint32_t*)(d + 80) = (uint32_t)*(const uint64_t*)(s + 104); *(uint32_t*)(d + 84) = (uint32_t)*(const uint64_t*)(s + 112);
    *(uint64_t*)(d + 88) = *(const uint64_t*)(s + 8);       /* ino */
}

/* Socket-Aufrufe fuer 32 Bit: x = x86_64-Aufrufnummer, v[6] = Argumente */
static int64_t sock32(struct la_proz* g, int x, uint64_t* v) {
    uint64_t kb[40];
    if (x == 46 || x == 47) {   /* sendmsg / recvmsg: struct msghdr (28 Byte), iovec (8 Byte) und cmsghdr (12 Byte) umwandeln */
        if (!ok_ptr(g, v[1], 28)) return -L_EFAULT;
        uint32_t* m = (uint32_t*)v[1];
        uint32_t niov = m[3]; if (niov > 16) return -L_EINVAL;
        uint8_t* kbuf = kmalloc(1024); if (!kbuf) return -L_ENOMEM;
        memset(kbuf, 0, 1024);
        uint64_t* km = (uint64_t*)kbuf; uint64_t* kv = (uint64_t*)(kbuf + 64); uint8_t* kc = kbuf + 384;
        if (!ok_ptr(g, m[2], niov * 8ULL)) { kfree(kbuf); return -L_EFAULT; }
        for (uint32_t i = 0; i < niov; i++) { kv[i * 2] = ((uint32_t*)(uint64_t)m[2])[i * 2]; kv[i * 2 + 1] = ((uint32_t*)(uint64_t)m[2])[i * 2 + 1]; }
        km[0] = m[0]; *(uint32_t*)&km[1] = m[1];
        km[2] = (uint64_t)kv; km[3] = niov;
        uint32_t cl32 = m[5];
        if (m[4] && cl32) {
            if (cl32 > 400 || !ok_ptr(g, m[4], cl32)) { kfree(kbuf); return -L_EINVAL; }
            if (x == 46) {   /* Steuernachrichten 32 -> 64 Bit */
                uint32_t i = 0, o = 0;
                while (i + 12 <= cl32) {
                    uint32_t len = *(uint32_t*)(uint64_t)(m[4] + i);
                    if (len < 12 || i + len > cl32) break;
                    uint32_t dl = len - 12;
                    if (o + 16 + dl > 600) break;
                    *(uint64_t*)(kc + o) = 16 + dl; *(uint32_t*)(kc + o + 8) = *(uint32_t*)(uint64_t)(m[4] + i + 4); *(uint32_t*)(kc + o + 12) = *(uint32_t*)(uint64_t)(m[4] + i + 8);
                    memcpy(kc + o + 16, (void*)(uint64_t)(m[4] + i + 12), dl);
                    o += (16 + dl + 7) & ~7u; i += (len + 3) & ~3u;
                }
                km[4] = (uint64_t)kc; km[5] = o;
            } else { km[4] = (uint64_t)kc; km[5] = cl32 + cl32 / 3 + 16 > 600 ? 600 : cl32 + cl32 / 3 + 16; }
        }
        g->kb_lo = (uint64_t)kbuf; g->kb_hi = g->kb_lo + 1024;
        int64_t r = dispatch(g, x, v[0], (uint64_t)km, v[2], 0, 0, 0);
        if (x == 47) {
            m[1] = *(uint32_t*)&km[1];
            if (r >= 0 && m[4] && km[5]) {   /* empfangene Steuernachrichten 64 -> 32 Bit */
                uint32_t i = 0, o = 0; uint64_t tot = km[5];
                while (i + 16 <= tot) {
                    uint64_t len = *(uint64_t*)(kc + i);
                    if (len < 16 || i + len > tot) break;
                    uint32_t dl = (uint32_t)len - 16;
                    if (o + 12 + dl > cl32) { m[6] |= 8; break; }   /* MSG_CTRUNC */
                    *(uint32_t*)(uint64_t)(m[4] + o) = 12 + dl; *(uint32_t*)(uint64_t)(m[4] + o + 4) = *(uint32_t*)(kc + i + 8); *(uint32_t*)(uint64_t)(m[4] + o + 8) = *(uint32_t*)(kc + i + 12);
                    memcpy((void*)(uint64_t)(m[4] + o + 12), kc + i + 16, dl);
                    o += (12 + dl + 3) & ~3u; i += (uint32_t)((len + 7) & ~7ULL);
                }
                m[5] = o;
            } else m[5] = 0;
            m[6] = (m[6] & 8) | (*(uint32_t*)&km[6] & ~8u);
        }
        kfree(kbuf);
        return r;
    }
    return dispatch(g, x, v[0], v[1], v[2], v[3], v[4], v[5]);
}

static int64_t sys32_in(struct la_proz* g, uint32_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
static int64_t sys32(struct la_proz* g, uint32_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    g->in32++;   /* innere 64-Bit-Aufrufe nicht doppelt protokollieren */
    int tid_ = task_current_id(); if (tid_ >= 0 && tid_ < TASK_MAX) { la_im_aufruf[tid_] = (uint16_t)(0x8000 | ((nr & 0x7FFF) + 1)); la_im_arg[tid_] = a1; }
    int64_t r = sys32_in(g, nr, a1, a2, a3, a4, a5, a6);
    if (tid_ >= 0 && tid_ < TASK_MAX) la_im_aufruf[tid_] = 0;
    g->in32--;
    if (la_spur && (la_spur == 1 || r < 0)) {
        char t[200]; int k = 0; const char* h = "0123456789abcdef";
        t[k++] = '['; t[k++] = '3'; t[k++] = '2'; t[k++] = ' '; { int v = g->pid; char d[8]; int m = 0; do { d[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) t[k++] = d[--m]; }
        t[k++] = ' '; for (int q = 8; q >= 0; q -= 4) t[k++] = h[(nr >> q) & 15];
        t[k++] = '='; { uint64_t v = (uint64_t)r; if (r < 0) { t[k++] = '-'; v = (uint64_t)(-r); } for (int q = 28; q >= 0; q -= 4) t[k++] = h[(v >> q) & 15]; }
        uint64_t pa = 0;
        switch (nr) { case 5: case 10: case 12: case 14: case 33: case 38: case 39: case 40: case 83: case 85: case 195: case 196: case 9: pa = a1; break;
                      case 295: case 296: case 297: case 300: case 301: case 302: case 305: case 307: case 383: case 439: pa = a2; break; }
        if (pa) { char ps[160]; if (ok_str(g, pa, ps, sizeof ps) >= 0) { t[k++] = ' '; for (int q = 0; ps[q] && k < 190; q++) t[k++] = ps[q]; } }
        t[k++] = ']'; t[k++] = '\n'; t[k] = 0; serial_debug_print(t);
    }
    return r;
}
static int64_t sys32_in(struct la_proz* g, uint32_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    uint64_t kb[48];   /* Zwischenpuffer (384 Byte) fuer umzuwandelnde Strukturen */
    int64_t r;
    g->kb_lo = (uint64_t)kb; g->kb_hi = g->kb_lo + sizeof kb;
#define SX(v) ((int64_t)(int32_t)(v))
    switch (nr) {
        /* unveraenderte Struktur/Argumente */
        case 1: r = dispatch(g, 60, a1, 0, 0, 0, 0, 0); break;
        case 252: r = dispatch(g, 231, a1, 0, 0, 0, 0, 0); break;
        case 3: r = dispatch(g, 0, a1, a2, a3, 0, 0, 0); break;
        case 4: r = dispatch(g, 1, a1, a2, a3, 0, 0, 0); break;
        case 5: r = dispatch(g, 2, a1, a2, a3, 0, 0, 0); break;
        case 6: r = dispatch(g, 3, a1, 0, 0, 0, 0, 0); break;
        case 8: r = dispatch(g, 85, a1, a2, 0, 0, 0, 0); break;
        case 10: r = dispatch(g, 87, a1, 0, 0, 0, 0, 0); break;
        case 12: r = dispatch(g, 80, a1, 0, 0, 0, 0, 0); break;
        case 33: r = dispatch(g, 21, a1, a2, 0, 0, 0, 0); break;
        case 38: r = dispatch(g, 82, a1, a2, 0, 0, 0, 0); break;
        case 39: r = dispatch(g, 83, a1, a2, 0, 0, 0, 0); break;
        case 40: r = dispatch(g, 84, a1, 0, 0, 0, 0, 0); break;
        case 41: r = dispatch(g, 32, a1, 0, 0, 0, 0, 0); break;
        case 42: r = dispatch(g, 22, a1, 0, 0, 0, 0, 0); break;
        case 63: r = dispatch(g, 33, a1, a2, 0, 0, 0, 0); break;
        case 330: r = dispatch(g, 292, a1, a2, a3, 0, 0, 0); break;
        case 331: r = dispatch(g, 293, a1, a2, 0, 0, 0, 0); break;
        case 85: r = dispatch(g, 89, a1, a2, a3, 0, 0, 0); break;
        case 183: r = dispatch(g, 79, a1, a2, 0, 0, 0, 0); break;
        case 20: r = dispatch(g, 39, 0, 0, 0, 0, 0, 0); break;
        case 224: r = dispatch(g, 186, 0, 0, 0, 0, 0, 0); break;
        case 64: r = dispatch(g, 110, 0, 0, 0, 0, 0, 0); break;
        case 24: case 199: r = dispatch(g, 102, 0, 0, 0, 0, 0, 0); break;
        case 47: case 200: r = dispatch(g, 104, 0, 0, 0, 0, 0, 0); break;
        case 49: case 201: r = dispatch(g, 107, 0, 0, 0, 0, 0, 0); break;
        case 50: case 202: r = dispatch(g, 108, 0, 0, 0, 0, 0, 0); break;
        case 37: r = dispatch(g, 62, a1, a2, 0, 0, 0, 0); break;
        case 270: r = dispatch(g, 234, a1, a2, a3, 0, 0, 0); break;
        case 45: r = dispatch(g, 12, a1, 0, 0, 0, 0, 0); break;
        case 91: r = dispatch(g, 11, a1, a2, 0, 0, 0, 0); break;
        case 125: r = dispatch(g, 10, a1, a2, a3, 0, 0, 0); break;
        case 219: r = dispatch(g, 28, a1, a2, a3, 0, 0, 0); break;
        case 163: r = dispatch(g, 25, a1, a2, a3, a4, a5, 0); break;
        case 54: r = dispatch(g, 16, a1, a2, a3, 0, 0, 0); break;
        case 55: case 221: r = dispatch(g, 72, a1, a2, a3, 0, 0, 0); break;
        case 220: r = dispatch(g, 217, a1, a2, a3, 0, 0, 0); break;
        case 122: r = dispatch(g, 63, a1, 0, 0, 0, 0, 0); break;
        case 158: r = dispatch(g, 24, 0, 0, 0, 0, 0, 0); break;
        case 168: r = dispatch(g, 7, a1, a2, SX(a3), 0, 0, 0); break;
        case 175: r = dispatch(g, 14, a1, a2, a3, a4, 0, 0); break;
        case 258: r = dispatch(g, 218, a1, 0, 0, 0, 0, 0); break;
        case 311: r = dispatch(g, 273, a1, a2, 0, 0, 0, 0); break;
        case 355: r = dispatch(g, 318, a1, a2, a3, 0, 0, 0); break;
        case 295: r = dispatch(g, 257, a1, a2, a3, a4, 0, 0); break;
        case 296: r = dispatch(g, 258, a1, a2, a3, 0, 0, 0); break;
        case 301: r = dispatch(g, 263, a1, a2, a3, 0, 0, 0); break;
        case 305: r = dispatch(g, 267, a1, a2, a3, a4, 0, 0); break;
        case 307: r = dispatch(g, 269, a1, a2, a3, 0, 0, 0); break;
        case 383: r = dispatch(g, 332, a1, a2, a3, a4, a5, 0); break;
        /* *_time64 (i386 seit Linux 5.1): struct __kernel_timespec ist 16 Byte wie unter x86_64 -> direkt weiter */
        case 403: r = dispatch(g, 228, a1, a2, 0, 0, 0, 0); break;              /* clock_gettime64 */
        case 404: r = 0; break;                                                 /* clock_settime64 */
        case 406: r = dispatch(g, 229, a1, a2, 0, 0, 0, 0); break;              /* clock_getres_time64 */
        case 407: r = dispatch(g, 230, a1, a2, a3, a4, 0, 0); break;            /* clock_nanosleep_time64 */
        case 412: r = dispatch(g, 280, a1, a2, a3, a4, 0, 0); break;            /* utimensat_time64 */
        case 414: r = dispatch(g, 271, a1, a2, a3, a4, a5, 0); break;           /* ppoll_time64 */
        case 413: r = dispatch(g, 270, a1, a2, a3, a4, a5, 0); break;           /* pselect6_time64 (Signalmasken-Paar ignoriert) */
        case 422: r = dispatch(g, 202, a1, a2, a3, a4, a5, a6); break;          /* futex_time64 */
        case 439: r = dispatch(g, 439, a1, a2, a3, a4, 0, 0); break;            /* faccessat2 */
        case 297: r = dispatch(g, 259, a1, a2, a3, a4, 0, 0); break;            /* mknodat */
        /* Verknuepfungen und *at-Aufrufe (Steam entpackt Symlinks in seinen Paketen: "Failed to create symlink ... errno=38") */
        case 9: r = dispatch(g, 86, a1, a2, 0, 0, 0, 0); break;                 /* link */
        case 83: r = dispatch(g, 88, a1, a2, 0, 0, 0, 0); break;                /* symlink */
        case 198: r = dispatch(g, 94, a1, a2, a3, 0, 0, 0); break;              /* lchown32 */
        case 207: r = dispatch(g, 93, a1, a2, a3, 0, 0, 0); break;              /* fchown32 */
        case 298: r = dispatch(g, 260, a1, a2, a3, a4, a5, 0); break;           /* fchownat */
        case 302: r = dispatch(g, 264, a1, a2, a3, a4, 0, 0); break;            /* renameat */
        case 303: r = dispatch(g, 265, a1, a2, a3, a4, a5, 0); break;           /* linkat */
        case 304: r = dispatch(g, 266, a1, a2, a3, 0, 0, 0); break;             /* symlinkat */
        case 306: r = dispatch(g, 268, a1, a2, a3, 0, 0, 0); break;             /* fchmodat */
        case 353: r = dispatch(g, 316, a1, a2, a3, a4, a5, 0); break;           /* renameat2 */
        case 14: r = dispatch(g, 133, a1, a2, a3, 0, 0, 0); break;              /* mknod */
        case 386: r = -38; break;                                               /* rseq: ENOSYS, glibc kommt ohne aus */
        case 126: {   /* sigprocmask (alt): Mengen sind 32 Bit (old_sigset_t) */
            uint64_t* b = &g->sigblk[task_current_id()];
            if (a3) { if (!ok_ptr(g, a3, 4)) { r = -L_EFAULT; break; } *(uint32_t*)a3 = (uint32_t)*b; }
            if (a2) {
                if (!ok_ptr(g, a2, 4)) { r = -L_EFAULT; break; }
                uint64_t m = *(uint32_t*)a2;
                if (a1 == 0) *b |= m; else if (a1 == 1) *b &= ~m; else if (a1 == 2) *b = (*b & ~0xFFFFFFFFULL) | m; else { r = -L_EINVAL; break; }
                *b &= ~SIGFREI;
            }
            r = 0; break;
        }
        case 340: r = dispatch(g, 302, a1, a2, a3, a4, 0, 0); break;
        case 120: {   /* clone(flags, stack, ptid, tls, ctid) */
            extern uint64_t elf_start_tls32[3]; extern uint16_t elf_start_gs32; extern int elf_start_tls32_ok;
            struct task* tc = task_current();
            for (int q = 0; q < 3; q++) elf_start_tls32[q] = tc->tls32_desc[q];
            elf_start_gs32 = tc->tls32_gs; elf_start_tls32_ok = 1;
            if (a1 & 0x80000) {   /* CLONE_SETTLS: user_desc* */
                if (!ok_ptr(g, a4, 16)) { elf_start_tls32_ok = 0; r = -L_EFAULT; break; }
                uint32_t* u = (uint32_t*)a4; int idx = (int)u[0]; if (idx == -1) idx = 9;
                if (idx < 9 || idx > 11) { elf_start_tls32_ok = 0; r = -L_EINVAL; break; }
                uint32_t base = u[1], lim = u[2], fl = u[3];
                uint64_t d = (lim & 0xFFFFULL) | ((uint64_t)(base & 0xFFFFFF) << 16) | (0xF2ULL << 40) | ((uint64_t)((lim >> 16) & 0xF) << 48)
                           | ((uint64_t)((fl & 1) ? 0x4 : 0) << 52) | ((uint64_t)((fl & 0x10) ? 0x8 : 0) << 52) | ((uint64_t)(base >> 24) << 56);
                elf_start_tls32[idx - 9] = d; elf_start_gs32 = (uint16_t)(idx * 8 + 3); u[0] = (uint32_t)idx;
            }
            r = dispatch(g, 56, a1 & ~0x80000ULL, a2, a3, a5, 0, 0);
            elf_start_tls32_ok = 0;
            break;
        }
        case 173: r = l_sigreturn32(g, cur_frame, 4); break;
        case 119: r = l_sigreturn32(g, cur_frame, 8); break;   /* alter Rahmen: der Rueckkehrcode hat "sig" schon vom Stack genommen */
        case 186: {   /* sigaltstack: stack_t ist 12 Byte */
            uint64_t kn[3], ko[3];
            g->kb_lo = (uint64_t)kb; g->kb_hi = (uint64_t)kb + sizeof kb;
            { uint64_t lo = (uint64_t)kn < (uint64_t)ko ? (uint64_t)kn : (uint64_t)ko; if ((uint64_t)kb < lo) lo = (uint64_t)kb; uint64_t hi = (uint64_t)kn + sizeof kn > (uint64_t)ko + sizeof ko ? (uint64_t)kn + sizeof kn : (uint64_t)ko + sizeof ko; if ((uint64_t)kb + sizeof kb > hi) hi = (uint64_t)kb + sizeof kb; g->kb_lo = lo; g->kb_hi = hi; }
            if (a1) { if (!ok_ptr(g, a1, 12)) { r = -L_EFAULT; break; } kn[0] = ((uint32_t*)a1)[0]; kn[1] = ((uint32_t*)a1)[1]; kn[2] = ((uint32_t*)a1)[2]; }
            r = dispatch(g, 131, a1 ? (uint64_t)kn : 0, a2 ? (uint64_t)ko : 0, 0, 0, 0, 0);
            if (r == 0 && a2) { if (!ok_ptr(g, a2, 12)) { r = -L_EFAULT; break; } ((uint32_t*)a2)[0] = (uint32_t)ko[0]; ((uint32_t*)a2)[1] = (uint32_t)ko[1]; ((uint32_t*)a2)[2] = (uint32_t)ko[2]; }
            break;
        }
        case 102: {   /* socketcall(call, args*) */
            static const uint8_t map[19] = { 0, 41, 49, 42, 50, 43, 51, 52, 53, 44, 45, 44, 45, 48, 54, 55, 46, 47, 288 };
            if (a1 < 1 || a1 > 18) { r = -L_EINVAL; break; }
            if (!ok_ptr(g, a2, 24)) { r = -L_EFAULT; break; }
            uint64_t v[6]; for (int i = 0; i < 6; i++) v[i] = ((uint32_t*)a2)[i];
            int x = map[a1];
            if (a1 == 9) { v[4] = 0; v[5] = 0; }   /* send(fd,buf,len,flags) = sendto ohne Adresse */
            if (a1 == 10) { v[4] = 0; v[5] = 0; }  /* recv */
            r = sock32(g, x, v); break;
        }
        case 359: case 360: case 361: case 362: case 363: case 364: case 365: case 366: case 367: case 368: case 369: case 370: case 371: case 372: case 373: {
            static const uint16_t map[15] = { 41, 53, 49, 42, 50, 288, 55, 54, 51, 52, 44, 46, 45, 47, 48 };
            uint64_t v[6] = { a1, a2, a3, a4, a5, a6 };
            r = sock32(g, map[nr - 359], v); break;
        }
        case 142: {   /* _newselect(n, r, w, e, timeval32*) */
            uint64_t to = a5;
            if (a5) { if (!ok_ptr(g, a5, 8)) { r = -L_EFAULT; break; } kb[0] = ((uint32_t*)a5)[0]; kb[1] = ((uint32_t*)a5)[1]; to = (uint64_t)kb; }
            r = dispatch(g, 23, a1, a2, a3, a4, to, 0);
            if (a5 && r >= 0) { ((uint32_t*)a5)[0] = (uint32_t)kb[0]; ((uint32_t*)a5)[1] = (uint32_t)kb[1]; }
            break;
        }
        case 308: {   /* pselect6(n, r, w, e, timespec32*, sigmask) */
            uint64_t to = a5;
            if (a5) { if (!ok_ptr(g, a5, 8)) { r = -L_EFAULT; break; } kb[0] = ((uint32_t*)a5)[0]; kb[1] = ((uint32_t*)a5)[1]; to = (uint64_t)kb; }
            r = dispatch(g, 270, a1, a2, a3, a4, to, 0);
            if (a5 && r >= 0) { ((uint32_t*)a5)[0] = (uint32_t)kb[0]; ((uint32_t*)a5)[1] = (uint32_t)kb[1]; }
            break;
        }
        case 309: {   /* ppoll(fds, n, timespec32*, sigmask, size) */
            uint64_t to = a3;
            if (a3) { if (!ok_ptr(g, a3, 8)) { r = -L_EFAULT; break; } kb[0] = ((uint32_t*)a3)[0]; kb[1] = ((uint32_t*)a3)[1]; to = (uint64_t)kb; }
            r = dispatch(g, 271, a1, a2, to, 0, 0, 0);
            break;
        }
        case 254: r = dispatch(g, 213, a1, 0, 0, 0, 0, 0); break;
        case 255: r = dispatch(g, 233, a1, a2, a3, a4, 0, 0); break;
        case 256: r = dispatch(g, 232, a1, a2, a3, a4, 0, 0); break;
        case 329: r = dispatch(g, 291, a1, 0, 0, 0, 0, 0); break;
        case 323: r = dispatch(g, 284, a1, 0, 0, 0, 0, 0); break;
        case 328: r = dispatch(g, 290, a1, a2, 0, 0, 0, 0); break;
        case 15: r = dispatch(g, 90, a1, a2, 0, 0, 0, 0); break;
        case 94: r = dispatch(g, 91, a1, a2, 0, 0, 0, 0); break;
        case 133: r = dispatch(g, 81, a1, 0, 0, 0, 0, 0); break;
        case 60: r = dispatch(g, 95, a1, 0, 0, 0, 0, 0); break;
        case 143: r = dispatch(g, 73, a1, a2, 0, 0, 0, 0); break;
        case 118: r = dispatch(g, 74, a1, 0, 0, 0, 0, 0); break;
        case 148: r = dispatch(g, 75, a1, 0, 0, 0, 0, 0); break;   /* fdatasync (Steam: registry.vdf) */
        case 36: r = 0; break;   /* sync */
        case 194: r = dispatch(g, 77, a1, a2 | (a3 << 32), 0, 0, 0, 0); break;
        case 193: r = dispatch(g, 76, a1, a2 | (a3 << 32), 0, 0, 0, 0); break;
        case 65: r = dispatch(g, 111, 0, 0, 0, 0, 0, 0); break;
        case 66: r = dispatch(g, 112, 0, 0, 0, 0, 0, 0); break;
        case 57: r = dispatch(g, 109, a1, a2, 0, 0, 0, 0); break;
        case 147: r = dispatch(g, 124, a1, 0, 0, 0, 0, 0); break;
        case 242: r = dispatch(g, 204, a1, a2, a3, 0, 0, 0); break;
        case 241: r = dispatch(g, 203, a1, a2, a3, 0, 0, 0); break;
        case 172: r = dispatch(g, 157, a1, a2, a3, a4, a5, 0); break;
        case 238: r = dispatch(g, 200, a1, a2, 0, 0, 0, 0); break;
        case 75: r = 0; break;   /* setrlimit */
        case 77: { if (!ok_ptr(g, a2, 72)) { r = -L_EFAULT; break; } memset((void*)a2, 0, 72); r = 0; break; }   /* getrusage (Nullwerte) */
        case 212: case 213: case 214: case 215: r = 0; break;   /* chown32/setuid32 ...: Einzelbenutzer */
        case 2: r = dispatch(g, 57, 0, 0, 0, 0, 0, 0); break;
        case 93: r = dispatch(g, 77, a1, a2, 0, 0, 0, 0); break;
        case 356: r = dispatch(g, 319, a1, a2, 0, 0, 0, 0); break;
        case 11: {   /* execve: argv/envp sind 32-Bit-Zeigerlisten */
            uint64_t* kv = kmalloc(2 * 82 * 8); if (!kv) { r = -L_ENOMEM; break; }
            uint64_t* ka = kv; uint64_t* ke = kv + 82; int na = 0, ne = 0;
            if (a2) { if (!ok_ptr(g, a2, 4)) { kfree(kv); r = -L_EFAULT; break; } while (na < 80 && ok_ptr(g, a2 + na * 4, 4) && ((uint32_t*)a2)[na]) { ka[na] = ((uint32_t*)a2)[na]; na++; } }
            if (a3) { while (ne < 80 && ok_ptr(g, a3 + ne * 4, 4) && ((uint32_t*)a3)[ne]) { ke[ne] = ((uint32_t*)a3)[ne]; ne++; } }
            ka[na] = 0; ke[ne] = 0;
            g->kb_lo = (uint64_t)kv; g->kb_hi = g->kb_lo + 2 * 82 * 8;
            r = dispatch(g, 59, a1, a2 ? (uint64_t)ka : 0, a3 ? (uint64_t)ke : 0, 0, 0, 0);
            kfree(kv); break;
        }
        case 114: r = dispatch(g, 61, a1, a2, a3, 0, 0, 0); break;
        case 7: r = dispatch(g, 61, a1, a2, a3, 0, 0, 0); break;
        /* Offsets / Zeiger anders */
        case 19: r = dispatch(g, 8, a1, (uint64_t)SX(a2), a3, 0, 0, 0); break;
        case 140: {   /* _llseek(fd, hi, lo, loff_t*, whence) */
            r = dispatch(g, 8, a1, (a2 << 32) | (a3 & 0xFFFFFFFFULL), a5, 0, 0, 0);
            if (r >= 0) { if (!ok_ptr(g, a4, 8)) { r = -L_EFAULT; break; } *(int64_t*)a4 = r; r = 0; }
            break;
        }
        case 180: r = dispatch(g, 17, a1, a2, a3, a4 | (a5 << 32), 0, 0); break;
        case 181: r = dispatch(g, 18, a1, a2, a3, a4 | (a5 << 32), 0, 0); break;
        case 192: r = dispatch(g, 9, a1, a2, a3, a4, (uint64_t)SX(a5), a6 * 4096ULL); break;
        case 195: case 196: case 197: {   /* stat64 / lstat64 / fstat64 */
            r = dispatch(g, nr == 195 ? 4 : nr == 196 ? 6 : 5, a1, (uint64_t)kb, 0, 0, 0, 0);
            if (r == 0) { if (!ok_ptr(g, a2, 96)) { r = -L_EFAULT; break; } st64_zu_32((const uint8_t*)kb, (uint8_t*)a2); }
            break;
        }
        case 99: case 100: case 268: case 269: {   /* statfs / fstatfs / statfs64(pfad, groesse, buf) / fstatfs64(fd, groesse, buf) -- Steam: "statvfs64 failed" */
            int f64 = nr >= 268; uint64_t ub = f64 ? a3 : a2;
            r = dispatch(g, (nr == 99 || nr == 268) ? 137 : 138, a1, (uint64_t)kb, 0, 0, 0, 0);
            if (r != 0) break;
            const uint64_t* q = kb;   /* struct statfs (64 Bit): type, bsize, blocks, bfree, bavail, files, ffree, fsid, namelen, frsize, flags */
            if (f64) {
                if (!ok_ptr(g, ub, 84)) { r = -L_EFAULT; break; }
                uint8_t* o = (uint8_t*)ub; memset(o, 0, 84);
                *(uint32_t*)(o + 0) = (uint32_t)q[0]; *(uint32_t*)(o + 4) = (uint32_t)q[1];
                for (int i = 0; i < 5; i++) *(uint64_t*)(o + 8 + 8 * i) = q[2 + i];
                *(uint64_t*)(o + 48) = q[7]; *(uint32_t*)(o + 56) = (uint32_t)q[8]; *(uint32_t*)(o + 60) = (uint32_t)q[9]; *(uint32_t*)(o + 64) = (uint32_t)q[10];
            } else {
                if (!ok_ptr(g, ub, 64)) { r = -L_EFAULT; break; }
                uint8_t* o = (uint8_t*)ub; memset(o, 0, 64);
                for (int i = 0; i < 7; i++) { uint64_t v = q[i]; *(uint32_t*)(o + 4 * i) = v > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)v; }
                *(uint64_t*)(o + 28) = q[7]; *(uint32_t*)(o + 36) = (uint32_t)q[8]; *(uint32_t*)(o + 40) = (uint32_t)q[9]; *(uint32_t*)(o + 44) = (uint32_t)q[10];
            }
            break;
        }
        case 300: {   /* fstatat64(dirfd, path, buf, flags) */
            r = dispatch(g, 262, (uint64_t)SX(a1), a2, (uint64_t)kb, a4, 0, 0);
            if (r == 0) { if (!ok_ptr(g, a3, 96)) { r = -L_EFAULT; break; } st64_zu_32((const uint8_t*)kb, (uint8_t*)a3); }
            break;
        }
        case 145: case 146: {   /* readv / writev */
            uint64_t n = a3; if (n > 16) n = 16;
            if (!ok_ptr(g, a2, n * 8)) { r = -L_EFAULT; break; }
            for (uint64_t i = 0; i < n; i++) { kb[i * 2] = ((uint32_t*)a2)[i * 2]; kb[i * 2 + 1] = ((uint32_t*)a2)[i * 2 + 1]; }
            r = dispatch(g, nr == 145 ? 19 : 20, a1, (uint64_t)kb, n, 0, 0, 0);
            break;
        }
        case 78: {   /* gettimeofday */
            if (!a1) { r = 0; break; }
            r = dispatch(g, 96, (uint64_t)kb, 0, 0, 0, 0, 0);
            if (r == 0) { if (!ok_ptr(g, a1, 8)) { r = -L_EFAULT; break; } ((uint32_t*)a1)[0] = (uint32_t)kb[0]; ((uint32_t*)a1)[1] = (uint32_t)kb[1]; }
            break;
        }
        case 13: {   /* time */
            r = dispatch(g, 201, 0, 0, 0, 0, 0, 0);
            if (r >= 0 && a1) { if (!ok_ptr(g, a1, 4)) { r = -L_EFAULT; break; } *(uint32_t*)a1 = (uint32_t)r; }
            break;
        }
        case 265: case 266: {   /* clock_gettime / clock_getres */
            r = dispatch(g, nr == 265 ? 228 : 229, a1, (uint64_t)kb, 0, 0, 0, 0);
            if (r == 0 && a2) { if (!ok_ptr(g, a2, 8)) { r = -L_EFAULT; break; } ((uint32_t*)a2)[0] = (uint32_t)kb[0]; ((uint32_t*)a2)[1] = (uint32_t)kb[1]; }
            break;
        }
        case 162: {   /* nanosleep */
            if (!ok_ptr(g, a1, 8)) { r = -L_EFAULT; break; }
            kb[0] = ((uint32_t*)a1)[0]; kb[1] = ((uint32_t*)a1)[1];
            r = dispatch(g, 35, (uint64_t)kb, 0, 0, 0, 0, 0);
            break;
        }
        case 320: {   /* utimensat(dirfd, pfad, timespec32[2], flags) */
            uint64_t t = 0;
            if (a3) {
                if (!ok_ptr(g, a3, 16)) { r = -L_EFAULT; break; }
                for (int i = 0; i < 2; i++) { kb[2 * i] = (uint64_t)(int64_t)((int32_t*)a3)[2 * i]; kb[2 * i + 1] = ((uint32_t*)a3)[2 * i + 1]; }
                t = (uint64_t)kb;
            }
            r = dispatch(g, 280, a1, a2, t, a4, 0, 0);
            break;
        }
        case 267: {   /* clock_nanosleep(Uhr, Flags, timespec32*, Rest*): glibc-usleep auf i386 */
            if (!ok_ptr(g, a3, 8)) { r = -L_EFAULT; break; }
            kb[0] = (uint64_t)(int64_t)((int32_t*)a3)[0]; kb[1] = ((uint32_t*)a3)[1];
            r = dispatch(g, 230, a1, a2, (uint64_t)kb, 0, 0, 0);
            break;
        }
        case 240: {   /* futex(uaddr, op, val, timeout*, uaddr2, val3) */
            uint64_t to = a4; uint32_t op = (uint32_t)a2 & 127;
            if (a4 && (op == 0 || op == 9 || op == 6)) {   /* nur WAIT, WAIT_BITSET, LOCK_PI haben eine Frist; bei REQUEUE/WAKE_OP ist a4 eine Zahl */
                if (!ok_ptr(g, a4, 8)) { r = -L_EFAULT; break; }
                kb[0] = ((uint32_t*)a4)[0]; kb[1] = ((uint32_t*)a4)[1]; to = (uint64_t)kb;
            }
            r = dispatch(g, 202, a1, a2, a3, to, a5, a6);
            break;
        }
        case 76: case 191: {   /* getrlimit / ugetrlimit: unsigned long ist 32 Bit */
            r = dispatch(g, 97, a1, (uint64_t)kb, 0, 0, 0, 0);
            if (r == 0) { if (!ok_ptr(g, a2, 8)) { r = -L_EFAULT; break; } for (int i = 0; i < 2; i++) ((uint32_t*)a2)[i] = kb[i] > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)kb[i]; }
            break;
        }
        case 174: {   /* rt_sigaction: struct sigaction ist 32 Bit (handler, flags, restorer, mask[8]) */
            uint64_t kn[4], ko[4];
            if (a2) { if (!ok_ptr(g, a2, 20)) { r = -L_EFAULT; break; } kn[0] = ((uint32_t*)a2)[0]; kn[1] = ((uint32_t*)a2)[1]; kn[2] = ((uint32_t*)a2)[2]; kn[3] = *(uint64_t*)(a2 + 12); }
            g->kb_lo = (uint64_t)kn < (uint64_t)ko ? (uint64_t)kn : (uint64_t)ko;
            { uint64_t hi1 = (uint64_t)kn + sizeof kn, hi2 = (uint64_t)ko + sizeof ko; g->kb_hi = hi1 > hi2 ? hi1 : hi2; if ((uint64_t)kb < g->kb_lo) g->kb_lo = (uint64_t)kb; if ((uint64_t)kb + sizeof kb > g->kb_hi) g->kb_hi = (uint64_t)kb + sizeof kb; }
            r = dispatch(g, 13, a1, a2 ? (uint64_t)kn : 0, a3 ? (uint64_t)ko : 0, a4, 0, 0);
            if (r == 0 && a3) { if (!ok_ptr(g, a3, 20)) { r = -L_EFAULT; } else { ((uint32_t*)a3)[0] = (uint32_t)ko[0]; ((uint32_t*)a3)[1] = (uint32_t)ko[1]; ((uint32_t*)a3)[2] = (uint32_t)ko[2]; *(uint64_t*)(a3 + 12) = ko[3]; } }
            break;
        }
        case 243: {   /* set_thread_area(user_desc*) */
            struct task* t = task_current();
            if (!t || !ok_ptr(g, a1, 16)) { r = -L_EFAULT; break; }
            uint32_t* u = (uint32_t*)a1; int idx = (int)u[0];
            if (idx == -1) idx = 9; if (idx < 9 || idx > 11) { r = -L_EINVAL; break; }
            uint32_t base = u[1], lim = u[2], fl = u[3];
            uint64_t d = (lim & 0xFFFFULL) | ((uint64_t)(base & 0xFFFFFF) << 16) | (0xF2ULL << 40) | ((uint64_t)((lim >> 16) & 0xF) << 48)
                       | ((uint64_t)((fl & 1) ? 0x4 : 0) << 52) | ((uint64_t)((fl & 0x10) ? 0x8 : 0) << 52) | ((uint64_t)(base >> 24) << 56);
            if (fl & 0x20) d &= ~(1ULL << 47);   /* seg_not_present */
            t->tls32_desc[idx - 9] = d;
            t->tls32_gs = (uint16_t)(idx * 8 + 3);
            { extern void gdt_tls32_laden(int, const uint64_t*); extern int smp_eigener_kern_index(void); gdt_tls32_laden(smp_eigener_kern_index(), t->tls32_desc); }
            u[0] = (uint32_t)idx; r = 0; break;
        }
        /* System V (Semaphoren, gemeinsamer Speicher): Sammelaufruf ipc(117) und die Einzelaufrufe ab Linux 5.1 */
        case 393: r = dispatch(g, 64, SX(a1), SX(a2), SX(a3), 0, 0, 0); break;               /* semget */
        case 394: r = dispatch(g, 66, SX(a1), SX(a2), SX(a3), a4, 0, 0); break;              /* semctl (arg als Wert) */
        case 395: r = dispatch(g, 29, SX(a1), a2, SX(a3), 0, 0, 0); break;                   /* shmget */
        case 397: r = dispatch(g, 30, SX(a1), a2, SX(a3), 0, 0, 0); break;                   /* shmat */
        case 398: r = dispatch(g, 67, a1, 0, 0, 0, 0, 0); break;                             /* shmdt */
        case 396: case 117: {
            uint32_t call = nr == 396 ? 24 : (uint32_t)(a1 & 0xFFFF);
            uint64_t first = nr == 396 ? a1 : a2, second = nr == 396 ? a2 : a3, third = a4, ptr = nr == 396 ? a3 : a5, fifth = a6;
            switch (call) {
                case 1: r = dispatch(g, 65, SX(first), ptr, second, 0, 0, 0); break;                          /* SEMOP */
                case 2: r = dispatch(g, 64, SX(first), SX(second), SX(third), 0, 0, 0); break;                 /* SEMGET */
                case 3: {                                                                                      /* SEMCTL: ptr zeigt auf union semun */
                    uint64_t arg = 0; if (ptr) { uint32_t v; if (!ok_ptr(g, ptr, 4)) { r = -L_EFAULT; break; } v = *(uint32_t*)ptr; arg = v; }
                    r = dispatch(g, 66, SX(first), SX(second), SX(third), arg, 0, 0); break; }
                case 4: {                                                                                      /* SEMTIMEDOP (timespec 32 Bit) */
                    if (fifth) { if (!ok_ptr(g, fifth, 8)) { r = -L_EFAULT; break; } kb[0] = *(uint32_t*)fifth; kb[1] = *(uint32_t*)(fifth + 4); r = dispatch(g, 220, SX(first), ptr, second, (uint64_t)kb, 0, 0); }
                    else r = dispatch(g, 65, SX(first), ptr, second, 0, 0, 0);
                    break; }
                case 21: {                                                                                     /* SHMAT: Adresse nach *third */
                    int64_t a = dispatch(g, 30, SX(first), ptr, SX(second), 0, 0, 0);
                    if (a < 0) { r = a; break; }
                    if (!ok_ptr(g, third, 4)) { r = -L_EFAULT; break; }
                    *(uint32_t*)third = (uint32_t)a; r = 0; break; }
                case 22: r = dispatch(g, 67, ptr, 0, 0, 0, 0, 0); break;                                       /* SHMDT */
                case 23: r = dispatch(g, 29, SX(first), second, SX(third), 0, 0, 0); break;                    /* SHMGET */
                case 24: {                                                                                     /* SHMCTL: shmid64_ds 32 Bit (84 Byte) */
                    int cmd = (int)(second & ~0x100u);
                    if (cmd == 2 || cmd == 13) {
                        if (!ok_ptr(g, ptr, 84)) { r = -L_EFAULT; break; }
                        memset(kb, 0, 112);
                        r = dispatch(g, 31, SX(first), (uint64_t)cmd, (uint64_t)kb, 0, 0, 0);
                        if (r >= 0) { memset((void*)ptr, 0, 84); *(uint32_t*)(ptr + 36) = (uint32_t)kb[6]; }
                    } else r = dispatch(g, 31, SX(first), (uint64_t)cmd, ptr, 0, 0, 0);
                    break; }
                default: r = -L_ENOSYS; break;
            }
            break; }
        default:
            if (linux_seriell_spiegeln) { serial_debug_print("[linux32] nicht umgesetzt: "); hex64(nr); serial_debug_putc('\n'); }
            r = -L_ENOSYS; break;
    }
#undef SX
    g->kb_lo = g->kb_hi = 0;
    return r;
}

void linux_syscall32(struct interrupt_frame* f) {
    struct task* t = task_current();
    if (!t || !t->linux_proz) { f->rax = (uint32_t)-L_ENOSYS; return; }
    struct la_proz* g = t->linux_proz;
    kernel_lock();
    cur_frame = f;
    uint32_t nr = (uint32_t)f->rax;
    if (linux_seriell_spiegeln >= 3) { serial_debug_print("[E32 "); hex64(nr); serial_debug_putc(' '); hex64((uint32_t)f->rbx); serial_debug_print("]\n"); }
    int64_t r = sys32(g, nr, (uint32_t)f->rbx, (uint32_t)f->rcx, (uint32_t)f->rdx, (uint32_t)f->rsi, (uint32_t)f->rdi, (uint32_t)f->rbp);
    kernel_unlock();
    if (exec_gemacht) { exec_gemacht = 0; sig_zustellen(g, f, -1, 0); return; }
    f->rax = (uint32_t)r;
    sig_zustellen(g, f, -1, 0);   /* anstehende Signale (32-Bit-Rahmen) */
}

/* 1, wenn im Fenster 'win' ein Linux-Prozess am Terminal haengt. */
int linux_tty_aktiv(int win) {
    for (int i = 0; i < LA_MAXPROZ; i++) { struct la_proz* g = la_alle[i]; if (g && g->aktiv && g->tty_win == win) return 1; }
    return 0;
}

/* Antwort des Terminals (z.B. Cursorposition) an den Prozess im Fenster. */
void linux_tty_antwort(int win, const char* s) {
    for (int i = 0; i < LA_MAXPROZ; i++) {
        struct la_proz* g = la_alle[i];
        if (!g || !g->aktiv || g->tty_win != win) continue;
        for (int q = 0; s[q] && g->flen + 1 < (int)sizeof g->fertig; q++) g->fertig[g->flen++] = s[q];
        task_wecken(g);
        return;
    }
}

/* Taste fuer das Terminal im Shell-Fenster 'win'. 1 = verbraucht. */
int linux_tty_taste(int win, char c, int strg) {
    { extern int windows_tty_taste(int win, char c, int strg); if (windows_tty_taste(win, c, strg)) return 1; }
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < LA_MAXPROZ; i++) {
        struct la_proz* g = la_alle[i];
        if (!g || !g->aktiv || g->tty_win != win) continue;
        if (pass == 0 && !g->liest_tty) continue;
        if (strg && (g->t_lf & 1) && (c == 'c' || c == 'C' || c == 3)) { if (g->t_lf & 8) aus_tty(g, "^C\n", 3); for (int q = 0; q < LA_MAXPROZ; q++) { struct la_proz* o = la_alle[q]; if (o && o->aktiv && o->tty_win == win) { if (o->sa_h[2] > 1) { sig_pend(o, 2); task_wecken(o); } else if (o->sa_h[2] != 1) for (int t = 0; t < o->nthreads; t++) task_kill(o->threads[t]); } } return 1; }
        if (!(g->t_lf & 2)) {   /* nicht kanonisch ("roh"): jedes Zeichen sofort ausliefern */
            char o = c;
            if (!strg) {   /* Pfeile, Pos1/Ende, Einfg/Entf als ESC-Folgen (xterm) */
                const char* es = c == 0x1C ? "\033[A" : c == 0x1D ? "\033[B" : c == 0x1F ? "\033[C" : c == 0x1E ? "\033[D" : c == 0x01 ? "\033[H" : c == 0x02 ? "\033[F" : c == 0x03 ? "\033[2~" : c == 0x7F ? "\033[3~" : 0;
                if (es) { for (int q = 0; es[q] && g->flen + 1 < (int)sizeof g->fertig; q++) g->fertig[g->flen++] = es[q]; task_wecken(g); return 1; }
            }
            if (strg && c >= 'a' && c <= 'z') o = (char)(c - 'a' + 1); else if (strg && c >= 'A' && c <= 'Z') o = (char)(c - 'A' + 1);
            else if (c == '\n' || c == '\r') o = (g->t_if & 0x100) ? '\n' : '\r';
            else if (c == '\b') o = 127;
            if (g->flen + 1 < (int)sizeof g->fertig) g->fertig[g->flen++] = o;
            if (g->t_lf & 8) { if (o == '\n' || o == '\r') aus_tty(g, "\n", 1); else if ((unsigned char)o >= 32 && o != 127) aus_tty(g, &o, 1); }
            task_wecken(g); return 1;
        }
        if (strg && (c == 'd' || c == 'D' || c == 4)) { if (g->zlen == 0) g->eof = 1; else { memcpy(g->fertig + g->flen, g->zeile, (size_t)g->zlen); g->flen += g->zlen; g->zlen = 0; } task_wecken(g); return 1; }
        if (c == '\n' || c == '\r') {
            if (g->t_lf & 8) aus_tty(g, "\n", 1);
            if (g->flen + g->zlen + 1 < (int)sizeof g->fertig) { memcpy(g->fertig + g->flen, g->zeile, (size_t)g->zlen); g->flen += g->zlen; g->fertig[g->flen++] = '\n'; }
            g->zlen = 0; task_wecken(g);
        } else if (c == '\b' || c == 0x7F) {
            if (g->zlen > 0) { g->zlen--; if (g->t_lf & 8) aus_tty(g, "\b", 1); }
        } else if ((unsigned char)c >= 32 && g->zlen < (int)sizeof g->zeile - 1) {
            g->zeile[g->zlen++] = c; if (g->t_lf & 8) aus_tty(g, &c, 1);
        }
        return 1;
    }
    return 0;
}
int linux_tty_laeuft(int win) {
    { extern int windows_tty_laeuft(int win); if (windows_tty_laeuft(win)) return 1; }
    for (int i = 0; i < LA_MAXPROZ; i++) if (la_alle[i] && la_alle[i]->aktiv && la_alle[i]->tty_win == win) return 1;
    return 0;
}
void linux_tty_fenster_zu(int win) {
    { extern void windows_tty_fenster_zu(int win); windows_tty_fenster_zu(win); }
    for (int i = 0; i < LA_MAXPROZ; i++) if (la_alle[i] && la_alle[i]->aktiv && la_alle[i]->tty_win == win) { la_alle[i]->tty_win = -1; for (int t = 0; t < la_alle[i]->nthreads; t++) task_kill(la_alle[i]->threads[t]); }
}

void linux_proz_freigeben(void* p) {
    struct la_proz* g = p;
    if (!g) return;
    if (--g->refs > 0) return;   /* andere Threads leben noch */
    for (int i = 0; i < LA_MAXPROZ; i++) if (la_alle[i] == g) la_alle[i] = 0;
    pinfo_ende(g->pid, 9);   /* nur wirksam, wenn der Prozess nicht schon regulaer beendet wurde (z. B. abgeschossen) */
    if (g->aktiv) {
        g->aktiv = 0;
        int noch = 0;
        for (int i = 0; i < LA_MAXPROZ; i++) if (la_alle[i] && la_alle[i]->aktiv && la_alle[i]->tty_win == g->tty_win) noch = 1;
        if (g->tty_win >= 0 && !noch) shell_linux_prompt(g->tty_win);
    }
    for (int i = 0; i < LA_FDS; i++) if (g->fd[i]) { struct la_fd* f = g->fd[i]; g->fd[i] = 0; fd_los(f); }
    for (int i = 0; i < g->nvma; i++) if (g->vma[i].f) fd_los(g->vma[i].f);
    if (g->lx) lxm_put(g->lx);
    ns_los(g->ns); g->ns = 0;
    kfree(g);
}

/* ───── Lader ───── */

struct eh { uint8_t id[16]; uint16_t typ, masch; uint32_t ver; uint64_t entry, phoff, shoff; uint32_t flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct ph { uint32_t typ, flags; uint64_t off, vaddr, paddr, filesz, memsz, align; };

static int push_str(struct la_proz* g, uint64_t* sp, const char* s) {
    uint64_t l = strlen(s) + 1;
    *sp -= l;
    return poke(g, *sp, s, l) == 0 ? 0 : -1;
}

/* Lesezugriff auf eine Programmdatei: FAT32 (VFS-Handle) oder ext2 (Inode) */
struct rdr { int ext; struct lx* l; uint32_t ino; int h; uint64_t pos; };
static int rdr_open(struct la_proz* g, struct rdr* r, const char* pfad, int ext) {
    r->ext = ext; r->pos = 0; r->h = -1;
    if (ext) {
        struct lx_stat st;
        if (!g->lx || lx_aufloesen(g->lx, LX_ROOT, pfad, 1, &r->ino, 0, 0) < 0 || lx_stat(g->lx, r->ino, &st) < 0 || (st.mode & 0170000) == 040000) return -1;
        r->l = g->lx; return 0;
    }
    r->h = vfs_open(pfad);
    return r->h < 0 ? -1 : 0;
}
static int rdr_read(struct rdr* r, void* buf, size_t n) { if (r->ext) { int64_t k = lx_lesen(r->l, r->ino, r->pos, buf, n); if (k < 0) return (int)k; r->pos += (uint64_t)k; return (int)k; } return vfs_read(r->h, buf, n); }
static void rdr_seek(struct rdr* r, uint64_t off) { if (r->ext) r->pos = off; else vfs_seek(r->h, (int64_t)off, VFS_SEEK_SET); }
static void rdr_close(struct rdr* r) { if (!r->ext) vfs_close(r->h); }


/* Seiten-Cache fuer Nur-Lese-Segmente von Programmen im ext2-Dateisystem (Stand Dez 2026): Chromium/Electron startet mehrere Prozesse aus
 * derselben ~220-MB-Datei; ohne Teilen belegt jeder Prozess den ganzen Programmtext neu. Schluessel: (Dateisystem, Inode, Dateiversatz). */
struct pc_e { struct lx* l; uint32_t ino; uint32_t pad; uint64_t off; uint64_t phys; };
#define PC_N 131072
static struct pc_e* pc_tab;
static uint64_t pc_hash(struct lx* l, uint32_t ino, uint64_t off) { uint64_t h = (uint64_t)(uintptr_t)l * 0x9E3779B97F4A7C15ULL ^ ((uint64_t)ino << 32) ^ (off >> 12) * 0xC2B2AE3D27D4EB4FULL; h ^= h >> 29; return h % PC_N; }
static uint64_t pc_suche(struct lx* l, uint32_t ino, uint64_t off) {
    if (!pc_tab) return 0;
    uint64_t h = pc_hash(l, ino, off);
    for (int k = 0; k < 16; k++) { struct pc_e* e = &pc_tab[(h + k) % PC_N]; if (!e->phys) return 0; if (e->l == l && e->ino == ino && e->off == off) return e->phys; }
    return 0;
}
static void pc_eintragen(struct lx* l, uint32_t ino, uint64_t off, uint64_t phys) {
    if (!pc_tab) { pc_tab = kmalloc(sizeof(struct pc_e) * PC_N); if (!pc_tab) return; memset(pc_tab, 0, sizeof(struct pc_e) * PC_N); }
    uint64_t h = pc_hash(l, ino, off);
    for (int k = 0; k < 16; k++) {
        struct pc_e* e = &pc_tab[(h + k) % PC_N];
        if (!e->phys) { if (!userspace_seite_teilen(phys)) return; e->l = l; e->ino = ino; e->off = off; e->phys = phys; return; }
    }
}
static int laden(struct la_proz* g, struct rdr* fd, struct eh* h, struct ph* phs, uint64_t basis, uint64_t* hoechst_aus, uint64_t* phdr_va_aus) {
    uint64_t hoechst = 0, phdr_va = 0;
    for (int i = 0; i < h->phnum; i++) {
        struct ph* p = &phs[i];
        if (p->typ != 1 || !p->memsz) continue;
        uint64_t va0 = (p->vaddr + basis) & ~(PG - 1), vend = (p->vaddr + basis + p->memsz + PG - 1) & ~(PG - 1);
        if (vend > hoechst) hoechst = vend;
        if (h->phoff >= p->off && h->phoff < p->off + p->filesz) phdr_va = p->vaddr + basis + (h->phoff - p->off);
        uint64_t fl = PAGE_USER | ((p->flags & 2) ? PAGE_WRITABLE : 0) | ((p->flags & 1) ? 0 : PAGE_NX);
        uint64_t d0 = p->vaddr + basis, d1 = d0 + p->filesz;
        for (uint64_t va = va0; va < vend; va += PG) {
            uint64_t von = va > d0 ? va : d0, bis = va + PG < d1 ? va + PG : d1;
            int cachebar = fd->ext && !(p->flags & 2) && von == va && bis == va + PG;   /* volle, nur lesbare Seite aus ext2 */
            uint64_t foff = p->off + (von - d0);
            if (cachebar) {
                uint64_t cp = pc_suche(fd->l, fd->ino, foff);
                if (cp && userspace_seite_teilen(cp)) { la_map(g, va, cp, fl); continue; }
            }
            uint64_t ph = (uint64_t)pmm_alloc_page();
            if (!ph) return -1;
            memset((void*)ph, 0, PG);
            if (la_map(g, va, ph, fl) != 0) { pmm_free_page((void*)ph); return -1; }
            if (von < bis) {
                rdr_seek(fd, p->off + (von - d0));
                if (rdr_read(fd, (void*)(ph + (von - va)), (size_t)(bis - von)) < (int)(bis - von)) { console_printf("linux: Segment unvollstaendig\n"); return -1; }
                if (cachebar) pc_eintragen(fd->l, fd->ino, foff, ph);
            }
        }
    }
    *hoechst_aus = hoechst; *phdr_va_aus = phdr_va;
    return 0;
}

struct la_args { int argc; char* argv[40]; int envc; char* envp[40]; };

/* ───── 32-Bit-Programme (i386, Kompatibilitaetsmodus) ───── */
struct eh32 { uint8_t id[16]; uint16_t typ, masch; uint32_t ver, entry, phoff, shoff, flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct ph32 { uint32_t typ, off, vaddr, paddr, filesz, memsz, flags, align; };
#define L32_PIE      0x56555000ULL
#define L32_INTERP   L32_INTERP_OBEN
#define L32_STACK    l32_oben()

static int rdr_laden32(struct rdr* fd, struct eh* h, struct ph* phs, int* hat_interp, char* interp) {
    struct eh32 e; struct ph32 p32[32];
    rdr_seek(fd, 0);
    if (rdr_read(fd, &e, sizeof e) < (int)sizeof e) return ELF_ERR_TOO_SHORT;
    if (e.id[0] != 0x7F || e.id[1] != 'E' || e.id[2] != 'L' || e.id[3] != 'F' || e.id[4] != 1 || e.id[5] != 1 || e.masch != 3 || (e.typ != 2 && e.typ != 3) || e.phentsize != sizeof(struct ph32) || e.phnum > 32) return ELF_ERR_INVALID;
    rdr_seek(fd, e.phoff);
    if (rdr_read(fd, p32, e.phnum * sizeof(struct ph32)) < (int)(e.phnum * sizeof(struct ph32))) return ELF_ERR_TOO_SHORT;
    memset(h, 0, sizeof *h);
    h->typ = e.typ; h->masch = 62; h->entry = e.entry; h->phoff = e.phoff; h->phentsize = sizeof(struct ph); h->phnum = e.phnum;
    for (int i = 0; i < e.phnum; i++) {
        phs[i].typ = p32[i].typ; phs[i].flags = p32[i].flags; phs[i].off = p32[i].off; phs[i].vaddr = p32[i].vaddr; phs[i].paddr = p32[i].paddr;
        phs[i].filesz = p32[i].filesz; phs[i].memsz = p32[i].memsz; phs[i].align = p32[i].align;
    }
    if (hat_interp) { *hat_interp = 0; interp[0] = 0; }
    for (int i = 0; i < e.phnum && interp; i++) if (phs[i].typ == 3 && phs[i].filesz < 100) {
        rdr_seek(fd, phs[i].off);
        if (rdr_read(fd, interp, (size_t)phs[i].filesz) < (int)phs[i].filesz) return ELF_ERR_TOO_SHORT;
        interp[phs[i].filesz] = 0; *hat_interp = 1;
    }
    return 0;
}

static int la_image32(struct la_proz* g, struct rdr* fd, struct la_args* a, uint64_t* entry_aus, uint64_t* sp_aus) {
    struct eh h; struct ph phs[32]; char interp[100]; int hi = 0;
    int r = rdr_laden32(fd, &h, phs, &hi, interp);
    if (r) { rdr_close(fd); return r; }
    g->ist32 = 1;
    uint64_t basis = h.typ == 3 ? L32_PIE : 0, hoechst = 0, phdr_va = 0, interp_basis = 0, interp_entry = 0;
    if (laden(g, fd, &h, phs, basis, &hoechst, &phdr_va) != 0) { rdr_close(fd); return ELF_ERR_NO_MEMORY; }
    rdr_close(fd);
    g->brk_start = g->brk = g->brk_ende = hoechst;
    g->mmap_next = L32_INTERP;
    g->img_lo = hoechst; for (int i = 0; i < h.phnum; i++) if (phs[i].typ == 1 && phs[i].memsz) { uint64_t v = (phs[i].vaddr + basis) & ~(PG - 1); if (v < g->img_lo) g->img_lo = v; }
    if (hi) {
        char hp[200]; char inrm[300]; int iext = 0; const char* ipf = hp;
        if (g->lx) { norm("/", interp, inrm, sizeof inrm); ns_global(g, inrm, inrm, sizeof inrm); if (!ext_umgehen(inrm)) { iext = 1; ipf = inrm; } }
        if (!iext && host_pfad(g, interp, hp, sizeof hp)) return ELF_ERR_INVALID;
        struct rdr ird; struct rdr* ifd = &ird;
        if (rdr_open(g, ifd, ipf, iext) < 0) { console_printf("linux: Interpreter %s fehlt (32 Bit)\n", interp); return ELF_ERR_NOT_FOUND; }
        struct eh ih; struct ph ips[32];
        if (rdr_laden32(ifd, &ih, ips, 0, 0) != 0 || ih.typ != 3) { rdr_close(ifd); return ELF_ERR_INVALID; }
        uint64_t ih_hoch, ih_phdr;
        interp_basis = L32_INTERP;
        if (laden(g, ifd, &ih, ips, interp_basis, &ih_hoch, &ih_phdr) != 0) { rdr_close(ifd); return ELF_ERR_NO_MEMORY; }
        rdr_close(ifd);
        interp_entry = ih.entry + interp_basis;
        g->mmap_next = L32_INTERP;
    }
    uint64_t top = L32_STACK, stk_seiten = 2048;
    if (vma_add(g, top - stk_seiten * PG, top, PAGE_USER | PAGE_WRITABLE | PAGE_NX, 0, 0) != 0) return ELF_ERR_NO_MEMORY;
    if (seiten_belegen(g, top - 32 * PG, 32 * PG, PAGE_USER | PAGE_WRITABLE | PAGE_NX) != 0) return ELF_ERR_NO_MEMORY;
    uint64_t sp = top - 16;
    uint64_t zuf = sp - 16;
    uint8_t zb[16]; for (int i = 0; i < 16; i++) zb[i] = (uint8_t)(zufall(g) >> 20);
    if (poke(g, zuf, zb, 16) != 0) return ELF_ERR_NO_MEMORY;
    sp = zuf;
    if (push_str(g, &sp, "i686") != 0) return ELF_ERR_NO_MEMORY;
    uint64_t plat = sp;
    if (push_str(g, &sp, g->exe) != 0) return ELF_ERR_NO_MEMORY;
    uint64_t execfn = sp;
    uint32_t envp[40], argv[40];
    for (int i = a->envc - 1; i >= 0; i--) { if (push_str(g, &sp, a->envp[i]) != 0) return ELF_ERR_NO_MEMORY; envp[i] = (uint32_t)sp; }
    for (int i = a->argc - 1; i >= 0; i--) { if (push_str(g, &sp, a->argv[i]) != 0) return ELF_ERR_NO_MEMORY; argv[i] = (uint32_t)sp; }
    sp &= ~15ULL;
    uint32_t aux[] = { 3, (uint32_t)phdr_va, 4, sizeof(struct ph32), 5, h.phnum, 6, PG, 7, (uint32_t)interp_basis, 8, 0, 9, (uint32_t)(h.entry + basis), 11, 1000, 12, 1000, 13, 1000, 14, 1000, 15, (uint32_t)plat, 16, 0, 17, 100, 23, 0, 25, (uint32_t)zuf, 26, 0, 31, (uint32_t)execfn, 0, 0 };
    uint64_t wortzahl = 1 + (uint64_t)a->argc + 1 + (uint64_t)a->envc + 1 + sizeof aux / 4;
    wortzahl = (wortzahl + 3) & ~3ULL;      /* esp beim Start 16-Byte-ausgerichtet */
    sp -= wortzahl * 4;
    uint32_t b[240]; int n = 0;
    b[n++] = (uint32_t)a->argc;
    for (int i = 0; i < a->argc; i++) b[n++] = argv[i];
    b[n++] = 0;
    for (int i = 0; i < a->envc; i++) b[n++] = envp[i];
    b[n++] = 0;
    for (unsigned i = 0; i < sizeof aux / 4; i++) b[n++] = aux[i];
    if (poke(g, sp, b, (uint64_t)n * 4) != 0) return ELF_ERR_NO_MEMORY;
    *entry_aus = interp_entry ? interp_entry : h.entry + basis;
    *sp_aus = sp;
    return 0;
}

/* Baut das Abbild (Segmente, Interpreter, Stack) in g->pml4 (muss ein frischer, leerer Adressraum sein). 0 = ok, sonst ELF_ERR_*. */
static int la_nm(int zeile) { if (la_spur) { char t[40] = "[la_image NO_MEMORY Zeile "; int k = 26; char d[8]; int m = 0; int v = zeile; do { d[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) t[k++] = d[--m]; t[k++] = ']'; t[k++] = '\n'; t[k] = 0; serial_debug_print(t); } return ELF_ERR_NO_MEMORY; }
static int la_image(struct la_proz* g, const char* pfad, struct la_args* a, uint64_t* entry_aus, uint64_t* sp_aus, int ext) {
    struct rdr rd; struct rdr* fd = &rd;
    if (rdr_open(g, fd, pfad, ext) < 0) return ELF_ERR_NOT_FOUND;
    struct eh h;
    if (rdr_read(fd, &h, sizeof h) < (int)sizeof h) { rdr_close(fd); return ELF_ERR_TOO_SHORT; }
    if (h.id[0] == 0x7F && h.id[1] == 'E' && h.id[2] == 'L' && h.id[3] == 'F' && h.id[4] == 1) return la_image32(g, fd, a, entry_aus, sp_aus);   /* 32 Bit */
    if (h.id[0] != 0x7F || h.id[1] != 'E' || h.id[2] != 'L' || h.id[3] != 'F' || h.id[4] != 2 || h.id[5] != 1 || h.masch != 62 || (h.typ != 2 && h.typ != 3) || h.phentsize != sizeof(struct ph) || h.phnum > 32) {
        rdr_close(fd); return ELF_ERR_INVALID;
    }
    struct ph phs[32];
    rdr_seek(fd, h.phoff);
    if (rdr_read(fd, phs, h.phnum * sizeof(struct ph)) < (int)(h.phnum * sizeof(struct ph))) { rdr_close(fd); return ELF_ERR_TOO_SHORT; }
    char interp[100]; interp[0] = 0;
    for (int i = 0; i < h.phnum; i++) if (phs[i].typ == 3 && phs[i].filesz < sizeof interp) {
        rdr_seek(fd, phs[i].off);
        if (rdr_read(fd, interp, (size_t)phs[i].filesz) < (int)phs[i].filesz) { rdr_close(fd); return ELF_ERR_TOO_SHORT; }
        interp[phs[i].filesz] = 0;
    }
    uint64_t basis = (h.typ == 3) ? 0x555555554000ULL : 0, hoechst = 0, phdr_va = 0, interp_basis = 0, interp_entry = 0;
    if (laden(g, fd, &h, phs, basis, &hoechst, &phdr_va) != 0) { rdr_close(fd); return la_nm(4400); }
    rdr_close(fd);
    /* Nicht-PIE-Programme liegen im niedrigen Bereich (ueber der Kernel-Identitaetsabbildung): der Heap kommt weit weg davon */
    g->brk_start = g->brk = g->brk_ende = hoechst < 0x40000000ULL ? 0x20000000000ULL : hoechst;
    g->mmap_next = MMAP_OBEN;
    if (interp[0]) {
        char hp[200]; char inrm[300]; int iext = 0; const char* ipf = hp;
        if (g->lx) { norm("/", interp, inrm, sizeof inrm); ns_global(g, inrm, inrm, sizeof inrm); if (!ext_umgehen(inrm)) { iext = 1; ipf = inrm; } }
        if (!iext && host_pfad(g, interp, hp, sizeof hp)) return ELF_ERR_INVALID;
        struct rdr ird; struct rdr* ifd = &ird;
        if (rdr_open(g, ifd, ipf, iext) < 0) { console_printf("linux: Interpreter %s fehlt (erwartet in %s)\n", interp, iext ? "dem ext2-Image" : hp); return ELF_ERR_NOT_FOUND; }
        struct eh ih; struct ph ips[32];
        if (rdr_read(ifd, &ih, sizeof ih) < (int)sizeof ih || ih.id[0] != 0x7F || ih.masch != 62 || ih.typ != 3 || ih.phnum > 32) { rdr_close(ifd); return ELF_ERR_INVALID; }
        rdr_seek(ifd, ih.phoff);
        rdr_read(ifd, ips, ih.phnum * sizeof(struct ph));
        uint64_t ih_hoch, ih_phdr;
        interp_basis = 0x00007F0000000000ULL;
        if (laden(g, ifd, &ih, ips, interp_basis, &ih_hoch, &ih_phdr) != 0) { rdr_close(ifd); return la_nm(4417); }
        rdr_close(ifd);
        interp_entry = ih.entry + interp_basis;
    }
    /* Stack */
    uint64_t top = USER_STACK_TOP, stk_seiten = 2048;   /* 8 MB, Seiten kommen beim ersten Zugriff; oben 32 Seiten gleich */
    if (vma_add(g, top - stk_seiten * PG, top, PAGE_USER | PAGE_WRITABLE | PAGE_NX, 0, 0) != 0) return la_nm(4423);
    if (seiten_belegen(g, top - 32 * PG, 32 * PG, PAGE_USER | PAGE_WRITABLE | PAGE_NX) != 0) return la_nm(4424);
    uint64_t sp = top - 16;
    uint64_t zuf = sp - 16;
    uint8_t zb[16]; for (int i = 0; i < 16; i++) zb[i] = (uint8_t)(zufall(g) >> 20);
    if (poke(g, zuf, zb, 16) != 0) return la_nm(4428);
    sp = zuf;
    if (push_str(g, &sp, "x86_64") != 0) return la_nm(4430);
    uint64_t plat = sp;
    if (push_str(g, &sp, g->exe) != 0) return la_nm(4432);
    uint64_t execfn = sp;
    uint64_t envp[40], argv[40];
    for (int i = a->envc - 1; i >= 0; i--) { if (push_str(g, &sp, a->envp[i]) != 0) return la_nm(4435); envp[i] = sp; }
    for (int i = a->argc - 1; i >= 0; i--) { if (push_str(g, &sp, a->argv[i]) != 0) return la_nm(4436); argv[i] = sp; }
    sp &= ~15ULL;
    uint64_t aux[] = { 3, phdr_va, 4, sizeof(struct ph), 5, h.phnum, 6, PG, 7, interp_basis, 8, 0, 9, h.entry + basis, 11, 1000, 12, 1000, 13, 1000, 14, 1000, 15, plat, 16, 0, 17, 100, 23, 0, 25, zuf, 26, 0, 31, execfn, 0, 0 };
    uint64_t wortzahl = 1 + (uint64_t)a->argc + 1 + (uint64_t)a->envc + 1 + sizeof aux / 8;
    if (wortzahl & 1) wortzahl++;      /* rsp beim Start 16-Byte-ausgerichtet */
    sp -= wortzahl * 8;
    uint64_t b[120]; int n = 0;
    b[n++] = (uint64_t)a->argc;
    for (int i = 0; i < a->argc; i++) b[n++] = argv[i];
    b[n++] = 0;
    for (int i = 0; i < a->envc; i++) b[n++] = envp[i];
    b[n++] = 0;
    for (unsigned i = 0; i < sizeof aux / 8; i++) b[n++] = aux[i];
    if (poke(g, sp, b, (uint64_t)n * 8) != 0) return la_nm(4449);
    *entry_aus = interp_entry ? interp_entry : h.entry + basis;
    *sp_aus = sp;
    return 0;
}

/* HOME wie in /etc/passwd fuer win95 (vorher "/": Steam legte "//.local" an) */
static const char* const la_env_vorgabe[] = { "PATH=/app:/usr/local/bin:/usr/bin:/bin", "HOME=/home/win95", "TERM=xterm", "LANG=C", "USER=win95", "LOGNAME=win95", "SHELL=/bin/sh", "PWD=/", "XDG_RUNTIME_DIR=/tmp", "WAYLAND_DISPLAY=wayland-0", "DISPLAY=:0", 0 };

int linux_starten(const char* pfad, const char* args, const char* wurzel) {
    int imext = pfad[0] == '/';   /* "/bin/sh": Programm liegt im ext2-Image der Wurzel */
    if (!imext && !vfs_exists(pfad)) { console_printf("linux: Datei nicht gefunden: %s\n", pfad); return ELF_ERR_NOT_FOUND; }
    struct la_proz* g = kmalloc(sizeof *g);
    if (!g) return la_nm(4462);
    memset(g, 0, sizeof *g);
    g->pml4 = userspace_create_address_space();
    if (!g->pml4) { kfree(g); return la_nm(4465); }
    g->zufall = 0x1234567 + (uint64_t)timer_get_ticks();
    g->epoch0 = rtc_epoch() - timer_get_ticks() / 100;
    { struct la_fd* t = fd_neu(FD_TTY); if (!t) goto fehler2; t->refs = 3; g->fd[0] = g->fd[1] = g->fd[2] = t; }
    { const char* w = (wurzel && wurzel[0]) ? wurzel : "\\LINUX"; int k = 0; while (w[k] && k < 99) { g->wurzel[k] = w[k]; k++; } g->wurzel[k] = 0; }
    g->cwd[0] = '/';
    g->t_if = 0x500; g->t_of = 5; g->t_cf = 0xBF; g->t_lf = 0x8A3B; g->t_cc[0] = 3; g->t_cc[1] = 28; g->t_cc[2] = 127; g->t_cc[3] = 21; g->t_cc[4] = 4; g->t_cc[6] = 1;
    g->lx = lxm_hol(g->wurzel);
    if (imext && !g->lx) { console_printf("linux: kein ext2-Image bei %s.000 (fuer %s)\n", g->wurzel, pfad); goto fehler2; }
    /* /app = Ordner des Programms */
    if (imext) {
        int k = 0; while (pfad[k] && k < 150) { g->exe[k] = pfad[k]; k++; } g->exe[k] = 0;
        g->app[0] = 0;
    } else {
        int k = 0, last = -1;
        while (pfad[k] && k < 119) { g->app[k] = pfad[k]; if (pfad[k] == '\\') last = k; k++; }
        g->app[last > 0 ? last : 0] = 0;
        const char* nm = pfad + (last >= 0 ? last + 1 : 0);
        const char* pre = "/app/"; int o = 0;
        while (pre[o]) { g->exe[o] = pre[o]; o++; }
        for (int q = 0; nm[q] && o < 150; q++) g->exe[o++] = nm[q];
        g->exe[o] = 0;
    }
    struct la_args* a = kmalloc(sizeof *a + 600);
    if (!a) goto fehler2;
    {
        char* tmp = (char*)(a + 1);
        int n = 0;
        if (args) { while (args[n] && n < 590) { tmp[n] = args[n]; n++; } }
        tmp[n] = 0;
        a->argc = 0; a->argv[a->argc++] = g->exe;
        /* Zerlegen wie eine Linux-Shell: "..." und '...' halten Leerzeichen zusammen (die Zeichen selbst fallen weg),
         * \ vor einem Zeichen nimmt es woertlich (ausser in '...'). So kommt  sh -c "a b"  als drei Argumente an.
         * Das Ergebnis wird an Ort und Stelle geschrieben (w <= i). */
        for (int i = 0; tmp[i];) {
            while (tmp[i] == ' ' || tmp[i] == '\t') i++;
            if (!tmp[i]) break;
            int w = i;
            char* anfang = &tmp[w];
            char q = 0;
            while (tmp[i]) {
                char c = tmp[i];
                if (q) {
                    if (c == q) { q = 0; i++; continue; }
                    if (c == '\\' && q == '"' && (tmp[i + 1] == '"' || tmp[i + 1] == '\\')) { tmp[w++] = tmp[i + 1]; i += 2; continue; }
                    tmp[w++] = c; i++; continue;
                }
                if (c == ' ' || c == '\t') break;
                if (c == '"' || c == '\'') { q = c; i++; continue; }
                if (c == '\\' && tmp[i + 1]) { tmp[w++] = tmp[i + 1]; i += 2; continue; }
                tmp[w++] = c; i++;
            }
            int ende = tmp[i] ? 1 : 0;
            tmp[w] = 0;
            if (a->argc < 38) a->argv[a->argc++] = anfang;
            if (ende) i++;
        }
        a->envc = 0;
        for (int i = 0; la_env_vorgabe[i]; i++) a->envp[a->envc++] = (char*)la_env_vorgabe[i];
        if (g->lx) ns_ordner(g, "/home/win95");   /* Heimatordner im Linux-Abbild anlegen, falls er fehlt */
    }
    uint64_t entry, sp;
    int fr = la_image(g, pfad, a, &entry, &sp, imext);
    kfree(a);
    if (fr != 0) { if (g->lx) lxm_put(g->lx); userspace_destroy_address_space(g->pml4); for (int i = 0; i < LA_FDS; i++) if (g->fd[i]) { struct la_fd* f = g->fd[i]; for (int k = i; k < LA_FDS; k++) if (g->fd[k] == f) g->fd[k] = 0; kfree(f); } kfree(g); console_printf("linux: Programm liess sich nicht laden (%d)\n", fr); return fr; }

    char name[32]; { const char* nm = pfad; for (const char* q = pfad; *q; q++) if (*q == '\\') nm = q + 1; int k = 0; while (nm[k] && k < 31) { name[k] = nm[k]; k++; } name[k] = 0; }
    g->refs = 1; { int k = 0; while (pfad[k] && k < 199) { g->hexe[k] = pfad[k]; k++; } g->hexe[k] = 0; }
    shell_open();   /* kein Befehlsfenster offen (z. B. Start per Doppelklick im Explorer)? Eines oeffnen, sonst laeuft das Programm unsichtbar */
    g->tty_win = shell_fenster_id();
    g->aktiv = 1;
    { int z = -1; for (int i = 0; i < LA_MAXPROZ; i++) if (!la_alle[i]) { z = i; break; } if (z < 0) { g->tty_win = -1; } else la_alle[z] = g; }
    int id = elf_task_starten(name, pfad, entry, sp, g->pml4, g);
    if (id < 0) { for (int i = 0; i < LA_MAXPROZ; i++) if (la_alle[i] == g) la_alle[i] = 0; if (g->lx) lxm_put(g->lx); kfree(g); return id; }   /* elf_task_starten hat den Adressraum schon freigegeben */
    g->task_id = id; g->threads[0] = id; g->nthreads = 1; g->fkind = 0; g->pid = 100 + id;
    pinfo_neu(g->pid, 0);
    return id;
fehler2:
    if (g->lx) lxm_put(g->lx);
    userspace_destroy_address_space(g->pml4);
    kfree(g);
    return la_nm(4546);
}

/* ───── fork ───── */
extern struct interrupt_frame* elf_start_regs;
static int64_t l_fork(struct la_proz* g, uint64_t flags, uint64_t stack, uint64_t ptid, uint64_t ctid) {
    struct la_proz* c = kmalloc(sizeof *c);
    struct interrupt_frame* rf = kmalloc(sizeof *rf);
    if (!c || !rf) { if (c) kfree(c); if (rf) kfree(rf); serial_debug_print("[linux] fork: kmalloc fehlt\n"); return -L_ENOMEM; }
    uint64_t* npml = userspace_klonen(g->pml4);
    if (!npml) { kfree(c); kfree(rf); serial_debug_print("[linux] fork: Adressraum klonen scheitert, freie Seiten 0x"); serial_debug_put_hex(pmm_free_pages(), 8); serial_debug_putc(10); return -L_ENOMEM; }
    memcpy(c, g, sizeof *c);
    if (c->lx) lxm_ref(c->lx);
    if (c->ns) c->ns->refs++;
    if (flags & CL_NEWNS) { if (ns_neu(c) < 0) { ns_los(c->ns); kfree(c); kfree(rf); userspace_destroy_address_space(npml); return -L_ENOMEM; } }
    c->pml4 = npml; c->fkind = 1; c->refs = 1; c->nthreads = 1; memset(c->clear_tid, 0, sizeof c->clear_tid); c->aktiv = 1; c->liest_tty = 0;
    for (int i = 0; i < LA_FDS; i++) if (c->fd[i]) c->fd[i]->refs++;
    for (int i = 0; i < c->nvma; i++) if (c->vma[i].f) c->vma[i].f->refs++;
    *rf = *cur_frame;
    rf->rax = 0; rf->rip = cur_frame->rip + (g->ist32 ? 0 : 2); rf->rcx = rf->rip; rf->r11 = rf->rflags; rf->cs = g->ist32 ? 0x3B : 0x1B; rf->ss = g->ist32 ? 0x43 : 0x23; rf->rflags |= 0x202;
    if (stack) rf->rsp = stack;
    elf_start_fs = task_current()->fs_base;
    if (g->ist32) { extern uint64_t elf_start_tls32[3]; extern uint16_t elf_start_gs32; extern int elf_start_tls32_ok; struct task* tc = task_current(); for (int q = 0; q < 3; q++) elf_start_tls32[q] = tc->tls32_desc[q]; elf_start_gs32 = tc->tls32_gs; elf_start_tls32_ok = 1; }
    elf_start_regs = rf;
    int id = elf_task_starten("linux-prozess", g->hexe, rf->rip, rf->rsp, npml, c);
    elf_start_fs = 0; elf_start_regs = 0;
    if (id < 0) {
        for (int i = 0; i < LA_FDS; i++) if (c->fd[i]) c->fd[i]->refs--;
        for (int i = 0; i < c->nvma; i++) if (c->vma[i].f) c->vma[i].f->refs--;
        if (c->lx) lxm_put(c->lx);
        ns_los(c->ns);
        kfree(c); kfree(rf);   /* elf_task_starten gibt den Adressraum bei Fehler frei */
        serial_debug_print("[linux] fork: kein Task frei\n");
        return -L_EAGAIN;
    }
    c->task_id = id; c->threads[0] = id; c->pid = 100 + id;
    c->sigblk[id] = g->sigblk[task_current_id()]; c->pend = 0; c->alarm_ende = 0;
    for (int i = 0; i < LA_MAXPROZ; i++) if (!la_alle[i]) { la_alle[i] = c; break; }
    pinfo_neu(c->pid, g->pid);
    if ((flags & 0x100000) && ok_ptr(g, ptid, 4)) *(uint32_t*)ptid = (uint32_t)c->pid;
    if ((flags & 0x1000000) && ok_ptr(c, ctid, 4)) { uint32_t v = (uint32_t)c->pid; poke(c, ctid, &v, 4); }
    return c->pid;
}

/* ───── execve ───── */
static int64_t l_execve(struct la_proz* g, uint64_t pfadp, uint64_t argvp, uint64_t envpp) {
    char gast[300];
    if (ok_str(g, pfadp, gast, sizeof gast) < 0) return -L_EFAULT;
    {   /* /proc/self/exe (Chromium startet seine Hilfsprozesse so) -> eigenes Programm */
        char kn[64]; if (virt_kanon(g, gast, kn, sizeof kn) && !strcmp(kn, "/proc/@/exe") && g->exe[0]) { int zi = 0; while (g->exe[zi] && zi < (int)sizeof gast - 1) { gast[zi] = g->exe[zi]; zi++; } gast[zi] = 0; }
    }
    /* Argumente und Umgebung in den Kernel kopieren */
    struct la_args* a = kmalloc(sizeof *a + 32768);
    if (!a) return -L_ENOMEM;
    char* ar = (char*)(a + 1); int an = 0, max = 32768;
    a->argc = a->envc = 0;
    for (int pass = 0; pass < 2; pass++) {
        uint64_t vp = pass ? envpp : argvp;
        for (int i = 0; vp && i < 38; i++) {
            if (!ok_ptr(g, vp + i * 8, 8)) { kfree(a); return -L_EFAULT; }
            uint64_t sp = *(uint64_t*)(vp + i * 8);
            if (!sp) break;
            int l = ok_str(g, sp, ar + an, max - an);
            if (l < 0) { kfree(a); return -L_EFAULT; }
            if (pass) a->envp[a->envc++] = ar + an; else a->argv[a->argc++] = ar + an;
            an += l + 1;
        }
    }
    char hp[200]; struct vfs_dirent e;
    char skript[200]; skript[0] = 0;
    char raw[512], nrm[300]; int ex = 0;
    char kopf[128]; int n = 0;
    if (g->lx) { int z = ext_ziel(g, -100, gast, raw, nrm); if (z < 0) { kfree(a); return z; } ex = z; }
    if (ex) { int r = ext_kopf(g, raw, kopf, &n); if (r < 0) { kfree(a); return r; } }
    else {
        if (host_pfad(g, gast, hp, sizeof hp) || vfs_stat(hp, &e) != 0 || (e.attributes & 0x10)) { kfree(a); return -L_ENOENT; }
        if (!elf_pfad_erlaubt(task_current_id(), hp)) { kfree(a); return -L_EACCES; }
    }
    {   /* #!-Skript */
        if (!ex) { int fd = vfs_open(hp); if (fd >= 0) { n = vfs_read(fd, kopf, 127); vfs_close(fd); } }
        if (n > 2 && kopf[0] == '#' && kopf[1] == '!') {
            kopf[n] = 0;
            int i = 2; while (kopf[i] == ' ') i++;
            char* ip = kopf + i;
            while (kopf[i] && kopf[i] != ' ' && kopf[i] != '\n' && kopf[i] != '\r') i++;
            char* opt = 0;
            if (kopf[i] == ' ') { kopf[i++] = 0; while (kopf[i] == ' ') i++; if (kopf[i] && kopf[i] != '\n' && kopf[i] != '\r') { opt = kopf + i; while (kopf[i] && kopf[i] != '\n' && kopf[i] != '\r') i++; } }
            kopf[i] = 0;
            if (an + 400 > max) { kfree(a); return -L_ENOMEM; }
            char* gp = ar + an; int l = (int)strlen(ip); memcpy(gp, ip, (size_t)l + 1); an += l + 1;
            char* op = 0; if (opt) { op = ar + an; l = (int)strlen(opt); memcpy(op, opt, (size_t)l + 1); an += l + 1; }
            char* sp2 = ar + an; l = (int)strlen(gast); memcpy(sp2, gast, (size_t)l + 1); an += l + 1;
            char* neu[40]; int nn = 0;
            neu[nn++] = gp; if (op) neu[nn++] = op; neu[nn++] = sp2;
            for (int k = 1; k < a->argc && nn < 38; k++) neu[nn++] = a->argv[k];
            for (int k = 0; k < nn; k++) a->argv[k] = neu[k];
            a->argc = nn;
            ex = 0;
            if (g->lx) { int z = ext_ziel(g, -100, gp, raw, nrm); if (z < 0) { kfree(a); return z; } ex = z; }
            if (ex) { int r = ext_kopf(g, raw, kopf, &n); if (r < 0) { kfree(a); return r; } }
            else if (host_pfad(g, gp, hp, sizeof hp) || vfs_stat(hp, &e) != 0) { kfree(a); return -L_ENOENT; }
            int k = 0; while (gp[k] && k < 199) { skript[k] = gp[k]; k++; } skript[k] = 0;
        }
    }
    char alt_exe[160]; strcpy(alt_exe, g->exe);
    { char nn[300]; norm(g->cwd, skript[0] ? skript : gast, nn, sizeof nn); int k = 0; while (nn[k] && k < 159) { g->exe[k] = nn[k]; k++; } g->exe[k] = 0; }
    uint64_t* alt = g->pml4;
    uint64_t* neu = userspace_create_address_space();
    if (!neu) { kfree(a); strcpy(g->exe, alt_exe); return -L_ENOMEM; }
    g->pml4 = neu;
    int schon = 0;
    if (g->fkind && g->nthreads == 1) {   /* frischer Fork-Zweig: alten (kopierten) Adressraum sofort abgeben, bevor das neue Abbild Speicher braucht */
        struct task* me0 = task_current();
        me0->cr3 = (uint64_t)neu;
        __asm__ volatile("mov %0, %%cr3" : : "r"((uint64_t)neu) : "memory");
        int benutzt0 = 0;
        for (int i = 0; i < TASK_MAX; i++) { struct task* t = task_get_by_index(i); if (t && t != me0 && t->state != TASK_STATE_FREE && t->cr3 == (uint64_t)alt) benutzt0 = 1; }
        if (!benutzt0) userspace_destroy_address_space(alt);
        schon = 1;
    }
    uint64_t entry, sp;
    struct la_vma* vsave = kmalloc(sizeof g->vma); int vn = g->nvma;
    if (!vsave) { g->pml4 = alt; userspace_destroy_address_space(neu); kfree(a); strcpy(g->exe, alt_exe); return -L_ENOMEM; }
    memcpy(vsave, g->vma, sizeof g->vma); g->nvma = 0;
    uint8_t alt32 = g->ist32; g->ist32 = 0;
    int fr = la_image(g, ex ? raw : hp, a, &entry, &sp, ex);
    kfree(a);
    if (fr != 0 && schon) { for (int i = 0; i < g->nvma; i++) if (g->vma[i].f) fd_los(g->vma[i].f); g->nvma = 0; for (int i = 0; i < vn; i++) if (vsave[i].f) fd_los(vsave[i].f); kfree(vsave); g->fkind = 0; ende(g, 127); return 0; }   /* kein Zurueck: Prozess endet wie nach fehlgeschlagenem exec (Code 127) */
    if (fr != 0) { g->ist32 = alt32; for (int i = 0; i < g->nvma; i++) if (g->vma[i].f) fd_los(g->vma[i].f); memcpy(g->vma, vsave, sizeof g->vma); g->nvma = vn; kfree(vsave); g->pml4 = alt; userspace_destroy_address_space(neu); strcpy(g->exe, alt_exe); return fr == ELF_ERR_NOT_FOUND ? -L_ENOENT : fr == ELF_ERR_NO_MEMORY ? -12 : fr == ELF_ERR_LOAD ? -14 : -8; }   /* ENOEXEC; Speichermangel -> ENOMEM, Ladefehler -> EFAULT (Diagnose in der Spur) */
    for (int i = 0; i < vn; i++) if (vsave[i].f) fd_los(vsave[i].f);
    kfree(vsave);
    /* ab hier gibt es kein Zurueck */
    { int ich = task_current_id(); for (int i = 0; i < g->nthreads; i++) if (g->threads[i] != ich) task_kill(g->threads[i]); g->nthreads = 1; g->threads[0] = ich; }
    for (int i = 0; i < LA_FDS; i++) if (g->fd[i] && g->cloexec[i]) { struct la_fd* f = g->fd[i]; g->fd[i] = 0; g->cloexec[i] = 0; fd_los(f); }
    for (int i = 1; i <= 64; i++) if (g->sa_h[i] > 1) { g->sa_h[i] = 0; g->sa_fl[i] = 0; }
    g->pend = 0; g->alt_size = 0; g->alarm_ende = 0;
    struct task* me = task_current();
    me->cr3 = (uint64_t)neu;
    me->fs_base = 0;
    g->clear_tid[task_current_id()] = 0;
    __asm__ volatile("mov %0, %%cr3" : : "r"((uint64_t)neu) : "memory");
    __asm__ volatile("wrmsr" : : "c"(0xC0000100u), "a"(0), "d"(0));
    {   /* alten Adressraum freigeben, wenn ihn kein (toter) Thread mehr haelt */
        int benutzt = 0;
        for (int i = 0; i < TASK_MAX; i++) { struct task* t = task_get_by_index(i); if (t && t != me && t->state != TASK_STATE_FREE && t->cr3 == (uint64_t)alt) benutzt = 1; }
        if (!benutzt && !schon) userspace_destroy_address_space(alt);
    }
    g->fkind = 0;
    me->ist32 = g->ist32; memset(me->tls32_desc, 0, sizeof me->tls32_desc); me->tls32_gs = 0;
    { extern void gdt_tls32_laden(int, const uint64_t*); extern int smp_eigener_kern_index(void); gdt_tls32_laden(smp_eigener_kern_index(), me->tls32_desc); }
    cur_frame->cs = g->ist32 ? 0x3B : 0x1B; cur_frame->ss = g->ist32 ? 0x43 : 0x23;
    if (g->ist32) __asm__ volatile("mov $0x43, %%ax\n mov %%ax, %%ds\n mov %%ax, %%es\n mov %%ax, %%fs\n mov %%ax, %%gs" : : : "ax");
    else __asm__ volatile("mov $0x23, %%ax\n mov %%ax, %%ds\n mov %%ax, %%es\n mov %%ax, %%fs\n mov %%ax, %%gs" : : : "ax");
    cur_frame->rip = entry; cur_frame->rsp = sp; cur_frame->rflags = 0x202;
    cur_frame->rax = cur_frame->rbx = cur_frame->rcx = cur_frame->rdx = cur_frame->rsi = cur_frame->rdi = cur_frame->rbp = 0;
    cur_frame->r8 = cur_frame->r9 = cur_frame->r10 = cur_frame->r11 = cur_frame->r12 = cur_frame->r13 = cur_frame->r14 = cur_frame->r15 = 0;
    exec_gemacht = 1;
    return 0;
}
