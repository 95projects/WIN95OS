/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WINDOWS_ABI_H
#define WINDOWS_ABI_H

/* Windows-Laufzeit ("Emulator", Stufe 1 — siehe WINDOWS_STATUS.md)
 *
 * Windows-x64-Programme (PE32+) laufen NATIV in Ring 3 (keine Befehlsemulation). Jede importierte Funktion
 * (kernel32, ntdll, msvcrt, ...) zeigt auf einen kleinen Stub im Programm:   mov eax, <Nr>  /  syscall  /  ret
 * "syscall" ist nicht freigeschaltet und loest #UD aus; windows_syscall_emulieren() (idt.c) uebersetzt das in einen Aufruf
 * der Kern-Funktion Nr (Aufrufkonvention Windows x64: rcx, rdx, r8, r9, danach Stapel).
 * Der gesamte Zustand liegt in struct w_proz (eigener Adressraum, eigene "C:\"-Welt unter C:\DATEN\<Name>\WINDOWS). */

#include <stdint.h>
#include "idt.h"

/* Handle-Tabelle je Prozess. 96 reichten fuer Chromium/Electron (claude.exe) nicht: viele Ereignisse, Threads,
 * Pipes und Schriftdateien - CreateFileW("nul") fiel dann mit Fehler 4 aus ("Unable to open nul device"). */
#define W_MAXH     1024
#define W_MAXPROZ  32   /* gleichzeitige Windows-Prozesse (war 8 - Chromium: Haupt-, crashpad-, GPU-, Netzwerk-, Speicher-, Audio- und Renderer-Prozesse) */
/* Befehlszeile: bis 8191 Zeichen (Windows erlaubt 32767). Im Programm liegt sie als UNICODE_STRING von
 * RTL_USER_PROCESS_PARAMETERS.CommandLine auf eigenen Seiten hinter dem TEB-Block (l_teb + W_CMD_OFS). */
#define W_CMDLINE_MAX 8192
#define W_MAXVIEW     128   /* Ansichten (MapViewOfFile) je Prozess */
#define W_CMD_OFS     0x4000ULL
#define W_CMD_SEITEN  4

enum { WH_FREI = 0, WH_STDIN, WH_STDOUT, WH_STDERR, WH_DATEI, WH_VERZ, WH_FIND, WH_EREIGNIS, WH_PSEUDO, WH_THREAD, WH_MUTEX, WH_SEM, WH_MAP, WH_TIMER, WH_KEY, WH_PIPE_R, WH_PIPE_W, WH_PROC, WH_SOCK, WH_IOCP, WH_NPIPE, WH_GERAET };
#define W_MAXTHR 128   /* Threads je Windows-Prozess (war 64; Chromium-Hauptprozess) */

struct w_h {
    int      typ;
    int      fd;             /* vfs-Handle (Datei) oder Verzeichnis-Handle */
    uint32_t zugriff;        /* GENERIC_READ/WRITE-Bits */
    int      angehaengt;
    int      signal;         /* WH_EREIGNIS */
    int      manuell;
    int      zaehler, maximum;   /* Semaphor: Zaehler/Hoechstwert; Mutex: Rekursionstiefe */
    uint32_t besitzer, exitcode;   /* Mutex: Thread-Nr; Thread: Endcode */
    char     pfad[200];      /* Host-Pfad */
    char     muster[64];     /* FindFirstFile: Suchmuster (nur Dateiname) */
    uint64_t iocp, iocp_key; uint32_t iocp_flags;   /* zugeordneter Abschlussport (Handle-Wert, 0 = keiner), Schluessel, Modus */
    int      erben;          /* HANDLE_FLAG_INHERIT: geht bei CreateProcess(bInheritHandles) an das Kind (gleicher Wert) */
    uint32_t rechte;         /* gewaehrte Zugriffsrechte; bisher nur bei Abschnitten (WH_MAP) ausgewertet, 0 = nicht erfasst */
    uint64_t pos;            /* WH_GERAET: Byte-Position; fd = Datentraeger-Nr. (blockdev) */
    uint64_t vol_start;      /* WH_GERAET mit buchst: erster Sektor der Partition */
    uint64_t vol_len;        /* WH_GERAET-Volume: Laenge der Partition in Sektoren */
    int      vol_part;       /* WH_GERAET-Volume: Partitionsnummer (1-basiert); 0 = ganzer Datentraeger (kein Volume) */
    char     buchst;         /* WH_GERAET: Volume mit Laufwerksbuchstabe (\\.\X:), 0 = keiner */
    int      gesperrt;       /* WH_GERAET: FSCTL_LOCK_VOLUME */
    int      loeschen;       /* WH_DATEI: beim Schliessen loeschen (FILE_FLAG_DELETE_ON_CLOSE / FileDispositionInfo) */
};

