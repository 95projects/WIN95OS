/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: kernel32/ntdll-Funktionen (Stufe 1: Konsolenprogramme). Siehe windows_abi.h. */
#include "windows_abi.h"
#include "task.h"
#include "vfs.h"
#include "blockdev.h"
#include "timer.h"
#include "rtc.h"
#include "console.h"
#include "serial.h"
#include "userspace.h"
#include "pmm.h"
#include "heap.h"
#include "string.h"
#include "smp_lock.h"
#include "rechte.h"

extern uint64_t rtc_epoch(void);
extern int linux_seriell_spiegeln;
extern int w_idx_exitprocess;

#define PG 4096ULL
#define ERR_FILE 2
#define ERR_PATH 3
#define ERR_ACCESS 5
#define ERR_HANDLE 6
#define ERR_NOMEM 8
#define ERR_PARAM 87
#define ERR_BUFFER 122
#define ERR_EXISTS 183
#define ERR_FEXISTS 80
#define ERR_NOMORE 18
#define ERR_PROC 127
#define ERR_MOD 126
#define ERR_ENV 203
#define ERR_NOTEMPTY 145
#define ERR_NOTSUPP 50
#define INVALID_H ((uint64_t)-1)

/* ───── sichere Zeichenketten aus dem Programm ───── */
int w_str(struct w_proz* w, uint64_t p, char* out, int max) {
    for (int i = 0; i < max - 1; i++) {
        if (!w_uok(w, p + (uint64_t)i, 1)) { out[i] = 0; return -1; }
        out[i] = *(const char*)(p + (uint64_t)i);
        if (!out[i]) return i;
    }
    out[max - 1] = 0; return max - 1;
}
int w_wstr(struct w_proz* w, uint64_t p, char* out, int max) {
    int o = 0;
    for (int i = 0; o < max - 1; i++) {
        if (!w_uok(w, p + (uint64_t)i * 2, 2)) { out[o] = 0; return -1; }
        uint16_t c = *(const uint16_t*)(p + (uint64_t)i * 2);
        if (!c) { out[o] = 0; return o; }
        if (c < 256) out[o++] = (char)c;
        else o += w_w2a(&c, 1, out + o, max - o);   /* typografische Ersetzungen wie dort */
    }
    out[max - 1] = 0; return max - 1;
}
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }
static int ist_wide_buf(uint64_t p) { (void)p; return 0; }
static void kop(char* d, int max, const char* s) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int gleich_i(const char* a, const char* b) {
    for (;; a++, b++) { char x = *a, y = *b; if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32; if (x != y) return 0; if (!x) return 1; }
}

/* ───── Einrichtung im laufenden Prozess (erster Aufruf des Start-Codes) ───── */
static void ds(struct w_proz* w, const char* name, uint64_t wert) {
    for (int i = 0; i < w->ndn; i++) if (!strcmp(w->dn[i], name)) *(uint64_t*)w->da[i] = wert;
}
static uint64_t ds_adr(struct w_proz* w, const char* name) {
    for (int i = 0; i < w->ndn; i++) if (!strcmp(w->dn[i], name)) return w->da[i];
    return 0;
}
static uint64_t str_in_prog(struct w_proz* w, const char* s) {
    int n = (int)strlen(s); uint64_t p = w_alloc(w, (uint64_t)n + 1, 0);
    if (p) memcpy((void*)p, s, (size_t)n + 1);
    return p;
}
void w_crt_ctype_init(struct w_proz* w);
void w_init_laufzeit(struct w_proz* w) {
    /* Prozess-/Thread-Kennung im TEB (ClientId) = GetCurrentProcessId/GetCurrentThreadId: Programme lesen sie auch direkt
     * (fs:[0x24] bzw. gs:[0x48]). Vorher stand dort fuer alle Threads 101 -> "bin ich der Hauptthread?" war ueberall wahr. */
    { uint32_t tid = w_tid_aktuell(), pid = (uint32_t)w->pid;
      if (w->pe32) { w_wpoke(w, w->teb32 + 0x20, &pid, 4); w_wpoke(w, w->teb32 + 0x24, &tid, 4); }
      else { uint64_t p64 = pid, t64 = tid; w_wpoke(w, w->teb + 0x40, &p64, 8); w_wpoke(w, w->teb + 0x48, &t64, 8); } }
    w_tls_block_neu(w, w->teb);
    /* stdin/stdout/stderr: liegt das Feld als Datenexport _iob vor (32-Bit-MinGW: stdout = &_iob[1]), ist es genau dieses */
    { uint64_t io = ds_adr(w, "_iob"); w->iob = io ? io : w_alloc(w, 0x30 * 4, 1); }
    if (w->iob) for (int i = 0; i < 3; i++) *(int32_t*)(w->iob + (uint64_t)i * W_IOB_GR(w) + (w->pe32 ? 16 : 28)) = i;   /* _file */
    ds(w, "__mb_cur_max", 1);
    { uint64_t tz = ds_adr(w, "_tzname"); if (tz) { uint64_t s = str_in_prog(w, "UTC"); if (w->pe32) { ((uint32_t*)tz)[0] = (uint32_t)s; ((uint32_t*)tz)[1] = (uint32_t)s; } else { ((uint64_t*)tz)[0] = s; ((uint64_t*)tz)[1] = s; } } }
    /* argc/argv/environ */
    {
        /* Befehlszeile zerlegen (bis W_CMDLINE_MAX Zeichen, 512 Argumente; Puffer auf dem Kern-Heap) */
        int argc = 0; const char* zeile = w->cmdline;
        uint64_t* av = kmalloc(512 * sizeof(uint64_t)); char* tok = kmalloc(W_CMDLINE_MAX);
        for (int i = 0; av && tok && zeile[i] && argc < 511;) {
            while (zeile[i] == ' ') i++;
            if (!zeile[i]) break;
            int tn = 0; int q = 0;
            while (zeile[i] && (q || zeile[i] != ' ')) { if (zeile[i] == '"') { q = !q; i++; continue; } if (tn < W_CMDLINE_MAX - 1) tok[tn++] = zeile[i]; i++; }
            tok[tn] = 0; av[argc++] = str_in_prog(w, tok);
        }
        if (tok) kfree(tok);
        /* Zeigerfelder: x64 8 Byte, 32-Bit-Prozesse (PE32) 4 Byte je Eintrag */
        uint64_t zg = w->pe32 ? 4 : 8;
        uint64_t arr = w_alloc(w, zg * (uint64_t)(argc + 1), 1);
        for (int i = 0; i < argc; i++) { if (w->pe32) ((uint32_t*)arr)[i] = (uint32_t)av[i]; else ((uint64_t*)arr)[i] = av[i]; }
        if (av) kfree(av);
        w->crt_argc = (uint64_t)argc; w->crt_argv = arr;
        int ne = 0; for (int o = 0; w->env[o]; o += (int)strlen(w->env + o) + 1) ne++;
        uint64_t earr = w_alloc(w, zg * (uint64_t)(ne + 1), 1); int k = 0;
        for (int o = 0; w->env[o]; o += (int)strlen(w->env + o) + 1) { uint64_t sp = str_in_prog(w, w->env + o); if (w->pe32) ((uint32_t*)earr)[k++] = (uint32_t)sp; else ((uint64_t*)earr)[k++] = sp; }
        w->crt_env = earr;
        ds(w, "__argc", (uint64_t)argc); ds(w, "__argv", arr); ds(w, "__initenv", earr); ds(w, "_environ", earr);
        ds(w, "_acmdln", str_in_prog(w, w->cmdline)); ds(w, "_pgmptr", str_in_prog(w, w->exe));
    }
    if (ds_adr(w, "__winitenv") || ds_adr(w, "_wenviron")) {   /* wmain-Programme (32-Bit-MinGW) schreiben/lesen die Breitzeichen-Umgebung direkt */
        extern uint64_t w_breit_feld(struct w_proz* w, uint64_t schmal);
        if (!w->crt_wenv) w->crt_wenv = w_breit_feld(w, w->crt_env);
        ds(w, "__winitenv", w->crt_wenv); ds(w, "_wenviron", w->crt_wenv);
    }
    w_crt_ctype_init(w);
}

/* Datenexport, der erst nach dem Start angefordert wird (GetProcAddress): mit den Werten des Starts fuellen */
void w_daten_fuellen(struct w_proz* w, const char* name, uint64_t adr) {
    uint64_t v = 0;
    if (!strcmp(name, "__initenv") || !strcmp(name, "_environ")) v = w->crt_env;
    else if (!strcmp(name, "__argv")) v = w->crt_argv;
    else if (!strcmp(name, "__argc")) v = w->crt_argc;
    else if (!strcmp(name, "__mb_cur_max")) v = 1;
    else if (!strcmp(name, "__winitenv") || !strcmp(name, "_wenviron")) {
        extern uint64_t w_breit_feld(struct w_proz* w, uint64_t schmal);
        if (!w->crt_wenv) w->crt_wenv = w_breit_feld(w, w->crt_env);
        v = w->crt_wenv;
    }
    else if (!strcmp(name, "_acmdln")) v = str_in_prog(w, w->cmdline);
    else if (!strcmp(name, "_wcmdln")) { int l = (int)strlen(w->cmdline); v = w_alloc(w, (uint64_t)(l + 1) * 2, 1); if (v) for (int i = 0; i < l; i++) ((uint16_t*)v)[i] = (uint8_t)w->cmdline[i]; }
    else if (!strcmp(name, "_pgmptr")) v = str_in_prog(w, w->exe);
    *(uint64_t*)adr = v;
}

