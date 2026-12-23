/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: Kindprozesse (CreateProcess), Prozess-Handles, anonyme Pipes, Umleitung der Standard-Ein-/Ausgabe (Stufe 2e).
 * Alle Aufrufe laufen unter der grossen Kernel-Sperre. */
#include "windows_abi.h"
#include "explorer.h"
#include "task.h"
#include "vfs.h"
#include "timer.h"
#include "string.h"
#include "serial.h"
#include "smp_lock.h"
#include "heap.h"

#define ERR_FILE 2
#define ERR_HANDLE 6
#define ERR_NOMEM 8
#define ERR_BADEXE 193
#define ERR_PARAM 87
#define INVALID_H ((uint64_t)-1)
#define INF 0xFFFFFFFFu
#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
#define P9  (*(uint64_t*)(f->rsp + 0x48))
#define P10 (*(uint64_t*)(f->rsp + 0x50))
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }

/* ───── Pipes ───── */
#define PIPE_KAP 65536
#define MAXPIPE 512   /* war 24: jede benannte Pipe belegt zwei, Chromium (Mojo) braucht je Kindprozess mehrere - bei 12 gleichzeitigen scheiterte CreateNamedPipe mit "Speichermangel" */
struct pipe { int benutzt; uint8_t* buf; uint32_t r, n; int lr, lw; };
static struct pipe pipes[MAXPIPE];

static int pipe_neu(void) {
    for (int i = 0; i < MAXPIPE; i++) if (!pipes[i].benutzt) {
        uint8_t* b = kmalloc(PIPE_KAP); if (!b) return -1;
        memset(&pipes[i], 0, sizeof pipes[i]); pipes[i].buf = b; pipes[i].benutzt = 1; return i;
    }
    return -1;
}
static void pipe_pruefen(int i) { struct pipe* p = &pipes[i]; if (p->benutzt && p->lr <= 0 && p->lw <= 0) { kfree(p->buf); memset(p, 0, sizeof *p); } }
struct pa { struct pipe* p; };
static int bed_lesen(struct w_proz* w, void* a) { (void)w; struct pipe* p = ((struct pa*)a)->p; return p->n > 0 || p->lw <= 0; }
static int bed_schreiben(struct w_proz* w, void* a) { (void)w; struct pipe* p = ((struct pa*)a)->p; return p->n < PIPE_KAP || p->lr <= 0; }

/* ───── Prozesstabelle ───── */
#define MAXPT 128   /* Prozesseintraege (Handles auf beendete Prozesse halten sie fest; war 32) */
struct pt { int benutzt; uint32_t pid; int fertig; uint32_t code; int hrefs; };
static struct pt ptab[MAXPT];

int w_proc_fertig(struct w_h* h) { int i = h->zaehler; return i >= 0 && i < MAXPT && ptab[i].benutzt && ptab[i].fertig; }
void w_proz_ende_melden(struct w_proz* w) {
    if (w->pt1 <= 0) return;
    struct pt* t = &ptab[w->pt1 - 1];
    t->fertig = 1; t->code = w->exit_code; w->pt1 = 0;
    if (t->hrefs <= 0) memset(t, 0, sizeof *t);
    w_alle_wecken();
}

static void np_los(struct w_h* h);
static void np_dup(struct w_h* h);
void w_obj_dup(struct w_h* h) {
    if (h->typ == WH_EREIGNIS) { w_ev_dup(h); return; }
    if (h->typ == WH_MAP) { w_sek_dup(h); return; }
    if (h->typ == WH_SOCK) { w_obj_sock_ref(h); return; }
    if (h->typ == WH_NPIPE) { np_dup(h); return; }
    if (h->typ == WH_PIPE_R && h->zaehler >= 0) pipes[h->zaehler].lr++;
    else if (h->typ == WH_PIPE_W && h->zaehler >= 0) pipes[h->zaehler].lw++;
    else if (h->typ == WH_PROC && h->zaehler >= 0 && h->zaehler < MAXPT) ptab[h->zaehler].hrefs++;
}
void w_obj_loslassen(struct w_h* h) {
    if (h->typ == WH_EREIGNIS) { w_ev_los(h); return; }
    if (h->typ == WH_MAP) { w_sek_los(h); return; }
    if (h->typ == WH_SOCK) { w_obj_sock_los(h); return; }
    if (h->typ == WH_NPIPE) { np_los(h); return; }
    if (h->typ == WH_PIPE_R && h->zaehler >= 0 && h->zaehler < MAXPIPE) { pipes[h->zaehler].lr--; pipe_pruefen(h->zaehler); w_alle_wecken(); }
    else if (h->typ == WH_PIPE_W && h->zaehler >= 0 && h->zaehler < MAXPIPE) { pipes[h->zaehler].lw--; pipe_pruefen(h->zaehler); w_alle_wecken(); }
    else if (h->typ == WH_PROC && h->zaehler >= 0 && h->zaehler < MAXPT) { struct pt* t = &ptab[h->zaehler]; if (--t->hrefs <= 0 && t->fertig) memset(t, 0, sizeof *t); }
}

/* Strom-Zugriff fuer umgeleitete Standard-Handles */
int w_strom_schreiben(struct w_proz* w, struct w_h* h, const char* s, int n) {
    if (h->typ == WH_DATEI) {
        if (h->fd < 0) return n;
        if (h->angehaengt) vfs_seek(h->fd, 0, VFS_SEEK_END);
        int done = 0; while (done < n) { int r = vfs_write(h->fd, s + done, (size_t)(n - done)); if (r <= 0) break; done += r; }
        return done;
    }
    if (h->typ != WH_PIPE_W || h->zaehler < 0) return -1;
    struct pipe* p = &pipes[h->zaehler]; int done = 0;
    while (done < n) {
        struct pa a = { p };
        w_blockieren(w, INF, bed_schreiben, &a);
        if (p->lr <= 0) return done ? done : -1;
        uint32_t k = (uint32_t)(n - done); if (k > PIPE_KAP - p->n) k = PIPE_KAP - p->n;
        for (uint32_t i = 0; i < k; i++) p->buf[(p->r + p->n + i) % PIPE_KAP] = (uint8_t)s[done + (int)i];
        p->n += k; done += (int)k; w_alle_wecken();
    }
    return done;
}
int w_strom_lesen(struct w_proz* w, struct w_h* h, char* out, int max) {
    if (h->typ == WH_DATEI) { if (h->fd < 0) return 0; int r = vfs_read(h->fd, out, (size_t)max); return r < 0 ? 0 : r; }
    if (h->typ != WH_PIPE_R || h->zaehler < 0) return -1;
    struct pipe* p = &pipes[h->zaehler]; struct pa a = { p };
    w_blockieren(w, INF, bed_lesen, &a);
    uint32_t k = p->n < (uint32_t)max ? p->n : (uint32_t)max;
    for (uint32_t i = 0; i < k; i++) out[i] = (char)p->buf[(p->r + i) % PIPE_KAP];
    p->r = (p->r + k) % PIPE_KAP; p->n -= k;
    if (k) w_alle_wecken();
    return (int)k;
}

