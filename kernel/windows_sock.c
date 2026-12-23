/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: Winsock (ws2_32) auf dem Netzwerk-Stapel des Kerns (Stufe 2f).
 * TCP (Client, ein lauschender Server), UDP (bis zu 4 Sockets), Namensaufloesung ueber den Kern-DNS.
 * Alle Aufrufe laufen unter der grossen Kernel-Sperre. */
#include "windows_abi.h"
#include "task.h"
#include "timer.h"
#include "string.h"
#include "serial.h"
#include "smp_lock.h"
#include "heap.h"
#include "netdev.h"
#include "tcp.h"
#include "udp.h"
#include "dns.h"

#define INVALID_SOCKET ((uint64_t)-1)
#define SOCKET_ERROR ((uint64_t)(int64_t)-1)
#define E_WOULDBLOCK 10035
#define E_NOTSOCK 10038
#define E_INVAL 10022
#define E_AFNOSUPPORT 10047
#define E_NETUNREACH 10051
#define E_CONNRESET 10054
#define E_NOTCONN 10057
#define E_TIMEDOUT 10060
#define E_CONNREFUSED 10061
#define E_ADDRINUSE 10048
#define E_NOMEM 10055
#define E_HOSTNOTFOUND 11001
#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
#define P9 (*(uint64_t*)(f->rsp + 0x48))
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }

struct uq { int rd, n; struct { uint8_t ip[4]; uint16_t port, len; uint8_t d[1500]; } p[8]; };
struct ws {
    int used, af, typ, tcp, nb, listen, connected, slot;
    uint16_t lport, rport; uint8_t rip[4];
    uint8_t* rx; int rxn, rxeof;
    /* Loopback (127.x.x.x): Gegenstelle im Kernel, ohne Netzwerkkarte */
    int lopeer, lon, lozu, lopn, lopend[8]; uint8_t* lob;
    struct uq* uq; uint32_t rcvto;
    /* WSAEventSelect: Ereignis-Handle im Prozess evw, gewuenschte FD_*-Ereignisse, aufgezeichnete (bis WSAEnumNetworkEvents) */
    struct w_proz* evw; uint64_t evh; uint32_t evm, evoffen, evgemeldet; int32_t everr[10];
};
#define MAXWS 64
static struct ws socks[MAXWS];
static struct ws* udp_slots[4];
static uint16_t eph = 49152;

static void udp_zu(int sl, const uint8_t ip[4], uint16_t port, const uint8_t* d, uint16_t len) {
    struct ws* s = udp_slots[sl]; if (!s || !s->uq || s->uq->n >= 8 || len > 1500) return;
    int i = (s->uq->rd + s->uq->n) % 8; memcpy(s->uq->p[i].ip, ip, 4); s->uq->p[i].port = port; s->uq->p[i].len = len; memcpy(s->uq->p[i].d, d, len); s->uq->n++;
}
static void uh0(const uint8_t* ip, uint16_t p, const uint8_t* d, uint16_t l) { udp_zu(0, ip, p, d, l); }
static void uh1(const uint8_t* ip, uint16_t p, const uint8_t* d, uint16_t l) { udp_zu(1, ip, p, d, l); }
static void uh2(const uint8_t* ip, uint16_t p, const uint8_t* d, uint16_t l) { udp_zu(2, ip, p, d, l); }
static void uh3(const uint8_t* ip, uint16_t p, const uint8_t* d, uint16_t l) { udp_zu(3, ip, p, d, l); }
static udp_handler_fn const uhs[4] = { uh0, uh1, uh2, uh3 };

#define LOB_GR 32768
static void sock_frei(struct ws* s) {
    if (s->lopeer > 0) { struct ws* pe = &socks[s->lopeer - 1]; pe->lopeer = 0; pe->lozu = 1; }
    if (s->lob) kfree(s->lob);
    if (s->tcp > 0) tcp_schliessen(s->tcp - 1, 100);
    if (s->uq) { for (int i = 0; i < 4; i++) if (udp_slots[i] == s) { udp_slots[i] = 0; udp_port_freigeben(s->lport); } kfree(s->uq); }
    if (s->listen) tcp_horchen_beenden();
    if (s->rx) kfree(s->rx);
    memset(s, 0, sizeof *s);
}
void w_obj_sock_dup(struct w_h* h) { (void)h; }
void w_obj_sock_los(struct w_h* h) { if (h->zaehler >= 0 && h->zaehler < MAXWS && socks[h->zaehler].used && --socks[h->zaehler].used <= 0) sock_frei(&socks[h->zaehler]); }
void w_obj_sock_ref(struct w_h* h) { if (h->zaehler >= 0 && h->zaehler < MAXWS) socks[h->zaehler].used++; }

static struct ws* hol(struct w_proz* w, uint64_t sh) {
    struct w_h* h = w_h_hol(w, sh);
    if (!h || h->typ != WH_SOCK || h->zaehler < 0 || h->zaehler >= MAXWS) { w_fehler(w, E_NOTSOCK); return 0; }
    return &socks[h->zaehler];
}
static uint64_t err(struct w_proz* w, uint32_t e) { w_fehler(w, e); return SOCKET_ERROR; }
static int lo_aktiv(struct ws* s) { return s->lopeer > 0 || s->lozu; }
#define RXGR 16384   /* Empfangspuffer je Socket: bei 2 KB brauchte jeder 16-KB-TLS-Satz acht Aufrufe (Steam-Download war dadurch sehr langsam) */
static void fuellen(struct ws* s) {
    if (lo_aktiv(s)) {
        if (s->rxn > 0 || s->rxeof) return;
        if (!s->rx) { s->rx = kmalloc(RXGR); if (!s->rx) return; }
        if (s->lon > 0) { int k = s->lon < RXGR ? s->lon : RXGR; memcpy(s->rx, s->lob, (size_t)k); memmove(s->lob, s->lob + k, (size_t)(s->lon - k)); s->lon -= k; s->rxn = k; }
        else if (s->lozu) s->rxeof = 1;
        return;
    }
    if (s->tcp <= 0 || s->rxn > 0 || s->rxeof) return;
    if (!s->rx) { s->rx = kmalloc(RXGR); if (!s->rx) return; }
    int r = tcp_lesen(s->tcp - 1, s->rx, RXGR);
    if (r > 0) s->rxn = r; else if (r < 0) s->rxeof = 1;
}
static int les_bereit(struct ws* s) {
    if (s->listen) return tcp_eingehend_bereit() || s->lopn > 0;
    if (s->uq) return s->uq->n > 0;
    if (lo_aktiv(s)) { fuellen(s); return s->rxn > 0 || s->rxeof; }
    if (s->tcp > 0) { fuellen(s); return s->rxn > 0 || s->rxeof || !tcp_ist_offen(s->tcp - 1); }
    return 1;   /* nicht verbunden: Lesen schlaegt sofort fehl */
}
static int schr_bereit(struct ws* s) { if (s->listen) return 0; if (lo_aktiv(s)) return s->lopeer > 0; if (s->tcp > 0) return tcp_ist_offen(s->tcp - 1); return s->uq != 0 || !s->connected; }