/* ───── Prozess, Modul ───── */
static uint64_t pseudo_handle(const char* n) {
    char t[64]; const char* b = n; for (const char* q = n; *q; q++) if (*q == '\\' || *q == '/') b = q + 1;
    kop(t, sizeof t, b);
    int k = (int)strlen(t); if (k > 4 && gleich_i(t + k - 4, ".dll")) t[k - 4] = 0;
    uint32_t h = 5381; for (int i = 0; t[i]; i++) { char c = t[i]; if (c >= 'A' && c <= 'Z') c += 32; h = h * 33 + (uint8_t)c; }
    return 0x00007FFE00000000ULL + (uint64_t)((h & 0xFFF) + 1) * 0x100000ULL;
}
static int laufzeit_dll(const char* n) {
    char t[64]; const char* b = n; for (const char* q = n; *q; q++) if (*q == '\\' || *q == '/') b = q + 1;
    kop(t, sizeof t, b);
    return gleich_i(t, "vcruntime140.dll") || gleich_i(t, "vcruntime140_1.dll") || gleich_i(t, "msvcp140.dll") || gleich_i(t, "msvcp140_1.dll") || gleich_i(t, "concrt140.dll") || gleich_i(t, "vcomp140.dll") || !strncmp(b, "msvcr", 5) || !strncmp(b, "MSVCR", 5) || !strncmp(b, "msvcp", 5) || !strncmp(b, "MSVCP", 5) || !strncmp(b, "ucrt", 4);
}
static uint64_t modul_wert(struct w_proz* w, const char* n) {
    if (!n[0]) return w->basis;
    int mi = w_mod_nach_name(w, n);
    if (mi >= 0) return w->mod[mi].basis;
    if (w_sysdll_w(w, n) || laufzeit_dll(n)) return pseudo_handle(n);
    return 0;
}
static uint64_t f_GetModuleHandleA(struct w_proz* w, struct interrupt_frame* f) {
    if (!P1) return w->basis;
    char n[260]; if (w_str(w, P1, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return 0; }
    uint64_t r = modul_wert(w, n); if (!r) w_fehler(w, ERR_MOD); return r;
}
static uint64_t f_GetModuleHandleW(struct w_proz* w, struct interrupt_frame* f) {
    if (!P1) return w->basis;
    char n[260]; if (w_wstr(w, P1, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return 0; }
    uint64_t r = modul_wert(w, n); if (!r) w_fehler(w, ERR_MOD); return r;
}
static uint64_t modhandle_ex(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (flags, name | adresse, *handle) */
    uint64_t r = 0;
    if (P1 & 4) { for (int i = 0; i < w->nmod; i++) if (P2 >= w->mod[i].basis && P2 < w->mod[i].basis + w->mod[i].groesse) r = w->mod[i].basis; if (!r && P2 >= w->basis && P2 < w->basis + w->groesse) r = w->basis; }
    else if (!P2) r = w->basis;
    else { char n[260]; if ((wide ? w_wstr(w, P2, n, sizeof n) : w_str(w, P2, n, sizeof n)) >= 0) r = modul_wert(w, n); }
    if (!r) { w_fehler(w, ERR_MOD); return 0; }
    if (P3 && wl(w, P3, w->pe32 ? 4 : 8)) { if (w->pe32) *(uint32_t*)P3 = (uint32_t)r; else *(uint64_t*)P3 = r; }   /* HMODULE: 4 Byte in 32 Bit */
    return 1;
}
static uint64_t f_GetModuleHandleExW(struct w_proz* w, struct interrupt_frame* f) { return modhandle_ex(w, f, 1); }
static uint64_t f_GetModuleHandleExA(struct w_proz* w, struct interrupt_frame* f) { return modhandle_ex(w, f, 0); }   /* Chromium: Modul zu einer Codeadresse */
static uint64_t laden_name(struct w_proz* w, struct interrupt_frame* f, const char* n) {
    int mi = w_mod_nach_name(w, n);
    if (mi > 0) { w->mod[mi].refs++; return w->mod[mi].basis; }
    if (mi == 0) return w->basis;
    if (w_sysdll_w(w, n)) return pseudo_handle(n);
    uint64_t r = w_mod_laufzeit_laden(w, f, n);
    if (r) return r;
    if (laufzeit_dll(n)) { w_fehler(w, 0); return pseudo_handle(n); }
    serial_debug_print("[windows] LoadLibrary: nicht gefunden: "); serial_debug_print(n); serial_debug_print("\n");
    return 0;
}
static uint64_t f_LoadLibraryA(struct w_proz* w, struct interrupt_frame* f) {
    char n[260]; if (w_str(w, P1, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return 0; }
    return laden_name(w, f, n);
}
static uint64_t f_LoadLibraryW(struct w_proz* w, struct interrupt_frame* f) {
    char n[260]; if (w_wstr(w, P1, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return 0; }
    return laden_name(w, f, n);
}
static uint64_t f_FreeLibrary(struct w_proz* w, struct interrupt_frame* f) {
    int mi = w_mod_nach_basis(w, P1);
    if (mi > 0 && w->mod[mi].refs > 1) w->mod[mi].refs--;   /* Module bleiben im Speicher (kein Entladen) */
    return 1;
}
static uint64_t f_GetProcAddress(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t r;
    if (P2 < 0x10000) { r = w_mod_proc(w, P1, 0, (uint32_t)P2);
        if (!r && w_mod_nach_basis(w, P1) < 0) {   /* Pseudo-Modul einer System-DLL: Name ueber den Griff wiederfinden, Ordinal -> Name */
            static const char* const ord_dlls[] = { "comctl32", "oleaut32", "shell32", "shlwapi", "ws2_32", "wsock32", "uxtheme", "mmdevapi", 0 };
            extern const char* w_ordinal_name(const char* dll, uint32_t ord);
            for (int i = 0; ord_dlls[i] && !r; i++) if (pseudo_handle(ord_dlls[i]) == P1) { const char* on = w_ordinal_name(ord_dlls[i], (uint32_t)P2); if (on) r = w_mod_proc(w, P1, on, 0); }
        }
        if (!r) { char t[16]; int k = 0, v = (int)P2; char z[8]; int zn = 0; do { z[zn++] = (char)('0' + v % 10); v /= 10; } while (v); t[k++] = '#'; while (zn) t[k++] = z[--zn]; t[k] = 0;
                  int mi = w_mod_nach_basis(w, P1); serial_debug_print("[windows] GetProcAddress: Ordinal nicht vorhanden: "); serial_debug_print(mi >= 0 ? w->mod[mi].name : "?"); serial_debug_print(t); serial_debug_print("\n"); } }
    else { static char n[640]; /* lange C++-Namen; unter der Kernel-Sperre */ if (w_str(w, P2, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return 0; } r = w_mod_proc(w, P1, n, 0);
           if (!r) { serial_debug_print("[windows] GetProcAddress: nicht vorhanden: "); serial_debug_print(n); serial_debug_print("\n"); } }
    if (!r) w_fehler(w, ERR_PROC);
    return r;
}
static uint64_t modname(struct w_proz* w, struct interrupt_frame* f, int wide) {
    uint64_t h = P1, buf = P2, n = P3;
    int mi = h ? w_mod_nach_basis(w, h) : 0;
    char sp[80]; const char* spf = 0;
    if (h && mi < 0) {   /* eingebaute System-DLL ohne Datei: ueblicher Windows-Pfad */
        extern const char* w_kern_dll_name(int);
        for (int i = 0; w_kern_dll_name(i); i++) if (pseudo_handle(w_kern_dll_name(i)) == h) { snprintf(sp, sizeof sp, "C:\\WINDOWS\\SYSTEM32\\%s.dll", w_kern_dll_name(i)); spf = sp; break; }
        if (!spf) { w_fehler(w, ERR_MOD); return 0; }
    }
    const char* pf = spf ? spf : w->mod[mi < 0 ? 0 : mi].pfad[0] ? w->mod[mi < 0 ? 0 : mi].pfad : w->exe;
    int l = (int)strlen(pf);
    if (n == 0) return 0;
    int k = l < (int)n - 1 ? l : (int)n - 1;
    if (!wl(w, buf, (uint64_t)(k + 1) * (wide ? 2 : 1))) { w_fehler(w, ERR_PARAM); return 0; }
    if (wide) { for (int i = 0; i < k; i++) ((uint16_t*)buf)[i] = (uint8_t)pf[i]; ((uint16_t*)buf)[k] = 0; }
    else { memcpy((void*)buf, pf, (size_t)k); ((char*)buf)[k] = 0; }
    if (k < l) { w_fehler(w, ERR_BUFFER); return n; }
    return (uint64_t)k;
}
static uint64_t f_GetModuleFileNameA(struct w_proz* w, struct interrupt_frame* f) { return modname(w, f, 0); }
static uint64_t f_GetModuleFileNameW(struct w_proz* w, struct interrupt_frame* f) { return modname(w, f, 1); }
static uint64_t f_GetCurrentProcess(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return (uint64_t)-1; }
static uint64_t f_GetCurrentThread(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return (uint64_t)-2; }
static uint64_t f_GetCurrentProcessId(struct w_proz* w, struct interrupt_frame* f) { (void)f; return (uint64_t)w->pid; }
static uint64_t f_GetCurrentThreadId(struct w_proz* w, struct interrupt_frame* f) { (void)f; (void)w; return w_tid_aktuell(); }
static uint64_t f_ExitProcess(struct w_proz* w, struct interrupt_frame* f) { w_ende(w, (int)(uint32_t)P1); return 0; }
/* Fehlerberichte (WER): die Go-Laufzeit fragt die Flags ab und meldet schwere Fehler per RaiseFailFastException */
static uint64_t f_WerGetFlags(struct w_proz* w, struct interrupt_frame* f) { if (P2 && w_uok(w, P2, 4)) *(uint32_t*)P2 = 0; return 0; }
extern void w_api_spur_ausgeben(void);
static uint64_t f_RaiseFailFastException(struct w_proz* w, struct interrupt_frame* f) {
    /* Fehlersuche (nur serielle Ausgabe): Ausnahmecode, -adresse und Aufrufer */
    serial_debug_print("[windows] RaiseFailFastException: Code 0x");
    if (P1 && w_uok(w, P1, 16)) { serial_debug_put_hex(*(uint32_t*)P1, 8); serial_debug_print(" Adresse 0x"); serial_debug_put_hex(*(uint64_t*)(P1 + 16 < P1 ? 0 : P1 + 16), 16); }
    if (w_uok(w, f->rsp, 8)) { serial_debug_print(" Aufrufer 0x"); serial_debug_put_hex(*(uint64_t*)f->rsp, 16); }
    { int k = 0; serial_debug_print(" Stapel:"); for (uint64_t a = f->rsp; a < f->rsp + 0x1000 && k < 14 && w_uok(w, a, 8); a += 8) { uint64_t v = *(uint64_t*)a; if (v >= 0x00007FF600000000ULL && v < 0x00007FF610000000ULL) { serial_debug_print(" "); serial_debug_put_hex(v & 0xFFFFFFFFULL, 8); k++; } } }
    if (P1 && w_uok(w, P1, 48)) { serial_debug_print("\n  Info0 0x"); serial_debug_put_hex(*(uint64_t*)(P1 + 32), 16); serial_debug_print(" Info1 0x"); serial_debug_put_hex(*(uint64_t*)(P1 + 40), 16); }
    if (P2 && w_uok(w, P2, 0x100)) {
        static const struct { int o; const char* n; } rg[] = { {0xF8,"rip"},{0x78,"rax"},{0x80,"rcx"},{0x88,"rdx"},{0x98,"rsp"},{0xA0,"rbp"},{0xB8,"r8"},{0xC0,"r9"},{0xB0,"rdi"},{0xA8,"rsi"} };
        serial_debug_print("\n ");
        for (int i = 0; i < 10; i++) { serial_debug_print(" "); serial_debug_print(rg[i].n); serial_debug_print("=0x"); serial_debug_put_hex(*(uint64_t*)(P2 + rg[i].o), 16); }
    }
    for (int sp = 0; sp < 2; sp++) {   /* Modul + Versatz fuer Adresse und Aufrufer (Fehlersuche) */
        uint64_t ad = 0; if (sp == 0) { if (P1 && w_uok(w, P1, 24)) ad = *(uint64_t*)(P1 + 16); } else if (w_uok(w, f->rsp, 8)) ad = *(uint64_t*)f->rsp;
        for (int m = 0; ad && m < w->nmod; m++) if (ad >= w->mod[m].basis && ad < w->mod[m].basis + w->mod[m].groesse) { serial_debug_print(sp ? "\n  Aufrufer in " : "\n  Adresse in "); serial_debug_print(w->mod[m].name); serial_debug_print("+0x"); serial_debug_put_hex(ad - w->mod[m].basis, 8); }
    }
    {   /* Fehlersuche: Rueckkehradressen auf dem Stapel (Modul+Versatz) */
        int k = 0; serial_debug_print("\n  Stapel-Module:");
        for (uint64_t a = f->rsp; a < f->rsp + 0x6000 && k < 60 && w_uok(w, a, 8); a += 8) {
            uint64_t v = *(uint64_t*)a;
            for (int m = 1; m < w->nmod; m++) if (v >= w->mod[m].basis && v < w->mod[m].basis + w->mod[m].groesse) { serial_debug_print(" "); serial_debug_print(w->mod[m].name); serial_debug_print("+"); serial_debug_put_hex(v - w->mod[m].basis, 8); k++; break; }
        }
    }
    serial_debug_print("\n"); w_api_spur_ausgeben();
    w_ende(w, (int)0xC0000602u); return 0;
}   /* STATUS_FAIL_FAST_EXCEPTION */
static uint64_t f_TerminateProcess(struct w_proz* w, struct interrupt_frame* f) {
    if (w_eigener_proz(w, P1)) w_ende(w, (int)(uint32_t)P2);
    return w_proc_beenden(w, P1, (uint32_t)P2);
}
static uint64_t f_GetLastError(struct w_proz* w, struct interrupt_frame* f) { (void)f; return w_fehler_lesen(w); }
static uint64_t f_SetLastError(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, (uint32_t)P1); return 0; }
static uint64_t f_Nop0(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t f_Nop1(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_SetThreadErrorMode(struct w_proz* w, struct interrupt_frame* f) { if (P2 && wl(w, P2, 4)) *(uint32_t*)P2 = 0; return 1; }
static uint64_t f_GetThreadErrorMode(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
/* Konsolentitel ist leer: Zeichenfolge leer zurueck, 0 Zeichen */
static uint64_t f_GetConsoleTitleW(struct w_proz* w, struct interrupt_frame* f) { if (P1 && P2 && wl(w, P1, 2)) *(uint16_t*)P1 = 0; w_fehler(w, 6); return 0; }   /* kein Konsolenfenster: Fehler ERROR_INVALID_HANDLE wie unter Windows */
static uint64_t f_GetConsoleTitleA(struct w_proz* w, struct interrupt_frame* f) { if (P1 && P2 && wl(w, P1, 1)) *(char*)P1 = 0; w_fehler(w, 6); return 0; }
/* NUMA/Prozessorgruppen/Thread-Pool-IO: ein Prozessor, eine Gruppe, ein Knoten (.NET-Laufzeit fragt das beim Start ab) */
static uint64_t f_GetNumaHighestNodeNumber(struct w_proz* w, struct interrupt_frame* f) { if (P1 && wl(w, P1, 4)) *(uint32_t*)P1 = 0; return 1; }
static uint64_t f_GetNumaProcessorNodeEx(struct w_proz* w, struct interrupt_frame* f) { if (P2 && wl(w, P2, 2)) *(uint16_t*)P2 = 0; return 1; }
static uint64_t f_GetCurrentProcessorNumberEx(struct w_proz* w, struct interrupt_frame* f) { if (P1 && wl(w, P1, 4)) *(uint32_t*)P1 = 0, *(uint16_t*)(P1 + 4) = 0, *(uint8_t*)(P1 + 6) = 0, *(uint8_t*)(P1 + 7) = 0; return 0; }
static uint64_t f_GetThreadIdealProcessorEx(struct w_proz* w, struct interrupt_frame* f) { if (P2 && wl(w, P2, 8)) *(uint64_t*)P2 = 0; return 1; }
static uint64_t f_SetThreadIdealProcessorEx(struct w_proz* w, struct interrupt_frame* f) { if (P3 && wl(w, P3, 8)) *(uint64_t*)P3 = 0; return 1; }
static uint64_t f_GetProcessGroupAffinity(struct w_proz* w, struct interrupt_frame* f) { if (P2 && wl(w, P2, 2)) { if (*(uint16_t*)P2 < 1) { *(uint16_t*)P2 = 1; w_fehler(w, 122); return 0; } *(uint16_t*)P2 = 1; if (P3 && wl(w, P3, 2)) *(uint16_t*)P3 = 0; } return 1; }
static uint64_t f_GetEnabledXStateFeatures(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 3; }
static uint64_t f_GetLargePageMinimum(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t f_Ident1(struct w_proz* w, struct interrupt_frame* f) { (void)w; return P1; }
static uint64_t f_GetVersion(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return (19045ULL << 16) | 10; }
static uint64_t verex(struct w_proz* w, struct interrupt_frame* f, int wide) {
    uint64_t p = P1; if (!wl(w, p, 20)) return 0;
    uint32_t sz = *(uint32_t*)p;
    uint32_t* v = (uint32_t*)p;
    v[1] = 10; v[2] = 0; v[3] = 19045; v[4] = 2;
    if (sz >= (wide ? 284u : 148u)) { if (wide) *(uint16_t*)(p + 20) = 0; else *(char*)(p + 20) = 0; }
    return 1;
}
static uint64_t f_GetVersionExA(struct w_proz* w, struct interrupt_frame* f) { return verex(w, f, 0); }
static uint64_t f_GetVersionExW(struct w_proz* w, struct interrupt_frame* f) { return verex(w, f, 1); }
static uint64_t f_RtlGetVersion(struct w_proz* w, struct interrupt_frame* f) { verex(w, f, 1); return 0; }
static uint64_t f_IsProcessorFeaturePresent(struct w_proz* w, struct interrupt_frame* f) { (void)w; uint32_t n = (uint32_t)P1; return n == 6 || n == 7 || n == 10 || n == 13 || n == 17 || n == 3 ? 1 : 0; }
static uint64_t f_GetStartupInfo(struct w_proz* w, struct interrupt_frame* f) { uint32_t n = w->pe32 ? 68 : 104; if (wl(w, P1, n)) { memset((void*)P1, 0, n); *(uint32_t*)P1 = n; } return 0; }
static uint64_t f_GetCommandLineA(struct w_proz* w, struct interrupt_frame* f) {
    (void)f; static uint64_t dummy; (void)dummy;
    uint64_t a = ds_adr(w, "_acmdln"); if (a && *(uint64_t*)a) return *(uint64_t*)a;
    uint64_t p = w_alloc(w, strlen(w->cmdline) + 1, 0); if (p) memcpy((void*)p, w->cmdline, strlen(w->cmdline) + 1); return p;
}
static uint64_t f_GetCommandLineW(struct w_proz* w, struct interrupt_frame* f) {
    (void)f; int n = (int)strlen(w->cmdline);
    uint64_t p = w_alloc(w, (uint64_t)(n + 1) * 2, 0); if (p) w_a2w(w->cmdline, -1, (uint16_t*)p, n + 1); return p;
}
static uint64_t f_GetEnvironmentStringsA(struct w_proz* w, struct interrupt_frame* f) { (void)f; uint64_t p = w_alloc(w, (uint64_t)w->envlen + 2, 1); if (p) memcpy((void*)p, w->env, (size_t)w->envlen); return p; }
static uint64_t f_GetEnvironmentStringsW(struct w_proz* w, struct interrupt_frame* f) {
    (void)f; uint64_t p = w_alloc(w, ((uint64_t)w->envlen + 2) * 2, 1); if (!p) return 0;
    for (int i = 0; i < w->envlen; i++) ((uint16_t*)p)[i] = (uint8_t)w->env[i];
    return p;
}
static uint64_t f_FreeEnvironmentStrings(struct w_proz* w, struct interrupt_frame* f) { w_frei(w, P1); return 1; }
static int env_finden(struct w_proz* w, const char* name) {
    int nl = (int)strlen(name);
    for (int o = 0; w->env[o]; o += (int)strlen(w->env + o) + 1) {
        int i = 0; while (i < nl && w->env[o + i]) { char x = w->env[o + i], y = name[i]; if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32; if (x != y) break; i++; }
        if (i == nl && w->env[o + i] == '=') return o;
    }
    return -1;
}
static uint64_t getenv_core(struct w_proz* w, struct interrupt_frame* f, const char* name, int wide) {
    int o = env_finden(w, name);
    if (o < 0) { w_fehler(w, ERR_ENV); return 0; }
    const char* v = w->env + o + strlen(name) + 1; int vl = (int)strlen(v);
    uint64_t buf = P2, n = P3;
    if ((uint64_t)vl + 1 > n) return (uint64_t)vl + 1;
    if (!wl(w, buf, (uint64_t)(vl + 1) * (wide ? 2 : 1))) return 0;
    if (wide) w_a2w(v, -1, (uint16_t*)buf, vl + 1); else memcpy((void*)buf, v, (size_t)vl + 1);
    return (uint64_t)vl;
}
static uint64_t f_GetEnvironmentVariableA(struct w_proz* w, struct interrupt_frame* f) { char n[100]; if (w_str(w, P1, n, sizeof n) < 0) return 0; return getenv_core(w, f, n, 0); }
static uint64_t f_GetEnvironmentVariableW(struct w_proz* w, struct interrupt_frame* f) { char n[100]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0; return getenv_core(w, f, n, 1); }
static uint64_t setenv_core(struct w_proz* w, const char* n, const char* v) {
    int o = env_finden(w, n);
    if (o >= 0) { int l = (int)strlen(w->env + o) + 1; memmove(w->env + o, w->env + o + l, (size_t)(w->envlen - o - l)); w->envlen -= l; }
    if (v) {
        int nl = (int)strlen(n), vl = (int)strlen(v);
        int ende = w->envlen - 1;
        if (ende + nl + vl + 3 >= (int)sizeof w->env) { w_fehler(w, ERR_NOMEM); return 0; }
        memcpy(w->env + ende, n, (size_t)nl); w->env[ende + nl] = '='; memcpy(w->env + ende + nl + 1, v, (size_t)vl + 1);
        ende += nl + vl + 2; w->env[ende] = 0; w->envlen = ende + 1;
    }
    return 1;
}
static uint64_t f_SetEnvironmentVariableA(struct w_proz* w, struct interrupt_frame* f) { char n[100], v[400]; if (w_str(w, P1, n, sizeof n) < 0) return 0; if (P2) { if (w_str(w, P2, v, sizeof v) < 0) return 0; return setenv_core(w, n, v); } return setenv_core(w, n, 0); }
static uint64_t f_SetEnvironmentVariableW(struct w_proz* w, struct interrupt_frame* f) { char n[100], v[400]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0; if (P2) { if (w_wstr(w, P2, v, sizeof v) < 0) return 0; return setenv_core(w, n, v); } return setenv_core(w, n, 0); }

/* ───── Speicher ───── */
static uint64_t f_HeapCreate(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0x00007FFE0F000000ULL; }
static uint64_t f_GetProcessHeap(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0x00007FFE0F000000ULL; }
static uint64_t f_HeapAlloc(struct w_proz* w, struct interrupt_frame* f) { uint64_t p = w_alloc(w, P3, (P2 & 8) != 0); if (!p) { if (linux_seriell_spiegeln) { char z[24]; int n = 0; uint64_t v = P3; char t[24]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); serial_debug_print("[windows] HeapAlloc scheitert, Bytes: "); while (k) z[n++] = t[--k]; z[n] = 0; serial_debug_print(z); serial_debug_putc('\n'); } w_fehler(w, ERR_NOMEM); } return p; }
static uint64_t f_HeapFree(struct w_proz* w, struct interrupt_frame* f) { w_frei(w, P3); return 1; }
static uint64_t f_HeapReAlloc(struct w_proz* w, struct interrupt_frame* f) { uint64_t p = w_realloc(w, P3, P4, (P2 & 8) != 0); if (!p) w_fehler(w, ERR_NOMEM); return p; }
static uint64_t f_HeapSize(struct w_proz* w, struct interrupt_frame* f) { return w_groesse(w, P3); }
static uint64_t f_LocalAlloc(struct w_proz* w, struct interrupt_frame* f) { uint64_t p = w_alloc(w, P2, (P1 & 0x40) != 0); if (!p) w_fehler(w, ERR_NOMEM); return p; }
static uint64_t f_LocalFree(struct w_proz* w, struct interrupt_frame* f) { w_frei(w, P1); return 0; }
static uint64_t f_LocalReAlloc(struct w_proz* w, struct interrupt_frame* f) { return w_realloc(w, P1, P2, (P3 & 0x40) != 0); }
static uint64_t f_LocalSize(struct w_proz* w, struct interrupt_frame* f) { return w_groesse(w, P1); }
static uint64_t f_GlobalLock(struct w_proz* w, struct interrupt_frame* f) { (void)w; return P1; }
/* Seitenschutz (PAGE_*-Wert) fuer schon abgebildete Seiten setzen; nicht abgebildete werden beim ersten Zugriff les-/schreibbar angelegt */
static void seiten_schutz(struct w_proz* w, uint64_t a, uint64_t sz, uint32_t np) {
    uint64_t fl = PAGE_USER;
    if (np & (0x04 | 0x08 | 0x40 | 0x80)) fl |= PAGE_WRITABLE;
    if (!(np & (0x10 | 0x20 | 0x40 | 0x80))) fl |= PAGE_NX;
    if ((np & 0xFF) == 0x01) fl |= PAGE_KEINZUGRIFF;   /* PAGE_NOACCESS: fuer VirtualQuery gemerkt */
    for (uint64_t p = a & ~(PG - 1); p < a + sz; p += PG) if (userspace_virt_to_phys(w->pml4, p) && !(p >= 0x00007FF5F0000000ULL && p < 0x00007FF5F0010000ULL)) {
        if ((fl & PAGE_WRITABLE) && w_abb_privat(w, p) < 0) continue;   /* geteilte Programmbild-Seite: erst eigene Kopie */
        userspace_protect_page(w->pml4, p, fl);
    }
}
static uint64_t f_VirtualAlloc(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t addr = P1, sz = P2; uint32_t typ = (uint32_t)P3;
    if (!sz) { w_fehler(w, ERR_PARAM); return 0; }
    if (addr) {
        if ((typ & 0x2000) && addr >= w->arena_next && w_varreserve_fest(w, addr, sz)) return addr;
        if (addr < w->l_arena || addr + sz > w->arena_next) { w_fehler(w, ERR_PARAM); return 0; }   /* feste Adressen nur innerhalb schon reservierter Bereiche */
        /* MEM_COMMIT auf Seiten, die vorher PAGE_NOACCESS/READONLY bekamen (Chromium PartitionAlloc), muss den neuen Schutz
         * setzen - sonst blieb die Seite schreibgeschuetzt und der erste Schreibzugriff stuerzte ab */
        if (typ & 0x1000) seiten_schutz(w, addr, sz, (uint32_t)P4);
        return addr;
    }
    if (!(typ & 0x3000)) { w_fehler(w, ERR_PARAM); return 0; }
    uint64_t a = w_varreserve(w, sz);
    if (!a) w_fehler(w, ERR_NOMEM);
    return a;
}
static uint64_t f_VirtualFree(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t a = P1, sz = P2; uint32_t typ = (uint32_t)P3;
    if (a < w->l_arena || a >= w->arena_next) { w_fehler(w, ERR_PARAM); return 0; }
    if (typ & 0x8000) {   /* MEM_RELEASE: Groesse unbekannt -> ganze zusammenhaengende Seiten ab a bis zum naechsten unbelegten Bereich */
        if (!sz) { uint64_t p = a; while (p < w->arena_next && userspace_virt_to_phys(w->pml4, p)) p += PG; sz = p - a; }
    }
    if (sz) w_seiten_frei(w, a, sz);
    return 1;
}
static uint64_t f_VirtualProtect(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t a = P1, sz = P2; uint32_t np = (uint32_t)P3;
    if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = 0x04;
    seiten_schutz(w, a, sz, np);
    return 1;
}
static uint64_t f_VirtualQuery(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t a = P1, buf = P2;
    uint64_t pg = a & ~(PG - 1);
    int da = userspace_virt_to_phys(w->pml4, pg) != 0 || (pg >= w->l_arena && pg < w->arena_next);
    /* Stapel: AllocationBase = unteres Ende der Reservierung (Go prueft damit die Stapelgrenzen: "bad g0 stack") */
    uint64_t stapel_basis = 0;
    if (pg >= w->stapel_unten && pg < w->l_stack) stapel_basis = w->stapel_unten;
    for (int q = 0; q < W_MAXTHR && !stapel_basis; q++) if (w->thr[q].benutzt && pg >= w->thr[q].stapel_lo - PG && pg < w->thr[q].stapel_hi) stapel_basis = w->thr[q].stapel_lo - PG;
    if (stapel_basis) da = 1;
    /* Schutz der Seite wie gesetzt (VirtualProtect/MapViewOfFile) - vorher immer PAGE_READWRITE; Chromium prueft damit, dass
     * schreibgeschuetzte Seiten es wirklich sind (CHECK im Renderer) */
    uint32_t schutz = 0x04;
    { uint64_t e = userspace_pte_lesen(w->pml4, pg);
      if (e) schutz = (e & PAGE_KEINZUGRIFF) ? 0x01 : (e & PAGE_WRITABLE) ? ((e & PAGE_NX) ? 0x04 : 0x40) : ((e & PAGE_NX) ? 0x02 : 0x20); }
    /* Ansicht (MapViewOfFile): ein Bereich vom Typ MEM_MAPPED mit der Groesse der Ansicht - Chromium prueft damit die Groesse
     * gemeinsamen Speichers (vorher immer 4096 -> CHECK beim Start von Kindprozessen) */
    int vi = w_view_finden(w, pg);
    if (vi >= 0) {
        uint64_t va = w->view[vi].addr, ende = va + ((w->view[vi].groesse + PG - 1) & ~(PG - 1));
        if (w->pe32) {
            if (!wl(w, buf, 28)) return 0;
            uint32_t* m = (uint32_t*)buf; memset(m, 0, 28);
            m[0] = (uint32_t)pg; m[1] = (uint32_t)va; m[2] = 0x04; m[3] = (uint32_t)(ende - pg); m[4] = 0x1000; m[5] = schutz; m[6] = 0x40000;
            return 28;
        }
        if (!wl(w, buf, 48)) return 0;
        uint64_t* m = (uint64_t*)buf; memset(m, 0, 48);
        m[0] = pg; m[1] = va; ((uint32_t*)m)[4] = 0x04; m[3] = ende - pg;
        ((uint32_t*)m)[8] = 0x1000; ((uint32_t*)m)[9] = schutz; ((uint32_t*)m)[10] = 0x40000;
        return 48;
    }
    if (w->pe32) {   /* MEMORY_BASIC_INFORMATION32: 28 Byte (x64-Fassung schrieb 48 und zerstoerte den Aufrufer-Stapel) */
        if (!wl(w, buf, 28)) return 0;
        uint32_t* m = (uint32_t*)buf; memset(m, 0, 28);
        m[0] = (uint32_t)pg; m[1] = (uint32_t)(stapel_basis ? stapel_basis : pg >= w->basis && pg < w->basis + w->groesse ? w->basis : pg);
        m[2] = da ? 0x04 : 0; m[3] = PG; m[4] = da ? 0x1000 : 0x10000; m[5] = da ? schutz : 1;
        m[6] = da ? (pg >= w->basis && pg < w->basis + w->groesse ? 0x1000000 : 0x20000) : 0;
        return 28;
    }
    if (!wl(w, buf, 48)) return 0;
    uint64_t* m = (uint64_t*)buf; memset(m, 0, 48);
    m[0] = pg; m[1] = stapel_basis ? stapel_basis : pg >= w->basis && pg < w->basis + w->groesse ? w->basis : pg;
    ((uint32_t*)m)[4] = da ? 0x04 : 0; m[3] = PG;
    ((uint32_t*)m)[8] = da ? 0x1000 : 0x10000; ((uint32_t*)m)[9] = da ? schutz : 1;
    ((uint32_t*)m)[10] = da ? (pg >= w->basis && pg < w->basis + w->groesse ? 0x1000000 : 0x20000) : 0;
    return 48;
}
static uint64_t f_GlobalMemoryStatusEx(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P1, 64)) return 0;
    uint64_t* m = (uint64_t*)P1; memset(m, 0, 64); *(uint32_t*)m = 64; ((uint32_t*)m)[1] = 40;
    m[1] = 2048ULL << 20; m[2] = 1200ULL << 20; m[3] = 4096ULL << 20; m[4] = 3000ULL << 20; m[5] = 1ULL << 40; m[6] = 1ULL << 39;
    return 1;
}
static void systeminfo32(uint8_t* s, int nativ) {   /* SYSTEM_INFO fuer 32-Bit-Programme: 36 Byte (x64: 48; vorher ueberschrieb das 12 Byte des Aufrufer-Stapels -> Steam) */
    memset(s, 0, 36);
    *(uint16_t*)s = nativ ? 9 : 0;                   /* GetNativeSystemInfo: AMD64, GetSystemInfo (WoW64): INTEL */
    *(uint32_t*)(s + 4) = 4096; *(uint32_t*)(s + 8) = 0x10000; *(uint32_t*)(s + 12) = 0x7FFEFFFFu;
    *(uint32_t*)(s + 16) = 1; *(uint32_t*)(s + 20) = 1; *(uint32_t*)(s + 24) = nativ ? 8664 : 586; *(uint32_t*)(s + 28) = 65536; *(uint16_t*)(s + 32) = 6;
}
static uint64_t f_GetNativeSystemInfo(struct w_proz* w, struct interrupt_frame* f);
static uint64_t f_GetSystemInfo(struct w_proz* w, struct interrupt_frame* f) {
    if (w->pe32) { if (wl(w, P1, 36)) systeminfo32((uint8_t*)P1, 0); return 0; }
    return f_GetNativeSystemInfo(w, f);
}
static uint64_t f_GetNativeSystemInfo(struct w_proz* w, struct interrupt_frame* f) {
    if (w->pe32) { if (wl(w, P1, 36)) systeminfo32((uint8_t*)P1, 1); return 0; }
    if (!wl(w, P1, 48)) return 0;
    uint8_t* s = (uint8_t*)P1; memset(s, 0, 48);
    *(uint16_t*)s = 9; *(uint32_t*)(s + 4) = 4096; *(uint64_t*)(s + 8) = 0x10000; *(uint64_t*)(s + 16) = 0x00007FFFFFFEFFFFULL;
    *(uint64_t*)(s + 24) = 1; *(uint32_t*)(s + 32) = 1; *(uint32_t*)(s + 36) = 8664; *(uint32_t*)(s + 40) = 65536; *(uint16_t*)(s + 44) = 6;
    return 0;
}

/* ───── TLS / FLS ───── */
static uint64_t f_TlsAlloc(struct w_proz* w, struct interrupt_frame* f) {
    (void)f;
    for (int i = 0; i < 64; i++) if (!(w->tls_belegt & (1ULL << i))) { w->tls_belegt |= 1ULL << i; for (int q = 0; q < W_MAXTHR; q++) if (w->thr[q].benutzt) *(uint64_t*)(w->thr[q].teb + 0x1480 + (uint64_t)i * 8) = 0; *(uint64_t*)(w->teb + 0x1480 + (uint64_t)i * 8) = 0; return (uint64_t)i; }
    w_fehler(w, ERR_NOMEM); return 0xFFFFFFFFu;
}
static uint64_t f_TlsFree(struct w_proz* w, struct interrupt_frame* f) { uint64_t i = P1; if (i >= 64) return 0; w->tls_belegt &= ~(1ULL << i); return 1; }
static uint64_t f_TlsGetValue(struct w_proz* w, struct interrupt_frame* f) { uint64_t i = P1; if (i >= 64) { w_fehler(w, ERR_PARAM); return 0; } w_fehler(w, 0); return *(uint64_t*)(w_teb_aktuell() + 0x1480 + i * 8); }
static uint64_t f_TlsSetValue(struct w_proz* w, struct interrupt_frame* f) { uint64_t i = P1; if (i >= 64) { w_fehler(w, ERR_PARAM); return 0; } *(uint64_t*)(w_teb_aktuell() + 0x1480 + i * 8) = P2; return 1; }
static uint64_t f_FlsAlloc(struct w_proz* w, struct interrupt_frame* f) {
    (void)f;
    for (int i = 0; i < 128; i++) if (!(w->fls_belegt[i >> 5] & (1u << (i & 31)))) { w->fls_belegt[i >> 5] |= 1u << (i & 31); w->fls[i] = 0; return (uint64_t)i; }
    w_fehler(w, ERR_NOMEM); return 0xFFFFFFFFu;
}
static uint64_t f_FlsFree(struct w_proz* w, struct interrupt_frame* f) { uint64_t i = P1; if (i >= 128) return 0; w->fls_belegt[i >> 5] &= ~(1u << (i & 31)); return 1; }
/* FLS-Werte gehoeren je Thread (neue Threads sehen 0); der Hauptthread nutzt w->fls */
static uint64_t* fls_werte(struct w_proz* w) {
    uint64_t teb = w_teb_aktuell();
    if (!teb || teb == w->teb) return w->fls;
    for (int i = 0; i < W_MAXTHR; i++) if (w->thr[i].benutzt && w->thr[i].teb == teb) {
        if (!w->thr[i].fls) { w->thr[i].fls = kmalloc(128 * 8); if (!w->thr[i].fls) return w->fls; for (int q = 0; q < 128; q++) w->thr[i].fls[q] = 0; }
        return w->thr[i].fls;
    }
    return w->fls;
}
static uint64_t f_FlsGetValue(struct w_proz* w, struct interrupt_frame* f) { uint64_t i = P1; if (i >= 128) { w_fehler(w, ERR_PARAM); return 0; } w_fehler(w, 0); return fls_werte(w)[i]; }
static uint64_t f_FlsSetValue(struct w_proz* w, struct interrupt_frame* f) { uint64_t i = P1; if (i >= 128) { w_fehler(w, ERR_PARAM); return 0; } fls_werte(w)[i] = P2; return 1; }

/* ───── Zeit ───── */
static uint64_t f_Sleep(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t ms = (uint32_t)P1;
    if (ms == 0) { task_yield(); return 0; }
    uint64_t schluessel = 0;
    task_warten_anmelden(&schluessel, (ms + 9) / 10);
    task_warten_schlafen();
    return 0;
}
static uint64_t f_SwitchToThread(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; task_yield(); return 1; }
static uint64_t f_GetTickCount(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return (uint32_t)w_ticks_ms(); }
static uint64_t f_GetTickCount64(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return w_ticks_ms(); }
static uint64_t f_QueryPerformanceCounter(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P1, 8)) return 0;
    uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    static uint64_t tsc0, ms0; uint64_t tsc = ((uint64_t)hi << 32) | lo, ms = w_ticks_ms();
    if (!tsc0) { tsc0 = tsc; ms0 = ms; }
    uint64_t dm = ms - ms0, dt = tsc - tsc0;
    /* Zaehler in 100-ns-Einheiten: aus dem PIT-Takt, zwischen zwei Takten mit dem TSC verfeinert (gleichmaessig, nie rueckwaerts) */
    static uint64_t letzte; uint64_t v = dm * 10000ULL;
    if (dm >= 200) { uint64_t proms = dt / dm; if (proms) { uint64_t fein = (dt - dm * proms) * 10000ULL / proms; if (fein < 100000ULL) v += fein; } }
    if (v < letzte) v = letzte; letzte = v;
    *(uint64_t*)P1 = v; return 1;
}
static uint64_t f_QueryPerformanceFrequency(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 8)) return 0; *(uint64_t*)P1 = 10000000ULL; return 1; }
static uint64_t f_GetSystemTimeAsFileTime(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 8)) return 0; *(uint64_t*)P1 = w_filetime_jetzt(); return 0; }
static void filetime_zu_systemzeit(uint64_t ft, uint16_t* s) {
    uint64_t t = ft / 10000000ULL, ms = (ft / 10000ULL) % 1000; uint64_t days = t / 86400ULL, rest = t % 86400ULL;
    s[4] = (uint16_t)(rest / 3600); s[5] = (uint16_t)((rest / 60) % 60); s[6] = (uint16_t)(rest % 60); s[7] = (uint16_t)ms;
    s[2] = (uint16_t)((days + 1) % 7);   /* 1601-01-01 war ein Montag */
    int64_t z = (int64_t)days + 584754 - 584694;   /* Tage seit 1601 -> Tage ab 0000-03-01 Zaehlung (Howard Hinnant) */
    z = (int64_t)days - 134774 + 719468;           /* 134774 Tage zwischen 1601-01-01 und 1970-01-01 */
    int64_t era = (z >= 0 ? z : z - 146096) / 146097; unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100); unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1; unsigned m = mp < 10 ? mp + 3 : mp - 9;
    s[0] = (uint16_t)(y + (m <= 2)); s[1] = (uint16_t)m; s[3] = (uint16_t)d;
}
static uint64_t f_GetSystemTime(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 16)) return 0; filetime_zu_systemzeit(w_filetime_jetzt(), (uint16_t*)P1); return 0; }
static uint64_t f_FileTimeToSystemTime(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 8) || !wl(w, P2, 16)) return 0; filetime_zu_systemzeit(*(uint64_t*)P1, (uint16_t*)P2); return 1; }