static uint64_t f_CreatePipe(struct w_proz* w, struct interrupt_frame* f) {   /* (*hRead, *hWrite, attr, size) */
    if (!wl(w, P1, w->pe32 ? 4 : 8) || !wl(w, P2, w->pe32 ? 4 : 8)) { w_fehler(w, ERR_PARAM); return 0; }
    int pi = pipe_neu(); if (pi < 0) { w_fehler(w, ERR_NOMEM); return 0; }
    int r = w_h_neu(w, WH_PIPE_R), s = r < 0 ? -1 : w_h_neu(w, WH_PIPE_W);
    if (r < 0 || s < 0) { if (r >= 0) w->h[r].typ = WH_FREI; pipes[pi].lr = pipes[pi].lw = 0; pipe_pruefen(pi); w_fehler(w, ERR_NOMEM); return 0; }
    w->h[r].zaehler = pi; w->h[s].zaehler = pi; pipes[pi].lr = 1; pipes[pi].lw = 1;
    w->h[r].erben = w->h[s].erben = w_sa_erben(w, P3);
    if (w->pe32) { *(uint32_t*)P1 = (uint32_t)w_h_wert(r); *(uint32_t*)P2 = (uint32_t)w_h_wert(s); }   /* 32-Bit-Programm: Handles sind 4 Byte gross */
    else { *(uint64_t*)P1 = w_h_wert(r); *(uint64_t*)P2 = w_h_wert(s); }
    return 1;
}
static uint64_t f_PeekNamedPipe(struct w_proz* w, struct interrupt_frame* f) {   /* (h, buf, bufsize, *gelesen, *verfuegbar, *rest) */
    struct w_h* h = w_h_hol(w, P1);
    if (!h || h->typ != WH_PIPE_R) { w_fehler(w, 109); return 0; }
    struct pipe* p = &pipes[h->zaehler];
    if (p->n == 0 && p->lw <= 0) { w_fehler(w, 109); return 0; }
    uint32_t k = 0;
    if (P2 && P3 && wl(w, P2, (uint32_t)P3)) { k = p->n < (uint32_t)P3 ? p->n : (uint32_t)P3; for (uint32_t i = 0; i < k; i++) ((uint8_t*)P2)[i] = p->buf[(p->r + i) % PIPE_KAP]; }
    if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = k;
    if (P5 && wl(w, P5, 4)) *(uint32_t*)P5 = p->n;
    if (P6 && wl(w, P6, 4)) *(uint32_t*)P6 = 0;
    return 1;
}
static uint64_t f_GetNamedPipeInfo(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }

/* ───── Benannte Pipes (Nov 2026) ─────
 * Ein Server legt mit CreateNamedPipe eine Instanz an, ein Client oeffnet sie mit CreateFile("\\.\pipe\name").
 * Getragen von den anonymen Pipes oben: "ein" = Client -> Server, "aus" = Server -> Client. Der Client einer
 * eingehenden Pipe (PIPE_ACCESS_INBOUND) bekommt ein gewoehnliches Schreib-Handle (WH_PIPE_W) - es laesst sich wie bei
 * CreatePipe an Kindprozesse als Standardausgabe vererben (so faengt ninja die Ausgabe seiner Befehle auf).
 * OVERLAPPED: ConnectNamedPipe und ReadFile ohne Daten melden ERROR_IO_PENDING; abgeschlossen werden sie im Adressraum
 * des Besitzers (w_npipe_abschliessen: beim Warten am Abschlussport und in GetOverlappedResult), mit Paket am Port. */
#define MAXNP 128   /* war 16 - Chromium verbindet jeden Kindprozess (und crashpad) ueber benannte Pipes */
struct npipe {
    int benutzt, modus, ein, aus, verbunden, server_offen, client_da;
    int server_refs;   /* Server-Handles auf diese Instanz (DuplicateHandle, Vererbung an Kindprozesse) */
    char name[96];
    struct w_proz* cw; uint64_t c_h, c_ov;                                 /* ausstehendes ConnectNamedPipe */
    /* ausstehendes ReadFile je Seite ([0] = Server, [1] = Client): Mojo (Chromium) liest auf BEIDEN Seiten gleichzeitig
     * ueberlappt - vorher gab es einen gemeinsamen Platz, und die zweite Seite bekam ERROR_PIPE_BUSY */
    struct { struct w_proz* w; uint64_t h, ov, buf; uint32_t len; } r[2];
};
static struct npipe npipes[MAXNP];
static int kl_gleich(const char* a, const char* b) {
    for (; *a && *b; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x == '/') x = '\\'; if (y == '/') y = '\\'; if (x != y) return 0; }
    return *a == *b;
}
static const char* pipe_name(const char* n) {   /* "\\.\pipe\x" -> "x", sonst 0 */
    const char* v = "\\\\.\\pipe\\"; int i = 0;
    for (; v[i]; i++) { char c = n[i]; if (c == '/') c = '\\'; if (c >= 'A' && c <= 'Z') c += 32; if (c != v[i] && !(i == 2 && c == '?')) return 0; }   /* \\?\pipe\ = \\.\pipe\ (libuv benutzt diese Schreibweise) */
    return n + i;
}
static void ov_setzen(struct w_proz* w, uint64_t ov, uint64_t status, uint64_t n) {
    if (!ov || !w_uok(w, ov, w->pe32 ? 20 : 32)) return;
    if (w->pe32) { *(uint32_t*)ov = (uint32_t)status; *(uint32_t*)(ov + 4) = (uint32_t)n; }
    else { *(uint64_t*)ov = status; *(uint64_t*)(ov + 8) = n; }
}
static void ov_melden(struct w_proz* w, uint64_t handle, uint64_t ov, uint64_t status, uint32_t n, uint32_t fehler) {
    ov_setzen(w, ov, status, n);
    if (ov && w_uok(w, ov, w->pe32 ? 20 : 32)) { uint64_t ev = w->pe32 ? *(uint32_t*)(ov + 16) : *(uint64_t*)(ov + 24); if (ev) w_ereignis_setzen(w, ev & ~1ULL); }
    w_iocp_melden(w, handle, ov, n, fehler);
}
int w_npipe_name(struct w_h* h, char* out, int max);
static struct npipe* np_von(struct w_h* h);
int w_npipe_name(struct w_h* h, char* out, int max) { struct npipe* p = np_von(h); if (!p) return -1; w_kopie(out, max, p->name); return (int)strlen(out); }
static struct npipe* np_von(struct w_h* h) { int i = h->zaehler; return (h->typ == WH_NPIPE && i >= 0 && i < MAXNP && npipes[i].benutzt) ? &npipes[i] : 0; }

