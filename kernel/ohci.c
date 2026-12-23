/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ohci.h"
#include "pci.h"
#include "dma.h"
#include "vmm.h"
#include "timer.h"
#include "serial.h"
#include "string.h"

/*
 * OHCI-Treiber, siehe ohci.h. Aufbau nach der OpenHCI-Spezifikation 1.0a.
 *
 * Verfahren: je Controller EINE dauerhafte Endpoint Descriptor (ED) in der Control-Liste und EINE in der
 * Bulk-Liste, die pro Transfer umkonfiguriert werden (zwischen Transfers mit Skip-Bit stillgelegt).
 * Daten-Toggle in Software (explizit je Transfer Descriptor). Interrupt-Endpunkte haben je eine feste ED
 * in einer Kette, auf die alle 32 Eintraege der HCCA-Tabelle zeigen (jeder Frame).
 * Kein Interrupt-Betrieb: der Controller wird per Abfrage bedient.
 */

#define OHCI_MAX_CTRL 4
#define OHCI_MAX_INT  8
#define TD_POOL       20

/* Register (Byte-Offsets) */
#define R_REVISION   0x00
#define R_CONTROL    0x04
#define R_CMDSTATUS  0x08
#define R_INTSTATUS  0x0C
#define R_INTENABLE  0x10
#define R_INTDISABLE 0x14
#define R_HCCA       0x18
#define R_CTRLHEAD   0x20
#define R_CTRLCUR    0x24
#define R_BULKHEAD   0x28
#define R_BULKCUR    0x2C
#define R_FMINTERVAL 0x34
#define R_PERSTART   0x40
#define R_LSTHRESH   0x44
#define R_RHDESCA    0x48
#define R_RHSTATUS   0x50
#define R_RHPORT     0x54

#define C_CBSR3   3u
#define C_PLE     (1u << 2)
#define C_CLE     (1u << 4)
#define C_BLE     (1u << 5)
#define C_HCFS(x) ((uint32_t)(x) << 6)
#define C_IR      (1u << 8)
#define CS_HCR    (1u << 0)
#define CS_CLF    (1u << 1)
#define CS_BLF    (1u << 2)
#define CS_OCR    (1u << 3)
#define IS_WDH    (1u << 1)

#define P_CCS  (1u << 0)
#define P_PES  (1u << 1)
#define P_PRS  (1u << 4)
#define P_PPS  (1u << 8)
#define P_LSDA (1u << 9)
#define P_CSC  (1u << 16)
#define P_PRSC (1u << 20)
#define P_CHG  0x001F0000u

struct ed { volatile uint32_t flags, tail, head, next; } __attribute__((aligned(16)));
struct td { volatile uint32_t flags, cbp, next, be; } __attribute__((aligned(16)));

#define ED_K     (1u << 14)
#define ED_S     (1u << 13)
#define TD_CC(f) (((f) >> 28) & 0xF)
#define TD_NEU   (0xFu << 28)
#define DP_SETUP 0u
#define DP_OUT   1u
#define DP_IN    2u

struct o_int {
    int used;
    uint8_t adresse, ep, dt, low, dummy;   /* dummy: Index des Platzhalter-TD (0/1) */
    uint16_t mps;
    struct ed* ed;
    struct td* td[2];
    uint8_t* puffer;
};

struct iso_td { volatile uint32_t flags, bp0, next, be; volatile uint16_t psw[8]; } __attribute__((aligned(32)));
#define ISO_TDS 24
#define ISO_PUFFER_GR 2048u
#define C_IE (1u << 3)
struct o_iso {
    int used;
    uint8_t adresse, ep;
    uint16_t mps;
    uint8_t pro_td;                  /* Pakete je TD (hoechstens 8, durch 2 KB Puffer begrenzt) */
    struct ed* ed;
    struct iso_td* tds;              /* ISO_TDS Stueck */
    uint8_t* puffer;                 /* ISO_TDS * 2 KB */
    uint8_t belegt[ISO_TDS];
    int dummy;                       /* Index des Platzhalter-TD (ED.tail) */
    int fifo[ISO_TDS]; int fifo_kopf, fifo_n;
    int ausstehend;                  /* eingereihte Pakete */
    uint8_t anzahl[ISO_TDS];
    uint32_t frame;                  /* naechster Startframe */
};

struct o_rx {
    int used, armed;
    uint8_t adresse, ep, dummy;
    uint32_t laenge, phys;
    struct ed* ed;
    struct td* td[2];
};
#define OHCI_MAX_RX 4

struct ohci_ctrl {
    struct o_rx rxs[OHCI_MAX_RX];
    struct o_iso iso;
    int used;
    struct pci_device* pci;
    volatile uint8_t* regs;
    int nports;
    uint8_t* hcca;
    struct ed* ced; struct ed* bed;
    struct td* cdummy; struct td* bdummy;
    struct td* tds;
    uint8_t* setup_puf;
    uint8_t* cbuf;           /* 4 KB Zwischenpuffer fuer Control-Daten */
    struct o_int ints[OHCI_MAX_INT];
};

static struct ohci_ctrl ctrls[OHCI_MAX_CTRL];
static int ctrl_anzahl = 0, port_summe = 0;

struct ohci_dev {
    uint8_t used, ctrl, low, mps0;
    uint32_t dt_mask;
    uint16_t bulk_mps_in, bulk_mps_out;
};
static struct ohci_dev devs[128];
static int enum_ctrl = 0;
static uint8_t enum_low = 0;