/* ───── Konsole ───── */
static struct w_h* stdh(struct w_proz* w, uint64_t h) { struct w_h* x = w_h_hol(w, h); return x; }
static uint64_t f_GetStdHandle(struct w_proz* w, struct interrupt_frame* f) {
    (void)w; int32_t n = (int32_t)P1;
    return n == -10 ? w_h_wert(1) : n == -11 ? w_h_wert(2) : n == -12 ? w_h_wert(3) : INVALID_H;
}
static uint64_t f_GetConsoleMode(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = stdh(w, P1); if (!h || h->typ < WH_STDIN || h->typ > WH_STDERR || !wl(w, P2, 4)) { w_fehler(w, 6); return 0; }
    *(uint32_t*)P2 = h->typ == WH_STDIN ? w->conmode_ein : w->conmode_aus; return 1;
}
static uint64_t f_SetConsoleMode(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = stdh(w, P1); if (!h || h->typ < WH_STDIN || h->typ > WH_STDERR) { w_fehler(w, 6); return 0; }
    if (h->typ == WH_STDIN) w->conmode_ein = (uint32_t)P2; else w->conmode_aus = (uint32_t)P2; return 1;
}
static uint64_t f_GetConsoleScreenBufferInfo(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P2, 22)) return 0;
    uint16_t* s = (uint16_t*)P2; memset(s, 0, 22);
    s[0] = 80; s[1] = 300; s[4] = 7; s[6] = 0; s[7] = 0; s[8] = 79; s[9] = 24; s[10] = 80; s[11] = 25;
    return 1;
}
static uint64_t f_GetConsoleCP(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 437; }
static int konsole_schreiben(struct w_proz* w, const char* s, int n) { w_tty_roh(w, s, n); return n; }
static uint64_t wcon(struct w_proz* w, struct interrupt_frame* f, int wide) {
    struct w_h* h = stdh(w, P1); if (!h || (h->typ != WH_STDOUT && h->typ != WH_STDERR)) { w_fehler(w, 6); return 0; }
    uint64_t n = (uint32_t)P3;
    if (!wl(w, P2, n * (wide ? 2 : 1))) { w_fehler(w, ERR_PARAM); return 0; }
    uint64_t done = 0; char tmp[256];
    while (done < n) {
        int k = (int)(n - done); if (k > 255) k = 255;
        int ka = k;
        if (wide) ka = w_w2a((const uint16_t*)P2 + done, k, tmp, 256); else { memcpy(tmp, (const char*)P2 + done, (size_t)k); tmp[k] = 0; }
        konsole_schreiben(w, tmp, ka); done += (uint64_t)k;
    }
    if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = (uint32_t)n;
    return 1;
}
static uint64_t f_WriteConsoleA(struct w_proz* w, struct interrupt_frame* f) { return wcon(w, f, 0); }
static uint64_t f_WriteConsoleW(struct w_proz* w, struct interrupt_frame* f) { return wcon(w, f, 1); }
static uint64_t rcon(struct w_proz* w, struct interrupt_frame* f, int wide) {
    struct w_h* h = stdh(w, P1); if (!h || h->typ != WH_STDIN) { w_fehler(w, 6); return 0; }
    uint64_t n = (uint32_t)P3; if (!n) return 0;
    if (!wl(w, P2, n * (wide ? 2 : 1))) { w_fehler(w, ERR_PARAM); return 0; }
    char tmp[300]; int k = (int)(n > 299 ? 299 : n);
    int r = w_tty_lesen(w, tmp, k, 0);
    if (wide) for (int i = 0; i < r; i++) ((uint16_t*)P2)[i] = (uint8_t)tmp[i]; else memcpy((void*)P2, tmp, (size_t)r);
    if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = (uint32_t)r;
    return 1;
}
static uint64_t f_ReadConsoleA(struct w_proz* w, struct interrupt_frame* f) { return rcon(w, f, 0); }
static uint64_t f_ReadConsoleW(struct w_proz* w, struct interrupt_frame* f) { return rcon(w, f, 1); }
static uint64_t f_GetFileType(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = stdh(w, P1); if (!h) { w_fehler(w, 6); return 0; }
    /* Ordner-Handles sind wie unter Windows FILE_TYPE_DISK (CPython stat(): sonst galt jeder Ordner als Geraet, "No module named encodings") */
    if (h->typ == WH_DATEI && h->fd == -2) return 2;   /* NUL ist unter Windows ein Zeichengeraet */
    return h->typ >= WH_STDIN && h->typ <= WH_STDERR ? 2 : ((h->typ == WH_DATEI || h->typ == WH_VERZ) ? 1 : (h->typ == WH_PIPE_R || h->typ == WH_PIPE_W || h->typ == WH_NPIPE) ? 3 : 0);
}
static uint64_t f_OutputDebugStringA(struct w_proz* w, struct interrupt_frame* f) { char s[300]; if (w_str(w, P1, s, sizeof s) >= 0) serial_debug_print(s); return 0; }
static uint64_t f_OutputDebugStringW(struct w_proz* w, struct interrupt_frame* f) { char s[300]; if (w_wstr(w, P1, s, sizeof s) >= 0) serial_debug_print(s); return 0; }   /* wie A: auf die serielle Konsole */