static uint64_t np_anlegen(struct w_proz* w, struct interrupt_frame* f, const char* n) {   /* (Name, OpenMode, PipeMode, Instanzen, Aus, Ein, Frist, sa) */
    const char* name = pipe_name(n);
    if (!name || !*name) { w_fehler(w, 123); return w->pe32 ? 0xFFFFFFFFu : INVALID_H; }   /* ERROR_INVALID_NAME */
    int k = -1; for (int i = 0; i < MAXNP; i++) if (!npipes[i].benutzt) { k = i; break; }
    int hi = k < 0 ? -1 : w_h_neu(w, WH_NPIPE);
    if (hi < 0) { w_fehler(w, ERR_NOMEM); return w->pe32 ? 0xFFFFFFFFu : INVALID_H; }
    struct npipe* p = &npipes[k]; memset(p, 0, sizeof *p);
    p->modus = (int)(P2 & 3); if (!p->modus) p->modus = 3;
    p->ein = p->aus = -1;
    if (p->modus & 1) { p->ein = pipe_neu(); if (p->ein >= 0) pipes[p->ein].lr = 1; }   /* Server liest */
    if (p->modus & 2) { p->aus = pipe_neu(); if (p->aus >= 0) pipes[p->aus].lw = 1; }  /* Server schreibt */
    if (((p->modus & 1) && p->ein < 0) || ((p->modus & 2) && p->aus < 0)) {
        if (p->ein >= 0) { pipes[p->ein].lr = 0; pipe_pruefen(p->ein); } if (p->aus >= 0) { pipes[p->aus].lw = 0; pipe_pruefen(p->aus); }
        w->h[hi].typ = WH_FREI; w_fehler(w, ERR_NOMEM); return w->pe32 ? 0xFFFFFFFFu : INVALID_H;
    }
    w_kopie(p->name, sizeof p->name, name); p->benutzt = 1; p->server_offen = 1; p->server_refs = 1;
    w->h[hi].zaehler = k; w->h[hi].fd = 0;   /* fd 0 = Server, 1 = Client (Duplex) */
    w->h[hi].erben = w_sa_erben(w, P8);
    return w_h_wert(hi);
}
static uint64_t f_CreateNamedPipeA(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_str(w, P1, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return INVALID_H; } return np_anlegen(w, f, n); }
static uint64_t f_CreateNamedPipeW(struct w_proz* w, struct interrupt_frame* f) { char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return INVALID_H; } return np_anlegen(w, f, n); }

int w_npipe_oeffnen(struct w_proz* w, const char* n, uint32_t zugriff, uint32_t* fehler) {
    const char* name = pipe_name(n); if (!name) { *fehler = ERR_FILE; return -1; }
    struct npipe* p = 0; int gefunden = 0;
    for (int i = 0; i < MAXNP; i++) if (npipes[i].benutzt && npipes[i].server_offen && kl_gleich(npipes[i].name, name)) { gefunden = 1; if (!npipes[i].client_da) { p = &npipes[i]; break; } }
    if (!p) { *fehler = gefunden ? 231 : ERR_FILE; return -1; }   /* ERROR_PIPE_BUSY / nicht vorhanden */
    int k = (int)(p - npipes), hi;
    int lesen = (zugriff & 0x80000000u) != 0 || (zugriff & 1), schreiben = (zugriff & 0x40000000u) != 0 || (zugriff & 2);
    if (p->modus == 1 || (schreiben && !lesen && p->ein >= 0)) {          /* Client schreibt nur: gewoehnliches Schreib-Ende */
        hi = w_h_neu(w, WH_PIPE_W); if (hi < 0) { *fehler = ERR_NOMEM; return -1; }
        w->h[hi].zaehler = p->ein; pipes[p->ein].lw++;
    } else if (p->modus == 2 || (lesen && !schreiben && p->aus >= 0)) {   /* Client liest nur */
        hi = w_h_neu(w, WH_PIPE_R); if (hi < 0) { *fehler = ERR_NOMEM; return -1; }
        w->h[hi].zaehler = p->aus; pipes[p->aus].lr++;
    } else {                                                                /* beides */
        hi = w_h_neu(w, WH_NPIPE); if (hi < 0) { *fehler = ERR_NOMEM; return -1; }
        w->h[hi].zaehler = k; w->h[hi].fd = 1;
        if (p->ein >= 0) pipes[p->ein].lw++;
        if (p->aus >= 0) pipes[p->aus].lr++;
    }
    p->client_da = 1; p->verbunden = 1;
    w_alle_wecken();
    *fehler = 0; return hi;
}

/* Zustand einer Lese-Seite: Daten da (>0), Gegenseite weg (-1), warten (0) */
static int np_lesbar(struct npipe* p, int client) {
    int pi = client ? p->aus : p->ein; if (pi < 0) return -1;
    if (pipes[pi].n > 0) return 1;
    if (!p->verbunden) return 0;
    return pipes[pi].lw <= 0 ? -1 : 0;
}
static uint32_t np_kopieren(struct npipe* p, int client, uint8_t* out, uint32_t max) {
    struct pipe* q = &pipes[client ? p->aus : p->ein];
    uint32_t k = q->n < max ? q->n : max;
    for (uint32_t i = 0; i < k; i++) out[i] = q->buf[(q->r + i) % PIPE_KAP];
    q->r = (q->r + k) % PIPE_KAP; q->n -= k;
    if (k) w_alle_wecken();
    return k;
}
void w_npipe_abschliessen(struct w_proz* w) {
    for (int i = 0; i < MAXNP; i++) {
        struct npipe* p = &npipes[i]; if (!p->benutzt) continue;
        if (p->cw == w && p->verbunden) { p->cw = 0; ov_melden(w, p->c_h, p->c_ov, 0, 0, 0); }
        for (int c = 0; c < 2; c++) if (p->r[c].w == w) {
            int z = np_lesbar(p, c);
            if (z > 0) {
                uint32_t k = w_uok(w, p->r[c].buf, p->r[c].len) ? np_kopieren(p, c, (uint8_t*)p->r[c].buf, p->r[c].len) : 0;
                p->r[c].w = 0; ov_melden(w, p->r[c].h, p->r[c].ov, 0, k, 0);
            } else if (z < 0) { p->r[c].w = 0; ov_melden(w, p->r[c].h, p->r[c].ov, 0xC000014Bu, 0, 109); }   /* STATUS_PIPE_BROKEN */
        }
    }
}
struct np_warte { struct npipe* p; int client; };
static int bed_np(struct w_proz* w, void* a) { struct np_warte* x = a; (void)w; return np_lesbar(x->p, x->client) != 0; }
static int bed_np_verb(struct w_proz* w, void* a) { (void)w; return ((struct npipe*)a)->verbunden; }

uint64_t w_npipe_rw(struct w_proz* w, uint64_t handle, struct w_h* h, uint64_t buf, uint32_t n, uint64_t bytes_aus, uint64_t ov, int schreiben) {
    struct npipe* p = np_von(h); if (!p) { w_fehler(w, ERR_HANDLE); return 0; }
    int client = h->fd == 1;
    if (bytes_aus && w_uok(w, bytes_aus, 4)) *(uint32_t*)bytes_aus = 0;
    if (schreiben) {
        int pi = client ? p->ein : p->aus;
        if (pi < 0) { w_fehler(w, 5); return 0; }
        if (!p->verbunden) { w_fehler(w, 536); return 0; }   /* ERROR_PIPE_LISTENING */
        struct w_h t; memset(&t, 0, sizeof t); t.typ = WH_PIPE_W; t.zaehler = pi;
        int r = w_strom_schreiben(w, &t, (const char*)buf, (int)n);
        if (r < 0) { w_fehler(w, 232); return 0; }   /* ERROR_NO_DATA: Gegenseite geschlossen */
        if (bytes_aus && w_uok(w, bytes_aus, 4)) *(uint32_t*)bytes_aus = (uint32_t)r;
        if (ov) ov_melden(w, handle, ov, 0, (uint32_t)r, 0);
        return 1;
    }
    int z = np_lesbar(p, client);
    if (z == 0 && ov) {   /* nichts da: ausstehend */
        if (p->r[client].w) { serial_debug_print("[windows] npipe: zweiter Lesevorgang (231)\n"); w_fehler(w, 231); return 0; }   /* auf dieser Seite liest schon jemand */
        p->r[client].w = w; p->r[client].h = handle; p->r[client].ov = ov; p->r[client].buf = buf; p->r[client].len = n;
        ov_setzen(w, ov, 0x103, 0);
        w_fehler(w, 997); return 0;   /* ERROR_IO_PENDING */
    }
    if (z == 0) { struct np_warte x = { p, client }; w_blockieren(w, INF, bed_np, &x); z = np_lesbar(p, client); }
    if (z < 0) { w_fehler(w, 109); return 0; }   /* ERROR_BROKEN_PIPE */
    uint32_t k = np_kopieren(p, client, (uint8_t*)buf, n);
    if (bytes_aus && w_uok(w, bytes_aus, 4)) *(uint32_t*)bytes_aus = k;
    if (ov) ov_melden(w, handle, ov, 0, k, 0);
    return 1;
}
static uint64_t f_ConnectNamedPipe(struct w_proz* w, struct interrupt_frame* f) {   /* (h, OVERLAPPED*) */
    struct w_h* h = w_h_hol(w, P1); struct npipe* p = h ? np_von(h) : 0;
    if (!p || h->fd != 0) { w_fehler(w, ERR_HANDLE); return 0; }
    if (p->verbunden) { w_fehler(w, 535); return 0; }   /* ERROR_PIPE_CONNECTED: Client war schneller (kein Paket) */
    if (P2) { p->cw = w; p->c_h = P1; p->c_ov = P2; ov_setzen(w, P2, 0x103, 0); w_fehler(w, 997); return 0; }
    w_blockieren(w, INF, bed_np_verb, p);
    return 1;
}
/* CancelIo/CancelIoEx: ausstehende Pipe-Vorgaenge (ConnectNamedPipe, ReadFile) dieses Handles enden mit
 * STATUS_CANCELLED / ERROR_OPERATION_ABORTED, mit Paket am Abschlussport - wie unter Windows. Andere E/A laeuft synchron. */
