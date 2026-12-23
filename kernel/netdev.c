/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "netdev.h"
#include "task.h"
#include "smp_lock.h"
#include "timer.h"
#include "eth.h"
#include "string.h"
#include "serial.h"

static struct netdev g_karten[NETDEV_MAX_KARTEN];
static int g_anzahl = 0;

static int g_init_gemacht = 0;

void netdev_init(void) {
    /* Nur beim ERSTEN Aufruf zuruecksetzen: USB-Netzwerkkarten melden sich schon waehrend des
     * USB-Starts an, der vor dem Netzwerkstart liegt - ein spaeterer Aufruf darf sie nicht loeschen. */
    if (g_init_gemacht) return;
    g_init_gemacht = 1;
    g_anzahl = 0;
    memset(g_karten, 0, sizeof(g_karten));
}

static int stumm_senden(struct netdev* d, const void* data, uint16_t len) { (void)d; (void)data; (void)len; return 0; }

void netdev_entfernen(struct netdev* dev) {
    if (!dev) return;
    dev->entfernt = 1;
    dev->verbunden = 0;
    dev->send = stumm_senden;
    dev->poll = 0;
    dev->neu_starten = 0;
}

struct netdev* netdev_registrieren(const char* name, const uint8_t mac[6]) {
    netdev_init();
    struct netdev* dev = 0;
    for (int k = 0; k < g_anzahl; k++)            /* abgezogene Karte: Platz wiederverwenden */
        if (g_karten[k].entfernt) { dev = &g_karten[k]; break; }
    if (!dev) {
        if (g_anzahl >= NETDEV_MAX_KARTEN) {
            serial_debug_print("[netdev] Maximale Kartenzahl erreicht, weitere Karte ignoriert.\n");
            return 0;
        }
        dev = &g_karten[g_anzahl++];
    }
    memset(dev, 0, sizeof(*dev));

    int i = 0;
    while (name[i] && i < (int)sizeof(dev->name) - 1) {
        dev->name[i] = name[i];
        i++;
    }
    dev->name[i] = 0;

    for (int j = 0; j < 6; j++) dev->mac[j] = mac[j];
    dev->verbunden = 1;

    serial_debug_print("[netdev] Karte registriert: ");
    serial_debug_print(dev->name);
    serial_debug_print("\n");
    return dev;
}

int netdev_anzahl(void) {
    return g_anzahl;
}

struct netdev* netdev_get(int index) {
    if (index < 0 || index >= g_anzahl) return 0;
    return &g_karten[index];
}

static struct netdev* g_bevorzugt;
void netdev_standard_waehlen(struct netdev* dev) { g_bevorzugt = dev; }

struct netdev* netdev_default(void) {
    if (g_bevorzugt && !g_bevorzugt->entfernt) return g_bevorzugt;
    for (int i = 0; i < g_anzahl; i++)
        if (!g_karten[i].entfernt) return &g_karten[i];
    return 0;
}

static volatile int g_bg_task = -1;
static volatile int g_bg_abbruch = 0;

void netdev_bg_task_setzen(int task_id) { g_bg_task = task_id; if (task_id < 0) g_bg_abbruch = 0; }
void netdev_bg_abbrechen(int an) { g_bg_abbruch = an ? 1 : 0; }
int  netdev_bg_task_belegt(void) { return g_bg_task >= 0; }
int  netdev_ist_bg_task(void) { return g_bg_task >= 0 && task_current_id() == g_bg_task; }
int  netdev_bg_abbruch(void) { return g_bg_abbruch && g_bg_task >= 0 && task_current_id() == g_bg_task; }

static volatile int g_koop[NETDEV_KOOP_MAX];
static int koop_ist_aufrufer(void) { int id = task_current_id(); for (int i = 0; i < NETDEV_KOOP_MAX; i++) if (g_koop[i] == id + 1) return 1; return 0; }
void netdev_koop_anmelden(int task_id) { for (int i = 0; i < NETDEV_KOOP_MAX; i++) if (!g_koop[i]) { g_koop[i] = task_id + 1; return; } }
void netdev_koop_abmelden(int task_id) { for (int i = 0; i < NETDEV_KOOP_MAX; i++) if (g_koop[i] == task_id + 1) g_koop[i] = 0; }

void netdev_bg_schritt(void) {
    timer_lebenszeichen();
    if ((g_bg_task >= 0 && task_current_id() == g_bg_task) || koop_ist_aufrufer()) {
        int lt = kernel_lock_ganz_freigeben();
        task_yield();
        __asm__ volatile("pause");
        kernel_lock_wieder_holen(lt);
    }
}

static volatile int g_poll_tiefe = 0;
int netdev_in_poll(void) { return g_poll_tiefe > 0; }