/* ───── Dateien ───── */
static uint16_t fat_zu_ft_dummy;
static uint64_t fat_zu_filetime(uint16_t date, uint16_t time);
/* FILETIME -> FAT (Datum << 16 | Zeit); 0 = nicht darstellbar (vor 1980 / nach 2107) */
static uint32_t filetime_zu_fat(uint64_t ft) {
    uint16_t st[8]; filetime_zu_systemzeit(ft, st);
    if (st[0] < 1980 || st[0] > 2107) return 0;
    uint16_t d = (uint16_t)(((st[0] - 1980) << 9) | (st[1] << 5) | st[3]);
    uint16_t z = (uint16_t)((st[4] << 11) | (st[5] << 5) | (st[6] / 2));
    return ((uint32_t)d << 16) | z;
}
uint32_t w_filetime_zu_fat(uint64_t ft) { return filetime_zu_fat(ft); }
static uint64_t fat_zu_filetime(uint16_t date, uint16_t time) {
    int y = 1980 + (date >> 9), m = (date >> 5) & 15, d = date & 31; if (m < 1) m = 1; if (d < 1) d = 1;
    int hh = time >> 11, mm = (time >> 5) & 63, ss = (time & 31) * 2;
    int yy = y - (m <= 2); int64_t era = (yy >= 0 ? yy : yy - 399) / 400; unsigned yoe = (unsigned)(yy - era * 400);
    unsigned doy = (153 * (unsigned)(m + (m > 2 ? -3 : 9)) + 2) / 5 + (unsigned)d - 1; unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t tage1970 = era * 146097 + (int64_t)doe - 719468;
    uint64_t sek = (uint64_t)(tage1970 * 86400 + hh * 3600 + mm * 60 + ss) + 11644473600ULL;
    (void)fat_zu_ft_dummy; return sek * 10000000ULL;
}
/* Dateirechte (GrantedAccess) aus dwDesiredAccess: generische Rechte aufgeloest, SYNCHRONIZE immer dabei. Vorher meldete
 * NtQueryObject fuer jede Datei 0x1F0003 (u. a. DELETE, Schreiben) - Chromium bricht ab, wenn eine nur zum Lesen geoeffnete
 * Datei, die es an einen Kindprozess gibt, Schreibrechte zeigt. */