static int io_abbrechen(struct w_proz* w, uint64_t h, uint64_t ov) {
    int n = 0;
    for (int i = 0; i < MAXNP; i++) {
        struct npipe* p = &npipes[i]; if (!p->benutzt) continue;
        if (p->cw == w && p->c_h == h && (!ov || p->c_ov == ov)) { uint64_t o = p->c_ov; p->cw = 0; ov_melden(w, h, o, 0xC0000120u, 0, 995); n++; }
        for (int c = 0; c < 2; c++) if (p->r[c].w == w && p->r[c].h == h && (!ov || p->r[c].ov == ov)) { uint64_t o = p->r[c].ov; p->r[c].w = 0; ov_melden(w, h, o, 0xC0000120u, 0, 995); n++; }
    }
    return n;
}
static uint64_t f_CancelIoEx(struct w_proz* w, struct interrupt_frame* f) { if (!io_abbrechen(w, P1, P2)) { w_fehler(w, 1168); return 0; } return 1; }   /* ERROR_NOT_FOUND */
static uint64_t f_CancelIo(struct w_proz* w, struct interrupt_frame* f) { io_abbrechen(w, P1, 0); return 1; }
static uint64_t f_DisconnectNamedPipe(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); struct npipe* p = h ? np_von(h) : 0;
    if (!p || h->fd != 0) { w_fehler(w, ERR_HANDLE); return 0; }
    p->verbunden = 0; p->client_da = 0; p->r[0].w = p->r[1].w = 0; p->cw = 0;
    if (p->ein >= 0) pipes[p->ein].n = 0;
    return 1;
}
static uint64_t f_WaitNamedPipeA(struct w_proz* w, struct interrupt_frame* f) {
    char n[300]; if (w_str(w, P1, n, sizeof n) < 0) return 0;
    const char* name = pipe_name(n); if (!name) { w_fehler(w, ERR_FILE); return 0; }
    for (int i = 0; i < MAXNP; i++) if (npipes[i].benutzt && npipes[i].server_offen && !npipes[i].client_da && kl_gleich(npipes[i].name, name)) return 1;
    w_fehler(w, ERR_FILE); return 0;
}
static uint64_t f_WaitNamedPipeW(struct w_proz* w, struct interrupt_frame* f) {
    char n[300]; if (w_wstr(w, P1, n, sizeof n) < 0) return 0;
    const char* name = pipe_name(n); if (!name) { w_fehler(w, ERR_FILE); return 0; }
    for (int i = 0; i < MAXNP; i++) if (npipes[i].benutzt && npipes[i].server_offen && !npipes[i].client_da && kl_gleich(npipes[i].name, name)) return 1;
    w_fehler(w, ERR_FILE); return 0;
}
/* Kopie eines Pipe-Handles (DuplicateHandle, Vererbung): weitere Referenz auf die getragenen Pipes */
static void np_dup(struct w_h* h) {
    struct npipe* p = np_von(h); if (!p) return;
    if (h->fd == 0) { p->server_refs++; if (p->ein >= 0) pipes[p->ein].lr++; if (p->aus >= 0) pipes[p->aus].lw++; }
    else { if (p->ein >= 0) pipes[p->ein].lw++; if (p->aus >= 0) pipes[p->aus].lr++; }
}
/* Server- oder Duplex-Client-Handle schliessen */
static void np_los(struct w_h* h) {
    struct npipe* p = np_von(h); if (!p) return;
    if (h->fd == 0) {
        if (p->ein >= 0) { pipes[p->ein].lr--; pipe_pruefen(p->ein); } if (p->aus >= 0) { pipes[p->aus].lw--; pipe_pruefen(p->aus); }
        if (--p->server_refs <= 0) {   /* letztes Server-Handle (vorher: schon das erste Schliessen - eine vererbte Kopie im Kind war dann tot) */
            p->server_offen = 0;
            memset(p, 0, sizeof *p);   /* Client-Enden leben ueber die anonymen Pipes weiter */
        }
    } else {
        if (p->ein >= 0) { pipes[p->ein].lw--; pipe_pruefen(p->ein); } if (p->aus >= 0) { pipes[p->aus].lr--; pipe_pruefen(p->aus); }
    }
    w_alle_wecken();
}
/* HANDLE_FLAG_INHERIT (1) wird gemerkt und bei CreateProcess(bInheritHandles) ausgewertet; PROTECT_FROM_CLOSE (2) nicht */
static uint64_t f_SetHandleInformation(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h) return (P1 == (uint64_t)-1 || P1 == (uint64_t)-2) ? 1 : (w_fehler(w, ERR_HANDLE), 0);
    if (P2 & 1) h->erben = (P3 & 1) != 0;
    return 1;
}
static uint64_t f_GetHandleInformation(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h) { w_fehler(w, ERR_HANDLE); return 0; }
    if (P2 && wl(w, P2, 4)) *(uint32_t*)P2 = h->erben ? 1u : 0u; return 1;
}