struct w_thr {
    int      benutzt, task_id, fertig, handle_idx, susp;
    uint64_t teb, stapel_lo, stapel_hi, start, param;
    uint32_t exitcode, tid;
    uint64_t* fls;    /* Fiber-lokaler Speicher dieses Threads (128 Werte), beim ersten Zugriff angelegt */
    uint64_t teb32;   /* 32-Bit-Programme: eigenes TEB32 (FS) je Thread - SEH-Kette fs:[0], Stapelgrenzen, TLS-Feld */
};

#define W_MAXMOD 48
#define W_MAXUNRES 512
struct w_mod {   /* geladenes Modul: Programm (Nr. 0) oder DLL */
    char     name[40];            /* ohne ".dll" */
    char     pfad[260];           /* Windows-Pfad */
    uint64_t basis, groesse, entry;
    uint32_t exp_rva, exp_size, imp_rva, exc_rva, exc_size;
    int      dll, init_fertig, refs, tls_idx;
    uint64_t tls_start, tls_ende, tls_idxptr; uint32_t tls_null;
};

struct w_proz {
    uint64_t* pml4;
    int       task_id, tty_win, aktiv, pid;
    uint64_t  basis, entry, groesse, stapel_unten;
    uint64_t  teb, peb, daten;                    /* Adressen im Programm */
    uint64_t  arena_next;                         /* naechste freie Adresse im Arena-Bereich (Heap/VirtualAlloc) */
    uint64_t  thunk_next, thunk_ende;             /* Code-Stuecke, die der Kern zur Laufzeit erzeugt */
    char      wurzel[110];                        /* Host-Pfad der privaten "C:\" (C:\DATEN\<Name>\WINDOWS) */
    char      cwd[260];                           /* Windows-Pfad */
    char      exe[260];                           /* Windows-Pfad der Programmdatei */
    char      exe_host[200];
    char      temp_win[140];                      /* %TEMP% / GetTempPath als Windows-Pfad (Z:\TEMP\ bzw. Z:\BENUTZER\<Name>\TEMP(B)\) */
    char      name[32];
    char      cmdline[W_CMDLINE_MAX];             /* Befehlszeile (Chromium-Kindprozesse: weit ueber 500 Zeichen) */
    uint32_t  conmode_ein, conmode_aus;
    char      fertig[1024]; int flen, fpos;       /* Tastatur: fertige Zeichen */
    char      zeile[300];   int zlen;
    int       eof, liest_tty, liest_roh;
    uint64_t  tls_belegt;                         /* TlsAlloc-Slots 0..63 */
    uint64_t  fls[128]; uint32_t fls_belegt[4];
    uint64_t  frei_liste[24];                     /* Heap: freie Bloecke je Groessenklasse (16 B ... 128 MB) */
    uint64_t  iob;                                /* FILE-Feld (3 Eintraege) im Programm */
    uint64_t  atexit_fn[64]; int n_atexit;
    int       n_unres; char (*unres)[56];         /* nicht aufgeloeste Importe (Namen) */
    uint64_t  start_ticks, zufall;
    uint64_t  crt_argc, crt_argv, crt_env;
    uint64_t  crt_wargv, crt_wenv;                /* UCRT-Breitzeichen-Fassungen (erst bei Bedarf angelegt) */
    uint32_t  letzter_fehler_dummy;
    int       beendet;
    struct w_h h[W_MAXH];
    uint64_t  chunk_next, chunk_end;              /* Heap: Stueck fuer kleine Bloecke */
    int       haupt_susp;                         /* SuspendThread-Zaehler des Hauptthreads */
    uint64_t  arg32;                              /* 32 Bit: Adresse des ersten Arguments auf dem Programmstapel (laufender Aufruf, fuer variadische Funktionen) */
    struct { uint64_t a, n; } frei_ber[64]; int n_frei_ber;   /* freigegebene grosse Bloecke (Adressraum wiederverwenden, wichtig unter 4 GB) */
    const char* dn[40]; uint64_t da[40]; int ndn; uint64_t dnext;   /* Datenexporte (_fmode, __argc ...) im Datenbereich */
    char      env[1800]; int envlen;              /* Umgebungsblock (a=b\0 ... \0) */
    int       n_api_gesamt;
    uint64_t  ctype_tab, errno_adr, lconv_adr, rand_state, onexit_dummy;
    uint64_t  crtf[16];                           /* fopen-Dateien: FILE-Adresse im Programm -> h-Index in crtf_h */
    int       crtf_h[16];
    struct w_thr thr[W_MAXTHR];
    int       refs, nsusp, pin, hauptkern, alle_tot, main_fertig;
    uint64_t  thread_thunk;
    struct w_mod mod[W_MAXMOD];
    int       nmod, ninit, helfer, ntls;
    int       initliste[W_MAXMOD];
    struct { uint64_t tab, basis, ende; uint32_t n, id; } dyn[128];   /* RtlAddFunctionTable, RtlAddGrowableFunctionTable (id != 0) */
    int       ndyn;
    uint32_t  exit_code; int pt1;                  /* Prozessende: Code, Eintrag in der Prozesstabelle (+1) */
    uint64_t  wsa_mem;                             /* Winsock: kleiner Speicher fuer gethostbyname/inet_ntoa */
    int       pe32;                                /* 32-Bit-Programm (PE32, Kompatibilitaetsmodus, windows32.c) */
    int       abb;                                 /* gemeinsame Programmbild-Seiten (Eintrag +1, windows_abi.c), 0 = keine */
    uint64_t  l_stub, l_teb, l_data, l_stack, l_arena, l_img, teb32;   /* Adressbelegung (x64: oben, PE32: unter 4 GB) */
    void*     gui;                                 /* user32/gdi32-Zustand (windows_gui.c), erst beim ersten Zugriff */
    void*     reg;                                 /* Registry (windows_reg.c), erst beim ersten Zugriff angelegt */
    struct { uint64_t addr, groesse, off; int h, sek; } view[W_MAXVIEW];   /* MapViewOfFile; sek = gemeinsamer Abschnitt + 1 (0 = Kopie einer Datei) */
};

