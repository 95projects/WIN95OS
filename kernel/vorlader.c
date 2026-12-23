/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "vorlader.h"
#include "netdev.h"
#include "task.h"
#include "smp_lock.h"
#include "heap.h"
#include "string.h"
#include "timer.h"
#include "serial.h"

#define VL_MAX 96
#define VL_URL 600
#define VL_KOPF 700
enum { VL_FREI = 0, VL_WARTET, VL_LAEDT, VL_FERTIG, VL_FEHLT };

struct vl_eintrag {
    int zustand; uint32_t host; int status;
    char url[VL_URL]; char endurl[VL_URL]; char kopf[VL_KOPF];
    uint8_t* d; uint32_t len;
};
static struct vl_eintrag g_e[VL_MAX];
static volatile int g_stop = 0;          /* 1 = alles abbrechen (Seitenwechsel) */
static volatile int g_arbeiter = 0;      /* laufende Hilfs-Tasks */
static uint32_t g_bytes = 0;             /* belegter Zwischenspeicher */
static int g_n_treffer, g_n_geladen, g_n_fehl, g_n_parallel_max;

static int heap_gross(void) { return heap_total_bytes() >= (128ull << 20); }
static uint32_t cache_max(void) { uint64_t h = heap_total_bytes(); return h >= (512ull << 20) ? (48u << 20) : h >= (256ull << 20) ? (24u << 20) : h >= (128ull << 20) ? (12u << 20) : (4u << 20); }
static uint32_t einzel_max(void) { uint64_t h = heap_total_bytes(); return h >= (512ull << 20) ? (2u << 20) : heap_gross() ? (1u << 20) : (512u << 10); }   /* groessere Dateien laedt der Browser wie bisher selbst */
/* Der Kernel-Heap ist 16 bis 512 MB gross (kernel.c) */
static int parallel_max(void) { return heap_total_bytes() >= (256ull << 20) ? VORLADER_PARALLEL : heap_gross() ? 8 : 4; }

static void warten_kurz(void) {
    timer_lebenszeichen();
    int lt = kernel_lock_ganz_freigeben();
    task_yield();
    __asm__ volatile("pause");
    kernel_lock_wieder_holen(lt);
}

/* Schema+Name als Kennzahl */
static uint32_t host_kennzahl(const char* u) {
    uint32_t h = 2166136261u; int sl = 0;
    for (; *u; u++) { if (*u == '/' && ++sl == 3) break; if (*u == '?' || *u == '#') break; char c = *u; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); h = (h ^ (uint8_t)c) * 16777619u; }
    return h ? h : 1;
}
static int ist_http(const char* u) {
    return (u[0]=='h'||u[0]=='H') && (u[1]=='t'||u[1]=='T') && (u[2]=='t'||u[2]=='T') && (u[3]=='p'||u[3]=='P') &&
           (u[4]==':' || ((u[4]=='s'||u[4]=='S') && u[5]==':')) ;
}

static void eintrag_leeren(struct vl_eintrag* e) {
    if (e->d) { g_bytes -= e->len; kfree(e->d); }
    memset(e, 0, sizeof *e);
}

/* Naechster ladbarer Eintrag: 0 = nichts mehr wartet, -1 = es wartet etwas, aber alle Server sind ausgelastet */
static int naechster(struct vl_eintrag** out) {
    int wartet = 0;
    for (int i = 0; i < VL_MAX; i++) {
        struct vl_eintrag* e = &g_e[i];
        if (e->zustand != VL_WARTET) continue;
        wartet = 1;
        int aktiv = 0, fertig = 0;
        for (int k = 0; k < VL_MAX; k++) {
            if (g_e[k].host != e->host) continue;
            if (g_e[k].zustand == VL_LAEDT) aktiv++;
            else if (g_e[k].zustand == VL_FERTIG || g_e[k].zustand == VL_FEHLT) fertig++;
        }
        if (aktiv >= VORLADER_PRO_HOST) continue;
        if (!fertig && aktiv > 0) continue;     /* erster Zugriff auf den Server geht allein */
        *out = e; return 1;
    }
    return wartet ? -1 : 0;
}