/* ─── Zeit ─── */
static uint64_t tsc_pro_ms = 0;
static inline uint64_t tsc_lesen(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}
static uint64_t tsc_ms_eichen(void) {
    if (!tsc_pro_ms) {
        uint64_t a = tsc_lesen();
        timer_busy_delay_ms(10);
        uint64_t b = tsc_lesen();
        uint64_t p = (b - a) / 10;
        tsc_pro_ms = (p >= 100000u) ? p : 2000000u;
    }
    return tsc_pro_ms;
}
static void pause_ms(uint32_t ms) { timer_busy_delay_ms(ms); }
static inline void barriere(void) { __asm__ volatile("mfence" ::: "memory"); }

static inline uint32_t rr(struct ohci_ctrl* c, uint32_t off) { return *(volatile uint32_t*)(c->regs + off); }
static inline void rw(struct ohci_ctrl* c, uint32_t off, uint32_t v) { *(volatile uint32_t*)(c->regs + off) = v; }
static inline uint32_t port_r(struct ohci_ctrl* c, int p) { return rr(c, R_RHPORT + 4u * (uint32_t)p); }
static inline void port_w(struct ohci_ctrl* c, int p, uint32_t v) { rw(c, R_RHPORT + 4u * (uint32_t)p, v); }

static uint32_t phys32(const void* p, int* ok) {
    uint64_t ph = dma_phys(p);
    if (ph >= 0x100000000ULL) { if (ok) *ok = 0; return 0; }
    return (uint32_t)ph;
}