typedef uint64_t (*w_fn)(struct w_proz*, struct interrupt_frame*);
struct w_api { const char* name; w_fn fn; uint32_t datasize; };   /* fn == 0 && datasize > 0: Datenexport (Zeiger auf Speicher) */

/* Aufrufargumente (Windows x64) */
struct pe_coff { uint16_t machine, nsect; uint32_t zeit, symtab, nsym; uint16_t optsize, chars; } __attribute__((packed));
struct pe_dir { uint32_t rva, size; };
struct pe_opt {
    uint16_t magic; uint8_t lmaj, lmin; uint32_t codesize, initsize, uninitsize, entry, codebase;
    uint64_t imagebase; uint32_t sectalign, filealign; uint16_t osmaj, osmin, imaj, imin, smaj, smin; uint32_t win32ver, imagesize, hdrsize, checksum;
    uint16_t subsystem, dllchars; uint64_t stackres, stackcommit, heapres, heapcommit; uint32_t loaderflags, ndirs; struct pe_dir dir[16];
} __attribute__((packed));
struct pe_sect { char name[8]; uint32_t vsize, rva, rawsize, rawptr, reloc, line; uint16_t nreloc, nline; uint32_t chars; } __attribute__((packed));

#define P1 (f->rcx)
#define P2 (f->rdx)
#define P3 (f->r8)
#define P4 (f->r9)
#define P5 (*(uint64_t*)(f->rsp + 0x28))
#define P6 (*(uint64_t*)(f->rsp + 0x30))
#define P7 (*(uint64_t*)(f->rsp + 0x38))
#define P8 (*(uint64_t*)(f->rsp + 0x40))