static struct ws* neu(struct w_proz* w, int af, int typ, uint64_t* handle) {
    int si = -1; for (int i = 0; i < MAXWS; i++) if (!socks[i].used) { si = i; break; }
    int hi = si < 0 ? -1 : w_h_neu(w, WH_SOCK);
    if (hi < 0) { w_fehler(w, E_NOMEM); return 0; }
    memset(&socks[si], 0, sizeof socks[si]); socks[si].used = 1; socks[si].af = af; socks[si].typ = typ; socks[si].slot = -1;
    w->h[hi].zaehler = si; *handle = w_h_wert(hi); return &socks[si];
}

/* ───── Start/Ende, Fehler ───── */
static uint64_t f_WSAStartup(struct w_proz* w, struct interrupt_frame* f) {
    /* WSADATA: x64 408 Byte (Zahlen vorn, Texte ab 16/273), x86 400 Byte (Texte ab 4/261, Zahlen ab 390) */
    uint32_t gr = w->pe32 ? 400 : 408;
    if (!wl(w, P2, gr)) return 10014;
    uint8_t* d = (uint8_t*)P2; memset(d, 0, gr);
    *(uint16_t*)d = 0x0202; *(uint16_t*)(d + 2) = 0x0202;
    if (w->pe32) { memcpy(d + 4, "Win95OS Winsock 2.2", 20); memcpy(d + 261, "Running", 8); *(uint16_t*)(d + 390) = 32767; *(uint16_t*)(d + 392) = 65467; }
    else { *(uint16_t*)(d + 4) = 32767; *(uint16_t*)(d + 6) = 65467; memcpy(d + 16, "Win95OS Winsock 2.2", 20); memcpy(d + 273, "Running", 8); }
    return 0;
}
static uint64_t f_WSACleanup(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t f_WSAGetLastError(struct w_proz* w, struct interrupt_frame* f) { (void)f; return w_fehler_lesen(w); }
static uint64_t f_WSASetLastError(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, (uint32_t)P1); return 0; }

/* ───── Sockets anlegen/schliessen ───── */
static uint64_t sock_core(struct w_proz* w, int af, int typ, int proto) {
    (void)proto;
    if (af != 2) { w_fehler(w, E_AFNOSUPPORT); return INVALID_SOCKET; }
    if (typ != 1 && typ != 2) { w_fehler(w, 10044); return INVALID_SOCKET; }
    uint64_t h; struct ws* s = neu(w, af, typ, &h); if (!s) return INVALID_SOCKET;
    if (typ == 2) { s->uq = kmalloc(sizeof *s->uq); if (!s->uq) { w_datei_schliessen(w, (int)(h / 4 - 1)); w_fehler(w, E_NOMEM); return INVALID_SOCKET; } memset(s->uq, 0, sizeof *s->uq); }
    return h;
}
static uint64_t f_socket(struct w_proz* w, struct interrupt_frame* f) { return sock_core(w, (int)P1, (int)P2, (int)P3); }
static uint64_t f_WSASocketW(struct w_proz* w, struct interrupt_frame* f) { return sock_core(w, (int)P1, (int)P2, (int)P3); }
static uint64_t f_closesocket(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_SOCK) return err(w, E_NOTSOCK);
    w_datei_schliessen(w, (int)(h - w->h)); return 0;
}
static uint64_t f_shutdown(struct w_proz* w, struct interrupt_frame* f) { struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR; if (s->lopeer > 0 && ((uint32_t)P2 == 1 || (uint32_t)P2 == 2)) socks[s->lopeer - 1].lozu = 1; return 0; }

/* ───── Adressen ───── */
static int sa_lesen(struct w_proz* w, uint64_t a, uint64_t len, uint8_t ip[4], uint16_t* port) {
    if (!a || len < 8 || !wl(w, a, 8) || *(uint16_t*)a != 2) return -1;
    *port = (uint16_t)((((uint8_t*)a)[2] << 8) | ((uint8_t*)a)[3]); memcpy(ip, (uint8_t*)a + 4, 4); return 0;
}
static void sa_schreiben(struct w_proz* w, uint64_t a, uint64_t lenp, const uint8_t ip[4], uint16_t port) {
    if (!a || !lenp || !wl(w, lenp, 4) || !wl(w, a, 16)) return;
    uint8_t* d = (uint8_t*)a; memset(d, 0, 16); *(uint16_t*)d = 2; d[2] = (uint8_t)(port >> 8); d[3] = (uint8_t)port; memcpy(d + 4, ip, 4);
    if (*(int32_t*)lenp > 16) *(int32_t*)lenp = 16;
}
static int udp_binden(struct ws* s, uint16_t port) {
    int sl = -1; for (int i = 0; i < 4; i++) if (!udp_slots[i]) { sl = i; break; }
    if (sl < 0) return -1;
    if (!port) port = eph++;
    udp_slots[sl] = s; s->slot = sl;
    if (!udp_port_registrieren(port, uhs[sl])) { udp_slots[sl] = 0; return -1; }
    s->lport = port; return 0;
}
static uint64_t f_bind(struct w_proz* w, struct interrupt_frame* f) {
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    uint8_t ip[4]; uint16_t port; if (sa_lesen(w, P2, P3, ip, &port) < 0) return err(w, E_INVAL);
    if (s->uq) { if (s->slot >= 0) return err(w, E_INVAL); if (udp_binden(s, port) < 0) return err(w, E_ADDRINUSE); return 0; }
    s->lport = port ? port : eph++; return 0;
}
/* ───── Netzwerkereignisse (WSAEventSelect / WSAEnumNetworkEvents) ─────
 * Vorher war WSAEventSelect wirkungslos und connect auf nicht blockierenden Sockets meldete sofortigen Erfolg. Chromium
 * (Netzwerkdienst, TCPSocketWin) verlangt das Windows-Verhalten: connect liefert WSAEWOULDBLOCK, der Abschluss kommt als
 * FD_CONNECT ueber das Ereignis; gelesen wird nach FD_READ/FD_CLOSE (sonst NOTREACHED -> Absturz des Netzwerkdienstes).
 * Der TCP-Stapel des Kerns meldet nichts von sich aus: die Bedingungen werden beim Warten auf Ereignisse geprueft
 * (w_sock_ereignisse aus windows_thr.c, alle 20 ms, solange ein Socket beobachtet wird). */