uint32_t w_datei_rechte(uint32_t z) {
    uint32_t r = z & 0x011F01FFu;
    if (z & 0x80000000u) r |= 0x120089u;   /* FILE_GENERIC_READ */
    if (z & 0x40000000u) r |= 0x120116u;   /* FILE_GENERIC_WRITE */
    if (z & 0x20000000u) r |= 0x1200A0u;   /* FILE_GENERIC_EXECUTE */
    if (z & 0x10000000u) r |= 0x1F01FFu;   /* FILE_ALL_ACCESS */
    if (z & 0x02000000u) r |= 0x1F01FFu;   /* MAXIMUM_ALLOWED */
    return r | 0x100000u;
}
int w_datei_schliessen(struct w_proz* w, int idx) {
    struct w_h* h = &w->h[idx];
    if (h->typ == WH_THREAD && h->fd >= 0 && h->fd < W_MAXTHR && w->thr[h->fd].handle_idx == idx) w->thr[h->fd].handle_idx = -1;
    if (h->typ == WH_DATEI && h->fd >= 0) { int geteilt = 0; for (int q = 0; q < W_MAXH; q++) if (q != idx && w->h[q].typ == WH_DATEI && w->h[q].fd == h->fd) geteilt = 1; if (!geteilt) { vfs_close(h->fd); if (h->loeschen && h->pfad[0]) vfs_delete(h->pfad); } }
    else if ((h->typ == WH_VERZ || h->typ == WH_FIND) && h->fd >= 0) vfs_closedir(h->fd);
    else if (h->typ == WH_MAP) { if (h->fd >= 0) vfs_close(h->fd); else w_obj_loslassen(h); }
    else if (h->typ == WH_PIPE_R || h->typ == WH_PIPE_W || h->typ == WH_PROC || h->typ == WH_SOCK || h->typ == WH_NPIPE || h->typ == WH_EREIGNIS) w_obj_loslassen(h);
    h->typ = WH_FREI; h->fd = -1; h->loeschen = 0;
    return 1;
}
/* Handle-Index oder -1 (Fehlercode in *fehler) */
int w_datei_oeffnen(struct w_proz* w, const char* winpfad, uint32_t zugriff, uint32_t dispo, uint32_t* fehler) {
    char hp[300];
    int pr = w_pfad(w, winpfad, hp, sizeof hp, 0);
    if (pr == -3) { *fehler = ERR_ACCESS; return -1; }
    if (pr < 0) { *fehler = ERR_PATH; return -1; }
    if (pr >= 2) {
        int i = w_h_neu(w, pr == 3 ? WH_STDIN : pr == 4 ? WH_STDOUT : WH_DATEI);
        if (i < 0) { *fehler = 4; return -1; }
        if (pr == 2) w->h[i].fd = -2;
        w->h[i].zugriff = zugriff; return i;
    }
    int schreib = (zugriff & (0x40000000u | 0x10000000u | 0x2u | 0x4u)) != 0;
    struct vfs_dirent e; int da = vfs_stat(hp, &e) == 0;
    int wurzel = hp[3] == 0 || (hp[2] == '\\' && hp[3] == 0);
    if (wurzel) da = 1;
    int istdir = wurzel || (da && (e.attributes & VFS_ATTR_DIRECTORY));
    if (istdir) {
        int d = vfs_opendir(hp); if (d < 0) { *fehler = ERR_PATH; return -1; }
        int i = w_h_neu(w, WH_VERZ); if (i < 0) { vfs_closedir(d); *fehler = 4; return -1; }
        w->h[i].fd = d; kop(w->h[i].pfad, sizeof w->h[i].pfad, hp); return i;
    }
    switch (dispo) {
        case 1: if (da) { *fehler = ERR_FEXISTS; return -1; } break;           /* CREATE_NEW */
        case 2: if (da) *fehler = 0; break;                                    /* CREATE_ALWAYS */
        case 3: if (!da) { *fehler = ERR_FILE; return -1; } break;             /* OPEN_EXISTING */
        case 4: break;                                                         /* OPEN_ALWAYS */
        case 5: if (!da) { *fehler = ERR_FILE; return -1; } break;             /* TRUNCATE_EXISTING */
        default: *fehler = ERR_PARAM; return -1;
    }
    if (!da || ((dispo == 2 || dispo == 5) && da)) {
        if (da) { if (!(schreib)) { /* nichts zu leeren */ } else vfs_delete(hp); }
        if (!da || schreib) { if (vfs_create(hp) < 0) { serial_debug_print("[windows] vfs_create fehlgeschlagen: "); serial_debug_print(hp); serial_debug_putc('\n'); *fehler = !da ? ERR_PATH : ERR_ACCESS; return -1; } }
    }
    int fd = vfs_open(hp);
    if (fd < 0) { if (linux_seriell_spiegeln) { serial_debug_print("[windows] vfs_open fehlgeschlagen: "); serial_debug_print(hp); serial_debug_putc('\n'); } *fehler = ERR_FILE; return -1; }
    int i = w_h_neu(w, WH_DATEI); if (i < 0) { vfs_close(fd); *fehler = 4; return -1; }
    w->h[i].fd = fd; w->h[i].zugriff = zugriff; w->h[i].rechte = w_datei_rechte(zugriff); kop(w->h[i].pfad, sizeof w->h[i].pfad, hp);
    *fehler = ((dispo == 2 || dispo == 4) && da) ? ERR_EXISTS : 0;
    return i;
}
static uint64_t createfile_core(struct w_proz* w, struct interrupt_frame* f, const char* n) {
    uint32_t err = 0;
    int i = (n[0] == '\\' && n[1] == '\\' && (n[2] == '.' || n[2] == '?') && n[3] == '\\') ? w_npipe_oeffnen(w, n, (uint32_t)P2, &err) : -2;   /* \\.\pipe\... */
    if (i == -1 && err == ERR_FILE) i = -2;   /* keine Pipe dieses Namens: wie bisher als Geraet/Datei versuchen */
    if (i >= 0) { w->h[i].erben = w_sa_erben(w, P4); w_fehler(w, 0); return w_h_wert(i); }
    if (i == -1) { w_fehler(w, err); return INVALID_H; }
    i = w_geraet_oeffnen(w, n, (uint32_t)P2, &err);   /* \\.\PhysicalDriveN, \\.\X:, Volume-/Datentraegerpfade (windows_geraet.c) */
    if (i >= 0) { w->h[i].erben = w_sa_erben(w, P4); w_fehler(w, 0); return w_h_wert(i); }
    if (i == -1) { w_fehler(w, err); return INVALID_H; }
    i = w_datei_oeffnen(w, n, (uint32_t)P2, (uint32_t)P5, &err);
    if (i >= 0) w->h[i].erben = w_sa_erben(w, P4);
    if (i >= 0 && w->h[i].typ == WH_DATEI) w->h[i].loeschen = (P6 & 0x04000000u) != 0;   /* FILE_FLAG_DELETE_ON_CLOSE */
    if (i < 0) { if (linux_seriell_spiegeln && err != ERR_EXISTS) { serial_debug_print("[windows] CreateFile fehlgeschlagen: "); serial_debug_print(n); serial_debug_putc('\n'); } w_fehler(w, err); return INVALID_H; }
    w_fehler(w, err);
    return w_h_wert(i);
}
static uint64_t f_CreateFileA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return INVALID_H; } return createfile_core(w, f, n); }
static uint64_t f_CreateFileW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return INVALID_H; } return createfile_core(w, f, n); }
static uint64_t f_CloseHandle(struct w_proz* w, struct interrupt_frame* f) {
    if (P1 == INVALID_H || P1 == (uint64_t)-2) return 1;
    struct w_h* h = w_h_hol(w, P1); if (!h) { w_fehler(w, ERR_HANDLE); return 0; }
    int idx = (int)(h - w->h);
    if (idx >= 1 && idx <= 3) return 1;
    return (uint64_t)w_datei_schliessen(w, idx);
}
/* OVERLAPPED bei Dateien: die E/A laeuft synchron an der Stelle Offset/OffsetHigh; danach Internal/InternalHigh setzen,
 * hEvent signalisieren und - ist das Handle einem Abschlussport zugeordnet - ein Paket einreihen (wie Windows auch bei
 * sofortigem Abschluss). Vorher wurde OVERLAPPED ignoriert: falsche Dateistelle, und ein Programm, das am Port wartet
 * (Steam beim Entpacken), wartete ewig. */
