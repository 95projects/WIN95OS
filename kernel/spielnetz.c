/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "spielnetz.h"
#include "tcp.h"
#include "netdev.h"
#include "ip.h"

static int g_task = -1;            /* Besitzer, -1 = frei */
static int g_port;
static int g_verwaist;             /* Besitzer beendet: spielnetz_tick() raeumt auf */
static tcp_handle g_h[SPN_PLAETZE] = { -1, -1, -1 };

static void alles_zu(void) {
    for (int i = 0; i < SPN_PLAETZE; i++) { if (g_h[i] >= 0) tcp_verwerfen(g_h[i]); g_h[i] = -1; }
    if (g_port && tcp_horch_port() == g_port) tcp_horchen_beenden();   /* nur den eigenen Listener schliessen */
    g_task = -1; g_port = 0; g_verwaist = 0;
}

void spielnetz_task_ende(int task) { if (task == g_task) g_verwaist = 1; }
void spielnetz_tick(void) { if (g_verwaist) alles_zu(); }

int spielnetz_aufruf(int task, int op, int a, void* b, int c) {
    spielnetz_tick();
    if (op == SPN_EIGENE_IP) {
        const struct ip_konfig* k = ip_konfig_get();
        const uint8_t* ip = k->ip;
        if (!netdev_default() || !(ip[0] | ip[1] | ip[2] | ip[3])) return -3;
        for (int i = 0; i < 4; i++) ((uint8_t*)b)[i] = ip[i];
        return 0;
    }
    if (op == SPN_OEFFNEN) {
        struct netdev* dev = netdev_default();
        if (g_task >= 0 && g_task != task) return -4;
        if (g_task == task) alles_zu();
        if (a < 1024 || a > 65535) return -1;
        if (!dev) return -3;
        if (tcp_horch_port()) return -2;
        g_task = task; g_port = a;
        tcp_listen(dev, (uint16_t)a);
        return 0;
    }
    if (task != g_task) return -1;
    if (op == SPN_ENDE) { alles_zu(); return 0; }
    if (op == SPN_ANNEHMEN) {
        if (tcp_horch_port() != g_port) return -2;
        if (!tcp_eingehend_bereit()) return -1;
        tcp_handle h = tcp_annehmen(2);
        if (h < 0) return -1;
        for (int i = 0; i < SPN_PLAETZE; i++) if (g_h[i] < 0) { g_h[i] = h; return i; }
        tcp_verwerfen(h);                              /* alles besetzt */
        return -1;
    }
    if (a < 0 || a >= SPN_PLAETZE || g_h[a] < 0) return -1;
    if (op == SPN_TRENNEN) { tcp_verwerfen(g_h[a]); g_h[a] = -1; return 0; }
    if (op == SPN_SENDEN) {
        int frei = tcp_sendeplatz(g_h[a]);
        if (frei < 0) return -1;
        if (c > frei) c = frei;
        return c ? tcp_senden(g_h[a], b, (uint16_t)c, 10) : 0;
    }
    if (op == SPN_LESEN) return tcp_lesen(g_h[a], b, (uint16_t)c);
    return -1;
}