static void bar_mappen(uint64_t phys, uint64_t groesse) {
    uint64_t start = phys & ~0xFFFULL;
    uint64_t ende = (phys + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t a = start; a < ende; a += 0x1000ULL)
        vmm_map_page(a, a, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
}

/* ─── Start ─── */
static int ctrl_starten(struct pci_device* pci, struct ohci_ctrl* c) {
    uint64_t bar = pci_bar_mmio_adresse(pci, 0);
    if (!bar || !pci_bar_ist_mmio(pci->bar[0])) return 0;
    bar_mappen(bar, 0x1000);
    pci_bus_mastering_aktivieren(pci);
    c->pci = pci;
    c->regs = (volatile uint8_t*)(uintptr_t)bar;
    if ((rr(c, R_REVISION) & 0xFF) != 0x10) return 0;

    /* Uebernahme von BIOS/SMM */
    if (rr(c, R_CONTROL) & C_IR) {
        rw(c, R_CMDSTATUS, CS_OCR);
        for (int i = 0; i < 100 && (rr(c, R_CONTROL) & C_IR); i++) pause_ms(10);
    }

    uint32_t fi_alt = rr(c, R_FMINTERVAL);
    rw(c, R_INTDISABLE, 0xC000007Fu);
    rw(c, R_CMDSTATUS, CS_HCR);
    int ok = 0;
    for (int i = 0; i < 100; i++) { if (!(rr(c, R_CMDSTATUS) & CS_HCR)) { ok = 1; break; } pause_ms(1); }
    if (!ok) { serial_debug_print("[ohci] HC-Reset haengt.\n"); return 0; }

    c->hcca = (uint8_t*)dma_alloc(256, 256);
    c->ced = (struct ed*)dma_alloc(sizeof(struct ed), 16);
    c->bed = (struct ed*)dma_alloc(sizeof(struct ed), 16);
    c->cdummy = (struct td*)dma_alloc(sizeof(struct td), 16);
    c->bdummy = (struct td*)dma_alloc(sizeof(struct td), 16);
    c->tds = (struct td*)dma_alloc(sizeof(struct td) * TD_POOL, 16);
    c->setup_puf = (uint8_t*)dma_alloc(64, 64);
    c->cbuf = (uint8_t*)dma_alloc(4096, 4096);
    if (c->cbuf) memset(c->cbuf, 0, 4096);
    if (!c->cbuf || !c->hcca || !c->ced || !c->bed || !c->cdummy || !c->bdummy || !c->tds || !c->setup_puf) {
        serial_debug_print("[ohci] DMA-Speicher fehlt.\n");
        return 0;
    }
    for (int i = 0; i < OHCI_MAX_INT; i++) {
        struct o_int* e = &c->ints[i];
        e->ed = (struct ed*)dma_alloc(sizeof(struct ed), 16);
        e->td[0] = (struct td*)dma_alloc(sizeof(struct td), 16);
        e->td[1] = (struct td*)dma_alloc(sizeof(struct td), 16);
        e->puffer = (uint8_t*)dma_alloc(64, 64);
        if (!e->ed || !e->td[0] || !e->td[1] || !e->puffer) return 0;
        memset(e->ed, 0, sizeof(struct ed)); memset(e->td[0], 0, sizeof(struct td));
        memset(e->td[1], 0, sizeof(struct td)); memset(e->puffer, 0, 64);
    }
    memset(c->hcca, 0, 256);
    memset(c->ced, 0, sizeof(struct ed)); memset(c->bed, 0, sizeof(struct ed));
    memset(c->cdummy, 0, sizeof(struct td)); memset(c->bdummy, 0, sizeof(struct td));
    memset(c->tds, 0, sizeof(struct td) * TD_POOL);

    int pok = 1;
    c->ced->flags = ED_K; c->ced->tail = c->ced->head = phys32(c->cdummy, &pok); c->ced->next = 0;
    c->bed->flags = ED_K; c->bed->tail = c->bed->head = phys32(c->bdummy, &pok); c->bed->next = 0;
    if (!pok || !phys32(c->hcca, 0)) { serial_debug_print("[ohci] DMA-Speicher liegt ueber 4 GB.\n"); return 0; }

    rw(c, R_HCCA, phys32(c->hcca, 0));
    rw(c, R_CTRLHEAD, phys32(c->ced, 0));
    rw(c, R_CTRLCUR, 0);
    rw(c, R_BULKHEAD, phys32(c->bed, 0));
    rw(c, R_BULKCUR, 0);
    uint32_t fi = 0x2EDF;
    uint32_t fsmps = ((fi - 210u) * 6u) / 7u;
    rw(c, R_FMINTERVAL, ((~fi_alt & 0x80000000u)) | (fsmps << 16) | fi);
    rw(c, R_PERSTART, (fi * 9u) / 10u);
    rw(c, R_LSTHRESH, 0x628);
    barriere();
    rw(c, R_CONTROL, C_CBSR3 | C_PLE | C_CLE | C_BLE | C_HCFS(2));
    pause_ms(5);

    uint32_t a = rr(c, R_RHDESCA);
    c->nports = (int)(a & 0xFF);
    if (c->nports <= 0 || c->nports > 15) return 0;
    rw(c, R_RHSTATUS, 1u << 16);   /* SetGlobalPower */
    for (int p = 0; p < c->nports; p++) port_w(c, p, P_PPS);
    uint32_t pot = (a >> 24) * 2u;
    pause_ms(pot < 20 ? 20 : (pot > 100 ? 100 : pot));
    return 1;
}

int ohci_init(void) {
    ctrl_anzahl = 0; port_summe = 0;
    memset(devs, 0, sizeof(devs));
    int idx = 0;
    struct pci_device* d;
    while (ctrl_anzahl < OHCI_MAX_CTRL && (d = pci_finde_klasse(0x0C, 0x03, idx)) != 0) {
        idx = pci_geraet_index(d) + 1;
        if (d->prog_if != 0x10) continue;
        struct ohci_ctrl* c = &ctrls[ctrl_anzahl];
        memset(c, 0, sizeof(*c));
        pci_beanspruchen(d);
        if (ctrl_starten(d, c)) {
            c->used = 1;
            ctrl_anzahl++;
            port_summe += c->nports;
            serial_debug_print("[ohci] Controller gestartet.\n");
        } else {
            serial_debug_print("[ohci] Controller konnte nicht gestartet werden.\n");
        }
    }
    return ctrl_anzahl;
}

int ohci_controller_anzahl(void) { return ctrl_anzahl; }

/* ─── Ports ─── */
static struct ohci_ctrl* port_ctrl(int port, int* lokal) {
    for (int i = 0; i < ctrl_anzahl; i++) {
        if (port < ctrls[i].nports) { if (lokal) *lokal = port; return &ctrls[i]; }
        port -= ctrls[i].nports;
    }
    return 0;
}
static int ohci_port_anzahl(void) { return port_summe; }
static int ohci_port_verbunden(int port) {
    int l; struct ohci_ctrl* c = port_ctrl(port, &l);
    return c ? (port_r(c, l) & P_CCS) != 0 : 0;
}
static int ohci_port_lowspeed(int port) {
    int l; struct ohci_ctrl* c = port_ctrl(port, &l);
    return c ? (port_r(c, l) & P_LSDA) != 0 : 0;
}
static int ohci_port_highspeed(int port) { (void)port; return 0; }

static void ohci_port_reset(int port) {
    int l; struct ohci_ctrl* c = port_ctrl(port, &l);
    if (!c) return;
    enum_ctrl = (int)(c - ctrls);
    uint32_t v = port_r(c, l);
    enum_low = (v & P_LSDA) ? 1 : 0;
    if (!(v & P_CCS)) return;
    port_w(c, l, P_PRS);
    for (int i = 0; i < 100; i++) { if (port_r(c, l) & P_PRSC) break; pause_ms(1); }
    port_w(c, l, P_PRSC | P_CSC);
    pause_ms(20);
    if (!(port_r(c, l) & P_PES)) port_w(c, l, P_PES);
    pause_ms(10);
    enum_low = (port_r(c, l) & P_LSDA) ? 1 : 0;
}

/* ─── Transfer-Kern ─── */
struct stufe { uint8_t dp, dt; uint32_t phys, len; };

static void td_fuellen(struct td* t, const struct stufe* s, uint32_t next_phys) {
    t->cbp = s->len ? s->phys : 0;
    t->next = next_phys;
    t->be = s->len ? s->phys + s->len - 1 : 0;
    barriere();
    t->flags = TD_NEU | (7u << 21) | ((uint32_t)s->dp << 19) | ((2u | (s->dt ? 1u : 0u)) << 24) |
               ((s->dp == DP_IN) ? (1u << 18) : 0);
}

/* ed: die zu benutzende dauerhafte ED (Control oder Bulk), dummy: deren Platzhalter-TD.
 * Rueckgabe: 0 ok, -1 Fehler, -2 Zeitlimit. */
static int kette_ausfuehren(struct ohci_ctrl* c, struct ed* ed, struct td* dummy, uint8_t addr, uint8_t ep,
                            uint8_t low, uint16_t mps, int control, const struct stufe* st, int n,
                            uint32_t timeout_ms, uint32_t* uebertragen, int kurz_ende) {
    if (n <= 0 || n > TD_POOL) return -1;
    int ok = 1;
    uint32_t dummy_p = phys32(dummy, &ok);
    uint32_t tp[TD_POOL];
    for (int i = 0; i < n; i++) tp[i] = phys32(&c->tds[i], &ok);
    if (!ok) return -1;

    for (int i = 0; i < n; i++) td_fuellen(&c->tds[i], &st[i], i + 1 < n ? tp[i + 1] : dummy_p);
    ed->flags = (uint32_t)addr | ((uint32_t)(ep & 0xF) << 7) | (low ? ED_S : 0) | ((uint32_t)mps << 16) | ED_K;
    ed->tail = dummy_p;
    ed->head = tp[0];
    barriere();
    ed->flags &= ~ED_K;
    barriere();
    rw(c, R_CMDSTATUS, control ? CS_CLF : CS_BLF);

    uint64_t tsc_ms = tsc_ms_eichen();
    uint64_t t0 = tsc_lesen(), limit = tsc_ms * timeout_ms;
    int ergebnis = 0;
    for (;;) {
        int alle = 1, fehler = 0, kurz = 0;
        for (int i = 0; i < n; i++) {
            uint32_t cc = TD_CC(c->tds[i].flags);
            if (cc == 0xF || cc == 0xE) { alle = 0; break; }   /* nicht fertig */
            if (cc != 0) { fehler = 1; break; }
            if (kurz_ende && st[i].dp == DP_IN && st[i].len && c->tds[i].cbp != 0 && i + 1 < n) { kurz = 1; break; }
        }
        if (fehler) { ergebnis = -1; break; }
        if (alle || kurz) break;
        if (tsc_lesen() - t0 > limit) { ergebnis = -2; break; }
    }

    ed->flags |= ED_K;
    barriere();
    pause_ms(2);
    rw(c, R_INTSTATUS, IS_WDH);
    *(volatile uint32_t*)(c->hcca + 0x84) = 0;

    if (uebertragen) {
        uint32_t sum = 0;
        for (int i = 0; i < n; i++) {
            if (!st[i].len || st[i].dp == DP_SETUP) continue;
            uint32_t cc = TD_CC(c->tds[i].flags);
            if (cc != 0) continue;
            uint32_t cbp = c->tds[i].cbp;
            sum += cbp ? (cbp - st[i].phys) : st[i].len;
        }
        *uebertragen = sum;
    }
    return ergebnis;
}

static int control_intern(struct ohci_ctrl* c, uint8_t addr, uint8_t low, uint8_t mps,
                          const uint8_t* setup, void* daten, uint16_t laenge, int richtung_in) {
    int ok = 1;
    memcpy(c->setup_puf, setup, 8);
    struct stufe st[3];
    int n = 0;
    st[n].dp = DP_SETUP; st[n].dt = 0; st[n].phys = phys32(c->setup_puf, &ok); st[n].len = 8; n++;
    if (laenge > 0 && daten) {
        if (laenge > 4096) return -1;
        if (!richtung_in) memcpy(c->cbuf, daten, laenge);
        uint32_t p = phys32(c->cbuf, &ok);
        st[n].dp = richtung_in ? DP_IN : DP_OUT; st[n].dt = 1; st[n].phys = p; st[n].len = laenge; n++;
    }
    st[n].dp = (laenge > 0 && daten && richtung_in) ? DP_OUT : DP_IN; st[n].dt = 1; st[n].phys = 0; st[n].len = 0; n++;
    if (!ok) return -1;
    uint32_t get = 0;
    int r = kette_ausfuehren(c, c->ced, c->cdummy, addr, 0, low, mps, 1, st, n, 500, &get, 0);
    if (r != 0) return -1;
    if (richtung_in && laenge > 0 && daten) memcpy(daten, c->cbuf, laenge < get ? laenge : get);
    return (int)get;
}

static int ohci_control_transfer(uint8_t adresse, uint8_t max_paket, const void* setup_paket,
                                 void* daten, uint16_t laenge, int richtung_in, int lowspeed) {
    (void)lowspeed;
    const uint8_t* su = (const uint8_t*)setup_paket;
    struct ohci_ctrl* c; uint8_t low, mps;
    if (adresse == 0) {
        if (enum_ctrl < 0 || enum_ctrl >= ctrl_anzahl) return -1;
        c = &ctrls[enum_ctrl]; low = enum_low; mps = max_paket ? max_paket : 8;
    } else {
        if (adresse >= 128 || !devs[adresse].used) return -1;
        c = &ctrls[devs[adresse].ctrl]; low = devs[adresse].low; mps = devs[adresse].mps0;
    }
    int r = control_intern(c, adresse, low, mps, su, daten, laenge, richtung_in);
    if (r < 0) return r;
    if (adresse == 0 && su[0] == 0x00 && su[1] == 0x05 && su[2] != 0 && su[2] < 128) {
        struct ohci_dev* d = &devs[su[2]];
        memset(d, 0, sizeof(*d));
        d->used = 1; d->ctrl = (uint8_t)(c - ctrls); d->low = low; d->mps0 = mps;
    }
    if (adresse != 0 && su[0] == 0x02 && su[1] == 0x01 && su[2] == 0 && su[3] == 0) {
        uint8_t ep = su[4];
        devs[adresse].dt_mask &= ~(1u << ((ep & 0xF) + ((ep & 0x80) ? 16 : 0)));
    }
    return r;
}

static int ohci_hub_kind(int hub_slot, int hub_port, int lowspeed, int highspeed, uint32_t route, int tiefe,
                         int root_port, int tt_noetig, int tt_hub_slot, int tt_port, uint8_t neue_adresse) {
    (void)hub_port; (void)route; (void)tiefe; (void)root_port; (void)tt_noetig; (void)tt_hub_slot; (void)tt_port;
    (void)highspeed;
    if (hub_slot <= 0 || hub_slot >= 128 || !devs[hub_slot].used) return -1;
    struct ohci_ctrl* c = &ctrls[devs[hub_slot].ctrl];
    uint8_t low = lowspeed ? 1 : 0;
    uint8_t mps = 8;
    uint8_t setup[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x08, 0x00 };
    uint8_t* puf = c->setup_puf + 16;
    int n = control_intern(c, 0, low, mps, setup, puf, 8, 1);
    if (n < 8) return -1;
    if (puf[7] >= 8 && puf[7] <= 64) mps = puf[7];
    uint8_t sa[8] = { 0x00, 0x05, neue_adresse, 0, 0, 0, 0, 0 };
    if (control_intern(c, 0, low, mps, sa, 0, 0, 0) < 0) return -1;
    struct ohci_dev* d = &devs[neue_adresse];
    memset(d, 0, sizeof(*d));
    d->used = 1; d->ctrl = (uint8_t)(c - ctrls); d->low = low; d->mps0 = mps;
    pause_ms(10);
    return 0;
}

static int ohci_slot_lesen(uint8_t adresse) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return 0;
    return adresse;
}

