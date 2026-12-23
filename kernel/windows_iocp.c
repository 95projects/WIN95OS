/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: E/A-Abschlussports (IOCP), Nov 2026.
 *
 * Viele Programme warten zentral an einem Abschlussport, auch reine Konsolenprogramme: die Go-Laufzeit (jedes
 * Go-Programm, z. B. fzf) weckt ihren Netz-Poller darueber, ninja wartet so auf Unterprozesse, Steam fuer Netzwerk.
 * Vorher meldeten CreateIoCompletionPort/PostQueuedCompletionStatus nur "nicht unterstuetzt".
 *
 * Umfang: Port anlegen, Handles zuordnen (Schluessel), Pakete einreihen (PostQueuedCompletionStatus und
 * w_iocp_melden() fuer fertige OVERLAPPED-Vorgaenge, z. B. ConnectEx), abholen einzeln (GetQueuedCompletionStatus)
 * oder mehrere (GetQueuedCompletionStatusEx), jeweils mit Zeitgrenze. Die E/A selbst arbeitet weiter synchron;
 * ein zugeordnetes Handle bekommt nach einem fertigen OVERLAPPED-Vorgang sein Paket wie unter Windows - ausser
 * SetFileCompletionNotificationModes(FILE_SKIP_COMPLETION_PORT_ON_SUCCESS) ist gesetzt.
 * Strukturen in 32- und 64-Bit-Layout (OVERLAPPED_ENTRY: 16 bzw. 32 Byte).
 */
#include "windows_abi.h"
#include "string.h"
#include "timer.h"
#include "heap.h"

#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
#define INF 0xFFFFFFFFu
#define ERR_PARAM 87
#define ERR_HANDLE 6
#define WAIT_TIMEOUT_ 258
#define PORT_MAX 256
#define Q_MAX 512

struct paket { uint64_t key, ov; uint32_t bytes, status; };
struct port {
    struct w_proz* w; int used;
    uint32_t kopf, n;
    struct paket q[Q_MAX];
};
static struct port* g_port[PORT_MAX];
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return p && w_uok(w, p, n); }

static struct port* port_hol(struct w_proz* w, uint64_t hv) {
    struct w_h* h = w_h_hol(w, hv);
    if (!h || h->typ != WH_IOCP || h->fd < 0 || h->fd >= PORT_MAX || !g_port[h->fd] || g_port[h->fd]->w != w) return 0;
    return g_port[h->fd];
}
static int einreihen(struct port* p, uint64_t key, uint64_t ov, uint32_t bytes, uint32_t status) {
    if (p->n >= Q_MAX) return 0;
    struct paket* e = &p->q[(p->kopf + p->n) % Q_MAX];
    e->key = key; e->ov = ov; e->bytes = bytes; e->status = status; p->n++;
    w_wecken(p->w);
    return 1;
}

/* fertiger OVERLAPPED-Vorgang auf einem Handle: Paket an dessen Port (falls zugeordnet) */
void w_iocp_melden(struct w_proz* w, uint64_t handle, uint64_t ov, uint32_t bytes, uint32_t status) {
    struct w_h* h = w_h_hol(w, handle);
    if (!h || !h->iocp || (h->iocp_flags & 1)) return;   /* nicht zugeordnet / Erfolg ohne Paket gewuenscht */
    struct w_h* ph = w_h_hol(w, h->iocp);
    if (!ph || ph->typ != WH_IOCP || ph->fd < 0 || ph->fd >= PORT_MAX || !g_port[ph->fd]) return;
    einreihen(g_port[ph->fd], h->iocp_key, ov, bytes, status);
}
/* Prozessende (windows_abi.c): Ports des Prozesses freigeben */
void w_iocp_freigeben(struct w_proz* w) {
    for (int i = 0; i < PORT_MAX; i++) if (g_port[i] && g_port[i]->w == w) { kfree(g_port[i]); g_port[i] = 0; }
}