#define FD_READ_ 0x01
#define FD_WRITE_ 0x02
#define FD_ACCEPT_ 0x08
#define FD_CONNECT_ 0x10
#define FD_CLOSE_ 0x20
static void ev_aufzeichnen(struct ws* s, uint32_t e, int fehler) {
    for (int b = 0; b < 10; b++) if (e & (1u << b)) s->everr[b] = fehler;
    s->evoffen |= e;
    if ((s->evoffen & s->evm) && s->evw && s->evh) w_ereignis_setzen(s->evw, s->evh);
}
static void ev_pruefen(struct ws* s) {
    if (!s->evm || !s->evw) return;
    uint32_t e = 0;
    if (s->listen) { if ((s->evm & FD_ACCEPT_) && (tcp_eingehend_bereit() || s->lopn > 0)) e |= FD_ACCEPT_; }
    else if (s->uq) { if (s->uq->n > 0) e |= FD_READ_; }
    else if (lo_aktiv(s)) {
        fuellen(s);
        if (s->rxn > 0) e |= FD_READ_;
        else if (s->rxeof && !(s->evgemeldet & FD_CLOSE_)) { e |= FD_CLOSE_; s->evgemeldet |= FD_CLOSE_; }
    }
    else if (s->tcp > 0) {
        fuellen(s);
        if (s->rxn > 0) e |= FD_READ_;
        else if ((s->rxeof || !tcp_ist_offen(s->tcp - 1)) && !(s->evgemeldet & FD_CLOSE_)) { e |= FD_CLOSE_; s->evgemeldet |= FD_CLOSE_; }
    }
    e &= s->evm;
    if (e) ev_aufzeichnen(s, e, 0);
}
/* Fuer das Warten auf Ereignisse: Bedingungen aller beobachteten Sockets des Prozesses pruefen; 1 = es gibt welche */
int w_sock_ereignisse(struct w_proz* w) {
    int n = 0;
    for (int i = 0; i < MAXWS; i++) if (socks[i].used && socks[i].evw == w && socks[i].evm) { ev_pruefen(&socks[i]); n = 1; }
    return n;
}
static uint64_t f_WSAEventSelect(struct w_proz* w, struct interrupt_frame* f) {   /* (s, hEvent, lNetworkEvents) */
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    uint32_t m = (uint32_t)P3;
    if (m && !w_h_hol(w, P2)) return err(w, E_INVAL);
    s->evw = m ? w : 0; s->evh = m ? P2 : 0; s->evm = m; s->evoffen = 0; s->evgemeldet = 0; memset(s->everr, 0, sizeof s->everr);
    if (m) s->nb = 1;   /* WSAEventSelect schaltet den Socket auf nicht blockierend (wie unter Windows) */
    if ((m & FD_WRITE_) && s->tcp > 0 && tcp_ist_offen(s->tcp - 1)) ev_aufzeichnen(s, FD_WRITE_, 0);
    ev_pruefen(s);
    return 0;
}
static uint64_t f_WSAEnumNetworkEvents(struct w_proz* w, struct interrupt_frame* f) {   /* (s, hEvent, WSANETWORKEVENTS*) */
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    if (!wl(w, P3, 44)) return err(w, 10014);
    ev_pruefen(s);
    uint8_t* r = (uint8_t*)P3; uint32_t e = s->evoffen & s->evm;
    *(uint32_t*)r = e; for (int b = 0; b < 10; b++) *(int32_t*)(r + 4 + b * 4) = (e & (1u << b)) ? s->everr[b] : 0;
    s->evoffen &= ~e;
    if (P2) { struct w_h* h = w_h_hol(w, P2); if (h && h->typ == WH_EREIGNIS) w_ev_setzen(h, 0); }
    return 0;
}
static uint64_t f_WSACloseEvent(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_EREIGNIS) { w_fehler(w, 6); return 0; }
    return (uint64_t)w_datei_schliessen(w, (int)(h - w->h));
}

/* Verbindung aufbauen (blockierend, hoechstens ca. 1 s). 0 = verbunden, sonst Winsock-Fehler */
static uint32_t verbinden(struct w_proz* w, struct ws* s, uint64_t sa, uint64_t len) {
    uint8_t ip[4]; uint16_t port; if (sa_lesen(w, sa, len, ip, &port) < 0) return E_INVAL;
    memcpy(s->rip, ip, 4); s->rport = port;
    if (s->uq) { s->connected = 1; return 0; }
    if (s->tcp > 0 || s->lopeer > 0) return 10056;
    if (ip[0] == 127) {
        struct ws* l = 0; for (int i = 0; i < MAXWS; i++) if (socks[i].used && socks[i].listen && socks[i].lport == port && socks[i].lopn < 8) { l = &socks[i]; break; }
        if (!l) return E_CONNREFUSED;
        int si = -1; for (int i = 0; i < MAXWS; i++) if (!socks[i].used) { si = i; break; }
        if (si < 0) return E_NOMEM;
        int ci = (int)(s - socks);
        if (!s->lport) s->lport = eph++;
        struct ws* sv = &socks[si]; memset(sv, 0, sizeof *sv);
        sv->used = 1; sv->af = 2; sv->typ = 1; sv->slot = -1; sv->connected = 1; sv->lport = port; sv->rport = s->lport; sv->rip[0] = 127; sv->rip[3] = 1; sv->lopeer = ci + 1;
        s->lopeer = si + 1; s->connected = 1; s->lozu = 0; s->rxeof = 0;
        l->lopend[l->lopn++] = si;
        return 0;
    }
    struct netdev* dev = netdev_default(); if (!dev) return E_NETUNREACH;
    int h = tcp_verbinden(dev, ip, port, 1000);
    if (h < 0) return E_CONNREFUSED;
    s->tcp = h + 1; s->connected = 1; if (!s->lport) s->lport = eph++;
    return 0;
}
static uint64_t f_connect(struct w_proz* w, struct interrupt_frame* f) {
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    uint32_t e = verbinden(w, s, P2, P3);
    if (s->nb && !s->uq && e != E_INVAL && e != 10056) {
        /* nicht blockierend: der Aufbau ist hier schon entschieden, gemeldet wird er wie unter Windows spaeter (FD_CONNECT) */
        ev_aufzeichnen(s, FD_CONNECT_, (int)e);
        if (!e) ev_aufzeichnen(s, FD_WRITE_, 0);
        return err(w, E_WOULDBLOCK);
    }
    return e ? err(w, e) : 0;
}
static uint64_t f_listen(struct w_proz* w, struct interrupt_frame* f) {
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    struct netdev* dev = netdev_default(); if (!dev || s->uq) return err(w, E_INVAL);
    if (!s->lport) s->lport = eph++;
    tcp_listen(dev, s->lport); s->listen = 1; return 0;
}
static uint64_t f_accept(struct w_proz* w, struct interrupt_frame* f) {   /* (s, addr, *len) */
    struct ws* s = hol(w, P1); if (!s) return INVALID_SOCKET;
    if (!s->listen) { w_fehler(w, E_INVAL); return INVALID_SOCKET; }
    for (;;) {
        if (tcp_eingehend_bereit() || s->lopn > 0) break;
        if (s->nb) { w_fehler(w, E_WOULDBLOCK); return INVALID_SOCKET; }
        w_warten(w, w, 2);
    }
    if (s->lopn > 0) {
        int si = s->lopend[0]; memmove(s->lopend, s->lopend + 1, (size_t)(--s->lopn) * sizeof(int));
        int hi = w_h_neu(w, WH_SOCK); if (hi < 0) { w_fehler(w, E_NOMEM); return INVALID_SOCKET; }
        w->h[hi].zaehler = si;
        uint8_t z[4] = {127, 0, 0, 1}; sa_schreiben(w, P2, P3, z, socks[si].rport);
        return w_h_wert(hi);
    }
    int h = tcp_annehmen(100); if (h < 0) { w_fehler(w, E_WOULDBLOCK); return INVALID_SOCKET; }
    uint64_t sh; struct ws* n = neu(w, 2, 1, &sh); if (!n) { tcp_schliessen(h, 10); return INVALID_SOCKET; }
    n->tcp = h + 1; n->connected = 1; n->lport = s->lport;
    uint8_t z[4] = {0, 0, 0, 0}; sa_schreiben(w, P2, P3, z, 0);
    return sh;
}