/* ─── Bulk ─── */
static int ohci_bulk_einrichten(uint8_t adresse, uint8_t ep, uint16_t mps, int richtung_in) {
    (void)ep;
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return 0;
    if (richtung_in) devs[adresse].bulk_mps_in = mps; else devs[adresse].bulk_mps_out = mps;
    return 1;
}

static int ohci_bulk_transfer(uint8_t adresse, uint8_t ep, void* daten, uint32_t laenge, int richtung_in) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return -1;
    struct ohci_dev* d = &devs[adresse];
    struct ohci_ctrl* c = &ctrls[d->ctrl];
    uint16_t mps = richtung_in ? d->bulk_mps_in : d->bulk_mps_out;
    if (!mps) mps = 64;
    if (mps > 64) mps = 64;   /* Full-Speed-Bulk: hoechstens 64 */
    int ok = 1;
    uint32_t p = laenge ? phys32(daten, &ok) : 0;
    if (!ok) return -1;

    struct stufe st[TD_POOL];
    int n = 0;
    uint32_t rest = laenge, off = 0;
    uint32_t bit = 1u << ((ep & 0xF) + (richtung_in ? 16 : 0));
    uint8_t dt = (d->dt_mask & bit) ? 1 : 0;
    if (laenge == 0) {
        st[n].dp = richtung_in ? DP_IN : DP_OUT; st[n].dt = dt; st[n].phys = 0; st[n].len = 0; n++;
    }
    while (rest > 0) {
        uint32_t a = p + off;
        uint32_t chunk = 4096u - (a & 0xFFFu);   /* bis zur Seitengrenze */
        if (chunk > rest) chunk = rest;
        if (n >= TD_POOL) return -1;
        st[n].dp = richtung_in ? DP_IN : DP_OUT;
        st[n].dt = dt;
        st[n].phys = a; st[n].len = chunk; n++;
        uint32_t pakete = (chunk + mps - 1) / mps;
        if (pakete & 1) dt ^= 1;
        rest -= chunk; off += chunk;
    }

    uint32_t get = 0;
    int r = kette_ausfuehren(c, c->bed, c->bdummy, adresse, ep, d->low, mps, 0, st, n,
                             richtung_in ? 1000 : 2000, &get, richtung_in);
    if (r != 0) {
        d->dt_mask &= ~bit;
        return -1;
    }
    uint32_t pakete = laenge == 0 ? 1 : (get + mps - 1) / mps;
    if (get == 0 && laenge) pakete = 1;
    uint8_t dt_neu = (uint8_t)(((d->dt_mask & bit) ? 1 : 0) ^ (pakete & 1));
    if (dt_neu) d->dt_mask |= bit; else d->dt_mask &= ~bit;
    return (int)get;
}