/* ───── Prozesse ───── */
static uint64_t f_GetExitCodeProcess(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P2, 4)) { w_fehler(w, ERR_PARAM); return 0; }
    if (w_eigener_proz(w, P1)) { *(uint32_t*)P2 = 259; return 1; }
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_PROC) { w_fehler(w, ERR_HANDLE); return 0; }
    struct pt* t = &ptab[h->zaehler]; *(uint32_t*)P2 = t->fertig ? t->code : 259; return 1;
}
static uint64_t f_GetProcessId(struct w_proz* w, struct interrupt_frame* f) {
    if (w_eigener_proz(w, P1)) return (uint64_t)w->pid;
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_PROC) { w_fehler(w, ERR_HANDLE); return 0; }
    return ptab[h->zaehler].pid;
}
static uint64_t f_OpenProcess(struct w_proz* w, struct interrupt_frame* f) {   /* (access, inherit, pid) */
    uint32_t pid = (uint32_t)P3;
    for (int i = 0; i < MAXPT; i++) if (ptab[i].benutzt && ptab[i].pid == pid) {
        int n = w_h_neu(w, WH_PROC); if (n < 0) { w_fehler(w, ERR_NOMEM); return 0; }
        w->h[n].zaehler = i; w->h[n].erben = (uint32_t)P2 != 0; ptab[i].hrefs++; return w_h_wert(n);
    }
    if (pid == (uint32_t)w->pid) { uint64_t e = w_eigener_proz_handle(w); if (e) { w_h_hol(w, e)->erben = (uint32_t)P2 != 0; return e; } }
    w_fehler(w, ERR_PARAM); return 0;
}
uint64_t w_proc_beenden(struct w_proz* w, uint64_t handle, uint32_t code) {
    struct w_h* h = w_h_hol(w, handle); if (!h || h->typ != WH_PROC) { w_fehler(w, ERR_HANDLE); return 0; }
    struct pt* t = &ptab[h->zaehler]; if (t->fertig) return 1;
    struct w_proz* c = w_proz_nach_pid((int)t->pid); if (!c) return 1;
    if (c == w) { w_ende(w, (int)code); return 1; }
    c->exit_code = code; w_alle_threads_toeten(c);
    return 1;
}

/* Befehlszeile: erstes Wort (in Anfuehrungszeichen oder bis Leerzeichen) abtrennen; Rest ohne fuehrende Leerzeichen */
static const char* cmd_rest(const char* c, char* erst, int max) {
    int n = 0; while (*c == ' ' || *c == '\t') c++;
    if (*c == '"') { c++; while (*c && *c != '"') { if (n < max - 1) erst[n++] = *c; c++; } if (*c == '"') c++; }
    else while (*c && *c != ' ' && *c != '\t') { if (n < max - 1) erst[n++] = *c; c++; }
    erst[n] = 0; while (*c == ' ' || *c == '\t') c++;
    return c;
}
static int hat_punkt(const char* n) { int p = 0; for (; *n; n++) { if (*n == '\\' || *n == '/') p = 0; else if (*n == '.') p = 1; } return p; }
static int hat_pfad(const char* n) { for (; *n; n++) if (*n == '\\' || *n == '/' || *n == ':') return 1; return 0; }

static int exe_finden(struct w_proz* w, const char* name, char* host, int max) {
    char n[300]; w_kopie(n, sizeof n - 8, name);
    if (!hat_punkt(n)) { int l = (int)strlen(n); memcpy(n + l, ".exe", 5); }
    if (w_pfad(w, n, host, max, 0) == 0 && vfs_exists(host)) return 1;
    if (!hat_pfad(n)) {
        char t[600]; w_kopie(t, 300, w->exe); int l = (int)strlen(t); while (l > 0 && t[l - 1] != '\\') l--;
        w_kopie(t + l, 300, n);
        if (w_pfad(w, t, host, max, 0) == 0 && vfs_exists(host)) return 1;
        w_kopie(t, 100, "C:\\Windows\\System32\\"); l = (int)strlen(t); w_kopie(t + l, 300, n);
        if (w_pfad(w, t, host, max, 0) == 0 && vfs_exists(host)) return 1;
    }
    return 0;
}

static void std_erben(struct w_proz* w, struct w_proz* c, int k, struct w_h* src) {
    if (!src) return;
    if (src->typ == WH_PIPE_R || src->typ == WH_PIPE_W) { c->h[k] = *src; w_obj_dup(&c->h[k]); }
    else if (src->typ == WH_DATEI && src->fd >= 0 && src->pfad[0]) {
        int nfd = vfs_open(src->pfad); if (nfd < 0) return;
        vfs_seek(nfd, vfs_tell(src->fd), VFS_SEEK_SET);
        c->h[k] = *src; c->h[k].fd = nfd;
    }
    (void)w;
}

/* Handles an einen anderen Prozess geben (Vererbung, DuplicateHandle). Geteilte Objekte (Pipes, benannte Pipes, Sockets,
 * Prozesse, Ereignisse, Abschnitte ohne Datei) bekommen eine Referenz mehr; Dateien werden neu geoeffnet (eigene Stelle,
 * wie std_erben); das Handle auf den eigenen Prozess wird dort ein Prozess-Handle auf den Absender. Threads, Abschnitte mit
 * Datei, Mutexe, Semaphoren und Zeitgeber sind nicht prozessuebergreifend und werden nicht weitergegeben. */
static int ptab_fuer(struct w_proz* w) {
    if (w->pt1 > 0) return w->pt1 - 1;
    for (int i = 0; i < MAXPT; i++) if (!ptab[i].benutzt) { memset(&ptab[i], 0, sizeof ptab[i]); ptab[i].benutzt = 1; ptab[i].pid = (uint32_t)w->pid; w->pt1 = i + 1; return i; }
    return -1;
}
struct w_proz* w_proz_von_handle(struct w_proz* w, uint64_t h) {
    if (w_eigener_proz(w, h)) return w;
    struct w_h* x = w_h_hol(w, h);
    if (!x || x->typ != WH_PROC || x->zaehler < 0 || x->zaehler >= MAXPT || !ptab[x->zaehler].benutzt || ptab[x->zaehler].fertig) return 0;
    return w_proz_nach_pid((int)ptab[x->zaehler].pid);
}
/* Handle k des Prozesses w als Handle z (freier oder eben belegter Platz) in Prozess c anlegen - fuer Vererbung und
 * DuplicateHandle zwischen Prozessen. Dieselben Regeln wie unten beschrieben; nicht uebertragbare Arten: -1. */
int w_handle_uebertragen(struct w_proz* w, int k, struct w_proz* c, int z) {
    struct w_h* src = &w->h[k];
    switch (src->typ) {
    case WH_PIPE_R: case WH_PIPE_W: case WH_NPIPE: case WH_SOCK: case WH_PROC: case WH_EREIGNIS:
        c->h[z] = *src; w_obj_dup(&c->h[z]); return 0;
    case WH_MAP:
        if (src->fd < 0 && src->besitzer) { c->h[z] = *src; w_obj_dup(&c->h[z]); return 0; }
        return -1;
    case WH_DATEI:
        if (src->fd == -2) { c->h[z] = *src; return 0; }   /* NUL */
        c->h[z].typ = WH_FREI; std_erben(w, c, z, src); return c->h[z].typ == WH_DATEI ? 0 : -1;
    case WH_PSEUDO:
        if (src->fd == W_FD_EIGENER_PROZ) { int pt = ptab_fuer(w); if (pt < 0) return -1; memset(&c->h[z], 0, sizeof c->h[z]); c->h[z].typ = WH_PROC; c->h[z].fd = -1; c->h[z].zaehler = pt; c->h[z].erben = src->erben; ptab[pt].hrefs++; return 0; }
        return -1;
    default: return -1;
    }
}
static void handle_erben(struct w_proz* w, struct w_proz* c, int k) {
    if (w_handle_uebertragen(w, k, c, k) != 0) c->h[k].typ = WH_FREI;
}