static void ov_stelle(struct w_proz* w, struct w_h* h, uint64_t ov) {
    if (ov && h->typ == WH_GERAET && wl(w, ov, w->pe32 ? 20 : 32)) { uint64_t o = *(uint64_t*)(ov + (w->pe32 ? 8 : 16)); h->pos = o; return; }   /* Offset + OffsetHigh */
    if (!ov || h->typ != WH_DATEI || h->fd < 0 || !wl(w, ov, w->pe32 ? 20 : 32)) return;
    uint64_t o = *(uint64_t*)(ov + (w->pe32 ? 8 : 16));   /* Offset + OffsetHigh (exFAT: ueber 4 GB) */
    vfs_seek(h->fd, (int64_t)o, VFS_SEEK_SET);
}
static void ov_fertig_datei(struct w_proz* w, uint64_t handle, uint64_t ov, uint64_t done) {
    if (!ov || !wl(w, ov, w->pe32 ? 20 : 32)) return;
    if (w->pe32) { *(uint32_t*)ov = 0; *(uint32_t*)(ov + 4) = (uint32_t)done; uint32_t ev = *(uint32_t*)(ov + 16); if (ev) w_ereignis_setzen(w, ev & ~1u); }
    else { *(uint64_t*)ov = 0; *(uint64_t*)(ov + 8) = done; uint64_t ev = *(uint64_t*)(ov + 24); if (ev) w_ereignis_setzen(w, ev & ~1ULL); }
    w_iocp_melden(w, handle, ov, (uint32_t)done, 0);
}
static uint64_t f_WriteFile(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h) { w_fehler(w, ERR_HANDLE); return 0; }
    uint64_t n = (uint32_t)P3;
    if (!wl(w, P2, n)) { w_fehler(w, 998); return 0; }
    if (h->typ == WH_NPIPE) return w_npipe_rw(w, P1, h, P2, (uint32_t)n, P4, P5, 1);
    uint64_t done = 0;
    ov_stelle(w, h, P5);
    if (h->typ == WH_STDOUT || h->typ == WH_STDERR) {
        while (done < n) { int k = (int)(n - done); if (k > 4000) k = 4000; w_tty_roh(w, (const char*)P2 + done, k); done += (uint64_t)k; }
    } else if (h->typ == WH_DATEI) {
        if (h->fd == -2) done = n;
        else {
            if (!(h->zugriff & (0x40000000u | 0x10000000u | 0x2u | 0x4u))) { w_fehler(w, ERR_ACCESS); return 0; }
            while (done < n) { uint64_t k = n - done; if (k > 16384) k = 16384; int r = vfs_write(h->fd, (const char*)P2 + done, (size_t)k); if (r < 0) { if (!done) { w_fehler(w, ERR_ACCESS); return 0; } break; } done += (uint64_t)r; if ((uint64_t)r < k) break; }
        }
    } else if (h->typ == WH_GERAET) {
        uint32_t e = w_geraet_rw(w, h, P2, n, 1, &done); if (e) { w_fehler(w, e); return 0; }
    } else if (h->typ == WH_PIPE_W) {
        int r = w_strom_schreiben(w, h, (const char*)P2, (int)n); if (r < 0) { w_fehler(w, 232); return 0; } done = (uint64_t)r;
    } else { w_fehler(w, ERR_HANDLE); return 0; }
    if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = (uint32_t)done;
    ov_fertig_datei(w, P1, P5, done);
    return 1;
}
static uint64_t f_ReadFile(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h) { w_fehler(w, ERR_HANDLE); return 0; }
    uint64_t n = (uint32_t)P3;
    if (!wl(w, P2, n)) { w_fehler(w, 998); return 0; }
    if (h->typ == WH_NPIPE) return w_npipe_rw(w, P1, h, P2, (uint32_t)n, P4, P5, 0);
    uint64_t done = 0;
    ov_stelle(w, h, P5);
    if (h->typ == WH_STDIN) { if (n) done = (uint64_t)w_tty_lesen(w, (char*)P2, (int)(n > 4000 ? 4000 : n), 0); }
    else if (h->typ == WH_DATEI) {
        if (h->fd == -2) done = 0;
        else while (done < n) { uint64_t k = n - done; if (k > 16384) k = 16384; int r = vfs_read(h->fd, (char*)P2 + done, (size_t)k); if (r <= 0) break; done += (uint64_t)r; if ((uint64_t)r < k) break; }
    } else if (h->typ == WH_GERAET) {
        uint32_t e = w_geraet_rw(w, h, P2, n, 0, &done); if (e && e != 38) { w_fehler(w, e); return 0; }
    } else if (h->typ == WH_PIPE_R) {
        if (n) { int r = w_strom_lesen(w, h, (char*)P2, (int)(n > 65536 ? 65536 : n)); if (r <= 0) { if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = 0; w_fehler(w, 109); return 0; } done = (uint64_t)r; }
    } else { w_fehler(w, ERR_HANDLE); return 0; }
    if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = (uint32_t)done;
    if (P5 && h->typ == WH_DATEI && done == 0 && n > 0) {   /* am Dateiende: Fehler ERROR_HANDLE_EOF, kein Paket (Windows meldet das sofort) */
        if (wl(w, P5, w->pe32 ? 20 : 32)) { if (w->pe32) { *(uint32_t*)P5 = 0xC0000011u; *(uint32_t*)(P5 + 4) = 0; } else { *(uint64_t*)P5 = 0xC0000011u; *(uint64_t*)(P5 + 8) = 0; } }
        w_fehler(w, 38); return 0;
    }
    ov_fertig_datei(w, P1, P5, done);
    return 1;
}
static int64_t groesse_von(struct w_h* h) {
    return vfs_groesse(h->fd);
}
static int geraet_suchen(struct w_h* h, int64_t off, int m, uint64_t* neu) {   /* Datentraeger: Position frei, Ende = Groesse */
    int64_t basis = m == 0 ? 0 : m == 1 ? (int64_t)h->pos : (int64_t)0;
    if (m == 2) return -1;   /* FILE_END: Windows meldet bei Datentraegern ERROR_INVALID_PARAMETER ohne bekannte Groesse - wie dort */
    if (basis + off < 0) return -1;
    *neu = h->pos = (uint64_t)(basis + off); return 0;
}
static uint64_t f_SetFilePointerEx(struct w_proz* w, struct interrupt_frame* f) {
    { struct w_h* g = w_h_hol(w, P1); if (g && g->typ == WH_GERAET) { uint64_t neu; if (geraet_suchen(g, (int64_t)P2, (int)P4, &neu) < 0) { w_fehler(w, ERR_PARAM); return 0; } if (P3 && wl(w, P3, 8)) *(uint64_t*)P3 = neu; return 1; } }
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_DATEI || h->fd < 0) { w_fehler(w, ERR_HANDLE); return 0; }
    int64_t off = (int64_t)P2; int m = (int)P4;
    if (vfs_seek(h->fd, off, m == 0 ? VFS_SEEK_SET : m == 1 ? VFS_SEEK_CUR : VFS_SEEK_END) < 0) { w_fehler(w, ERR_PARAM); return 0; }
    if (P3 && wl(w, P3, 8)) *(int64_t*)P3 = vfs_tell(h->fd);
    return 1;
}
static uint64_t f_SetFilePointer(struct w_proz* w, struct interrupt_frame* f) {
    { struct w_h* g = w_h_hol(w, P1); if (g && g->typ == WH_GERAET) {
        int64_t off = (int32_t)P2; if (P3 && wl(w, P3, 4)) off = (int64_t)(((uint64_t)*(uint32_t*)P3 << 32) | (uint32_t)P2);
        uint64_t neu; if (geraet_suchen(g, off, (int)P4, &neu) < 0) { w_fehler(w, ERR_PARAM); return 0xFFFFFFFFu; }
        if (P3 && wl(w, P3, 4)) *(uint32_t*)P3 = (uint32_t)(neu >> 32); w_fehler(w, 0); return (uint32_t)neu; } }
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_DATEI || h->fd < 0) { w_fehler(w, ERR_HANDLE); return 0xFFFFFFFFu; }
    int m = (int)P4;
    int64_t off = (int32_t)P2; if (P3 && wl(w, P3, 4)) off = (int64_t)(((uint64_t)*(uint32_t*)P3 << 32) | (uint32_t)P2);
    if (vfs_seek(h->fd, off, m == 0 ? VFS_SEEK_SET : m == 1 ? VFS_SEEK_CUR : VFS_SEEK_END) < 0) { w_fehler(w, ERR_PARAM); return 0xFFFFFFFFu; }
    int64_t neu = vfs_tell(h->fd);
    if (P3 && wl(w, P3, 4)) *(uint32_t*)P3 = (uint32_t)((uint64_t)neu >> 32);
    w_fehler(w, 0);
    return (uint32_t)neu;
}
static uint64_t f_GetFileSizeEx(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_DATEI || h->fd < 0 || !wl(w, P2, 8)) { w_fehler(w, ERR_HANDLE); return 0; }
    *(int64_t*)P2 = groesse_von(h); return 1;
}
static uint64_t f_GetFileSize(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_DATEI || h->fd < 0) { w_fehler(w, ERR_HANDLE); return 0xFFFFFFFFu; }
    if (P2 && wl(w, P2, 4)) *(uint32_t*)P2 = 0;
    return (uint32_t)groesse_von(h);
}
static uint64_t f_SetEndOfFile(struct w_proz* w, struct interrupt_frame* f) {   /* Dateiende = aktuelle Position (kuerzer oder laenger) */
    struct w_h* h = w_h_hol(w, P1);
    if (!h || h->typ != WH_DATEI || h->fd < 0) { w_fehler(w, ERR_HANDLE); return 0; }
    int64_t p = vfs_tell(h->fd);
    if (p < 0 || vfs_groesse_setzen(h->fd, (uint64_t)p) != 0) { w_fehler(w, 112); return 0; }   /* ERROR_DISK_FULL */
    return 1;
}
static uint64_t setattr_core(struct w_proz* w, const char* n, uint32_t attr) {
    char hp[300]; int r = w_pfad(w, n, hp, sizeof hp, 0);
    if (r != 0) { w_fehler(w, r == -3 ? ERR_ACCESS : ERR_PATH); return 0; }
    if (hp[3] == 0) return 1;   /* Laufwerkswurzel: nichts zu setzen */
    if (vfs_attribute_setzen(hp, (uint8_t)(attr & 0x27)) != 0) { w_fehler(w, vfs_exists(hp) ? ERR_ACCESS : ERR_FILE); return 0; }
    return 1;
}
static uint64_t f_SetFileAttributesA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return 0; return setattr_core(w, n, (uint32_t)P2); }
static uint64_t f_SetFileAttributesW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0; return setattr_core(w, n, (uint32_t)P2); }
/* SetFileTime(h, Erstellt, Zugriff, Geaendert): NULL bzw. 0 = unveraendert, 0xFFFFFFFF'FFFFFFFF = unveraendert */
static uint64_t f_SetFileTime(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1);
    if (!h || !h->pfad[0] || !h->pfad[3]) { w_fehler(w, ERR_HANDLE); return 0; }
    uint32_t t[3] = { 0, 0, 0 }; uint64_t q[3] = { P2, P3, P4 };
    for (int i = 0; i < 3; i++) if (q[i] && wl(w, q[i], 8)) { uint64_t ft = *(uint64_t*)q[i]; if (ft && ft != ~0ull) t[i] = filetime_zu_fat(ft); }
    if (!t[0] && !t[1] && !t[2]) return 1;
    if (vfs_zeiten_setzen(h->pfad, t[2], t[0], t[1]) != 0) { w_fehler(w, ERR_ACCESS); return 0; }
    return 1;
}
static uint64_t f_DeleteFileA_core(struct w_proz* w, const char* n) {
    char hp[300]; int r = w_pfad(w, n, hp, sizeof hp, 0);
    if (r != 0) { w_fehler(w, r == -3 ? ERR_ACCESS : ERR_PATH); return 0; }
    struct vfs_dirent e; if (vfs_stat(hp, &e) != 0) { w_fehler(w, ERR_FILE); return 0; }
    if (e.attributes & VFS_ATTR_DIRECTORY) { w_fehler(w, ERR_ACCESS); return 0; }
    if (vfs_delete(hp) < 0) { w_fehler(w, ERR_ACCESS); return 0; }
    return 1;
}
static uint64_t f_DeleteFileA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return 0; return f_DeleteFileA_core(w, n); }
static uint64_t f_DeleteFileW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0; return f_DeleteFileA_core(w, n); }
static uint64_t mkdir_core(struct w_proz* w, const char* n) {
    char hp[300]; int r = w_pfad(w, n, hp, sizeof hp, 0);
    if (r != 0) { w_fehler(w, r == -3 ? ERR_ACCESS : ERR_PATH); return 0; }
    if (vfs_exists(hp)) { w_fehler(w, ERR_EXISTS); return 0; }
    if (vfs_mkdir(hp) < 0) { w_fehler(w, ERR_PATH); return 0; }
    return 1;
}
static uint64_t f_CreateDirectoryA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return 0; return mkdir_core(w, n); }
static uint64_t f_CreateDirectoryW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0; return mkdir_core(w, n); }
static uint64_t rmdir_core(struct w_proz* w, const char* n) {
    char hp[300]; int r = w_pfad(w, n, hp, sizeof hp, 0);
    if (r != 0) { w_fehler(w, r == -3 ? ERR_ACCESS : ERR_PATH); return 0; }
    struct vfs_dirent e; if (vfs_stat(hp, &e) != 0 || !(e.attributes & VFS_ATTR_DIRECTORY)) { w_fehler(w, ERR_PATH); return 0; }
    int d = vfs_delete(hp); if (d == -2) { w_fehler(w, ERR_NOTEMPTY); return 0; } if (d < 0) { w_fehler(w, ERR_ACCESS); return 0; }
    return 1;
}
static uint64_t f_RemoveDirectoryA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return 0; return rmdir_core(w, n); }
static uint64_t f_RemoveDirectoryW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0; return rmdir_core(w, n); }
static uint64_t kopieren_core(struct w_proz* w, const char* a, const char* b, int nicht_ueberschreiben, int verschieben) {
    char ha[300], hb[300];
    int r1 = w_pfad(w, a, ha, sizeof ha, 0), r2 = w_pfad(w, b, hb, sizeof hb, 0);
    if (r1 != 0 || r2 != 0) { w_fehler(w, (r1 == -3 || r2 == -3) ? ERR_ACCESS : ERR_PATH); return 0; }
    if (!vfs_exists(ha)) { w_fehler(w, ERR_FILE); return 0; }
    if (vfs_exists(hb)) { if (nicht_ueberschreiben) { w_fehler(w, ERR_FEXISTS); return 0; } vfs_delete(hb); }
    /* Verschieben auf demselben Laufwerk: nur den Verzeichniseintrag umhaengen (Nov 2026; vorher immer kopieren und
     * loeschen - bei grossen Dateien langsam und mit doppeltem Platzbedarf) */
    if (verschieben && vfs_verschieben(ha, hb) == 0) return 1;
    if (vfs_kopieren_baum(ha, hb) < 0) { w_fehler(w, ERR_ACCESS); return 0; }
    if (verschieben) vfs_loeschen_baum(ha);
    return 1;
}
static uint64_t f_CopyFileA(struct w_proz* w, struct interrupt_frame* f) { char a[300], b[300]; if (w_str(w, P1, a, sizeof a) < 0 || w_str(w, P2, b, sizeof b) < 0) return 0; return kopieren_core(w, a, b, (int)P3, 0); }
static uint64_t f_CopyFileW(struct w_proz* w, struct interrupt_frame* f) { char a[300], b[300]; if (w_wstr(w, P1, a, sizeof a) < 0 || w_wstr(w, P2, b, sizeof b) < 0) return 0; return kopieren_core(w, a, b, (int)P3, 0); }
static uint64_t f_MoveFileA(struct w_proz* w, struct interrupt_frame* f) { char a[300], b[300]; if (w_str(w, P1, a, sizeof a) < 0 || w_str(w, P2, b, sizeof b) < 0) return 0; return kopieren_core(w, a, b, 1, 1); }
static uint64_t f_MoveFileW(struct w_proz* w, struct interrupt_frame* f) { char a[300], b[300]; if (w_wstr(w, P1, a, sizeof a) < 0 || w_wstr(w, P2, b, sizeof b) < 0) return 0; return kopieren_core(w, a, b, 1, 1); }
static uint64_t f_MoveFileExA(struct w_proz* w, struct interrupt_frame* f) { char a[300], b[300]; if (w_str(w, P1, a, sizeof a) < 0 || w_str(w, P2, b, sizeof b) < 0) return 0; return kopieren_core(w, a, b, !(P3 & 1), 1); }
static uint64_t f_MoveFileExW(struct w_proz* w, struct interrupt_frame* f) { char a[300], b[300]; if (w_wstr(w, P1, a, sizeof a) < 0 || w_wstr(w, P2, b, sizeof b) < 0) return 0; return kopieren_core(w, a, b, !(P3 & 1), 1); }
static uint64_t attr_core(struct w_proz* w, const char* n) {
    char hp[300]; int r = w_pfad(w, n, hp, sizeof hp, 0);
    if (r == 2 || r == 3 || r == 4) return 0x80;
    if (r != 0) { w_fehler(w, r == -3 ? ERR_ACCESS : ERR_PATH); return 0xFFFFFFFFu; }
    if (hp[3] == 0) return 0x10;
    struct vfs_dirent e; if (vfs_stat(hp, &e) != 0) { w_fehler(w, ERR_FILE); return 0xFFFFFFFFu; }
    uint32_t a = e.attributes & 0x37; return a ? a : 0x80;
}
static uint64_t f_GetFileAttributesA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return 0xFFFFFFFFu; return attr_core(w, n); }
static uint64_t f_GetFileAttributesW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0xFFFFFFFFu; uint64_t r = attr_core(w, n); if (strstr(n, ".pak")) { serial_debug_print("[windows] Attribute "); serial_debug_print(n); serial_debug_print(" -> "); serial_debug_put_hex(r, 8); serial_debug_print("\n"); } return r; }
static uint64_t attrex_core(struct w_proz* w, struct interrupt_frame* f, const char* n) {
    char hp[300]; int r = w_pfad(w, n, hp, sizeof hp, 0);
    if (r != 0 || !wl(w, P3, 36)) { w_fehler(w, r == -3 ? ERR_ACCESS : ERR_PATH); return 0; }
    struct vfs_dirent e; memset(&e, 0, sizeof e);
    if (hp[3] != 0 && vfs_stat(hp, &e) != 0) { w_fehler(w, ERR_FILE); return 0; }
    uint8_t* o = (uint8_t*)P3; memset(o, 0, 36);
    uint32_t a = hp[3] == 0 ? 0x10 : (e.attributes & 0x37); *(uint32_t*)o = a ? a : 0x80;
    uint64_t ft = fat_zu_filetime(e.date, e.time);   /* Erstellt @4, Zugriff @12, Geaendert @20 */
    *(uint64_t*)(o + 4) = e.erstellt ? fat_zu_filetime((uint16_t)(e.erstellt >> 16), (uint16_t)e.erstellt) : ft;
    *(uint64_t*)(o + 12) = e.zugriff ? fat_zu_filetime(e.zugriff, 0) : ft; *(uint64_t*)(o + 20) = ft;
    *(uint32_t*)(o + 28) = (uint32_t)(e.groesse >> 32); *(uint32_t*)(o + 32) = (uint32_t)e.groesse; return 1;   /* nFileSizeHigh/Low */
}
static uint64_t f_GetFileAttributesExA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return 0; return attrex_core(w, f, n); }
static uint64_t f_GetFileAttributesExW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0; uint64_t r = attrex_core(w, f, n); if (strstr(n, ".pak")) { serial_debug_print("[windows] AttributeEx "); serial_debug_print(n); serial_debug_print(" -> "); serial_debug_put_hex(r, 8); serial_debug_print("\n"); } return r; }
/* Aenderungszeit eines Datei-/Ordner-Handles aus dem FAT-Eintrag (vorher immer "jetzt": CPython hielt jede .py-Datei
 * fuer geaendert und uebersetzte sie bei jedem Start neu) */
uint64_t w_handle_filetime(struct w_h* h) {
    struct vfs_dirent e;
    if (h && h->pfad[0] && h->pfad[3] && vfs_stat(h->pfad, &e) == 0 && (e.date || e.time)) return fat_zu_filetime(e.date, e.time);
    return w_filetime_jetzt();
}
static uint64_t f_GetFileInformationByHandle(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h || !wl(w, P2, 52)) { w_fehler(w, ERR_HANDLE); return 0; }
    memset((void*)P2, 0, 52); *(uint32_t*)P2 = h->typ == WH_VERZ ? 0x10u : 0x20u; if (h->typ == WH_DATEI && h->fd >= 0) { uint64_t g = (uint64_t)groesse_von(h); *(uint32_t*)(P2 + 32) = (uint32_t)(g >> 32); *(uint32_t*)(P2 + 36) = (uint32_t)g; }   /* nFileSizeHigh @32, nFileSizeLow @36 (vorher stand die Groesse im High-Teil -> _wstat64 lieferte Unsinn, Steam: "missing or incorrect size") */
    { uint64_t t = w_handle_filetime(h); *(uint64_t*)(P2 + 4) = t; *(uint64_t*)(P2 + 12) = t; *(uint64_t*)(P2 + 20) = t; }
    *(uint32_t*)(P2 + 28) = 0x95050000u;   /* Datentraeger-Seriennummer */
    *(uint32_t*)(P2 + 40) = 1;
    { uint32_t hsh = 2166136261u; for (const char* c = h->pfad; *c; c++) hsh = (hsh ^ (uint8_t)*c) * 16777619u; *(uint32_t*)(P2 + 44) = 0; *(uint32_t*)(P2 + 48) = hsh; }   /* Dateinummer: Hash des Pfades */
    return 1;
}

static int wild(const char* m, const char* s) {
    for (; *m; m++) {
        if (m[0] == '.' && m[1] == '*' && !m[2] && !*s) return 1;   /* DOS: "*.*" passt auch auf Namen ohne Punkt (Ordner!) */
        if (*m == '*') { while (m[1] == '*') m++; if (!m[1]) return 1; for (; *s; s++) if (wild(m + 1, s)) return 1; return wild(m + 1, s); }
        char x = *m, y = *s; if (!y) return 0;
        if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32;
        if (x != '?' && x != y) return 0;
        s++;
    }
    return *s == 0;
}
static int find_weiter(struct w_proz* w, struct w_h* h, uint64_t out, int wide) {
    struct vfs_dirent e;
    for (;;) {
        if (vfs_readdir(h->fd, &e) != 0) { w_fehler(w, ERR_NOMORE); return 0; }
        if (!wild(h->muster, e.name)) continue;
        break;
    }
    int sz = wide ? 592 : 320;
    if (!wl(w, out, (uint64_t)sz)) { w_fehler(w, 998); return 0; }
    uint8_t* o = (uint8_t*)out; memset(o, 0, (size_t)sz);
    uint32_t a = e.attributes & 0x37; *(uint32_t*)o = a ? a : 0x80;
    uint64_t ft = fat_zu_filetime(e.date, e.time);
    *(uint64_t*)(o + 4) = e.erstellt ? fat_zu_filetime((uint16_t)(e.erstellt >> 16), (uint16_t)e.erstellt) : ft;
    *(uint64_t*)(o + 12) = e.zugriff ? fat_zu_filetime(e.zugriff, 0) : ft; *(uint64_t*)(o + 20) = ft;
    *(uint32_t*)(o + 28) = (uint32_t)(e.groesse >> 32); *(uint32_t*)(o + 32) = (uint32_t)e.groesse;
    if (wide) w_a2w(e.name, -1, (uint16_t*)(o + 44), 260); else kop((char*)(o + 44), 260, e.name);
    return 1;
}
static uint64_t findfirst_core(struct w_proz* w, const char* n, uint64_t out, int wide) {
    char hp[300]; int r = w_pfad(w, n, hp, sizeof hp, 0);
    if (r != 0) { w_fehler(w, r == -3 ? ERR_ACCESS : ERR_PATH); return INVALID_H; }
    int l = (int)strlen(hp); int s = l; while (s > 0 && hp[s - 1] != '\\') s--;
    char muster[64]; kop(muster, sizeof muster, hp + s);
    int has_wild = 0; for (int i = 0; muster[i]; i++) if (muster[i] == '*' || muster[i] == '?') has_wild = 1;
    char dir[300]; kop(dir, sizeof dir, hp); if (s > 3) dir[s - 1] = 0; else dir[s] = 0;
    if (!has_wild) {   /* genau ein Name */
        struct vfs_dirent e2; if (vfs_stat(hp, &e2) != 0 && !(l == 3)) { w_fehler(w, ERR_FILE); return INVALID_H; }
    }
    int d = vfs_opendir(dir); if (d < 0) { w_fehler(w, ERR_PATH); return INVALID_H; }
    int i = w_h_neu(w, WH_FIND); if (i < 0) { vfs_closedir(d); w_fehler(w, 4); return INVALID_H; }
    w->h[i].fd = d; kop(w->h[i].muster, sizeof w->h[i].muster, muster[0] ? muster : "*");
    if (!find_weiter(w, &w->h[i], out, wide)) { w_datei_schliessen(w, i); w_fehler(w, ERR_FILE); return INVALID_H; }
    return w_h_wert(i);
}
static uint64_t f_FindFirstFileA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return INVALID_H; return findfirst_core(w, n, P2, 0); }
static uint64_t f_FindFirstFileW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return INVALID_H; return findfirst_core(w, n, P2, 1); }
static uint64_t f_FindFirstFileExW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return INVALID_H; return findfirst_core(w, n, P3, 1); }
static uint64_t f_FindFirstFileExA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return INVALID_H; return findfirst_core(w, n, P3, 0); }
static uint64_t f_FindNextFileA(struct w_proz* w, struct interrupt_frame* f) { struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_FIND) { w_fehler(w, ERR_HANDLE); return 0; } return (uint64_t)find_weiter(w, h, P2, 0); }
static uint64_t f_FindNextFileW(struct w_proz* w, struct interrupt_frame* f) { struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_FIND) { w_fehler(w, ERR_HANDLE); return 0; } return (uint64_t)find_weiter(w, h, P2, 1); }
static uint64_t f_FindClose(struct w_proz* w, struct interrupt_frame* f) { struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_FIND) { w_fehler(w, ERR_HANDLE); return 0; } return (uint64_t)w_datei_schliessen(w, (int)(h - w->h)); }