/* ─── Interrupt ─── */
static void int_kette_neu(struct ohci_ctrl* c) {
    struct ed* erste = 0;
    struct ed* letzte = 0;
    for (int i = 0; i < OHCI_MAX_INT; i++) {
        struct o_int* e = &c->ints[i];
        if (!e->used) continue;
        e->ed->next = 0;
        if (!erste) erste = e->ed; else letzte->next = phys32(e->ed, 0);
        letzte = e->ed;
    }
    if (c->iso.used) {   /* Isochron-ED immer ans Ende der Kette */
        c->iso.ed->next = 0;
        if (!erste) erste = c->iso.ed; else letzte->next = phys32(c->iso.ed, 0);
        letzte = c->iso.ed;
    }
    uint32_t ep = erste ? phys32(erste, 0) : 0;
    for (int i = 0; i < 32; i++) ((volatile uint32_t*)c->hcca)[i] = ep;
    barriere();
}

static void int_scharf(struct o_int* e) {
    struct td* t = e->td[e->dummy];          /* bisheriger Platzhalter wird zur echten Anfrage */
    struct td* n = e->td[e->dummy ^ 1];      /* der andere wird neuer Platzhalter */
    uint32_t np = phys32(n, 0);
    n->flags = 0; n->cbp = 0; n->be = 0; n->next = 0;
    struct stufe s = { DP_IN, e->dt, phys32(e->puffer, 0), e->mps > 64 ? 64u : e->mps };
    td_fuellen(t, &s, np);
    barriere();
    e->ed->tail = np;
    barriere();
    e->dummy ^= 1;   /* jetzt ist td[dummy] der Platzhalter, die Anfrage steht in td[dummy^1] */
}