/* explorer.exe gibt es unter Win95OS nicht: Aufrufe wie "explorer.exe /select,"datei"" (Protokoll zeigen) oder "explorer.exe ordner"
 * oeffnen den eingebauten Explorer im passenden Ordner. URIs (claude://, shell:...) werden nicht geoeffnet (0 = kein explorer-Aufruf
 * oder nicht behandelbar -> normaler Weg/Fehler). */
static int k_ncmp(const char* a, const char* b, size_t n) { for (size_t i = 0; i < n; i++) { if (a[i] != b[i]) return (unsigned char)a[i] < (unsigned char)b[i] ? -1 : 1; if (!a[i]) return 0; } return 0; }
/* "shell:AppsFolder\\<Familienname>!<App-Id>": installiertes MSIX-Paket (winrt.c der Hilfs-DLL entpackt nach
 * C:\\Program Files\\WindowsApps\\<Name>_<Version>_<Arch>__<Herausgeber-ID>) suchen und aus AppxManifest.xml das
 * Programm (Application Id=... Executable=...) bestimmen. Familienname = <Name>_<Herausgeber-ID>. 1 = gefunden. */
static int xml_attr_k(const char* x, const char* von, const char* attr, char* out, int max) {   /* Attribut im Element ab von */
    out[0] = 0; const char* e = von; while (*e && *e != '>') e++;
    int al = (int)strlen(attr);
    for (const char* q = von; q + al < e; q++) {
        if ((q[-1] == ' ' || q[-1] == '\t' || q[-1] == '\n' || q[-1] == '\r') && !k_ncmp(q, attr, (size_t)al) && q[al] == '=' && (q[al + 1] == '"' || q[al + 1] == '\'')) {
            char z = q[al + 1]; const char* r = q + al + 2; int n = 0;
            while (*r && *r != z && n < max - 1) out[n++] = *r++;
            out[n] = 0; return 1;
        }
    }
    (void)x; return 0;
}
static int appsfolder_finden(struct w_proz* w, const char* aumid, char* exe_win, int emax, char* ordner_win, int omax) {
    char fam[160]; int fl = 0; while (aumid[fl] && aumid[fl] != '!' && fl < 159) { fam[fl] = aumid[fl]; fl++; } fam[fl] = 0;
    const char* app = aumid[fl] == '!' ? aumid + fl + 1 : "";
    int us = -1; for (int i = 0; fam[i]; i++) if (fam[i] == '_') us = i;
    if (us <= 0) return 0;
    char wurzel_win[] = "C:\\Program Files\\WindowsApps", host[220], vo[600];
    if (w_pfad(w, wurzel_win, host, sizeof host, vo) != 0) return 0;
    int dh = vfs_opendir(host); if (dh < 0) return 0;
    struct vfs_dirent de; int ok = 0;
    char* man = kmalloc(65536);
    while (man && !ok && vfs_readdir(dh, &de) == 0) {
        if (!(de.attributes & 0x10)) continue;
        int nl = (int)strlen(de.name);
        /* Name_ am Anfang, __<Herausgeber-ID> am Ende */
        if (k_ncmp(de.name, fam, (size_t)us + 1)) continue;
        int pl = (int)strlen(fam + us + 1);
        if (nl < pl + 2 || strcmp(de.name + nl - pl, fam + us + 1) || de.name[nl - pl - 1] != '_' || de.name[nl - pl - 2] != '_') continue;
        char mp[300]; w_kopie(mp, sizeof mp, host); int l = (int)strlen(mp); w_kopie(mp + l, (int)sizeof mp - l, "\\"); l++; w_kopie(mp + l, (int)sizeof mp - l, de.name);
        l = (int)strlen(mp); w_kopie(mp + l, (int)sizeof mp - l, "\\AppxManifest.xml");
        int fd = vfs_open(mp); if (fd < 0) continue;
        int n = vfs_read(fd, man, 65535); vfs_close(fd); if (n <= 0) continue; man[n] = 0;
        for (char* a = man; (a = strstr(a, "<Application ")); a++) {
            char id[80], ex[200];
            if (!xml_attr_k(man, a, "Executable", ex, sizeof ex)) continue;
            xml_attr_k(man, a, "Id", id, sizeof id);
            if (app[0] && strcmp(id, app)) continue;
            w_kopie(ordner_win, omax, wurzel_win); int o = (int)strlen(ordner_win); w_kopie(ordner_win + o, omax - o, "\\"); o++; w_kopie(ordner_win + o, omax - o, de.name);
            w_kopie(exe_win, emax, ordner_win); o = (int)strlen(exe_win); w_kopie(exe_win + o, emax - o, "\\"); o++; w_kopie(exe_win + o, emax - o, ex);
            for (char* q = exe_win; *q; q++) if (*q == '/') *q = '\\';
            ok = 1; break;
        }
    }
    if (man) kfree(man);
    vfs_closedir(dh);
    return ok;
}
/* Rueckgabe: 0 = kein Explorer-Aufruf, 1 = erledigt (Explorer geoeffnet oder Adresse ohne Handler), 2 = stattdessen neu_exe starten */
static int explorer_aufruf(struct w_proz* w, const char* exe, const char* args, char* neu_exe, int nmax, char* neu_cwd, int cmax) {
    const char* b = exe; for (const char* q = exe; *q; q++) if (*q == '\\' || *q == '/') b = q + 1;
    char n[16]; int i = 0; for (; b[i] && i < 15; i++) n[i] = (char)(b[i] >= 'A' && b[i] <= 'Z' ? b[i] + 32 : b[i]); n[i] = 0;
    if (strcmp(n, "explorer.exe") && strcmp(n, "explorer")) return 0;
    char z[300]; int o = 0; const char* a = args ? args : "";
    while (*a == ' ') a++;
    int sel = 0; if ((a[0] == '/' || a[0] == '-') && (a[1] == 's' || a[1] == 'S') && (a[2] == 'e' || a[2] == 'E')) { sel = 1; while (*a && *a != ',') a++; if (*a == ',') a++; }
    while (*a == ' ') a++;
    for (; *a && o < 299; a++) { if (*a != '"') z[o++] = *a; }
    z[o] = 0;
    while (o > 0 && z[o - 1] == ' ') z[--o] = 0;
    if ((z[0] == 's' || z[0] == 'S') && !k_ncmp(z + 1, "hell:", 5)) {
        const char* r = z + 6;
        if ((r[0] == 'A' || r[0] == 'a') && (r[1] == 'p' || r[1] == 'P') && (r[2] == 'p' || r[2] == 'P') && (r[3] == 's' || r[3] == 'S') && r[10] == '\\'
            && appsfolder_finden(w, r + 11, neu_exe, nmax, neu_cwd, cmax)) return 2;
        return 1;   /* andere shell:-Ziele: nichts zu oeffnen */
    }
    if (strstr(z, "://")) return 1;   /* Adressen (claude://, https://): kein Programm dafuer eingetragen */
    char host[220], vo[600];
    if (!z[0] || w_pfad(w, z, host, sizeof host, vo) != 0) { explorer_open_bei("C:\\"); return 1; }
    struct vfs_dirent de; int ist_ordner = vfs_stat(host, &de) == 0 && (de.attributes & 0x10);
    if (sel || !ist_ordner) { int l = (int)strlen(host); while (l > 0 && host[l - 1] != '\\' && host[l - 1] != '/') l--; if (l > 3) l--; host[l > 0 ? l : 0] = 0; if (l <= 2) w_kopie(host, sizeof host, "C:\\"); }
    explorer_open_bei(host);
    return 1;
}
static uint64_t proc_erzeugen_k(struct w_proz* w, struct interrupt_frame* f, int wide, char* cmd);
static uint64_t proc_erzeugen(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* Befehlszeile auf dem Kern-Heap (bis W_CMDLINE_MAX) */
    char* cmd = kmalloc(W_CMDLINE_MAX); if (!cmd) { w_fehler(w, ERR_NOMEM); return 0; }
    cmd[0] = 0; uint64_t r = proc_erzeugen_k(w, f, wide, cmd); kfree(cmd); return r;
}
static uint64_t proc_erzeugen_k(struct w_proz* w, struct interrupt_frame* f, int wide, char* cmd) {
    char app[300] = "", erst[300], host[220], cwd[260] = "";
    if (P1 && (wide ? w_wstr(w, P1, app, sizeof app) : w_str(w, P1, app, sizeof app)) < 0) { w_fehler(w, ERR_PARAM); return 0; }
    if (P2 && (wide ? w_wstr(w, P2, cmd, W_CMDLINE_MAX) : w_str(w, P2, cmd, W_CMDLINE_MAX)) < 0) { w_fehler(w, ERR_PARAM); return 0; }
    if (P8 && (wide ? w_wstr(w, P8, cwd, sizeof cwd) : w_str(w, P8, cwd, sizeof cwd)) < 0) { w_fehler(w, ERR_PARAM); return 0; }
    const char* args = cmd_rest(cmd, erst, sizeof erst);
    if (!P1 && !cmd[0]) { w_fehler(w, ERR_PARAM); return 0; }
    const char* exe = app[0] ? app : erst;
    char neu_exe[300], neu_cwd[300];
    int ex_r = explorer_aufruf(w, exe, args, neu_exe, sizeof neu_exe, neu_cwd, sizeof neu_cwd);
    if (ex_r == 2) {   /* App aus einem MSIX-Paket: dieses Programm starten, Arbeitsordner = Paketordner */
        w_kopie(app, sizeof app, neu_exe); exe = app; args = "";
        cmd[0] = '"'; w_kopie(cmd + 1, W_CMDLINE_MAX - 3, neu_exe); { int l = (int)strlen(cmd); cmd[l] = '"'; cmd[l + 1] = 0; }
        if (!cwd[0]) w_kopie(cwd, sizeof cwd, neu_cwd);
    } else if (ex_r) {   /* "explorer.exe [/select,]pfad": den Explorer von Win95OS oeffnen, Prozess gilt als beendet */
        uint64_t si = P9, pi = P10; if (!wl(w, pi, w->pe32 ? 16 : 24)) { w_fehler(w, ERR_PARAM); return 0; } (void)si;
        int ptn = -1; for (int i = 0; i < MAXPT; i++) if (!ptab[i].benutzt) { ptn = i; break; }
        int hp = ptn < 0 ? -1 : w_h_neu(w, WH_PROC), ht = hp < 0 ? -1 : w_h_neu(w, WH_PSEUDO);
        if (hp < 0 || ht < 0) { if (hp >= 0) w->h[hp].typ = WH_FREI; w_fehler(w, ERR_NOMEM); return 0; }
        ptab[ptn].benutzt = 1; ptab[ptn].pid = 0; ptab[ptn].fertig = 1; ptab[ptn].code = 1; ptab[ptn].hrefs = 1; w->h[hp].zaehler = ptn;   /* explorer.exe endet unter Windows mit 1 */
        if (w->pe32) { *(uint32_t*)pi = (uint32_t)w_h_wert(hp); *(uint32_t*)(pi + 4) = (uint32_t)w_h_wert(ht); *(uint32_t*)(pi + 8) = 0; *(uint32_t*)(pi + 12) = 0; }
        else { *(uint64_t*)pi = w_h_wert(hp); *(uint64_t*)(pi + 8) = w_h_wert(ht); *(uint32_t*)(pi + 16) = 0; *(uint32_t*)(pi + 20) = 0; }
        return 1;
    }
    if (!exe_finden(w, exe, host, sizeof host)) { serial_debug_print("[windows] CreateProcess: Programm nicht gefunden: "); serial_debug_print(exe); serial_debug_print("\n"); w_fehler(w, ERR_FILE); return 0; }
    if (!windows_ist_pe(host)) { serial_debug_print("[windows] CreateProcess: kein PE: "); serial_debug_print(host); serial_debug_print("\n"); w_fehler(w, ERR_BADEXE); return 0; }
    serial_debug_print("[windows] CreateProcess: "); serial_debug_print(host); serial_debug_print("\n");
    uint64_t si = P9, pi = P10;
    if (!wl(w, si, w->pe32 ? 68 : 104) || !wl(w, pi, w->pe32 ? 16 : 24)) { w_fehler(w, ERR_PARAM); return 0; }
    /* Datenordner des Elternprogramms mitbenutzen (ohne "\WINDOWS") */
    char daten[120]; w_kopie(daten, sizeof daten, w->wurzel); { int l = (int)strlen(daten); if (l > 8) daten[l - 8] = 0; }
    int ptn = -1; for (int i = 0; i < MAXPT; i++) if (!ptab[i].benutzt) { ptn = i; break; }
    int hp = ptn < 0 ? -1 : w_h_neu(w, WH_PROC), ht = hp < 0 ? -1 : w_h_neu(w, WH_PSEUDO);
    if (hp < 0 || ht < 0) { if (hp >= 0) w->h[hp].typ = WH_FREI; w_fehler(w, ERR_NOMEM); return 0; }
    int id = windows_starten(host, args, daten);
    struct w_proz* c = id < 0 ? 0 : w_proz_nach_task(id);
    if (!c) { w->h[hp].typ = WH_FREI; w->h[ht].typ = WH_FREI; w_fehler(w, id < 0 ? ERR_BADEXE : ERR_NOMEM); return 0; }
    /* Umgebung, Verzeichnis, Befehlszeile */
    if (P7) {
        int o = 0, ok_ = 1;
        if (P6 & 0x400) { const uint16_t* q = (const uint16_t*)P7; while (q[0]) { char t[400]; int n = w_w2a(q, -1, t, sizeof t); if (n < 0 || o + n + 2 >= (int)sizeof c->env) { ok_ = 0; break; } memcpy(c->env + o, t, (size_t)n + 1); o += n + 1; int l = 0; while (q[l]) l++; q += l + 1; } }
        else { const char* q = (const char*)P7; while (q[0]) { int n = (int)strlen(q); if (o + n + 2 >= (int)sizeof c->env) { ok_ = 0; break; } memcpy(c->env + o, q, (size_t)n + 1); o += n + 1; q += n + 1; } }
        if (ok_) { c->env[o] = 0; c->envlen = o + 1; }
    } else { memcpy(c->env, w->env, sizeof c->env); c->envlen = w->envlen; }
    if (cwd[0]) { char vo[600]; if (w_pfad(w, cwd, host, sizeof host, vo) == 0) w_kopie(c->cwd, sizeof c->cwd, vo); else w_kopie(c->cwd, sizeof c->cwd, w->cwd); }
    else w_kopie(c->cwd, sizeof c->cwd, w->cwd);
    if (cmd[0]) {
        w_kopie(c->cmdline, sizeof c->cmdline, cmd);
        w_cmdline_setzen(c);
    }
    /* Standard-Handles */
    uint32_t sflags = *(uint32_t*)(si + (w->pe32 ? 44 : 60));
    for (int k = 0; k < 3; k++) {
        struct w_h* src = 0;
        if (sflags & 0x100) { uint64_t v = w->pe32 ? (uint64_t)*(uint32_t*)(si + 56 + 4 * (uint64_t)k) : *(uint64_t*)(si + 80 + 8 * (uint64_t)k); src = w_h_hol(w, v); }
        else if (P5) src = &w->h[k + 1];
        if (src && src->typ != WH_STDIN && src->typ != WH_STDOUT && src->typ != WH_STDERR) std_erben(w, c, k + 1, src);
    }
    /* Vererbbare Handles (bInheritHandles): im Kind unter demselben Wert, wie unter Windows */
    if ((uint32_t)P5) for (int k = 4; k < W_MAXH; k++) if (w->h[k].typ != WH_FREI && w->h[k].erben && c->h[k].typ == WH_FREI) handle_erben(w, c, k);
    /* Prozesseintrag und Handles */
    ptab[ptn].benutzt = 1; ptab[ptn].pid = (uint32_t)c->pid; ptab[ptn].fertig = 0; ptab[ptn].hrefs = 1; c->pt1 = ptn + 1; c->exit_code = 0xC000013Au;
    w->h[hp].zaehler = ptn;
    if (w->pe32) { *(uint32_t*)pi = (uint32_t)w_h_wert(hp); *(uint32_t*)(pi + 4) = (uint32_t)w_h_wert(ht); *(uint32_t*)(pi + 8) = (uint32_t)c->pid; *(uint32_t*)(pi + 12) = 1000u + (uint32_t)id; }
    else { *(uint64_t*)pi = w_h_wert(hp); *(uint64_t*)(pi + 8) = w_h_wert(ht);
    *(uint32_t*)(pi + 16) = (uint32_t)c->pid; *(uint32_t*)(pi + 20) = 1000u + (uint32_t)id; }
    return 1;
}
/* ShellExecuteW/ShellExecuteExW: startet ausfuehrbare Windows-Programme; Dateizuordnungen gibt es nicht (ehrlicher Fehler).
 * Das Verb (auch "runas" = "als Administrator") aendert nichts: Win95OS kennt keine Benutzerkontensteuerung, das Programm
 * laeuft mit denselben Rechten. Mit hproc (SEE_MASK_NOCLOSEPROCESS) gibt es ein Prozess-Handle zum Warten. */