/* Arena fuer VirtualAlloc/Heap/DLLs (x64): etwa 32 TB. Chromium/Electron reserviert mit PartitionAlloc mehrere 16-GB-
 * Pools (auf 16 GB ausgerichtet) und V8 bis zu 1 TB fuer seine Sandbox; mit den frueheren 16 GB (ab 0x7FF000000000)
 * scheiterte schon die erste Reservierung (claude.exe: Absturz "out of memory", GetLastError 8). */
#define W_ARENA_START 0x0000600000000000ULL
#define W_ARENA_ENDE  0x00007FF400000000ULL

/* Kern der Laufzeit (windows_abi.c) */
int      w_uok(struct w_proz* w, uint64_t p, uint64_t n);
void     w_tty(struct w_proz* w, const char* s, int n);
void     w_ende(struct w_proz* w, int code);
void     w_fehler(struct w_proz* w, uint32_t code);
uint32_t w_fehler_lesen(struct w_proz* w);
uint64_t w_alloc(struct w_proz* w, uint64_t n, int nullen);
void     w_frei(struct w_proz* w, uint64_t p);
uint64_t w_realloc(struct w_proz* w, uint64_t p, uint64_t n, int nullen);
uint64_t w_groesse(struct w_proz* w, uint64_t p);
void     w_cmdline_setzen(struct w_proz* w);                  /* PEB-Befehlszeile aus w->cmdline */
uint64_t w_varreserve(struct w_proz* w, uint64_t n);                 /* Adressbereich aus der Arena (seitenweise, 64-KB-ausgerichtet) */
uint64_t w_varreserve_fest(struct w_proz* w, uint64_t a, uint64_t n);    /* feste Wunschadresse oberhalb des belegten Teils (x64) */
void     w_seiten_frei(struct w_proz* w, uint64_t a, uint64_t n);    /* Seiten zurueckgeben (spaeter genullt neu) */
int      w_echtes_laufwerk(char b);
int      w_dt_bus(int nr);   /* STORAGE_BUS_TYPE des Blockgeraets nr (windows_geraet.c) */
int      w_pfad(struct w_proz* w, const char* win, char* host, int max, char* winvoll);   /* 0 = ok; Host-Pfad, optional normalisierter Windows-Pfad */
int      w_dotnet_gemeinsam(const char* rest);   /* 1 = \Program Files\dotnet (gemeinsame .NET-Laufzeit, nicht je privater Welt) */
int      w_h_neu(struct w_proz* w, int typ);                         /* Index oder -1 */
struct w_h* w_h_hol(struct w_proz* w, uint64_t handle);
/* Echtes Handle auf den eigenen Prozess (DuplicateHandle(GetCurrentProcess()), OpenProcess(eigene PID)): WH_PSEUDO mit
 * fd = W_FD_EIGENER_PROZ. Windows gibt dort ein echtes Handle zurueck, nicht -1 (Chromium prueft das: CHECK). */
#define W_FD_EIGENER_PROZ (-3)
int      w_eigener_proz(struct w_proz* w, uint64_t handle);   /* -1 oder ein solches Handle */
int      w_sa_erben(struct w_proz* w, uint64_t sa);              /* SECURITY_ATTRIBUTES.bInheritHandle (0 ohne sa) */
struct w_proz* w_proz_von_handle(struct w_proz* w, uint64_t h);   /* Prozess hinter einem Prozess-Handle (auch -1), 0 = keiner */
int      w_handle_uebertragen(struct w_proz* von, int k, struct w_proz* nach, int z);   /* 0 = ok, -1 = Art nicht uebertragbar */
/* Ereignisse liegen in einer prozessuebergreifenden Tabelle (windows_thr.c), das Handle haelt nur die Nummer (zaehler):
 * so teilen sich vererbte, kopierte (DuplicateHandle) und benannte Handles ein Ereignis wie unter Windows */