static int ohci_interrupt_einrichten(uint8_t adresse, uint8_t ep, uint16_t mps, uint8_t intervall) {
    (void)intervall;
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return 0;
    struct ohci_dev* dv = &devs[adresse];
    struct ohci_ctrl* c = &ctrls[dv->ctrl];
    struct o_int* e = 0;
    for (int i = 0; i < OHCI_MAX_INT; i++) if (!c->ints[i].used) { e = &c->ints[i]; break; }
    if (!e) return 0;
    e->adresse = adresse; e->ep = (uint8_t)(ep & 0xF); e->mps = mps; e->low = dv->low; e->dt = 0; e->dummy = 0;
    uint32_t t0p = phys32(e->td[0], 0);
    e->ed->flags = (uint32_t)adresse | ((uint32_t)e->ep << 7) | (dv->low ? ED_S : 0) | ((uint32_t)(mps > 64 ? 64 : mps) << 16) | ED_K;
    e->ed->head = t0p; e->ed->tail = t0p; e->ed->next = 0;
    int_scharf(e);
    barriere();
    e->ed->flags &= ~ED_K;
    e->used = 1;
    int_kette_neu(c);
    return 1;
}

static int ohci_interrupt_abholen(uint8_t adresse, uint8_t ep, void* puffer, uint16_t max_laenge) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return -1;
    struct ohci_ctrl* c = &ctrls[devs[adresse].ctrl];
    for (int i = 0; i < OHCI_MAX_INT; i++) {
        struct o_int* e = &c->ints[i];
        if (!e->used || e->adresse != adresse || e->ep != (ep & 0xF)) continue;
        struct td* t = e->td[e->dummy ^ 1];     /* die ausstehende Anfrage */
        uint32_t cc = TD_CC(t->flags);
        if (cc == 0xF || cc == 0xE) return 0;
        if (cc != 0) {                           /* Fehler/Halt: ED entsperren, neu scharf (Toggle neu) */
            e->ed->head = phys32(e->td[e->dummy], 0);   /* leert den Halt */
            e->dt = 0;
            int_scharf(e);
            return 0;
        }
        uint32_t soll = e->mps > 64 ? 64u : e->mps;
        uint32_t cbp = t->cbp;
        uint32_t len = cbp ? (cbp - phys32(e->puffer, 0)) : soll;
        if (len > soll) len = soll;
        if (len > max_laenge) len = max_laenge;
        memcpy(puffer, e->puffer, len);
        e->dt ^= 1;
        int_scharf(e);
        return (int)len;
    }
    return -1;
}


/* ─── Einmaliger, nicht blockierender Bulk-IN-Empfang (usb_net.c) ─── */
static struct o_rx* rx_finden(struct ohci_ctrl* c, uint8_t adresse, uint8_t ep, int anlegen) {
    for (int i = 0; i < OHCI_MAX_RX; i++)
        if (c->rxs[i].used && c->rxs[i].adresse == adresse && c->rxs[i].ep == (ep & 0xF)) return &c->rxs[i];
    if (!anlegen) return 0;
    for (int i = 0; i < OHCI_MAX_RX; i++) {
        struct o_rx* r = &c->rxs[i];
        if (r->used) continue;
        if (!r->ed) {
            r->ed = (struct ed*)dma_alloc(sizeof(struct ed), 16);
            r->td[0] = (struct td*)dma_alloc(sizeof(struct td), 16);
            r->td[1] = (struct td*)dma_alloc(sizeof(struct td), 16);
            if (!r->ed || !r->td[0] || !r->td[1]) { r->ed = 0; return 0; }
        }
        memset(r->ed, 0, sizeof(struct ed)); memset(r->td[0], 0, sizeof(struct td)); memset(r->td[1], 0, sizeof(struct td));
        r->adresse = adresse; r->ep = (uint8_t)(ep & 0xF); r->armed = 0; r->dummy = 0;
        return r;
    }
    return 0;
}

static int ohci_bulk_in_starten(uint8_t adresse, uint8_t ep, void* daten, uint32_t laenge) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used || laenge == 0) return 0;
    struct ohci_dev* d = &devs[adresse];
    struct ohci_ctrl* c = &ctrls[d->ctrl];
    struct o_rx* r = rx_finden(c, adresse, ep, 1);
    if (!r || r->armed) return 0;
    uint16_t mps = d->bulk_mps_in ? d->bulk_mps_in : 64;
    if (mps > 64) mps = 64;
    uint32_t phys = phys32(daten, 0);
    if (!phys) return 0;
    uint32_t a = phys;
    if ((a & 0xFFF) + laenge > 8192) return 0;   /* ein TD: hoechstens zwei Seiten */
    uint32_t bit = 1u << ((ep & 0xF) + 16);
    if (!r->used) {
        uint32_t t0 = phys32(r->td[0], 0);
        r->ed->flags = (uint32_t)adresse | ((uint32_t)(ep & 0xF) << 7) | (d->low ? ED_S : 0) | ((uint32_t)mps << 16) | ED_K;
        r->ed->head = t0; r->ed->tail = t0;
        r->ed->next = c->bed->next;
        barriere();
        c->bed->next = phys32(r->ed, 0);
        barriere();
        r->used = 1;
    }
    struct td* t = r->td[r->dummy];
    struct td* n = r->td[r->dummy ^ 1];
    uint32_t np = phys32(n, 0);
    n->flags = 0; n->cbp = 0; n->be = 0; n->next = 0;
    struct stufe s = { DP_IN, (d->dt_mask & bit) ? 1 : 0, phys, laenge };
    td_fuellen(t, &s, np);
    barriere();
    r->ed->tail = np;
    barriere();
    r->ed->flags &= ~ED_K;
    r->dummy ^= 1;
    r->laenge = laenge; r->phys = phys; r->armed = 1;
    rw(c, R_CMDSTATUS, CS_BLF);
    return 1;
}