static uint64_t f_CreateIoCompletionPort(struct w_proz* w, struct interrupt_frame* f) {   /* (Datei, vorhandenerPort, Schluessel, Threads) */
    uint64_t datei = P1, alt = P2, key = P3;
    int ps = w->pe32 ? 4 : 8;
    if (ps == 4) { datei = (uint32_t)datei; alt = (uint32_t)alt; key = (uint32_t)key; }
    int ungueltig = (ps == 4) ? (datei == 0xFFFFFFFFu) : (datei == (uint64_t)-1);
    uint64_t port_h = alt;
    if (!alt) {
        int slot = -1; for (int i = 0; i < PORT_MAX; i++) if (!g_port[i]) { slot = i; break; }
        if (slot < 0) { w_fehler(w, 8); return 0; }
        int hi = w_h_neu(w, WH_IOCP); if (hi < 0) { w_fehler(w, 8); return 0; }
        struct port* p = kmalloc(sizeof *p); if (!p) { w->h[hi].typ = WH_FREI; w_fehler(w, 8); return 0; }
        memset(p, 0, sizeof *p); p->w = w; p->used = 1; g_port[slot] = p;
        w->h[hi].fd = slot;
        port_h = w_h_wert(hi);
    } else if (!port_hol(w, alt)) { w_fehler(w, ERR_PARAM); return 0; }
    if (!ungueltig) {
        struct w_h* h = w_h_hol(w, datei);
        if (!h) { w_fehler(w, ERR_HANDLE); return 0; }
        h->iocp = port_h; h->iocp_key = key;
    }
    return port_h;
}
static uint64_t f_PostQueuedCompletionStatus(struct w_proz* w, struct interrupt_frame* f) {   /* (Port, Bytes, Schluessel, OVERLAPPED*) */
    struct port* p = port_hol(w, P1); if (!p) { w_fehler(w, ERR_HANDLE); return 0; }
    uint64_t key = w->pe32 ? (uint32_t)P3 : P3, ov = w->pe32 ? (uint32_t)P4 : P4;
    if (!einreihen(p, key, ov, (uint32_t)P2, 0)) { w_fehler(w, 8); return 0; }
    return 1;
}
static int bed_paket(struct w_proz* w, void* a) { w_npipe_abschliessen(w); return ((struct port*)a)->n > 0; }   /* im Adressraum des Wartenden */
static uint64_t f_GetQueuedCompletionStatus(struct w_proz* w, struct interrupt_frame* f) {   /* (Port, *Bytes, *Schluessel, **OVERLAPPED, ms) */
    int ps = w->pe32 ? 4 : 8;
    struct port* p = port_hol(w, P1); if (!p) { w_fehler(w, ERR_HANDLE); return 0; }
    if (!wl(w, P2, 4) || !wl(w, P3, (uint64_t)ps) || !wl(w, P4, (uint64_t)ps)) { w_fehler(w, ERR_PARAM); return 0; }
    uint32_t ms = (uint32_t)P5;
    if (!w_blockieren(w, ms, bed_paket, p) || !p->n) {
        if (ps == 4) *(uint32_t*)P4 = 0; else *(uint64_t*)P4 = 0;
        w_fehler(w, WAIT_TIMEOUT_); return 0;
    }
    struct paket e = p->q[p->kopf]; p->kopf = (p->kopf + 1) % Q_MAX; p->n--;
    *(uint32_t*)P2 = e.bytes;
    if (ps == 4) { *(uint32_t*)P3 = (uint32_t)e.key; *(uint32_t*)P4 = (uint32_t)e.ov; } else { *(uint64_t*)P3 = e.key; *(uint64_t*)P4 = e.ov; }
    if (e.status) { w_fehler(w, e.status); return 0; }
    return 1;
}
static uint64_t f_GetQueuedCompletionStatusEx(struct w_proz* w, struct interrupt_frame* f) {   /* (Port, OVERLAPPED_ENTRY*, Anzahl, *entnommen, ms, alertable) */
    int ps = w->pe32 ? 4 : 8; uint64_t eg = ps == 4 ? 16 : 32;
    struct port* p = port_hol(w, P1); if (!p) { w_fehler(w, ERR_HANDLE); return 0; }
    uint32_t max = (uint32_t)P3; if (!max || !wl(w, P2, eg * max) || !wl(w, P4, 4)) { w_fehler(w, ERR_PARAM); return 0; }
    uint32_t ms = (uint32_t)P5;
    if (!w_blockieren(w, ms, bed_paket, p) || !p->n) { *(uint32_t*)P4 = 0; w_fehler(w, WAIT_TIMEOUT_); return 0; }
    uint32_t k = 0;
    while (p->n && k < max) {
        struct paket e = p->q[p->kopf]; p->kopf = (p->kopf + 1) % Q_MAX; p->n--;
        uint64_t a = P2 + eg * k;
        if (ps == 4) { ((uint32_t*)a)[0] = (uint32_t)e.key; ((uint32_t*)a)[1] = (uint32_t)e.ov; ((uint32_t*)a)[2] = e.status; ((uint32_t*)a)[3] = e.bytes; }
        else { ((uint64_t*)a)[0] = e.key; ((uint64_t*)a)[1] = e.ov; ((uint64_t*)a)[2] = e.status; ((uint32_t*)a)[6] = e.bytes; ((uint32_t*)a)[7] = 0; }
        k++;
    }
    *(uint32_t*)P4 = k;
    return 1;
}
static uint64_t f_SetFileCompletionNotificationModes(struct w_proz* w, struct interrupt_frame* f) {   /* (Handle, Flags): 1 = bei Erfolg kein Paket */
    struct w_h* h = w_h_hol(w, P1); if (!h) { w_fehler(w, ERR_HANDLE); return 0; }
    h->iocp_flags = (uint32_t)P2; return 1;
}

const struct w_api w_api_iocp[] = {
    A(CreateIoCompletionPort), A(PostQueuedCompletionStatus), A(GetQueuedCompletionStatus), A(GetQueuedCompletionStatusEx),
    A(SetFileCompletionNotificationModes),
};
const int w_api_iocp_n = (int)(sizeof w_api_iocp / sizeof w_api_iocp[0]);