/* ───── Senden / Empfangen ───── */
static int64_t sende_tcp(struct w_proz* w, struct ws* s, const uint8_t* b, uint64_t n) {
    if (lo_aktiv(s)) {
        uint64_t fertig = 0;
        while (fertig < n) {
            if (s->lopeer <= 0) { if (fertig) break; w_fehler(w, E_CONNRESET); return -1; }
            struct ws* pe = &socks[s->lopeer - 1];
            if (!pe->lob) { pe->lob = kmalloc(LOB_GR); if (!pe->lob) { w_fehler(w, E_NOMEM); return -1; } }
            uint64_t frei = (uint64_t)(LOB_GR - pe->lon);
            if (!frei) { if (s->nb) { if (fertig) break; w_fehler(w, E_WOULDBLOCK); return -1; } w_warten(w, w, 2); continue; }
            uint64_t k = n - fertig < frei ? n - fertig : frei;
            memcpy(pe->lob + pe->lon, b + fertig, (size_t)k); pe->lon += (int)k; fertig += k;
        }
        return (int64_t)fertig;
    }
    if (s->tcp <= 0) { w_fehler(w, E_NOTCONN); return -1; }
    uint64_t fertig = 0;
    while (fertig < n) {
        if (!tcp_ist_offen(s->tcp - 1)) { if (fertig) break; w_fehler(w, E_CONNRESET); return -1; }
        uint64_t k = n - fertig > 1400 ? 1400 : n - fertig;
        int r = tcp_senden(s->tcp - 1, b + fertig, (uint16_t)k, 500);
        if (r <= 0) { if (fertig) break; w_fehler(w, E_CONNRESET); return -1; }
        fertig += (uint64_t)r;
    }
    return (int64_t)fertig;
}
static int64_t sende_udp(struct w_proz* w, struct ws* s, const uint8_t* b, uint64_t n, const uint8_t ip[4], uint16_t port) {
    struct netdev* dev = netdev_default(); if (!dev) { w_fehler(w, E_NETUNREACH); return -1; }
    if (s->slot < 0 && udp_binden(s, 0) < 0) { w_fehler(w, E_ADDRINUSE); return -1; }
    if (n > 1400) { w_fehler(w, 10040); return -1; }
    if (!udp_senden(dev, ip, port, s->lport, b, (uint16_t)n)) { w_fehler(w, E_NETUNREACH); return -1; }
    return (int64_t)n;
}
static int64_t empfange(struct w_proz* w, struct ws* s, uint8_t* b, uint64_t n, int flags, uint8_t* vip, uint16_t* vport) {
    uint64_t t0 = timer_get_ticks();
    for (;;) {
        if (s->uq) {
            if (s->uq->n > 0) {
                int i = s->uq->rd; uint64_t k = n < s->uq->p[i].len ? n : s->uq->p[i].len;
                memcpy(b, s->uq->p[i].d, k); if (vip) memcpy(vip, s->uq->p[i].ip, 4); if (vport) *vport = s->uq->p[i].port;
                if (!(flags & 2)) { s->uq->rd = (i + 1) % 8; s->uq->n--; }
                return (int64_t)k;
            }
        } else if (s->tcp > 0 || lo_aktiv(s)) {
            fuellen(s);
            if (s->rxn > 0) {
                uint64_t k = n < (uint64_t)s->rxn ? n : (uint64_t)s->rxn; memcpy(b, s->rx, k);
                if (!(flags & 2)) { memmove(s->rx, s->rx + k, (size_t)s->rxn - k); s->rxn -= (int)k; }
                if (vip) memcpy(vip, s->rip, 4); if (vport) *vport = s->rport;
                return (int64_t)k;
            }
            if (s->rxeof || (s->tcp > 0 && !tcp_ist_offen(s->tcp - 1))) return 0;
        } else { w_fehler(w, E_NOTCONN); return -1; }
        if (s->nb) { w_fehler(w, E_WOULDBLOCK); return -1; }
        if (s->rcvto && timer_get_ticks() - t0 >= (uint64_t)(s->rcvto + 9) / 10) { w_fehler(w, E_TIMEDOUT); return -1; }
        w_warten(w, w, 2);
    }
}
static uint64_t f_send(struct w_proz* w, struct interrupt_frame* f) {
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    uint64_t n = (uint32_t)P3; if (!wl(w, P2, n)) return err(w, 10014);
    int64_t r = s->uq ? (s->connected ? sende_udp(w, s, (const uint8_t*)P2, n, s->rip, s->rport) : (w_fehler(w, 10057), -1)) : sende_tcp(w, s, (const uint8_t*)P2, n);
    return r < 0 ? SOCKET_ERROR : (uint64_t)r;
}
static uint64_t f_sendto(struct w_proz* w, struct interrupt_frame* f) {   /* (s, buf, len, flags, addr, alen) */
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    uint64_t n = (uint32_t)P3; if (!wl(w, P2, n)) return err(w, 10014);
    if (!s->uq) { int64_t r = sende_tcp(w, s, (const uint8_t*)P2, n); return r < 0 ? SOCKET_ERROR : (uint64_t)r; }
    uint8_t ip[4]; uint16_t port; if (sa_lesen(w, P5, P6, ip, &port) < 0) return err(w, E_INVAL);
    int64_t r = sende_udp(w, s, (const uint8_t*)P2, n, ip, port); return r < 0 ? SOCKET_ERROR : (uint64_t)r;
}
static uint64_t f_recv(struct w_proz* w, struct interrupt_frame* f) {
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    uint64_t n = (uint32_t)P3; if (!wl(w, P2, n)) return err(w, 10014);
    int64_t r = empfange(w, s, (uint8_t*)P2, n, (int)P4, 0, 0); return r < 0 ? SOCKET_ERROR : (uint64_t)r;
}
static uint64_t f_recvfrom(struct w_proz* w, struct interrupt_frame* f) {   /* (s, buf, len, flags, addr, *alen) */
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    uint64_t n = (uint32_t)P3; if (!wl(w, P2, n)) return err(w, 10014);
    uint8_t ip[4] = {0}; uint16_t port = 0;
    int64_t r = empfange(w, s, (uint8_t*)P2, n, (int)P4, ip, &port); if (r < 0) return SOCKET_ERROR;
    sa_schreiben(w, P5, P6, ip, port); return (uint64_t)r;
}
static void ov_fertig(struct w_proz* w, uint64_t sh, uint64_t ov, uint32_t n);
/* WSABUF: x64 {len, pad, buf8} = 16 Byte, x86 {len, buf4} = 8 Byte */
static uint32_t wb_gr(struct w_proz* w) { return w->pe32 ? 8 : 16; }
static void wb_lesen(struct w_proz* w, uint64_t a, uint32_t i, uint32_t* len, uint64_t* buf) {
    uint64_t e = a + (uint64_t)i * wb_gr(w); *len = *(uint32_t*)e; *buf = w->pe32 ? *(uint32_t*)(e + 4) : *(uint64_t*)(e + 8);
}
static uint64_t f_WSASend(struct w_proz* w, struct interrupt_frame* f) {   /* (s, bufs, n, *sent, flags, ovl, cr) */
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    uint32_t nb = (uint32_t)P3; if (!wl(w, P2, (uint64_t)nb * wb_gr(w))) return err(w, 10014);
    uint64_t sum = 0;
    for (uint32_t i = 0; i < nb; i++) {
        uint32_t len; uint64_t buf; wb_lesen(w, P2, i, &len, &buf);
        if (!len) continue; if (!wl(w, buf, len)) return err(w, 10014);
        int64_t r = s->uq ? sende_udp(w, s, (const uint8_t*)buf, len, s->rip, s->rport) : sende_tcp(w, s, (const uint8_t*)buf, len);
        if (r < 0) return SOCKET_ERROR; sum += (uint64_t)r; if ((uint64_t)r < len) break;
    }
    if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = (uint32_t)sum;
    ov_fertig(w, P1, w->pe32 ? (uint32_t)P6 : P6, (uint32_t)sum);   /* OVERLAPPED: sofort fertig, Paket an den Port (Go wartet darauf) */
    return 0;
}
static uint64_t f_WSARecv(struct w_proz* w, struct interrupt_frame* f) {   /* (s, bufs, n, *recvd, *flags, ovl, cr) */
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    uint32_t nb = (uint32_t)P3; if (!wl(w, P2, (uint64_t)nb * wb_gr(w))) return err(w, 10014);
    uint64_t sum = 0; int fl = P5 && wl(w, P5, 4) ? (int)*(uint32_t*)P5 : 0;
    for (uint32_t i = 0; i < nb; i++) {
        uint32_t len; uint64_t buf; wb_lesen(w, P2, i, &len, &buf);
        if (!len) continue; if (!wl(w, buf, len)) return err(w, 10014);
        if (sum) { fuellen(s); if (!les_bereit(s)) break; }
        int64_t r = empfange(w, s, (uint8_t*)buf, len, fl, 0, 0); if (r < 0) return SOCKET_ERROR;
        sum += (uint64_t)r; if (r == 0 || (uint64_t)r < len) break;
    }
    if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = (uint32_t)sum;
    if (P5 && wl(w, P5, 4)) *(uint32_t*)P5 = 0;
    ov_fertig(w, P1, w->pe32 ? (uint32_t)P6 : P6, (uint32_t)sum);
    return 0;
}