static int ohci_bulk_in_ergebnis(uint8_t adresse, uint8_t ep) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return -1;
    struct ohci_dev* d = &devs[adresse];
    struct ohci_ctrl* c = &ctrls[d->ctrl];
    struct o_rx* r = rx_finden(c, adresse, ep, 0);
    if (!r || !r->armed) return -1;
    struct td* t = r->td[r->dummy ^ 1];
    uint32_t cc = TD_CC(t->flags);
    if (cc == 0xF || cc == 0xE) return 0;
    uint32_t bit = 1u << ((ep & 0xF) + 16);
    r->armed = 0;
    if (cc != 0) {
        r->ed->head = phys32(r->td[r->dummy], 0);   /* Halt loeschen */
        d->dt_mask &= ~bit;
        return -1;
    }
    uint32_t get = t->cbp ? (t->cbp - r->phys) : r->laenge;
    if (get > r->laenge) get = r->laenge;
    uint16_t mps = d->bulk_mps_in ? d->bulk_mps_in : 64;
    if (mps > 64) mps = 64;
    uint32_t pakete = get == 0 ? 1 : (get + mps - 1) / mps;
    if (pakete & 1) d->dt_mask ^= bit;
    return get ? (int)get : -2;
}

static void rx_loesen(struct ohci_ctrl* c, uint8_t adresse) {
    int geaendert = 0;
    for (int i = 0; i < OHCI_MAX_RX; i++) {
        struct o_rx* r = &c->rxs[i];
        if (!r->used || r->adresse != adresse) continue;
        r->ed->flags |= ED_K;
        barriere();
        uint32_t rp = phys32(r->ed, 0);
        /* aus der Kette loesen: Vorgaenger = bed oder ein anderer rx-ED */
        struct ed* v = c->bed;
        for (int guard = 0; guard < 16; guard++) {
            if ((v->next & ~0xFu) == rp) { v->next = r->ed->next; break; }
            struct ed* nx = 0;
            for (int k = 0; k < OHCI_MAX_RX; k++)
                if (c->rxs[k].used && (v->next & ~0xFu) == phys32(c->rxs[k].ed, 0)) { nx = c->rxs[k].ed; break; }
            if (!nx) break;
            v = nx;
        }
        r->used = 0; r->armed = 0;
        geaendert = 1;
    }
    if (geaendert) pause_ms(3);
}


/* ─── Isochrone Ausgabe (USB-Audio) ─── */
static int ohci_iso_out_einrichten(uint8_t adresse, uint8_t ep, uint16_t mps, uint8_t binterval) {
    (void)binterval;
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used || mps == 0 || mps > 1023) return 0;
    struct ohci_dev* d = &devs[adresse];
    struct ohci_ctrl* c = &ctrls[d->ctrl];
    struct o_iso* s = &c->iso;
    if (s->used) return 0;
    if (!s->ed) {
        s->ed = (struct ed*)dma_alloc(sizeof(struct ed), 16);
        s->tds = (struct iso_td*)dma_alloc(sizeof(struct iso_td) * ISO_TDS, 32);
        s->puffer = (uint8_t*)dma_alloc(ISO_PUFFER_GR * ISO_TDS, 2048);
        if (!s->ed || !s->tds || !s->puffer) { s->ed = 0; return 0; }
    }
    memset(s->ed, 0, sizeof(struct ed)); memset(s->tds, 0, sizeof(struct iso_td) * ISO_TDS);
    memset(s->belegt, 0, sizeof(s->belegt));
    s->adresse = adresse; s->ep = (uint8_t)(ep & 0xF); s->mps = mps;
    uint32_t pt = ISO_PUFFER_GR / mps;
    s->pro_td = (uint8_t)(pt > 8 ? 8 : (pt < 1 ? 1 : pt));
    s->dummy = 0; s->belegt[0] = 1;
    s->fifo_kopf = 0; s->fifo_n = 0; s->ausstehend = 0; s->frame = 0;
    uint32_t t0 = phys32(&s->tds[0], 0);
    s->ed->flags = (uint32_t)adresse | ((uint32_t)(ep & 0xF) << 7) | (1u << 11) /* D = OUT */ | (1u << 15) /* ISO */
                 | ((uint32_t)mps << 16);
    s->ed->head = t0; s->ed->tail = t0; s->ed->next = 0;
    barriere();
    s->used = 1;
    int_kette_neu(c);
    rw(c, R_CONTROL, rr(c, R_CONTROL) | C_IE);
    return 1;
}