int      w_ev_signal(struct w_h* h);
void     w_ev_setzen(struct w_h* h, int an);
void     w_ev_dup(struct w_h* h);
void     w_ev_los(struct w_h* h);
int      w_npipe_name(struct w_h* h, char* out, int max);
/* Gemeinsame Abschnitte (CreateFileMapping ohne Datei): WH_MAP mit besitzer = Abschnitt + 1 (windows_k32b.c) */
void     w_sek_dup(struct w_h* h);
void     w_sek_los(struct w_h* h);
void     w_sek_prozessende(struct w_proz* w);                       /* Ansichten des Prozesses loesen */
int      w_view_finden(struct w_proz* w, uint64_t a);              /* Ansicht, in der a liegt, oder -1 */        /* Name einer benannten Pipe ("name" aus \\.\pipe\name) */
uint64_t w_eigener_proz_handle(struct w_proz* w);           /* neues solches Handle, 0 bei voller Tabelle */
uint64_t w_h_wert(int idx);
uint64_t w_thunk_liste(struct w_proz* w, const uint64_t* fns, int n, int mit_abbruch, int exit_code_modus, int code);
int      w_tty_lesen(struct w_proz* w, char* out, int max, int roh);  /* blockiert; Zeichenzahl, 0 = Dateiende */
int      w_tty_bereit(struct w_proz* w);
uint64_t w_filetime_jetzt(void);
uint32_t w_filetime_zu_fat(uint64_t ft);   /* FILETIME -> FAT (Datum << 16 | Zeit), 0 = ausserhalb 1980..2107 */
uint64_t w_handle_filetime(struct w_h* h);   /* Aenderungszeit (FAT) eines Datei-/Ordner-Handles, windows_k32.c */
int      w_str(struct w_proz* w, uint64_t p, char* out, int max);      /* Zeichenkette aus dem Programm sicher kopieren (Laenge, -1 = ungueltig) */
int      w_wstr(struct w_proz* w, uint64_t p, char* out, int max);     /* dasselbe fuer UTF-16 */
uint32_t w_datei_rechte(uint32_t zugriff);   /* GrantedAccess einer Datei aus dwDesiredAccess */
int      w_datei_oeffnen(struct w_proz* w, const char* winpfad, uint32_t zugriff, uint32_t dispo, uint32_t* fehler);   /* Handle-Index oder -1 */
int      w_datei_schliessen(struct w_proz* w, int idx);
uint64_t w_ticks_ms(void);
int      w_sock_ereignisse(struct w_proz* w);                         /* WSAEventSelect-Bedingungen pruefen (windows_sock.c) */
void     w_ereignis_setzen(struct w_proz* w, uint64_t handle);       /* Ereignis-Handle signalisieren (z. B. OVERLAPPED.hEvent) */
/* msvcrt-FILE: x64 48 Byte, 32 Bit 32 Byte; Zurueckstellpuffer (ungetc) im ungenutzten Feld _tmpfname */
#define W_IOB_GR(w) ((w)->pe32 ? 0x20u : 0x30u)
#define W_IOB_PB(w) ((w)->pe32 ? 0x1Cu : 0x28u)
uint64_t w_api_adresse(struct w_proz* w, const char* name);          /* Stub-Adresse einer Kern-Funktion (GetProcAddress), 0 = unbekannt */
int      w_w2a(const uint16_t* w16, int n, char* out, int max);      /* UTF-16 -> Zeichen (Latin-1/ASCII) ; n = -1: bis 0 ; liefert Laenge ohne 0 */
int      w_a2w(const char* a, int n, uint16_t* out, int max);