/* ───── Optionen, Namen ───── */
static uint64_t f_ioctlsocket(struct w_proz* w, struct interrupt_frame* f) {
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    if (!wl(w, P3, 4)) return err(w, 10014);
    uint32_t cmd = (uint32_t)P2;
    if (cmd == 0x8004667E) { s->nb = *(uint32_t*)P3 != 0; return 0; }
    if (cmd == 0x4004667F) { fuellen(s); *(uint32_t*)P3 = s->uq ? (s->uq->n ? s->uq->p[s->uq->rd].len : 0) : (uint32_t)s->rxn; return 0; }
    return err(w, E_INVAL);
}
/* Erweiterungsfunktionen (mswsock), ueber WSAIoctl(SIO_GET_EXTENSION_FUNCTION_POINTER) abgefragt. Ohne sie bricht z. B.
 * Steam mit "PlatformSocketsInit failed (10022)" ab. ConnectEx arbeitet synchron (verbindet, sendet die Anfangsdaten und
 * meldet das OVERLAPPED sofort fertig). WSASend/WSARecv mit OVERLAPPED ebenso: synchron, danach ein Paket an den
 * zugeordneten Abschlussport (ausser FILE_SKIP_COMPLETION_PORT_ON_SUCCESS). */
static void ov_fertig(struct w_proz* w, uint64_t sh, uint64_t ov, uint32_t n) {
    if (!ov) return;
    w_iocp_melden(w, sh, ov, n, 0);
    if (w->pe32) { if (!wl(w, ov, 20)) return; *(uint32_t*)ov = 0; *(uint32_t*)(ov + 4) = n; uint32_t ev = *(uint32_t*)(ov + 16); if (ev) w_ereignis_setzen(w, ev & ~1u); }
    else { if (!wl(w, ov, 32)) return; *(uint64_t*)ov = 0; *(uint64_t*)(ov + 8) = n; uint64_t ev = *(uint64_t*)(ov + 24); if (ev) w_ereignis_setzen(w, ev & ~1ULL); }
}
static uint64_t f_ConnectEx(struct w_proz* w, struct interrupt_frame* f) {   /* (s, name, namelen, sendbuf, sendlen, *gesendet, overlapped) */
    uint64_t sb = P4, sl = (uint32_t)P5, gs = P6, ov = P7;
    { struct ws* s = hol(w, P1); if (!s) return 0; uint32_t e = verbinden(w, s, P2, P3); if (e) { w_fehler(w, e); return 0; } }
    uint32_t n = 0;
    if (sb && sl) { struct ws* s = hol(w, P1); if (!s || !wl(w, sb, sl)) { w_fehler(w, 10014); return 0; }
                    int64_t r = sende_tcp(w, s, (const uint8_t*)sb, sl); if (r < 0) return 0; n = (uint32_t)r; }
    if (gs && wl(w, gs, 4)) *(uint32_t*)gs = n;
    ov_fertig(w, P1, ov, n);
    return 1;
}
static uint64_t f_DisconnectEx(struct w_proz* w, struct interrupt_frame* f) {   /* (s, overlapped, flags, reserviert) */
    struct ws* s = hol(w, P1); if (!s) return 0;
    if (s->tcp > 0) { tcp_schliessen(s->tcp - 1, 100); s->tcp = 0; s->connected = 0; }
    ov_fertig(w, P1, P2, 0);
    return 1;
}
static uint64_t f_WSAGetOverlappedResult(struct w_proz* w, struct interrupt_frame* f) {   /* (s, OVERLAPPED*, *Bytes, warten, *Flags) */
    extern uint64_t w_ov_ergebnis(struct w_proz* w, uint64_t ov, uint64_t bytes_aus);
    if (P5 && wl(w, P5, 4)) *(uint32_t*)P5 = 0;
    return w_ov_ergebnis(w, P2, P3);
}
/* WSAEnumProtocols: eine Liste der Protokoll-Anbieter (WSAPROTOCOL_INFO) gibt es nicht - ehrlicher Fehler (Go fragt beim Start) */
static uint64_t f_wsa_keine_liste(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_fehler(w, 10045); return SOCKET_ERROR; }
static uint64_t f_WSARecvMsg(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_fehler(w, 10045); return SOCKET_ERROR; }   /* WSAEOPNOTSUPP */
static uint64_t f_TransmitFile(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_fehler(w, 10045); return 0; }
static uint64_t f_WSAIoctl(struct w_proz* w, struct interrupt_frame* f) {
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    uint32_t cmd = (uint32_t)P2;
    if (cmd == 0x8004667E && P3 && wl(w, P3, 4)) { s->nb = *(uint32_t*)P3 != 0; return 0; }
    if (cmd == 0x98000004u) { if (P7 && wl(w, P7, 4)) *(uint32_t*)P7 = 0; return 0; }   /* SIO_KEEPALIVE_VALS: angenommen (TCP-Keepalive sendet der Stapel nicht; Steam: "Unable to set default socket options") */
    if (cmd == 0xC8000006u && wl(w, P3, 16) && (uint32_t)P4 >= 16) {   /* SIO_GET_EXTENSION_FUNCTION_POINTER: GUID -> Funktion */
        static const struct { uint32_t d1; const char* name; } ext[] = {
            { 0xb5367df1u, "AcceptEx" }, { 0x25a207b9u, "ConnectEx" }, { 0x7fda2e11u, "DisconnectEx" }, { 0xb5367df2u, "GetAcceptExSockaddrs" },
            { 0xb5367df0u, "TransmitFile" }, { 0xf689d7c8u, "WSARecvMsg" },
        };
        uint32_t d1 = *(uint32_t*)P3; uint32_t zg = w->pe32 ? 4 : 8;
        for (unsigned i = 0; i < sizeof ext / sizeof ext[0]; i++) if (ext[i].d1 == d1) {
            uint64_t a = w_api_adresse(w, ext[i].name);
            if (!a || !wl(w, P5, zg) || (uint32_t)P6 < zg) break;
            if (w->pe32) *(uint32_t*)P5 = (uint32_t)a; else *(uint64_t*)P5 = a;
            if (P7 && wl(w, P7, 4)) *(uint32_t*)P7 = zg;
            return 0;
        }
    }
    if (P7 && wl(w, P7, 4)) *(uint32_t*)P7 = 0;
    return err(w, E_INVAL);
}
static uint64_t f_setsockopt(struct w_proz* w, struct interrupt_frame* f) {   /* (s, level, name, val, len) */
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    if ((int)P2 == 0xFFFF && (int)P3 == 0x1006 && P4 && wl(w, P4, 4)) s->rcvto = *(uint32_t*)P4;
    return 0;
}
static uint64_t f_getsockopt(struct w_proz* w, struct interrupt_frame* f) {   /* (s, level, name, val, *len) */
    struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR;
    if (P4 && P5 && wl(w, P5, 4) && wl(w, P4, 4)) {
        int v = 0; if ((int)P2 == 0xFFFF && (int)P3 == 0x1008) v = s->typ; else if ((int)P2 == 0xFFFF && (int)P3 == 0x1006) v = (int)s->rcvto;
        *(int32_t*)P4 = v; *(int32_t*)P5 = 4;
    }
    return 0;
}
static uint64_t f_getsockname(struct w_proz* w, struct interrupt_frame* f) { struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR; uint8_t ip[4] = {0, 0, 0, 0}; sa_schreiben(w, P2, P3, ip, s->lport); return 0; }
static uint64_t f_getpeername(struct w_proz* w, struct interrupt_frame* f) { struct ws* s = hol(w, P1); if (!s) return SOCKET_ERROR; if (!s->connected) return err(w, E_NOTCONN); sa_schreiben(w, P2, P3, s->rip, s->rport); return 0; }
static uint64_t f_gethostname(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 8) || (int)P2 < 8) return err(w, 10014); memcpy((void*)P1, "WIN95OS", 8); return 0; }
/* GetHostNameW (Windows 8+): libuv (uv_os_gethostname, os.hostname() in Node/Electron) fragt nur diese Fassung - fehlte sie,
 * meldete libuv ENOSYS und Claude brach Teile seines Starts ab */