static void iso_aufraeumen(struct o_iso* s) {
    while (s->fifo_n > 0) {
        int i = s->fifo[s->fifo_kopf];
        uint32_t cc = TD_CC(s->tds[i].flags);
        if (cc == 0xF || cc == 0xE) break;
        s->belegt[i] = 0;
        s->ausstehend -= s->anzahl[i];
        s->fifo_kopf = (s->fifo_kopf + 1) % ISO_TDS;
        s->fifo_n--;
    }
}

static int ohci_iso_out_frei(uint8_t adresse, uint8_t ep) {
    (void)ep;
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return 0;
    struct o_iso* s = &ctrls[devs[adresse].ctrl].iso;
    if (!s->used || s->adresse != adresse) return 0;
    iso_aufraeumen(s);
    int frei = 0;
    for (int i = 0; i < ISO_TDS; i++) if (!s->belegt[i]) frei++;
    if (frei > 0) frei--;   /* einer wird als neuer Platzhalter gebraucht */
    return frei * s->pro_td;
}

static int ohci_iso_out_queue(uint8_t adresse, uint8_t ep, const void* daten, const uint16_t* laengen, int n) {
    (void)ep;
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used || n <= 0) return 0;
    struct ohci_ctrl* c = &ctrls[devs[adresse].ctrl];
    struct o_iso* s = &c->iso;
    if (!s->used || s->adresse != adresse) return 0;
    iso_aufraeumen(s);
    uint32_t jetzt = *(volatile uint32_t*)(c->hcca + 0x80) & 0xFFFF;
    if (s->ausstehend == 0) s->frame = (jetzt + 4) & 0xFFFF;
    const uint8_t* src = (const uint8_t*)daten;
    int gesamt = 0;
    while (n > 0) {
        int nf = -1;
        for (int i = 0; i < ISO_TDS; i++) if (!s->belegt[i]) { nf = i; break; }
        if (nf < 0 || s->fifo_n >= ISO_TDS - 1) break;
        int k = n > s->pro_td ? s->pro_td : n;
        struct iso_td* t = &s->tds[s->dummy];
        uint8_t* buf = s->puffer + (size_t)s->dummy * ISO_PUFFER_GR;
        uint32_t off = 0;
        for (int j = 0; j < k; j++) {
            uint32_t l = laengen[gesamt + j];
            if (off + l > ISO_PUFFER_GR) l = ISO_PUFFER_GR - off;
            memcpy(buf + off, src, l);
            src += laengen[gesamt + j];
            t->psw[j] = (uint16_t)(((phys32(buf, 0) & 0xFFF) + off) | 0xE000);
            off += l;
        }
        uint32_t bp = phys32(buf, 0);
        t->bp0 = bp & ~0xFFFu;
        t->be = bp + (off ? off - 1 : 0);
        t->next = phys32(&s->tds[nf], 0);
        barriere();
        t->flags = (s->frame & 0xFFFFu) | (7u << 21) | ((uint32_t)(k - 1) << 24) | (0xFu << 28);
        s->fifo[(s->fifo_kopf + s->fifo_n) % ISO_TDS] = s->dummy;
        s->fifo_n++;
        s->anzahl[s->dummy] = (uint8_t)k;
        s->ausstehend += k;
        s->frame = (s->frame + (uint32_t)k) & 0xFFFF;
        s->dummy = nf; s->belegt[nf] = 1;
        barriere();
        s->ed->tail = phys32(&s->tds[nf], 0);
        barriere();
        gesamt += k; n -= k;
    }
    return gesamt;
}

static void ohci_geraet_entfernen(uint8_t adresse) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return;
    struct ohci_ctrl* c = &ctrls[devs[adresse].ctrl];
    rx_loesen(c, adresse);
    if (c->iso.used && c->iso.adresse == adresse) {
        c->iso.ed->flags |= ED_K;
        c->iso.used = 0;
        int_kette_neu(c);
        pause_ms(3);
    }
    int geaendert = 0;
    for (int i = 0; i < OHCI_MAX_INT; i++) {
        struct o_int* e = &c->ints[i];
        if (!e->used || e->adresse != adresse) continue;
        e->ed->flags |= ED_K;
        e->used = 0;
        geaendert = 1;
    }
    if (geaendert) {
        int_kette_neu(c);
        pause_ms(3);
    }
    memset(&devs[adresse], 0, sizeof(devs[adresse]));
}

const struct usb_hc_ops ohci_ops = {
    .control_transfer = ohci_control_transfer,
    .port_anzahl = ohci_port_anzahl,
    .port_verbunden = ohci_port_verbunden,
    .port_lowspeed = ohci_port_lowspeed,
    .port_highspeed = ohci_port_highspeed,
    .port_reset = ohci_port_reset,
    .interrupt_endpunkt_einrichten = ohci_interrupt_einrichten,
    .interrupt_bericht_abholen = ohci_interrupt_abholen,
    .hub_kind_adressieren = ohci_hub_kind,
    .hc_slot_lesen = ohci_slot_lesen,
    .bulk_endpunkt_einrichten = ohci_bulk_einrichten,
    .bulk_transfer = ohci_bulk_transfer,
    .geraet_entfernen = ohci_geraet_entfernen,
    .bulk_in_starten = ohci_bulk_in_starten,
    .bulk_in_ergebnis = ohci_bulk_in_ergebnis,
    .iso_out_einrichten = ohci_iso_out_einrichten,
    .iso_out_queue = ohci_iso_out_queue,
    .iso_out_frei = ohci_iso_out_frei,
};