static int shell_start(struct w_proz* w, uint64_t pf, uint64_t pp, uint64_t pd, uint64_t* hproc) {   /* 0 = ok, sonst Windows-Fehlercode */
    char app[300] = "", par[400] = "", cwd[260] = "", host[220];
    if (!pf || w_wstr(w, pf, app, sizeof app) < 0) return ERR_PARAM;
    if (pp && w_wstr(w, pp, par, sizeof par) < 0) par[0] = 0;
    if (pd && w_wstr(w, pd, cwd, sizeof cwd) < 0) cwd[0] = 0;
    if (!exe_finden(w, app, host, sizeof host) || !windows_ist_pe(host)) return 1155;   /* ERROR_NO_ASSOCIATION */
    char daten[120]; w_kopie(daten, sizeof daten, w->wurzel); { int l = (int)strlen(daten); if (l > 8) daten[l - 8] = 0; }
    int ptn = -1, hp = -1;
    if (hproc) {
        *hproc = 0;
        for (int i = 0; i < MAXPT; i++) if (!ptab[i].benutzt) { ptn = i; break; }
        hp = ptn < 0 ? -1 : w_h_neu(w, WH_PROC); if (hp < 0) return ERR_NOMEM;
    }
    int id = windows_starten(host, par, daten);
    struct w_proz* c = id < 0 ? 0 : w_proz_nach_task(id);
    if (!c) { if (hp >= 0) w->h[hp].typ = WH_FREI; return ERR_NOMEM; }
    memcpy(c->env, w->env, sizeof c->env); c->envlen = w->envlen;
    if (cwd[0]) { char vo[600]; if (w_pfad(w, cwd, host, sizeof host, vo) == 0) w_kopie(c->cwd, sizeof c->cwd, vo); else w_kopie(c->cwd, sizeof c->cwd, w->cwd); } else w_kopie(c->cwd, sizeof c->cwd, w->cwd);
    if (hp >= 0) {
        ptab[ptn].benutzt = 1; ptab[ptn].pid = (uint32_t)c->pid; ptab[ptn].fertig = 0; ptab[ptn].hrefs = 1; c->pt1 = ptn + 1; c->exit_code = 0xC000013Au;
        w->h[hp].zaehler = ptn; *hproc = w_h_wert(hp);
    }
    return 0;
}
static uint64_t f_ShellExecuteW(struct w_proz* w, struct interrupt_frame* f) {   /* (hwnd, verb, file, params, dir, show) */
    int e = shell_start(w, P3, P4, P5, 0); if (e) { w_fehler(w, (uint32_t)e); return e == 1155 ? 31 : 8; } return 33;
}
static uint64_t f_ShellExecuteExW(struct w_proz* w, struct interrupt_frame* f) {   /* SHELLEXECUTEINFOW: x86 60 Byte, x64 112 Byte */
    int x64 = !w->pe32;
    if (!wl(w, P1, x64 ? 112 : 60)) { w_fehler(w, ERR_PARAM); return 0; }
    uint8_t* sei = (uint8_t*)P1;
    uint32_t maske = *(uint32_t*)(sei + 4);
    uint64_t datei = x64 ? *(uint64_t*)(sei + 24) : *(uint32_t*)(sei + 16), par = x64 ? *(uint64_t*)(sei + 32) : *(uint32_t*)(sei + 20),
             verz = x64 ? *(uint64_t*)(sei + 40) : *(uint32_t*)(sei + 24);
    uint64_t hp = 0;
    int e = shell_start(w, datei, par, verz, (maske & 0x40) ? &hp : 0);   /* SEE_MASK_NOCLOSEPROCESS */
    uint32_t inst = e ? (e == 1155 ? 31 : 8) : 33;
    if (x64) { *(uint64_t*)(sei + 56) = inst; *(uint64_t*)(sei + 104) = hp; } else { *(uint32_t*)(sei + 32) = inst; *(uint32_t*)(sei + 56) = (uint32_t)hp; }
    if (e) { w_fehler(w, (uint32_t)e); return 0; }
    return 1;
}
static uint64_t f_CreateProcessW(struct w_proz* w, struct interrupt_frame* f) { return proc_erzeugen(w, f, 1); }
static uint64_t f_CreateProcessA(struct w_proz* w, struct interrupt_frame* f) { return proc_erzeugen(w, f, 0); }

const struct w_api w_api_proc[] = {
    A(CreateNamedPipeA), A(CreateNamedPipeW), A(ConnectNamedPipe), A(CancelIo), A(CancelIoEx), A(DisconnectNamedPipe), A(WaitNamedPipeA), A(WaitNamedPipeW),
    AL(SetNamedPipeHandleState, f_GetNamedPipeInfo),
    A(CreatePipe), A(PeekNamedPipe), A(GetNamedPipeInfo), A(SetHandleInformation), A(GetHandleInformation),
    A(GetExitCodeProcess), A(GetProcessId), A(OpenProcess), A(CreateProcessW), A(CreateProcessA), A(ShellExecuteExW), A(ShellExecuteW),
};
const int w_api_proc_n = (int)(sizeof w_api_proc / sizeof w_api_proc[0]);