uint64_t w_teb_aktuell(void);                 /* TEB des laufenden Threads */
uint32_t w_tid_aktuell(void);
void     w_alle_threads_toeten(struct w_proz* w);
void     w_thread_tor(struct w_proz* w);       /* angehaltene Threads: hier warten */
int      w_warten(struct w_proz* w, const void* kanal, uint64_t ms_rest);   /* 1 = geweckt, 0 = Zeit abgelaufen */
void     w_wecken(struct w_proz* w);
void     windows_task_frei(void* p, int task_id);
int      w_seite_abbilden(struct w_proz* w, uint64_t va);
void     w_ende_thread(struct w_proz* w, uint32_t code);

/* Adressraum-Zugriff und Tabellen (windows_abi.c) fuer das Modulsystem (windows_mod.c) */
uint8_t* w_wp(struct w_proz* w, uint64_t va);
int      w_wpoke(struct w_proz* w, uint64_t va, const void* d, uint64_t n);
int      w_wpeek(struct w_proz* w, uint64_t va, void* d, uint64_t n);
int      w_abb_privat(struct w_proz* w, uint64_t va);   /* geteilte Bildseite vor dem Schreiben durch eine eigene Kopie ersetzen */
void     w_abb_los(struct w_proz* w);
int      w_wmap_neu(struct w_proz* w, uint64_t va, uint64_t flags);
void     w_em(uint8_t** p, const void* d, int n);
const struct w_api* w_api_nr(int i);
int      w_api_gesamt(void);
int      w_api_suche(const char* name);
int      w_gleich_i(const char* a, const char* b);
void     w_kopie(char* d, int max, const char* s);
extern uint8_t* w_stub_puffer;                 /* waehrend des Ladens: Stub-Seite im Kern (sonst 0 -> direkt ins Programm schreiben) */
uint64_t w_thunk_platz(struct w_proz* w, uint64_t n);

/* Module (windows_mod.c) */
int      w_mod_registrieren(struct w_proz* w, const char* name, const char* pfad, uint64_t basis, uint64_t groesse, const uint8_t* kopf, int ist_dll);
void     w_mod_importe(struct w_proz* w, int mi, int tiefe);
int      w_sysdll_w(struct w_proz* w, const char* name);   /* wie w_sysdll, aber 0 fuer opengl32, wenn eine echte Datei vorliegt */
int      w_mod_dll_beschaffen(struct w_proz* w, const char* name, int tiefe);   /* Modul-Nr. oder -1 */
int      w_mod_nach_name(struct w_proz* w, const char* name);
int      w_mod_nach_basis(struct w_proz* w, uint64_t basis);
uint64_t w_mod_export(struct w_proz* w, int mi, const char* name, uint32_t ord, int tiefe);
uint64_t w_mod_proc(struct w_proz* w, uint64_t hmod, const char* name, uint32_t ord);  /* GetProcAddress (Programm-Module und Systemnamen) */
uint8_t* w_mod_dllmain_aufrufe(struct w_proz* w, uint8_t* p);                     /* Code fuer alle noch nicht gestarteten DLLs */
uint64_t w_mod_laufzeit_laden(struct w_proz* w, struct interrupt_frame* f, const char* name);   /* LoadLibrary: 0 = Fehler (Fehlercode gesetzt) */
void     w_tls_block_neu(struct w_proz* w, uint64_t teb);
int      w_sysdll(const char* name);