static uint64_t f_GetHostNameW(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 16) || (int)P2 < 8) return err(w, 10014); static const uint16_t n[8] = { 'W', 'I', 'N', '9', '5', 'O', 'S', 0 }; memcpy((void*)P1, n, 16); return 0; }

/* select / WSAPoll */
/* fd_set: x64 {u_int n; pad; SOCKET fd[64] (8 Byte)}, x86 {u_int n; SOCKET fd[64] (4 Byte)} */
struct fdset { uint32_t n; uint32_t pad; uint64_t fd[64]; };
static uint64_t fs_gr(struct w_proz* w) { return w->pe32 ? 4 + 64 * 4 : sizeof(struct fdset); }
static uint32_t fs_n(uint64_t a) { return *(uint32_t*)a; }
static uint64_t fs_fd(struct w_proz* w, uint64_t a, uint32_t i) { return w->pe32 ? (uint64_t)*(uint32_t*)(a + 4 + i * 4) : *(uint64_t*)(a + 8 + (uint64_t)i * 8); }
static void fs_setzen(struct w_proz* w, uint64_t a, const uint64_t* fd, int n) {
    *(uint32_t*)a = (uint32_t)n;
    for (int i = 0; i < n; i++) { if (w->pe32) *(uint32_t*)(a + 4 + (uint64_t)i * 4) = (uint32_t)fd[i]; else *(uint64_t*)(a + 8 + (uint64_t)i * 8) = fd[i]; }
}
static int tick_ms(uint64_t t0, uint64_t ms) { return timer_get_ticks() - t0 >= (ms + 9) / 10; }
static uint64_t f_select(struct w_proz* w, struct interrupt_frame* f) {   /* (nfds, r, w, e, timeval) */
    uint64_t r = P2, wr = P3, ex = P4;
    if ((r && !wl(w, r, fs_gr(w))) || (wr && !wl(w, wr, fs_gr(w))) || (ex && !wl(w, ex, fs_gr(w)))) return err(w, 10014);
    int infinite = P5 == 0; uint64_t ms = 0; if (P5 && wl(w, P5, 8)) ms = (uint64_t)*(int32_t*)P5 * 1000 + (uint64_t)*(int32_t*)(P5 + 4) / 1000;
    uint64_t t0 = timer_get_ticks();
    for (;;) {
        int cnt = 0; uint64_t rr[64], ww[64]; int nr = 0, nw = 0;
        if (r) for (uint32_t i = 0; i < fs_n(r) && i < 64; i++) { uint64_t h = fs_fd(w, r, i); struct ws* s = hol(w, h); if (s && les_bereit(s)) rr[nr++] = h; }
        if (wr) for (uint32_t i = 0; i < fs_n(wr) && i < 64; i++) { uint64_t h = fs_fd(w, wr, i); struct ws* s = hol(w, h); if (s && schr_bereit(s)) ww[nw++] = h; }
        cnt = nr + nw;
        if (cnt || (!infinite && tick_ms(t0, ms))) {
            if (r) fs_setzen(w, r, rr, nr);
            if (wr) fs_setzen(w, wr, ww, nw);
            if (ex) *(uint32_t*)ex = 0;
            return (uint64_t)cnt;
        }
        w_warten(w, w, 2);
    }
}
static uint64_t f___WSAFDIsSet(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t a = P2; if (!a || !wl(w, a, 4)) return 0;
    uint64_t h = w->pe32 ? (uint32_t)P1 : P1;
    for (uint32_t i = 0; i < fs_n(a) && i < 64; i++) if (fs_fd(w, a, i) == h) return 1;
    return 0;
}
static uint64_t f_WSAPoll(struct w_proz* w, struct interrupt_frame* f) {   /* (fds, n, ms) */
    uint32_t eg = w->pe32 ? 8 : 16;   /* WSAPOLLFD: x64 {fd8, ev@8, rev@10}, x86 {fd4, ev@4, rev@6} */
    uint32_t n = (uint32_t)P2; if (!wl(w, P1, (uint64_t)n * eg)) return err(w, 10014);
    int32_t ms = (int32_t)P3; uint64_t t0 = timer_get_ticks();
    for (;;) {
        int cnt = 0;
        for (uint32_t i = 0; i < n; i++) {
            uint8_t* e = (uint8_t*)P1 + (uint64_t)i * eg; uint32_t eo = w->pe32 ? 4 : 8;
            uint64_t sh = w->pe32 ? *(uint32_t*)e : *(uint64_t*)e; int16_t ev = *(int16_t*)(e + eo), rv = 0;
            struct w_h* h = w_h_hol(w, sh); struct ws* s = (h && h->typ == WH_SOCK) ? &socks[h->zaehler] : 0;
            if (!s) rv = 4;
            else {
                if ((ev & 0x300) && les_bereit(s)) { rv |= (int16_t)(ev & 0x300); if (s->rxeof && s->rxn == 0) rv |= 2; }
                if ((ev & 0x10) && schr_bereit(s)) rv |= 0x10;
            }
            *(int16_t*)(e + eo + 2) = rv; if (rv) cnt++;
        }
        if (cnt || ms == 0 || (ms > 0 && tick_ms(t0, (uint64_t)ms))) return (uint64_t)cnt;
        w_warten(w, w, 2);
    }
}