static uint64_t fullpath_core(struct w_proz* w, struct interrupt_frame* f, const char* n, int wide) {
    char hp[300], vol[300]; int r = w_pfad(w, n, hp, sizeof hp, vol);
    if (r < 0) { w_fehler(w, ERR_PATH); return 0; }
    int l = (int)strlen(vol);
    if ((uint64_t)l + 1 > P2) return (uint64_t)l + 1;
    if (!wl(w, P3, (uint64_t)(l + 1) * (wide ? 2 : 1))) return 0;
    if (wide) w_a2w(vol, -1, (uint16_t*)P3, l + 1); else memcpy((void*)P3, vol, (size_t)l + 1);
    if (P4 && wl(w, P4, w->pe32 ? 4 : 8)) { int s = l; while (s > 0 && vol[s - 1] != '\\') s--; uint64_t fp = P3 + (uint64_t)s * (wide ? 2 : 1); if (w->pe32) *(uint32_t*)P4 = (uint32_t)fp; else *(uint64_t*)P4 = fp; }   /* lpFilePart: Zeigerbreite */
    return (uint64_t)l;
}
static uint64_t f_GetFullPathNameA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return 0; return fullpath_core(w, f, n, 0); }
static uint64_t f_GetFullPathNameW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0; return fullpath_core(w, f, n, 1); }
static uint64_t ausgabe_pfad(struct w_proz* w, uint64_t n, uint64_t buf, const char* s, int wide) {
    int l = (int)strlen(s);
    if ((uint64_t)l + 1 > n) return (uint64_t)l + 1;
    if (!wl(w, buf, (uint64_t)(l + 1) * (wide ? 2 : 1))) return 0;
    if (wide) w_a2w(s, -1, (uint16_t*)buf, l + 1); else memcpy((void*)buf, s, (size_t)l + 1);
    return (uint64_t)l;
}
static uint64_t f_GetCurrentDirectoryA(struct w_proz* w, struct interrupt_frame* f) { return ausgabe_pfad(w, P1, P2, w->cwd, 0); }
static uint64_t f_GetCurrentDirectoryW(struct w_proz* w, struct interrupt_frame* f) { return ausgabe_pfad(w, P1, P2, w->cwd, 1); }
static uint64_t setcwd_core(struct w_proz* w, const char* n) {
    char hp[300], vol[300]; int r = w_pfad(w, n, hp, sizeof hp, vol);
    if (r != 0) { w_fehler(w, ERR_PATH); return 0; }
    struct vfs_dirent e; if (hp[3] != 0 && (vfs_stat(hp, &e) != 0 || !(e.attributes & VFS_ATTR_DIRECTORY))) { w_fehler(w, ERR_PATH); return 0; }
    kop(w->cwd, sizeof w->cwd, vol); int l = (int)strlen(w->cwd); if (l > 3 && w->cwd[l - 1] == '\\') w->cwd[l - 1] = 0;
    return 1;
}
static uint64_t f_SetCurrentDirectoryA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return 0; return setcwd_core(w, n); }
static uint64_t f_SetCurrentDirectoryW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0; return setcwd_core(w, n); }
/* C:\TEMP bzw. TEMP(B) von Win95OS (im Programm Laufwerk Z:), siehe tempordner.h */
static uint64_t f_GetTempPathA(struct w_proz* w, struct interrupt_frame* f) { return ausgabe_pfad(w, P1, P2, w->temp_win[0] ? w->temp_win : "C:\\Users\\win95\\AppData\\Local\\Temp\\", 0) ; }
static uint64_t f_GetTempPathW(struct w_proz* w, struct interrupt_frame* f) { return ausgabe_pfad(w, P1, P2, w->temp_win[0] ? w->temp_win : "C:\\Users\\win95\\AppData\\Local\\Temp\\", 1); }
static uint64_t f_GetWindowsDirectoryA(struct w_proz* w, struct interrupt_frame* f) { return ausgabe_pfad(w, P2, P1, "C:\\Windows", 0); }
static uint64_t f_GetWindowsDirectoryW(struct w_proz* w, struct interrupt_frame* f) { return ausgabe_pfad(w, P2, P1, "C:\\Windows", 1); }
static uint64_t f_GetSystemDirectoryA(struct w_proz* w, struct interrupt_frame* f) { return ausgabe_pfad(w, P2, P1, "C:\\Windows\\System32", 0); }
static uint64_t f_GetSystemDirectoryW(struct w_proz* w, struct interrupt_frame* f) { return ausgabe_pfad(w, P2, P1, "C:\\Windows\\System32", 1); }
/* Laufwerke: C: (eigene Welt des Programms), Z: (= C: von Win95OS) und die eingehaengten Laufwerke D: bis Y: */
static char lw_buchst(struct w_proz* w, uint64_t p, int breit) {   /* Laufwerk aus "X:\\..." bzw. NULL = aktuelles */
    char s[16] = ""; if (p) { if ((breit ? w_wstr(w, p, s, sizeof s) : w_str(w, p, s, sizeof s)) < 0) return 0; }
    char b = (s[0] && s[1] == ':') ? s[0] : w->cwd[0];
    if (s[0] == '\\' && s[1] == '\\' && (s[2] == '?' || s[2] == '.') && s[3] == '\\' && s[4] && s[5] == ':') b = s[4];
    if (b >= 'a' && b <= 'z') b = (char)(b - 32);
    return b;
}
static uint32_t lw_typ(char b) {
    if (b == 'C' || b == 'Z') return 3;                        /* DRIVE_FIXED */
    if (!w_echtes_laufwerk(b)) return 1;                       /* DRIVE_NO_ROOT_DIR */
    if (vfs_netzlaufwerk_info(b, 0, 0)) return 4;              /* DRIVE_REMOTE */
    for (int i = 0; i < blockdev_anzahl(); i++) {
        const struct blockdev* d = blockdev_get(i);
        if (d && d->ata_drive == vfs_laufwerk_ata_drive(b)) { int bus = w_dt_bus(i); return bus == 7 || bus == 12 ? 2 : 3; }   /* DRIVE_REMOVABLE: USB, SD */
    }
    return 3;
}
static uint64_t f_GetDriveTypeA(struct w_proz* w, struct interrupt_frame* f) { return lw_typ(lw_buchst(w, P1, 0)); }
static uint64_t f_GetDriveTypeW(struct w_proz* w, struct interrupt_frame* f) { return lw_typ(lw_buchst(w, P1, 1)); }
static uint64_t f_GetLogicalDrives(struct w_proz* w, struct interrupt_frame* f) {
    (void)w; (void)f; uint32_t m = 0x04 | 0x02000000;
    for (char b = 'D'; b <= 'Y'; b++) if (w_echtes_laufwerk(b)) m |= 1u << (b - 'A');
    return m;
}
/* Freier Platz von Laufwerk C: aus dem Dateisystem (vorher fest 8 GB frei von 32 GB: der Steam-Installer zeigte "8.0GB") */
static uint64_t f_GetDiskFreeSpaceExW(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t gesamt = 32ULL << 30, frei = 8ULL << 30;
    char lw = lw_buchst(w, P1, 1); if (lw != 'C' && lw != 'Z' && !w_echtes_laufwerk(lw)) { w_fehler(w, ERR_PATH); return 0; }
    { uint64_t gs = 0, fr = 0; if (vfs_laufwerk_platz(lw == 'C' || lw == 'Z' ? 'C' : lw, &gs, &fr) == 0 && gs) { gesamt = gs; frei = fr; } }
    if (P2 && wl(w, P2, 8)) *(uint64_t*)P2 = frei;
    if (P3 && wl(w, P3, 8)) *(uint64_t*)P3 = gesamt;
    if (P4 && wl(w, P4, 8)) *(uint64_t*)P4 = frei;
    return 1;
}
static uint64_t f_GetDiskFreeSpaceExA(struct w_proz* w, struct interrupt_frame* f) {   /* wie W, Pfad als ANSI */
    char s[8] = ""; if (P1 && w_str(w, P1, s, sizeof s) < 0) return 0;
    char lw = s[0] && s[1] == ':' ? s[0] : w->cwd[0]; if (lw >= 'a' && lw <= 'z') lw = (char)(lw - 32);
    if (lw != 'C' && lw != 'Z' && !w_echtes_laufwerk(lw)) { w_fehler(w, ERR_PATH); return 0; }
    uint64_t gs = 32ULL << 30, fr = 8ULL << 30; { uint64_t g2 = 0, f2 = 0; if (vfs_laufwerk_platz(lw == 'Z' ? 'C' : lw, &g2, &f2) == 0 && g2) { gs = g2; fr = f2; } }
    if (P2 && wl(w, P2, 8)) *(uint64_t*)P2 = fr;
    if (P3 && wl(w, P3, 8)) *(uint64_t*)P3 = gs;
    if (P4 && wl(w, P4, 8)) *(uint64_t*)P4 = fr;
    return 1;
}
static uint64_t f_GetComputerNameA(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P2, 4) || !wl(w, P1, 8)) return 0;
    *(uint32_t*)P2 = 7; memcpy((void*)P1, "WIN95OS", 8); return 1;
}
static uint64_t f_GetUserNameA(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P2, 4) || !wl(w, P1, 8)) return 0;
    *(uint32_t*)P2 = 6; memcpy((void*)P1, "win95", 6); return 1;
}