/* Tabellen der Funktionen (je Datei) */
extern const struct w_api w_api_k32[]; extern const int w_api_k32_n;
extern const struct w_api w_api_crt[]; extern const int w_api_crt_n;
extern const struct w_api w_api_thr[]; extern const int w_api_thr_n;
extern const struct w_api w_api_seh[]; extern const int w_api_seh_n;
extern const struct w_api w_api_k2[]; extern const int w_api_k2_n;
extern const struct w_api w_api_k3[]; extern const int w_api_k3_n;
extern const struct w_api w_api_crypt[]; extern const int w_api_crypt_n;
extern const struct w_api w_api_cng[]; extern const int w_api_cng_n;
extern const struct w_api w_api_iocp[]; extern const int w_api_iocp_n;
extern const struct w_api w_api_geraet[]; extern const int w_api_geraet_n; /* windows_geraet.c: Datentraeger, Volumes */
int      w_geraet_oeffnen(struct w_proz* w, const char* n, uint32_t zugriff, uint32_t* err);
uint32_t w_geraet_rw(struct w_proz* w, struct w_h* h, uint64_t puf, uint64_t n, int schreiben, uint64_t* fertig);
int      w_dt_usb_info(int ata_drive, uint16_t* vid, uint16_t* pid, char* ven, char* prod, char* rev);   /* usb_msc.c */     /* windows_iocp.c: Abschlussports */
void w_iocp_melden(struct w_proz* w, uint64_t handle, uint64_t ov, uint32_t bytes, uint32_t status);
void w_iocp_freigeben(struct w_proz* w);
/* benannte Pipes (windows_proc.c) */
int  w_npipe_oeffnen(struct w_proz* w, const char* name, uint32_t zugriff, uint32_t* fehler);   /* CreateFile auf \\.\pipe\...: Handle-Index oder -1 */
uint64_t w_npipe_rw(struct w_proz* w, uint64_t handle, struct w_h* h, uint64_t buf, uint32_t n, uint64_t bytes_aus, uint64_t ov, int schreiben);
void w_npipe_abschliessen(struct w_proz* w);   /* ausstehende OVERLAPPED-Vorgaenge dieses Prozesses abschliessen (im eigenen Adressraum) */   /* windows_crypt.c: CRYPT32-Zertifikate */
extern const struct w_api w_api_reg[]; extern const int w_api_reg_n;
void w_reg_frei(struct w_proz* w);
extern const struct w_api w_api_gui[]; extern const int w_api_gui_n;
extern const struct w_api w_api_gdi[]; extern const int w_api_gdi_n;
void w_gui_frei(struct w_proz* w);
extern const struct w_api w_api_sock[]; extern const int w_api_sock_n;
void w_obj_sock_ref(struct w_h* h); void w_obj_sock_los(struct w_h* h);
extern const struct w_api w_api_proc[]; extern const int w_api_proc_n;
/* Kindprozesse, Pipes (windows_proc.c) */
int  w_strom_schreiben(struct w_proz* w, struct w_h* h, const char* s, int n);
int  w_strom_lesen(struct w_proz* w, struct w_h* h, char* out, int max);
void w_obj_dup(struct w_h* h);
void w_obj_loslassen(struct w_h* h);
int  w_proc_fertig(struct w_h* h);
void w_proz_ende_melden(struct w_proz* w);
uint64_t w_proc_beenden(struct w_proz* w, uint64_t handle, uint32_t code);
void w_alle_wecken(void);
struct w_proz* w_proz_nach_task(int id);
struct w_proz* w_proz_nach_pid(int pid);
void w_tty_roh(struct w_proz* w, const char* s, int n);
void w_tty_err(struct w_proz* w, const char* s, int n);
int  w_blockieren(struct w_proz* w, uint32_t ms, int (*bed)(struct w_proz*, void*), void* arg);
int w_datei_pfad_win(struct w_proz* w, struct w_h* h, char* out, int max);
uint64_t w_helfer_export(struct w_proz* w, const char* name);

/* Anbindung an Kern, Shell, IDT */
int  windows_starten(const char* pfad, const char* args, const char* daten_ordner);
int  windows_syscall_emulieren(struct interrupt_frame* f);
int  windows_seitenfehler(struct interrupt_frame* f, uint64_t cr2);
void windows_proz_freigeben(void* p);
int  windows_tty_taste(int win, char c, int strg);
int  windows_tty_laeuft(int win);
void windows_tty_fenster_zu(int win);
int  windows_ist_pe(const char* pfad);        /* 1 = Datei beginnt mit MZ und hat PE-Kopf */

#endif