/* Byte-Reihenfolge, Adress-Text */
static uint64_t f_htons(struct w_proz* w, struct interrupt_frame* f) { (void)w; uint16_t v = (uint16_t)P1; return (uint16_t)((v >> 8) | (v << 8)); }
static uint64_t f_htonl(struct w_proz* w, struct interrupt_frame* f) { (void)w; uint32_t v = (uint32_t)P1; return (v >> 24) | ((v >> 8) & 0xFF00) | ((v << 8) & 0xFF0000) | (v << 24); }
static int ip_lesen(const char* s, uint8_t ip[4]) {
    for (int i = 0; i < 4; i++) {
        if (*s < '0' || *s > '9') return 0; int v = 0; while (*s >= '0' && *s <= '9') { v = v * 10 + (*s++ - '0'); if (v > 255) return 0; }
        ip[i] = (uint8_t)v; if (i < 3) { if (*s != '.') return 0; s++; }
    }
    return *s == 0;
}
static uint64_t wsa_mem(struct w_proz* w) { if (!w->wsa_mem) w->wsa_mem = w_alloc(w, 512, 1); return w->wsa_mem; }
static void ip_text(const uint8_t ip[4], char* o) { int n = 0; for (int i = 0; i < 4; i++) { int v = ip[i]; char t[4]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) o[n++] = t[--k]; if (i < 3) o[n++] = '.'; } o[n] = 0; }
static uint64_t f_inet_addr(struct w_proz* w, struct interrupt_frame* f) { char s[32]; uint8_t ip[4]; if (w_str(w, P1, s, sizeof s) < 0 || !ip_lesen(s, ip)) return 0xFFFFFFFFu; uint32_t v; memcpy(&v, ip, 4); return v; }
static uint64_t f_inet_ntoa(struct w_proz* w, struct interrupt_frame* f) { uint64_t m = wsa_mem(w); if (!m) return 0; uint32_t v = (uint32_t)P1; uint8_t ip[4]; memcpy(ip, &v, 4); ip_text(ip, (char*)(m + 192)); return m + 192; }
static uint64_t f_inet_pton(struct w_proz* w, struct interrupt_frame* f) { char s[32]; uint8_t ip[4]; if ((int)P1 != 2) return err(w, E_AFNOSUPPORT) , (uint64_t)-1; if (w_str(w, P2, s, sizeof s) < 0 || !ip_lesen(s, ip) || !wl(w, P3, 4)) return 0; memcpy((void*)P3, ip, 4); return 1; }
static uint64_t f_inet_ntop(struct w_proz* w, struct interrupt_frame* f) { char t[20]; if ((int)P1 != 2 || !wl(w, P2, 4) || !wl(w, P3, 16)) return 0; ip_text((const uint8_t*)P2, t); if ((int)strlen(t) + 1 > (int)P4) return 0; strcpy((char*)P3, t); return P3; }