static uint64_t g_poll_zuletzt = 0, g_poll_pause_max = 0;
#ifdef NETZ_PAUSE_DEBUG
static uintptr_t g_poll_vorher_ra = 0;
#endif
static uint32_t g_poll_pausen_lang = 0;
uint32_t netdev_poll_pause_max_ms(void) { return (uint32_t)(g_poll_pause_max * 10ULL); }
uint32_t netdev_poll_pausen_lang(void) { return g_poll_pausen_lang; }

/* Eine Abholrunde: Pausenmessung, Treiber-poll, TCP-Sendepuffer. ra = Aufrufer (nur Testbau). */
static void poll_runde(uintptr_t ra) {
    (void)ra;
    if (g_poll_tiefe == 0) {   /* Pause seit der letzten Abholrunde (Ticks zu 10 ms) - nur wenn gerade Verkehr laeuft */
        uint64_t jetzt = timer_get_ticks();
        if (g_poll_zuletzt && jetzt > g_poll_zuletzt) {
            uint64_t p = jetzt - g_poll_zuletzt;
            int aktiv = 0;
            for (int i = 0; i < g_anzahl; i++) if (g_karten[i].rx_tick && jetzt - g_karten[i].rx_tick < 200) aktiv = 1;
            if (aktiv) {
#ifdef NETZ_PAUSE_DEBUG
                if (p >= 15) {   /* Testbau: wer hat die Pause beendet / wer kam davor? */
                                        serial_debug_print("[pause] ms="); serial_debug_put_hex((uint32_t)(p * 10), 8);
                    serial_debug_print(" vorher="); serial_debug_put_hex((uint32_t)g_poll_vorher_ra, 8);
                    serial_debug_print(" jetzt="); serial_debug_put_hex((uint32_t)ra, 8);
                    serial_debug_print(" task="); serial_debug_put_hex((uint32_t)task_current_id(), 2);
                    serial_debug_print("\n");
                }
#endif
                if (p > g_poll_pause_max) g_poll_pause_max = p;
                if (p >= 10) g_poll_pausen_lang++;
            }
        }
        g_poll_zuletzt = jetzt;
#ifdef NETZ_PAUSE_DEBUG
        g_poll_vorher_ra = ra;
#endif
    }
    g_poll_tiefe++;
    for (int i = 0; i < g_anzahl; i++) {
        if (g_karten[i].poll) g_karten[i].poll(&g_karten[i]);
    }
    { extern void tcp_bedienen(void); tcp_bedienen(); }   /* Sendepuffer: Versand und Wiederholungen im Hintergrund (tcp.c) */
    g_poll_tiefe--;
}

void netdev_poll_alle(void) {
    poll_runde((uintptr_t)__builtin_return_address(0));
    /* Kartenneustarts, die mitten in einer Empfangsschleife angefordert wurden (die Schleife hielt Zeiger auf den
     * Empfangsring): erst hier, ausserhalb jeder Schleife. */
    if (g_poll_tiefe == 0) {
        for (int i = 0; i < g_anzahl; i++) {
            if (g_karten[i].neustart_offen) { g_karten[i].neustart_offen = 0; eth_karte_neu_starten(&g_karten[i]); }
        }
    }
    if ((g_bg_task >= 0 && task_current_id() == g_bg_task) || koop_ist_aufrufer()) netdev_bg_schritt();
}

/* Zwischendurch abholen (Nov 2026): lange Arbeit in der Hauptschleife (Skripte nach dem Laden, Neuaufbau einer grossen
 * Seite) ruft das hier aus ihren Schleifen auf. Holt hoechstens alle 10 ms die Empfangsringe der Karten leer und bedient
 * die TCP-Sendepuffer - ohne die Sperre abzugeben, ohne Kartenneustart und ohne Hintergrundschritt; aus einer laufenden
 * Abholrunde heraus (Treiber-Empfangsschleife) passiert nichts. Vorher lief der Ring bei 1 s Rechenzeit ueber (Steam). */
static uint32_t g_zwischen_runden = 0;
uint32_t netdev_zwischen_runden(void) { return g_zwischen_runden; }
void netdev_poll_zwischendurch(void) {
    if (g_poll_tiefe || !g_anzahl) return;
    if (g_kernel_lock_besitzer != smp_eigener_kern_index()) return;   /* nur unter der Kernel-Sperre (wie die Hauptschleife) */
    uint64_t jetzt = timer_get_ticks();
    if (jetzt == g_poll_zuletzt) return;   /* Takt 10 ms */
    poll_runde((uintptr_t)__builtin_return_address(0));
    g_zwischen_runden++;
}

void netdev_empfangen(struct netdev* dev, const uint8_t* data, uint16_t len) {
    /* Reine Weiterreichung an die Ethernet-Schicht — netdev.c selbst
     * bleibt protokollfrei, siehe Kommentar in netdev.h. */
    dev->rx_rahmen++;
    dev->rx_bytes += len;
    dev->rx_tick = timer_get_ticks();
    eth_empfangen(dev, data, len);
}