static void vl_task(void) {
    kernel_lock();
    int tid = task_current_id();
    netdev_koop_anmelden(tid);
    struct netdev* dev = netdev_default();
    uint32_t tmpgr = einzel_max();
    uint8_t* tmp = 0;
    if (dev && http_ctx_anmelden(&g_stop) == 0) {
        tmp = (uint8_t*)kmalloc(tmpgr);
        if (tmp) {
            int aktiv_ist = 0;
            for (;;) {
                if (g_stop) break;
                struct vl_eintrag* e = 0;
                int r = naechster(&e);
                if (r == 0) break;
                if (r < 0) { warten_kurz(); continue; }
                e->zustand = VL_LAEDT;
                { int a = 0; for (int k = 0; k < VL_MAX; k++) if (g_e[k].zustand == VL_LAEDT) a++; if (a > g_n_parallel_max) g_n_parallel_max = a; }
                (void)aktiv_ist;
                struct http_antwort ant; memset(&ant, 0, sizeof ant);
                int ok = http_get(dev, e->url, tmp, tmpgr, &ant);
                if (g_stop) { e->zustand = VL_FEHLT; break; }
                if (ok && !ant.body_abgeschnitten && g_bytes + ant.body_len <= cache_max()) {
                    uint8_t* d = (uint8_t*)kmalloc(ant.body_len ? ant.body_len : 1);
                    if (d) {
                        if (ant.body_len) memcpy(d, tmp, ant.body_len);
                        e->d = d; e->len = ant.body_len; g_bytes += ant.body_len; e->status = ant.status_code;
                        const char* fu = http_letzte_url(); int q = 0; while (fu[q] && q < VL_URL - 1) { e->endurl[q] = fu[q]; q++; } e->endurl[q] = 0;
                        http_antwort_kopf(e->kopf, VL_KOPF);
                        e->zustand = VL_FERTIG; g_n_geladen++;
                        continue;
                    }
                }
                serial_debug_print("[vorlader] Abruf fehlgeschlagen: "); serial_debug_print(e->url); serial_debug_print(ok ? " (Antwort unvollstaendig oder Speicher voll)\n" : " (Verbindungsfehler)\n");
                e->zustand = VL_FEHLT; g_n_fehl++;
            }
            kfree(tmp);
        }
        http_ctx_abmelden();
    }
    netdev_koop_abmelden(tid);
    g_arbeiter--;
    kernel_unlock();
    task_exit();
}

static void arbeiter_starten(void) {
    int wartend = 0;
    for (int i = 0; i < VL_MAX; i++) if (g_e[i].zustand == VL_WARTET) wartend++;
    while (g_arbeiter < parallel_max() && g_arbeiter < wartend) {
        g_arbeiter++;
        if (task_create_kernel("vorlader", vl_task) < 0) { g_arbeiter--; break; }
    }
}

int vorlader_hinzu(const char* url) {
    if (!url || !ist_http(url) || strlen(url) >= VL_URL) return 0;
    if (g_stop) {
        if (g_arbeiter) return 0;
        for (int i = 0; i < VL_MAX; i++) eintrag_leeren(&g_e[i]);
        g_bytes = 0; g_stop = 0;
    }
    int frei = -1;
    for (int i = 0; i < VL_MAX; i++) {
        if (g_e[i].zustand == VL_FREI) { if (frei < 0) frei = i; }
        else if (!strcmp(g_e[i].url, url)) return 0;
    }
    if (frei < 0 || !netdev_default()) return 0;
    struct vl_eintrag* e = &g_e[frei];
    memset(e, 0, sizeof *e);
    strcpy(e->url, url); e->host = host_kennzahl(url); e->zustand = VL_WARTET;
    arbeiter_starten();
    return 1;
}

int vorlader_holen(const char* url, uint8_t* puffer, uint32_t cap, struct http_antwort* ant) {
    struct vl_eintrag* e = 0;
    if (g_stop) return 0;
    for (int i = 0; i < VL_MAX; i++) if (g_e[i].zustand != VL_FREI && !strcmp(g_e[i].url, url)) { e = &g_e[i]; break; }
    if (!e) return 0;
    uint64_t start = timer_get_ticks();
    while (e->zustand == VL_WARTET || e->zustand == VL_LAEDT) {
        if (e->zustand == VL_WARTET && g_arbeiter == 0) { e->zustand = VL_FEHLT; return 0; }
        if (netdev_bg_abbruch() || g_stop || timer_get_ticks() - start > 3500) return 0;
        warten_kurz();
    }
    if (e->zustand != VL_FERTIG || !e->d || e->len > cap) return 0;
    if (e->len) memcpy(puffer, e->d, e->len);
    ant->status_code = e->status; ant->body_len = e->len; ant->body_abgeschnitten = 0;
    http_synth_setzen(e->endurl, e->kopf);
    g_n_treffer++;
    return 1;
}

void vorlader_abbrechen(void) {
    int leer = 1;
    for (int i = 0; i < VL_MAX; i++) if (g_e[i].zustand != VL_FREI) { leer = 0; break; }
    if (leer && !g_arbeiter) return;
    g_stop = 1;
    uint64_t start = timer_get_ticks();
    while (g_arbeiter > 0 && timer_get_ticks() - start < 500) warten_kurz();
    if (g_arbeiter > 0) return;               /* Hilfs-Tasks noch nicht beendet: g_stop bleibt, vorlader_hinzu() raeumt spaeter */
    for (int i = 0; i < VL_MAX; i++) eintrag_leeren(&g_e[i]);
    g_bytes = 0; g_stop = 0;
}

void vorlader_statistik(int* treffer, int* geladen, int* fehl, int* parallel_max_o, uint32_t* bytes) {
    if (treffer) *treffer = g_n_treffer; if (geladen) *geladen = g_n_geladen; if (fehl) *fehl = g_n_fehl;
    if (parallel_max_o) *parallel_max_o = g_n_parallel_max; if (bytes) *bytes = g_bytes;
}