/* Namensaufloesung */
static int aufloesen(const char* name, uint8_t ip[4]) {
    if (ip_lesen(name, ip)) return 1;
    if (w_gleich_i(name, "localhost")) { ip[0] = 127; ip[1] = ip[2] = 0; ip[3] = 1; return 1; }
    struct netdev* dev = netdev_default(); if (!dev) return 0;
    return dns_aufloesen(dev, name, ip) ? 1 : 0;
}
static uint64_t f_gethostbyname(struct w_proz* w, struct interrupt_frame* f) {
    char n[256]; uint8_t ip[4]; uint64_t m = wsa_mem(w); if (!m) return 0;
    if (w_str(w, P1, n, sizeof n) < 0) { w_fehler(w, 10014); return 0; }
    if (!aufloesen(n, ip)) { w_fehler(w, E_HOSTNOTFOUND); return 0; }
    uint8_t* b = (uint8_t*)m; memset(b, 0, 192);
    { int l_ = (int)strlen(n); if (l_ > 120) l_ = 120; memcpy((char*)b + 64, n, (size_t)l_); }
    if (w->pe32) {   /* hostent x86: name4, aliases4, typ2, laenge2, liste4 */
        *(uint32_t*)(b + 0) = (uint32_t)(m + 64); *(uint32_t*)(b + 4) = (uint32_t)(m + 32); *(uint16_t*)(b + 8) = 2; *(uint16_t*)(b + 10) = 4; *(uint32_t*)(b + 12) = (uint32_t)(m + 40);
        *(uint32_t*)(b + 40) = (uint32_t)(m + 56); memcpy(b + 56, ip, 4);
    } else {
    *(uint64_t*)(b + 0) = m + 64; *(uint64_t*)(b + 8) = m + 32; *(uint16_t*)(b + 16) = 2; *(uint16_t*)(b + 18) = 4; *(uint64_t*)(b + 24) = m + 40;
    *(uint64_t*)(b + 40) = m + 56; memcpy(b + 56, ip, 4);
    }
    return m;
}
static int dienst(const char* s) {
    if (!s || !s[0]) return 0; int v = 0, num = 1; for (const char* p = s; *p; p++) { if (*p < '0' || *p > '9') { num = 0; break; } v = v * 10 + (*p - '0'); }
    if (num) return v;
    if (w_gleich_i(s, "http")) return 80; if (w_gleich_i(s, "https")) return 443; if (w_gleich_i(s, "ftp")) return 21; if (w_gleich_i(s, "ssh")) return 22;
    if (w_gleich_i(s, "smtp")) return 25; if (w_gleich_i(s, "domain")) return 53; if (w_gleich_i(s, "ntp")) return 123;
    return -1;
}
static uint64_t gai_core(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (node, service, hints, **res) */
    char node[256] = "", svc[64] = ""; uint8_t ip[4] = {0, 0, 0, 0};
    if (P1 && (wide ? w_wstr(w, P1, node, sizeof node) : w_str(w, P1, node, sizeof node)) < 0) return 10014;
    if (P2 && (wide ? w_wstr(w, P2, svc, sizeof svc) : w_str(w, P2, svc, sizeof svc)) < 0) return 10014;
    uint32_t zg = w->pe32 ? 4 : 8, ag = w->pe32 ? 32 : 48;   /* addrinfo: x64 48 Byte, x86 32 Byte */
    if (!wl(w, P4, zg)) return 10014;
    int flags = 0, fam = 0, typ = 0, proto = 0;
    if (P3 && wl(w, P3, ag)) { flags = *(int32_t*)P3; fam = *(int32_t*)(P3 + 4); typ = *(int32_t*)(P3 + 8); proto = *(int32_t*)(P3 + 12); }
    if (fam != 0 && fam != 2) return E_AFNOSUPPORT == 10047 ? 11001 : 11001;
    if (!node[0] && !svc[0]) return 11001;
    int port = dienst(svc); if (port < 0) return 10109;
    if (!node[0]) { if (flags & 1) { } else { ip[0] = 127; ip[3] = 1; } }
    else if (!aufloesen(node, ip)) return 11001;
    uint64_t a = w_alloc(w, 48 + 16 + 128, 1); if (!a) return 8;
    uint8_t* b = (uint8_t*)a; if (!typ) typ = 1; if (!proto) proto = typ == 1 ? 6 : 17;
    memset(b, 0, 48 + 16 + 128);
    *(int32_t*)(b + 0) = 0; *(int32_t*)(b + 4) = 2; *(int32_t*)(b + 8) = typ; *(int32_t*)(b + 12) = proto;
    if (w->pe32) { *(uint32_t*)(b + 16) = 16; *(uint32_t*)(b + 24) = (uint32_t)(a + 48); }   /* addrlen@16, canon@20, addr@24, next@28 */
    else { *(uint64_t*)(b + 16) = 16; *(uint64_t*)(b + 32) = a + 48; }
    uint8_t* sa = b + 48; *(uint16_t*)sa = 2; sa[2] = (uint8_t)(port >> 8); sa[3] = (uint8_t)port; memcpy(sa + 4, ip, 4);
    if ((flags & 2) && node[0]) {   /* AI_CANONNAME */
        int l = (int)strlen(node); if (l > 60) l = 60;
        if (wide) { w_a2w(node, l, (uint16_t*)(b + 64), 62); ((uint16_t*)(b + 64))[l] = 0; } else { memcpy(b + 64, node, (size_t)l); b[64 + l] = 0; }
        if (w->pe32) *(uint32_t*)(b + 20) = (uint32_t)(a + 64); else *(uint64_t*)(b + 24) = a + 64;
    }
    if (w->pe32) *(uint32_t*)P4 = (uint32_t)a; else *(uint64_t*)P4 = a;
    return 0;
}
static uint64_t f_getaddrinfo(struct w_proz* w, struct interrupt_frame* f) { uint64_t r = gai_core(w, f, 0); if (r) w_fehler(w, (uint32_t)r); return r; }
static uint64_t f_GetAddrInfoW(struct w_proz* w, struct interrupt_frame* f) { uint64_t r = gai_core(w, f, 1); if (r) w_fehler(w, (uint32_t)r); return r; }
static uint64_t f_freeaddrinfo(struct w_proz* w, struct interrupt_frame* f) { if (P1) w_frei(w, P1); return 0; }
static uint64_t f_getnameinfo(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 11001; }

const struct w_api w_api_sock[] = {
    A(WSAStartup), A(WSACleanup), A(WSAGetLastError), A(WSASetLastError), A(socket), A(WSASocketW), AL(WSASocketA, f_WSASocketW), A(closesocket), A(shutdown),
    A(bind), A(connect), A(listen), A(accept), A(send), A(sendto), A(recv), A(recvfrom), A(WSASend), A(WSARecv),
    A(ioctlsocket), A(WSAIoctl), A(setsockopt), A(getsockopt), A(getsockname), A(getpeername), A(gethostname),
    A(GetHostNameW), A(select), A(__WSAFDIsSet), A(WSAPoll), AL(ntohs, f_htons), A(htons), AL(ntohl, f_htonl), A(htonl),
    A(inet_addr), A(inet_ntoa), A(inet_pton), A(inet_ntop), A(gethostbyname), A(getaddrinfo), A(GetAddrInfoW), A(freeaddrinfo), AL(FreeAddrInfoW, f_freeaddrinfo), A(getnameinfo),
    A(WSAEventSelect), A(WSAEnumNetworkEvents), A(WSACloseEvent),
    A(ConnectEx), A(DisconnectEx), A(WSARecvMsg), A(TransmitFile), A(WSAGetOverlappedResult), AL(WSAEnumProtocolsW, f_wsa_keine_liste), AL(WSAEnumProtocolsA, f_wsa_keine_liste),
};
const int w_api_sock_n = (int)(sizeof w_api_sock / sizeof w_api_sock[0]);