/* ───── Zeichensatz-Umwandlung ───── */
static uint64_t f_MultiByteToWideChar(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t cp = (uint32_t)P1; int sl = (int)P4; uint64_t src = P3, dst = P5; int dl = (int)P6;
    if (!src) { w_fehler(w, ERR_PARAM); return 0; }
    if (sl < 0) { sl = 0; while (w_uok(w, src + (uint64_t)sl, 1) && ((const char*)src)[sl]) sl++; sl++; }
    if (!w_uok(w, src, (uint64_t)sl)) { w_fehler(w, ERR_PARAM); return 0; }
    const uint8_t* s = (const uint8_t*)src; int n = 0;
    if (dl > 0 && !w_uok(w, dst, (uint64_t)dl * 2)) { w_fehler(w, ERR_PARAM); return 0; }
    for (int i = 0; i < sl;) {
        uint32_t c = s[i++];
        if (cp == 65001 && c >= 0xC0) { int ex = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1; c &= (0x3F >> ex); for (int k = 0; k < ex && i < sl; k++) c = (c << 6) | (s[i++] & 0x3F); }
        if (c >= 0x10000) { c -= 0x10000; if (dl && n < dl) ((uint16_t*)dst)[n] = (uint16_t)(0xD800 + (c >> 10)); n++; c = 0xDC00 + (c & 0x3FF); }
        if (cp != 65001 && c >= 0x80 && c < 0xA0) { extern uint16_t w_cp1252_uni(uint8_t b); c = w_cp1252_uni((uint8_t)c); }   /* ACP 1252 */
        if (dl && n < dl) ((uint16_t*)dst)[n] = (uint16_t)c; else if (dl) { w_fehler(w, ERR_BUFFER); return 0; }
        n++;
    }
    return (uint64_t)n;
}
static uint64_t f_WideCharToMultiByte(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t cp = (uint32_t)P1; uint64_t src = P3; int sl = (int)P4; uint64_t dst = P5; int dl = (int)P6;
    if (!src) { w_fehler(w, ERR_PARAM); return 0; }
    if (sl < 0) { sl = 0; while (w_uok(w, src + (uint64_t)sl * 2, 2) && ((const uint16_t*)src)[sl]) sl++; sl++; }
    if (!w_uok(w, src, (uint64_t)sl * 2)) { w_fehler(w, ERR_PARAM); return 0; }
    if (dl > 0 && !w_uok(w, dst, (uint64_t)dl)) { w_fehler(w, ERR_PARAM); return 0; }
    const uint16_t* s = (const uint16_t*)src; int n = 0;
    for (int i = 0; i < sl; i++) {
        uint32_t c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < sl) { c = 0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00); i++; }
        uint8_t b[4]; int bn;
        if (cp == 65001) { if (c < 0x80) { b[0] = (uint8_t)c; bn = 1; } else if (c < 0x800) { b[0] = (uint8_t)(0xC0 | (c >> 6)); b[1] = (uint8_t)(0x80 | (c & 63)); bn = 2; } else if (c < 0x10000) { b[0] = (uint8_t)(0xE0 | (c >> 12)); b[1] = (uint8_t)(0x80 | ((c >> 6) & 63)); b[2] = (uint8_t)(0x80 | (c & 63)); bn = 3; } else { b[0] = (uint8_t)(0xF0 | (c >> 18)); b[1] = (uint8_t)(0x80 | ((c >> 12) & 63)); b[2] = (uint8_t)(0x80 | ((c >> 6) & 63)); b[3] = (uint8_t)(0x80 | (c & 63)); bn = 4; } }
        else { extern int w_cp1252(uint32_t c); int x = w_cp1252(c); if (x == -2) continue; b[0] = x < 0 ? '?' : (uint8_t)x; bn = 1; }   /* ACP 1252 */
        for (int k = 0; k < bn; k++) { if (dl) { if (n < dl) ((uint8_t*)dst)[n] = b[k]; else { w_fehler(w, ERR_BUFFER); return 0; } } n++; }
    }
    return (uint64_t)n;
}
static uint64_t f_GetACP(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1252; }
static uint64_t f_GetOEMCP(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 437; }
static uint64_t f_GetCPInfo(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P2, 20)) return 0;
    memset((void*)P2, 0, 20); *(uint32_t*)P2 = 1; ((uint8_t*)P2)[4] = '?'; return 1;
}
static uint64_t f_GetStringTypeW(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t src = P2; int n = (int)P3; uint64_t out = P4;
    if (!wl(w, src, (uint64_t)n * 2) || !wl(w, out, (uint64_t)n * 2)) return 0;
    for (int i = 0; i < n; i++) {
        uint16_t c = ((uint16_t*)src)[i], t = 0;
        if (c >= 'A' && c <= 'Z') t = 0x101; else if (c >= 'a' && c <= 'z') t = 0x102; else if (c >= '0' && c <= '9') t = 0x4;
        else if (c == ' ' || (c >= 9 && c <= 13)) t = 0x8; else if (c < 32) t = 0x20; else if (c < 128) t = 0x10;
        if ((c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f') || (c >= '0' && c <= '9')) t |= 0x80;
        if (c >= 'A' && c <= 'Z') t |= 0x100; ((uint16_t*)out)[i] = t;
    }
    return 1;
}
static uint64_t f_GetStringTypeA(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t src = P3; int n = (int)P4; uint64_t out = P5;
    if (n < 0) n = (int)strlen((const char*)src) + 1;
    if (!wl(w, src, (uint64_t)n) || !wl(w, out, (uint64_t)n * 2)) return 0;
    for (int i = 0; i < n; i++) {
        uint8_t c = ((uint8_t*)src)[i]; uint16_t t = 0;
        if (c >= 'A' && c <= 'Z') t = 0x101; else if (c >= 'a' && c <= 'z') t = 0x102; else if (c >= '0' && c <= '9') t = 0x4;
        else if (c == ' ' || (c >= 9 && c <= 13)) t = 0x8; else if (c < 32) t = 0x20; else if (c < 128) t = 0x10;
        ((uint16_t*)out)[i] = t;
    }
    return 1;
}
static uint64_t f_LCMapStringW(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t fl = (uint32_t)P2; uint64_t src = P3; int n = (int)P4; uint64_t dst = P5; int dl = (int)P6;
    if (n < 0) { n = 0; while (w_uok(w, src + (uint64_t)n * 2, 2) && ((uint16_t*)src)[n]) n++; n++; }
    if (!wl(w, src, (uint64_t)n * 2)) return 0;
    if (dl == 0) return (uint64_t)n;
    if (dl < n || !wl(w, dst, (uint64_t)n * 2)) { w_fehler(w, ERR_BUFFER); return 0; }
    for (int i = 0; i < n; i++) { uint16_t c = ((uint16_t*)src)[i]; if ((fl & 0x200) && c >= 'a' && c <= 'z') c -= 32; if ((fl & 0x100) && c >= 'A' && c <= 'Z') c += 32; ((uint16_t*)dst)[i] = c; }
    return (uint64_t)n;
}
static uint64_t f_LCMapStringEx(struct w_proz* w, struct interrupt_frame* f) { return f_LCMapStringW(w, f); }
static uint64_t f_CompareStringW(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t fl = (uint32_t)P2; uint64_t a = P3; int na = (int)P4, nb = (int)P6; uint64_t b = P5;
    if (na < 0) { na = 0; while (w_uok(w, a + (uint64_t)na * 2, 2) && ((uint16_t*)a)[na]) na++; }
    if (nb < 0) { nb = 0; while (w_uok(w, b + (uint64_t)nb * 2, 2) && ((uint16_t*)b)[nb]) nb++; }
    if (!wl(w, a, (uint64_t)na * 2) || !wl(w, b, (uint64_t)nb * 2)) return 0;
    for (int i = 0; i < na && i < nb; i++) {
        uint16_t x = ((uint16_t*)a)[i], y = ((uint16_t*)b)[i];
        if (fl & 1) { if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32; }
        if (x != y) return x < y ? 1 : 3;
    }
    return na == nb ? 2 : na < nb ? 1 : 3;
}
static uint64_t f_GetLocaleInfoW(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t t = (uint32_t)P2 & 0xFFFF; uint64_t buf = P3; int n = (int)P4; const char* s = "";
    if (t == 0x0E) s = "."; else if (t == 0x0F) s = ","; else if (t == 0x1004) s = "1252"; else if (t == 0x1009) s = "437"; else if (t == 0x5C) s = "en-US"; else s = "0";
    int l = (int)strlen(s) + 1; if (n == 0) return (uint64_t)l; if (n < l || !wl(w, buf, (uint64_t)l * 2)) { w_fehler(w, ERR_BUFFER); return 0; }
    w_a2w(s, -1, (uint16_t*)buf, l); return (uint64_t)l;
}
static uint64_t f_GetUserDefaultLCID(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0x409; }
static uint64_t f_lstrlenA(struct w_proz* w, struct interrupt_frame* f) { char t[2]; (void)t; uint64_t n = 0; while (w_uok(w, P1 + n, 1) && ((const char*)P1)[n]) n++; return n; }
static uint64_t f_lstrlenW(struct w_proz* w, struct interrupt_frame* f) { uint64_t n = 0; while (w_uok(w, P1 + n * 2, 2) && ((const uint16_t*)P1)[n]) n++; return n; }

static uint64_t f_InterlockedIncrement(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 4)) return 0; return (uint32_t)++*(int32_t*)P1; }
static uint64_t f_InterlockedDecrement(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 4)) return 0; return (uint32_t)--*(int32_t*)P1; }
static uint64_t f_InterlockedExchange(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 4)) return 0; int32_t o = *(int32_t*)P1; *(int32_t*)P1 = (int32_t)P2; return (uint32_t)o; }
static uint64_t f_InterlockedCompareExchange(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 4)) return 0; int32_t o = *(int32_t*)P1; if (o == (int32_t)P3) *(int32_t*)P1 = (int32_t)P2; return (uint32_t)o; }
static uint64_t f_InterlockedExchangeAdd(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 4)) return 0; int32_t o = *(int32_t*)P1; *(int32_t*)P1 = o + (int32_t)P2; return (uint32_t)o; }
static uint64_t f_InterlockedCompareExchange64(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 8)) return 0; uint64_t o = *(uint64_t*)P1; if (o == P3) *(uint64_t*)P1 = P2; return o; }
static uint64_t f_InterlockedExchange64(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 8)) return 0; uint64_t o = *(uint64_t*)P1; *(uint64_t*)P1 = P2; return o; }
static uint64_t f_FormatMessageA(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t fl = (uint32_t)P1; uint64_t buf = P5; uint32_t n = (uint32_t)P6; char m[40]; int l = 0; const char* t = "Fehler "; while (*t) m[l++] = *t++;
    uint32_t v = (uint32_t)P3; char q[12]; int qn = 0; do { q[qn++] = (char)('0' + v % 10); v /= 10; } while (v); while (qn) m[l++] = q[--qn]; m[l++] = '\r'; m[l++] = '\n'; m[l] = 0;
    if (fl & 0x100) { uint64_t p = w_alloc(w, (uint64_t)l + 1, 0); if (!p || !wl(w, buf, w->pe32 ? 4 : 8)) return 0; memcpy((void*)p, m, (size_t)l + 1); if (w->pe32) *(uint32_t*)buf = (uint32_t)p; else *(uint64_t*)buf = p; return (uint64_t)l; }
    if (n < (uint32_t)l + 1 || !wl(w, buf, (uint64_t)l + 1)) { w_fehler(w, ERR_BUFFER); return 0; }
    memcpy((void*)buf, m, (size_t)l + 1); return (uint64_t)l;
}

#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
const struct w_api w_api_k32[] = {
    A(GetModuleHandleA), A(GetModuleHandleW), A(GetModuleHandleExW), A(GetModuleHandleExA), A(LoadLibraryA), A(LoadLibraryW), AL(LoadLibraryExA, f_LoadLibraryA), AL(LoadLibraryExW, f_LoadLibraryW), A(FreeLibrary), A(GetProcAddress),
    A(GetModuleFileNameA), A(GetModuleFileNameW), A(GetCurrentProcess), A(GetCurrentThread), A(GetCurrentProcessId), A(GetCurrentThreadId),
    A(ExitProcess), A(TerminateProcess), A(GetLastError), A(SetLastError), A(GetVersion), A(GetVersionExA), A(GetVersionExW), A(RtlGetVersion),
    A(IsProcessorFeaturePresent), AL(GetStartupInfoA, f_GetStartupInfo), AL(GetStartupInfoW, f_GetStartupInfo), A(GetCommandLineA), A(GetCommandLineW),
    A(GetEnvironmentStringsA), A(GetEnvironmentStringsW), AL(GetEnvironmentStrings, f_GetEnvironmentStringsA), AL(FreeEnvironmentStringsA, f_FreeEnvironmentStrings), AL(FreeEnvironmentStringsW, f_FreeEnvironmentStrings),
    A(GetEnvironmentVariableA), A(GetEnvironmentVariableW), A(SetEnvironmentVariableA), A(SetEnvironmentVariableW),
    A(HeapCreate), AL(HeapDestroy, f_Nop1), A(GetProcessHeap), A(HeapAlloc), A(HeapFree), A(HeapReAlloc), A(HeapSize), AL(HeapValidate, f_Nop1), AL(HeapSetInformation, f_Nop1), AL(HeapLock, f_Nop1), AL(HeapUnlock, f_Nop1),
    A(LocalAlloc), A(LocalFree), A(LocalReAlloc), A(LocalSize), AL(GlobalAlloc, f_LocalAlloc), AL(GlobalFree, f_LocalFree), AL(GlobalReAlloc, f_LocalReAlloc), AL(GlobalSize, f_LocalSize), A(GlobalLock), AL(GlobalUnlock, f_Nop1),
    A(VirtualAlloc), A(VirtualFree), A(VirtualProtect), A(VirtualQuery), A(GlobalMemoryStatusEx), A(GetSystemInfo), A(GetNativeSystemInfo),
    A(TlsAlloc), A(TlsFree), A(TlsGetValue), A(TlsSetValue), A(FlsAlloc), A(FlsFree), A(FlsGetValue), AL(FlsGetValue2, f_FlsGetValue), A(FlsSetValue),
    A(Sleep), AL(SleepEx, f_Sleep), A(SwitchToThread), A(GetTickCount), A(GetTickCount64), A(QueryPerformanceCounter), A(QueryPerformanceFrequency), A(GetSystemTimeAsFileTime), AL(GetSystemTimePreciseAsFileTime, f_GetSystemTimeAsFileTime),
    A(GetSystemTime), AL(GetLocalTime, f_GetSystemTime), A(FileTimeToSystemTime),
    A(GetStdHandle), AL(SetStdHandle, f_Nop1), A(GetConsoleMode), A(SetConsoleMode), A(GetConsoleScreenBufferInfo), A(GetConsoleCP), AL(GetConsoleOutputCP, f_GetConsoleCP), AL(SetConsoleCP, f_Nop1), AL(SetConsoleOutputCP, f_Nop1),
    A(WriteConsoleA), A(WriteConsoleW), A(ReadConsoleA), A(ReadConsoleW), A(GetConsoleTitleW), A(GetConsoleTitleA), AL(SetConsoleTitleA, f_Nop1), AL(SetConsoleTitleW, f_Nop1), AL(SetConsoleTextAttribute, f_Nop1), AL(SetConsoleCtrlHandler, f_Nop1),
    AL(AllocConsole, f_Nop1), AL(FreeConsole, f_Nop1), AL(AttachConsole, f_Nop1), AL(GetConsoleWindow, f_Nop0), A(GetFileType), A(OutputDebugStringA), A(OutputDebugStringW),
    A(CreateFileA), A(CreateFileW), A(CloseHandle), A(WriteFile), A(ReadFile), A(SetFilePointer), A(SetFilePointerEx), A(GetFileSize), A(GetFileSizeEx), A(SetEndOfFile), AL(FlushFileBuffers, f_Nop1),
    A(DeleteFileA), A(DeleteFileW), A(CreateDirectoryA), A(CreateDirectoryW), A(RemoveDirectoryA), A(RemoveDirectoryW), A(CopyFileA), A(CopyFileW), A(MoveFileA), A(MoveFileW), A(MoveFileExA), A(MoveFileExW), A(SetFileAttributesA), A(SetFileAttributesW), A(SetFileTime),
    A(GetFileAttributesA), A(GetFileAttributesW), A(GetFileAttributesExA), A(GetFileAttributesExW), A(GetFileInformationByHandle),
    A(FindFirstFileA), A(FindFirstFileW), A(FindFirstFileExA), A(FindFirstFileExW), A(FindNextFileA), A(FindNextFileW), A(FindClose),
    A(GetFullPathNameA), A(GetFullPathNameW), A(GetCurrentDirectoryA), A(GetCurrentDirectoryW), A(SetCurrentDirectoryA), A(SetCurrentDirectoryW),
    A(GetTempPathA), A(GetTempPathW), AL(GetTempPath2W, f_GetTempPathW), AL(GetTempPath2A, f_GetTempPathA), A(GetWindowsDirectoryA), A(GetWindowsDirectoryW), A(GetSystemDirectoryA), A(GetSystemDirectoryW), A(GetDriveTypeA), A(GetDriveTypeW), A(GetLogicalDrives), A(GetDiskFreeSpaceExA), A(GetDiskFreeSpaceExW),
    A(GetComputerNameA), A(GetUserNameA),
    A(MultiByteToWideChar), A(WideCharToMultiByte), A(GetACP), A(GetOEMCP), A(GetCPInfo), AL(IsValidCodePage, f_Nop1), A(GetStringTypeW), A(GetStringTypeA), A(LCMapStringW), A(LCMapStringEx), A(CompareStringW), A(GetLocaleInfoW),
    A(GetUserDefaultLCID), AL(GetSystemDefaultLCID, f_GetUserDefaultLCID), AL(GetThreadLocale, f_GetUserDefaultLCID), AL(IsDBCSLeadByteEx, f_Nop0), AL(IsDBCSLeadByte, f_Nop0), A(lstrlenA), A(lstrlenW),
    AL(IsDebuggerPresent, f_Nop0), AL(RtlDllShutdownInProgress, f_Nop0), A(GetNumaHighestNodeNumber), A(GetNumaProcessorNodeEx), A(GetCurrentProcessorNumberEx), A(GetThreadIdealProcessorEx), A(SetThreadIdealProcessorEx), A(GetProcessGroupAffinity), A(GetEnabledXStateFeatures), A(GetLargePageMinimum), AL(SetThreadGroupAffinity, f_Nop1), AL(FlushProcessWriteBuffers, f_Nop0), AL(SetXStateFeaturesMask, f_Nop1), AL(SetErrorMode, f_Nop0), A(SetThreadErrorMode), A(GetThreadErrorMode), AL(GetErrorMode, f_Nop0), A(WerGetFlags), AL(WerSetFlags, f_Nop0), A(RaiseFailFastException), AL(DisableThreadLibraryCalls, f_Nop1), AL(SetThreadStackGuarantee, f_Nop1),
    AL(EncodePointer, f_Ident1), AL(DecodePointer, f_Ident1), 
    A(InterlockedIncrement), A(InterlockedDecrement), A(InterlockedExchange), A(InterlockedCompareExchange), A(InterlockedExchangeAdd), A(InterlockedCompareExchange64), A(InterlockedExchange64),
    A(FormatMessageA), AL(SetThreadPriority, f_Nop1), AL(GetThreadPriority, f_Nop0), AL(GetProcessAffinityMask, f_Nop0), AL(SetProcessWorkingSetSize, f_Nop1), AL(GetCurrentPackageId, f_Nop0),
};
const int w_api_k32_n = (int)(sizeof w_api_k32 / sizeof w_api_k32[0]);
