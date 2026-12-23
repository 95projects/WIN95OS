/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ehci.h"
#include "pci.h"
#include "dma.h"
#include "vmm.h"
#include "timer.h"
#include "serial.h"
#include "string.h"

/*
 * EHCI-Treiber, siehe ehci.h. Aufbau nach der Intel-EHCI-Spezifikation 1.0.
 *
 * Verfahren: Jeder Transfer baut eine kleine qTD-Kette, haengt eine TEMPORAERE Queue Head in die
 * Asynchrone Liste, wartet per Zeitstempelzaehler auf das Ende und nimmt die Queue Head wieder heraus
 * (Async-Advance-Doorbell). Der Daten-Toggle wird in Software gefuehrt (DTC=1, DT-Bit in jeder qTD).
 * Interrupt-Endpunkte haben je eine dauerhafte Queue Head in der Periodischen Liste (jeder Frame).
 */

#define EHCI_MAX_CTRL   4
#define EHCI_MAX_INT    8

/* Operational-Register (Offsets ab op-Basis) */
#define OP_USBCMD       0x00
#define OP_USBSTS       0x04
#define OP_USBINTR      0x08
#define OP_PERIODICBASE 0x14
#define OP_ASYNCLIST    0x18
#define OP_CONFIGFLAG   0x40
#define OP_PORTSC       0x44

#define CMD_RS     (1u << 0)
#define CMD_HCRESET (1u << 1)
#define CMD_PSE    (1u << 4)
#define CMD_ASE    (1u << 5)
#define CMD_IAAD   (1u << 6)
#define STS_IAA    (1u << 5)
#define STS_HALTED (1u << 12)
#define STS_PS     (1u << 14)
#define STS_AS     (1u << 15)

#define PORT_CCS   (1u << 0)
#define PORT_CSC   (1u << 1)
#define PORT_PED   (1u << 2)
#define PORT_PEDC  (1u << 3)
#define PORT_OCC   (1u << 5)
#define PORT_PR    (1u << 8)
#define PORT_LS_SHIFT 10
#define PORT_PP    (1u << 12)
#define PORT_PO    (1u << 13)
#define PORT_WC_MASK (PORT_CSC | PORT_PEDC | PORT_OCC)

/* qTD */
#define QTD_T        1u
#define TOK_ACTIVE   0x80u
#define TOK_HALTED   0x40u
#define TOK_ERRMASK  0x78u   /* DBE, Babble, Xact, Missed */
#define TOK_PID_OUT  0u
#define TOK_PID_IN   1u
#define TOK_PID_SETUP 2u
#define TOK_CERR3    (3u << 10)
#define TOK_DT       (1u << 31)

struct qtd { volatile uint32_t next, alt, token, buf[5]; } __attribute__((aligned(32)));
struct qh  { volatile uint32_t link, ep_char, ep_caps, cur_qtd, ov_next, ov_alt, ov_token, ov_buf[5];
             uint32_t pad[4]; } __attribute__((aligned(32)));

#define LINK_QH  (1u << 1)

enum { SPD_FS = 0, SPD_LS = 1, SPD_HS = 2 };

struct int_ep {
    int used;
    uint8_t adresse, ep;
    uint16_t mps;
    uint8_t speed, tt_addr, tt_port;
    uint8_t dt;
    struct qh*  qh;
    struct qtd* qtd;
    uint8_t* puffer;     /* 64 Byte, DMA */
};

struct ehci_ctrl {
    int used;
    struct pci_device* pci;
    volatile uint8_t* cap;
    volatile uint8_t* op;
    int nports;
    struct qh* async_head;
    uint32_t* frame_list;
    struct qh* int_anker;
    struct qh* int_ende;      /* letzte QH der Kette (zum Anhaengen) */
    int periodic_an;
    struct qh* tmp_qh;
    struct qtd* qtds;         /* Pool */
    struct qtd* dummy;
    uint8_t* setup_puf;       /* 64 Byte DMA */
    struct int_ep ints[EHCI_MAX_INT];
    char info[48];
};
#define QTD_POOL 12

static struct ehci_ctrl ctrls[EHCI_MAX_CTRL];
static int ctrl_anzahl = 0;
static int port_summe = 0;

struct rx_ep {
    int used, armed;
    uint8_t adresse, ep;
    uint32_t laenge;
    struct qh* qh;
    struct qtd* qtd;
};
#define EHCI_MAX_RX 4
static struct rx_ep rxs[EHCI_MAX_CTRL][EHCI_MAX_RX];

struct ehci_dev {
    uint8_t used, ctrl, speed, mps0, tt_addr, tt_port;
    uint32_t dt_mask;         /* Bit (ep&0xF) + (in?16:0): naechster Toggle fuer Bulk */
    uint16_t bulk_mps_in, bulk_mps_out;
};
static struct ehci_dev devs[128];
static int enum_ctrl = 0;
static uint8_t enum_speed = SPD_HS, enum_tt_addr = 0, enum_tt_port = 0;

/* ─── Zeit (TSC, einmalig gegen den PIT geeicht; funktioniert auch vor sti()) ─── */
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

/* ─── Register ─── */
static inline uint32_t op_r(struct ehci_ctrl* c, uint32_t off) { return *(volatile uint32_t*)(c->op + off); }
static inline void op_w(struct ehci_ctrl* c, uint32_t off, uint32_t v) { *(volatile uint32_t*)(c->op + off) = v; }
static inline uint32_t port_r(struct ehci_ctrl* c, int p) { return op_r(c, OP_PORTSC + 4u * (uint32_t)p); }
static inline void port_w(struct ehci_ctrl* c, int p, uint32_t v) { op_w(c, OP_PORTSC + 4u * (uint32_t)p, v); }

static void bar_mappen(uint64_t phys, uint64_t groesse) {
    uint64_t start = phys & ~0xFFFULL;
    uint64_t ende = (phys + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t a = start; a < ende; a += 0x1000ULL)
        vmm_map_page(a, a, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
}

static inline void barriere(void) { __asm__ volatile("mfence" ::: "memory"); }

static uint32_t phys32(const void* p, int* ok) {
    uint64_t ph = dma_phys(p);
    if (ph >= 0x100000000ULL) { if (ok) *ok = 0; return 0; }
    return (uint32_t)ph;
}

/* ─── BIOS-Uebergabe ─── */
static void bios_uebergabe(struct ehci_ctrl* c) {
    uint32_t hcc = *(volatile uint32_t*)(c->cap + 0x08);
    uint32_t eecp = (hcc >> 8) & 0xFF;
    int n = 0;
    while (eecp >= 0x40 && n++ < 16) {
        uint32_t cap = pci_read32(c->pci->bus, c->pci->device, c->pci->function, (uint8_t)eecp);
        if ((cap & 0xFF) == 1) {   /* Legacy Support */
            if (cap & (1u << 16)) {   /* BIOS Owned */
                pci_write8(c->pci->bus, c->pci->device, c->pci->function, (uint8_t)(eecp + 3), 1);   /* OS Owned */
                for (int i = 0; i < 100; i++) {
                    cap = pci_read32(c->pci->bus, c->pci->device, c->pci->function, (uint8_t)eecp);
                    if (!(cap & (1u << 16))) break;
                    pause_ms(10);
                }
            }
            /* SMIs aus */
            pci_write32(c->pci->bus, c->pci->device, c->pci->function, (uint8_t)(eecp + 4), 0);
            return;
        }
        eecp = (cap >> 8) & 0xFF;
    }
}

/* ─── Initialisierung eines Controllers ─── */
static int ctrl_starten(struct pci_device* pci, struct ehci_ctrl* c) {
    uint64_t bar = pci_bar_mmio_adresse(pci, 0);
    if (!bar || !pci_bar_ist_mmio(pci->bar[0])) return 0;
    bar_mappen(bar, 0x1000);
    pci_bus_mastering_aktivieren(pci);
    c->pci = pci;
    c->cap = (volatile uint8_t*)(uintptr_t)bar;
    uint32_t caplen = c->cap[0];
    c->op = c->cap + caplen;
    uint32_t hcs = *(volatile uint32_t*)(c->cap + 0x04);
    c->nports = (int)(hcs & 0xF);
    int ppc = (hcs >> 4) & 1;
    if (c->nports <= 0 || c->nports > 15) return 0;

    bios_uebergabe(c);

    /* anhalten, zuruecksetzen */
    op_w(c, OP_USBCMD, op_r(c, OP_USBCMD) & ~CMD_RS);
    for (int i = 0; i < 100 && !(op_r(c, OP_USBSTS) & STS_HALTED); i++) pause_ms(1);
    op_w(c, OP_USBCMD, CMD_HCRESET);
    int ok = 0;
    for (int i = 0; i < 100; i++) { if (!(op_r(c, OP_USBCMD) & CMD_HCRESET)) { ok = 1; break; } pause_ms(1); }
    if (!ok) { serial_debug_print("[ehci] HC-Reset haengt.\n"); return 0; }

    int pok = 1;
    c->frame_list = (uint32_t*)dma_alloc(4096, 4096);
    c->async_head = (struct qh*)dma_alloc(sizeof(struct qh), 32);
    c->int_anker  = (struct qh*)dma_alloc(sizeof(struct qh), 32);
    c->tmp_qh     = (struct qh*)dma_alloc(sizeof(struct qh), 32);
    c->qtds       = (struct qtd*)dma_alloc(sizeof(struct qtd) * QTD_POOL, 32);
    c->dummy      = (struct qtd*)dma_alloc(sizeof(struct qtd), 32);
    c->setup_puf  = (uint8_t*)dma_alloc(64, 64);
    if (!c->frame_list || !c->async_head || !c->int_anker || !c->tmp_qh || !c->qtds || !c->dummy || !c->setup_puf) {
        serial_debug_print("[ehci] DMA-Speicher fehlt.\n");
        return 0;
    }
    memset(c->frame_list, 0, 4096);
    memset(c->async_head, 0, sizeof(struct qh));
    memset(c->int_anker, 0, sizeof(struct qh));
    memset(c->tmp_qh, 0, sizeof(struct qh));
    memset(c->qtds, 0, sizeof(struct qtd) * QTD_POOL);
    memset(c->dummy, 0, sizeof(struct qtd));
    c->dummy->next = QTD_T; c->dummy->alt = QTD_T; c->dummy->token = 0;

    /* Async-Kopf: zeigt auf sich selbst, H-Bit, inaktiv */
    uint32_t ah = phys32(c->async_head, &pok);
    c->async_head->link = ah | LINK_QH;
    c->async_head->ep_char = (1u << 15) | (SPD_HS << 12);       /* H, HS */
    c->async_head->ep_caps = (1u << 30);
    c->async_head->ov_next = QTD_T; c->async_head->ov_alt = QTD_T; c->async_head->ov_token = 0;

    /* Interrupt-Anker (inaktive QH), alle Frames zeigen darauf */
    uint32_t an = phys32(c->int_anker, &pok);
    c->int_anker->link = QTD_T;
    c->int_anker->ep_char = (SPD_HS << 12);
    c->int_anker->ep_caps = (1u << 30) | 0x01u;
    c->int_anker->ov_next = QTD_T; c->int_anker->ov_alt = QTD_T; c->int_anker->ov_token = 0;
    c->int_ende = c->int_anker;
    for (int i = 0; i < 1024; i++) c->frame_list[i] = an | LINK_QH;
    if (!pok) { serial_debug_print("[ehci] DMA-Speicher liegt ueber 4 GB.\n"); return 0; }

    op_w(c, OP_USBINTR, 0);
    op_w(c, 0x10, 0);   /* CTRLDSSEGMENT */
    op_w(c, OP_PERIODICBASE, phys32(c->frame_list, 0));
    op_w(c, OP_ASYNCLIST, ah);
    barriere();
    op_w(c, OP_USBCMD, CMD_RS | CMD_ASE | (8u << 16));   /* 8 Mikroframes Interrupt-Schwelle */
    for (int i = 0; i < 100; i++) { if (!(op_r(c, OP_USBSTS) & STS_HALTED)) break; pause_ms(1); }
    if (op_r(c, OP_USBSTS) & STS_HALTED) { serial_debug_print("[ehci] startet nicht.\n"); return 0; }

    op_w(c, OP_CONFIGFLAG, 1);   /* alle Ports an EHCI */
    pause_ms(5);
    if (ppc) for (int p = 0; p < c->nports; p++) port_w(c, p, port_r(c, p) | PORT_PP);
    pause_ms(30);
    return 1;
}

int ehci_init(void) {
    ctrl_anzahl = 0; port_summe = 0;
    memset(devs, 0, sizeof(devs));
    int idx = 0;
    struct pci_device* d;
    while (ctrl_anzahl < EHCI_MAX_CTRL && (d = pci_finde_klasse(0x0C, 0x03, idx)) != 0) {
        idx = pci_geraet_index(d) + 1;
        if (d->prog_if != 0x20) continue;
        struct ehci_ctrl* c = &ctrls[ctrl_anzahl];
        memset(c, 0, sizeof(*c));
        pci_beanspruchen(d);
        if (ctrl_starten(d, c)) {
            c->used = 1;
            ctrl_anzahl++;
            port_summe += c->nports;
            serial_debug_print("[ehci] Controller gestartet.\n");
        } else {
            serial_debug_print("[ehci] Controller konnte nicht gestartet werden.\n");
        }
    }
    return ctrl_anzahl;
}

int ehci_controller_anzahl(void) { return ctrl_anzahl; }

/* ─── Ports ─── */
static struct ehci_ctrl* port_ctrl(int port, int* lokal) {
    for (int i = 0; i < ctrl_anzahl; i++) {
        if (port < ctrls[i].nports) { if (lokal) *lokal = port; return &ctrls[i]; }
        port -= ctrls[i].nports;
    }
    return 0;
}

static int ehci_port_anzahl(void) { return port_summe; }

static int ehci_port_verbunden(int port) {
    int l; struct ehci_ctrl* c = port_ctrl(port, &l);
    if (!c) return 0;
    uint32_t v = port_r(c, l);
    return (v & PORT_CCS) && !(v & PORT_PO);
}
static int ehci_port_lowspeed(int port) { (void)port; return 0; }
static int ehci_port_highspeed(int port) { (void)port; return 1; }

static void ehci_port_reset(int port) {
    int l; struct ehci_ctrl* c = port_ctrl(port, &l);
    if (!c) return;
    enum_ctrl = (int)(c - ctrls);
    enum_speed = SPD_HS; enum_tt_addr = 0; enum_tt_port = 0;

    uint32_t v = port_r(c, l);
    if (!(v & PORT_CCS) || (v & PORT_PO)) return;
    if (((v >> PORT_LS_SHIFT) & 3) == 1) {   /* K-Zustand: Low-Speed -> Companion */
        port_w(c, l, (v & ~PORT_WC_MASK) | PORT_PO);
        serial_debug_print("[ehci] Low-Speed-Geraet an Companion-Controller uebergeben.\n");
        return;
    }
    /* Reset: PR=1, PED=0 */
    v = (v & ~(PORT_WC_MASK | PORT_PED)) | PORT_PR;
    port_w(c, l, v);
    pause_ms(50);
    v = port_r(c, l);
    port_w(c, l, v & ~(PORT_WC_MASK | PORT_PR));
    for (int i = 0; i < 20; i++) { if (!(port_r(c, l) & PORT_PR)) break; pause_ms(2); }
    pause_ms(10);
    v = port_r(c, l);
    port_w(c, l, (v & ~PORT_WC_MASK) | (v & PORT_WC_MASK));   /* Aenderungsbits quittieren */
    if (!(v & PORT_PED)) {
        /* kein High-Speed-Geraet: an den Companion-Controller uebergeben */
        port_w(c, l, (v & ~PORT_WC_MASK) | PORT_PO);
        serial_debug_print("[ehci] Full-Speed-Geraet an Companion-Controller uebergeben.\n");
    }
}

/* ─── Transfer-Kern ─── */
struct stufe { uint8_t pid, dt; uint32_t phys; uint32_t len; };

static void qtd_fuellen(struct qtd* q, const struct stufe* s, uint32_t next_phys, uint32_t alt_phys, int ioc) {
    q->next = next_phys;
    q->alt = alt_phys;
    for (int i = 0; i < 5; i++) q->buf[i] = 0;
    if (s->len) {
        q->buf[0] = s->phys;
        uint32_t page = s->phys & ~0xFFFu;
        for (int i = 1; i < 5; i++) q->buf[i] = page + 4096u * (uint32_t)i;
    }
    q->token = TOK_ACTIVE | ((uint32_t)s->pid << 8) | TOK_CERR3 | ((ioc ? 1u : 0u) << 15) |
               (s->len << 16) | (s->dt ? TOK_DT : 0);
}

static void async_warten_iaa(struct ehci_ctrl* c) {
    op_w(c, OP_USBSTS, STS_IAA);
    op_w(c, OP_USBCMD, op_r(c, OP_USBCMD) | CMD_IAAD);
    for (int i = 0; i < 100; i++) {
        if (op_r(c, OP_USBSTS) & STS_IAA) break;
        pause_ms(1);
    }
    op_w(c, OP_USBSTS, STS_IAA);
}

/* Fuehrt eine qTD-Kette ueber die temporaere QH aus.
 * Rueckgabe: 0 = alles ok, -1 = Fehler/Halt, -2 = Zeitlimit. *uebertragen = Summe der Daten-Bytes (nur Stufen mit len>0, nicht SETUP). */
static int kette_ausfuehren(struct ehci_ctrl* c, uint8_t addr, uint8_t ep, uint8_t speed, uint16_t mps,
                            uint8_t tt_addr, uint8_t tt_port, int control, const struct stufe* st, int n,
                            uint32_t timeout_ms, uint32_t* uebertragen, int short_ok_ende) {
    if (n <= 0 || n > QTD_POOL) return -1;
    int ok = 1;
    uint32_t qp[QTD_POOL + 1];
    for (int i = 0; i < n; i++) qp[i] = phys32(&c->qtds[i], &ok);
    uint32_t dummy_p = phys32(c->dummy, &ok);
    uint32_t qh_p = phys32(c->tmp_qh, &ok);
    uint32_t head_p = phys32(c->async_head, &ok);
    if (!ok) return -1;

    /* Alt-Zeiger: bei kurzer Antwort geht es bei Control zur letzten Stufe (Status), sonst zum inaktiven Dummy */
    for (int i = 0; i < n; i++) {
        uint32_t alt = dummy_p;
        if (control && i < n - 1 && i >= 1) alt = qp[n - 1];     /* Datenstufe(n) -> Status */
        uint32_t next = (i + 1 < n) ? qp[i + 1] : QTD_T;
        qtd_fuellen(&c->qtds[i], &st[i], next, alt, i == n - 1);
        if (i == 0 && control) c->qtds[i].alt = QTD_T;
    }
    if (control && n == 3) c->qtds[1].alt = qp[2];

    struct qh* q = c->tmp_qh;
    memset(q, 0, sizeof(*q));
    uint32_t eps = speed;
    q->ep_char = (uint32_t)addr | ((uint32_t)(ep & 0xF) << 8) | (eps << 12) | (1u << 14) /*DTC*/ |
                 ((uint32_t)mps << 16) | ((speed != SPD_HS && control) ? (1u << 27) : 0);
    q->ep_caps = (1u << 30);
    if (speed != SPD_HS) q->ep_caps |= ((uint32_t)tt_addr << 16) | ((uint32_t)tt_port << 23);
    q->ov_next = qp[0];
    q->ov_alt = QTD_T;
    q->ov_token = 0;
    barriere();

    /* einhaengen (direkt hinter dem Kopf) */
    q->link = c->async_head->link;
    barriere();
    c->async_head->link = qh_p | LINK_QH;
    barriere();

    uint64_t tsc_ms = tsc_ms_eichen();
    uint64_t t0 = tsc_lesen(), limit = tsc_ms * timeout_ms;
    int ergebnis = 0;
    for (;;) {
        int alle_fertig = 1, fehler = 0, kurz = 0;
        for (int i = 0; i < n; i++) {
            uint32_t tk = c->qtds[i].token;
            if (tk & TOK_HALTED) { fehler = 1; break; }
            if (tk & TOK_ACTIVE) { alle_fertig = 0; break; }
            if (short_ok_ende && ((tk >> 16) & 0x7FFF) != 0 && st[i].pid == TOK_PID_IN && st[i].len) { kurz = 1; break; }
        }
        if (fehler) { ergebnis = -1; break; }
        if (alle_fertig || kurz) break;
        if (tsc_lesen() - t0 > limit) { ergebnis = -2; break; }
    }

    /* herausnehmen */
    c->async_head->link = q->link;
    barriere();
    async_warten_iaa(c);

    if (uebertragen) {
        uint32_t sum = 0;
        for (int i = 0; i < n; i++) {
            if (!st[i].len || st[i].pid == TOK_PID_SETUP) continue;
            uint32_t tk = c->qtds[i].token;
            if (tk & TOK_ACTIVE) continue;           /* nicht ausgefuehrt */
            sum += st[i].len - ((tk >> 16) & 0x7FFF);
        }
        *uebertragen = sum;
    }
    (void)head_p;
    return ergebnis;
}

/* ─── Control ─── */
static int control_intern(struct ehci_ctrl* c, uint8_t addr, uint8_t speed, uint8_t mps, uint8_t tt_addr, uint8_t tt_port,
                          const uint8_t* setup, void* daten, uint16_t laenge, int richtung_in) {
    int ok = 1;
    memcpy(c->setup_puf, setup, 8);
    struct stufe st[3];
    int n = 0;
    st[n].pid = TOK_PID_SETUP; st[n].dt = 0; st[n].phys = phys32(c->setup_puf, &ok); st[n].len = 8; n++;
    if (laenge > 0 && daten) {
        if (laenge > 16384) return -1;
        st[n].pid = richtung_in ? TOK_PID_IN : TOK_PID_OUT; st[n].dt = 1;
        st[n].phys = phys32(daten, &ok); st[n].len = laenge; n++;
    }
    st[n].pid = (laenge > 0 && daten && richtung_in) ? TOK_PID_OUT : TOK_PID_IN; st[n].dt = 1; st[n].phys = 0; st[n].len = 0; n++;
    if (!ok) return -1;

    uint32_t get = 0;
    int r = kette_ausfuehren(c, addr, 0, speed, mps, tt_addr, tt_port, 1, st, n, 500, &get, 0);
    if (r != 0) return -1;
    return (int)get;
}

static int ehci_control_transfer(uint8_t adresse, uint8_t max_paket, const void* setup_paket,
                                 void* daten, uint16_t laenge, int richtung_in, int lowspeed) {
    (void)lowspeed;
    const uint8_t* su = (const uint8_t*)setup_paket;
    struct ehci_ctrl* c;
    uint8_t speed, mps, tta, ttp;
    if (adresse == 0) {
        if (enum_ctrl < 0 || enum_ctrl >= ctrl_anzahl) return -1;
        c = &ctrls[enum_ctrl]; speed = enum_speed; mps = max_paket ? max_paket : 8; tta = enum_tt_addr; ttp = enum_tt_port;
    } else {
        if (adresse >= 128 || !devs[adresse].used) return -1;
        struct ehci_dev* d = &devs[adresse];
        c = &ctrls[d->ctrl]; speed = d->speed; mps = d->mps0; tta = d->tt_addr; ttp = d->tt_port;
    }
    int r = control_intern(c, adresse, speed, mps, tta, ttp, su, daten, laenge, richtung_in);
    if (r < 0) return r;

    if (adresse == 0 && su[0] == 0x00 && su[1] == 0x05 && su[2] != 0 && su[2] < 128) {   /* SET_ADDRESS */
        struct ehci_dev* d = &devs[su[2]];
        memset(d, 0, sizeof(*d));
        d->used = 1; d->ctrl = (uint8_t)(c - ctrls); d->speed = speed; d->mps0 = mps;
        d->tt_addr = tta; d->tt_port = ttp;
    }
    if (adresse != 0 && su[0] == 0x02 && su[1] == 0x01 && su[2] == 0 && su[3] == 0) {   /* CLEAR_FEATURE(ENDPOINT_HALT) */
        uint8_t ep = su[4];
        devs[adresse].dt_mask &= ~(1u << ((ep & 0xF) + ((ep & 0x80) ? 16 : 0)));
    }
    return r;
}

/* ─── Hub-Kinder ─── */
static int ehci_hub_kind(int hub_slot, int hub_port, int lowspeed, int highspeed, uint32_t route, int tiefe,
                         int root_port, int tt_noetig, int tt_hub_slot, int tt_port, uint8_t neue_adresse) {
    (void)hub_port; (void)route; (void)tiefe; (void)root_port;
    if (hub_slot <= 0 || hub_slot >= 128 || !devs[hub_slot].used) return -1;
    struct ehci_dev* hub = &devs[hub_slot];
    struct ehci_ctrl* c = &ctrls[hub->ctrl];
    uint8_t speed = highspeed ? SPD_HS : (lowspeed ? SPD_LS : SPD_FS);
    uint8_t tta = 0, ttp = 0;
    if (speed != SPD_HS) {
        /* Transaction Translator: der naechste High-Speed-Hub oberhalb (hier: der Hub selbst, wenn er HS ist) */
        if (tt_noetig) { tta = (uint8_t)tt_hub_slot; ttp = (uint8_t)tt_port; }
        else if (hub->speed == SPD_HS) { tta = (uint8_t)hub_slot; ttp = (uint8_t)hub_port; }
        else { tta = hub->tt_addr; ttp = hub->tt_port; }
    }
    uint8_t mps = (speed == SPD_HS) ? 64 : 8;
    uint8_t setup[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x08, 0x00 };
    uint8_t puf[8];
    int n = control_intern(c, 0, speed, mps, tta, ttp, setup, puf, 8, 1);
    if (n < 8) return -1;
    if (puf[7] >= 8 && puf[7] <= 64) mps = puf[7];
    uint8_t sa[8] = { 0x00, 0x05, neue_adresse, 0, 0, 0, 0, 0 };
    if (control_intern(c, 0, speed, mps, tta, ttp, sa, 0, 0, 0) < 0) return -1;
    struct ehci_dev* d = &devs[neue_adresse];
    memset(d, 0, sizeof(*d));
    d->used = 1; d->ctrl = (uint8_t)(c - ctrls); d->speed = speed; d->mps0 = mps; d->tt_addr = tta; d->tt_port = ttp;
    pause_ms(10);   /* Erholzeit nach SET_ADDRESS */
    return 0;
}

static int ehci_slot_lesen(uint8_t adresse) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return 0;
    return adresse;   /* hier dient die Adresse selbst als "Slot" (siehe Hub-Kinder: TT-Zuordnung) */
}

/* ─── Bulk ─── */
static int ehci_bulk_einrichten(uint8_t adresse, uint8_t ep, uint16_t mps, int richtung_in) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return 0;
    if (richtung_in) devs[adresse].bulk_mps_in = mps; else devs[adresse].bulk_mps_out = mps;
    (void)ep;
    return 1;
}

static int ehci_bulk_transfer(uint8_t adresse, uint8_t ep, void* daten, uint32_t laenge, int richtung_in) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return -1;
    struct ehci_dev* d = &devs[adresse];
    struct ehci_ctrl* c = &ctrls[d->ctrl];
    uint16_t mps = richtung_in ? d->bulk_mps_in : d->bulk_mps_out;
    if (!mps) mps = (d->speed == SPD_HS) ? 512 : 64;
    int ok = 1;
    uint32_t p = laenge ? phys32(daten, &ok) : 0;
    if (!ok) return -1;

    struct stufe st[QTD_POOL];
    int n = 0;
    uint32_t rest = laenge, off = 0;
    uint32_t bit = 1u << ((ep & 0xF) + (richtung_in ? 16 : 0));
    uint8_t dt = (d->dt_mask & bit) ? 1 : 0;
    if (laenge == 0) {
        st[n].pid = richtung_in ? TOK_PID_IN : TOK_PID_OUT; st[n].dt = dt; st[n].phys = 0; st[n].len = 0; n++;
    }
    while (rest > 0) {
        uint32_t chunk = rest > 16384u ? 16384u : rest;
        if (n >= QTD_POOL) return -1;
        st[n].pid = richtung_in ? TOK_PID_IN : TOK_PID_OUT;
        st[n].dt = dt;
        st[n].phys = p + off; st[n].len = chunk; n++;
        uint32_t pakete = (chunk + mps - 1) / mps;
        if (pakete & 1) dt ^= 1;
        rest -= chunk; off += chunk;
    }

    uint32_t get = 0;
    int r = kette_ausfuehren(c, adresse, ep, d->speed, mps, d->tt_addr, d->tt_port, 0, st, n,
                             richtung_in ? 1000 : 2000, &get, richtung_in);
    if (r != 0) {
        d->dt_mask &= ~bit;   /* nach Fehler: Toggle neu (der Aufrufer loest das Halt per CLEAR_FEATURE) */
        return -1;
    }
    /* Toggle fuer den naechsten Transfer: nach der TATSAECHLICH uebertragenen Paketzahl */
    uint32_t pakete = laenge == 0 ? 1 : (get + mps - 1) / mps;
    if (get == 0 && laenge) pakete = 1;
    uint8_t dt_neu = (uint8_t)(((d->dt_mask & bit) ? 1 : 0) ^ (pakete & 1));
    if (dt_neu) d->dt_mask |= bit; else d->dt_mask &= ~bit;
    return (int)get;
}

/* ─── Interrupt ─── */
static void periodic_an(struct ehci_ctrl* c) {
    if (c->periodic_an) return;
    op_w(c, OP_PERIODICBASE, phys32(c->frame_list, 0));
    op_w(c, OP_USBCMD, op_r(c, OP_USBCMD) | CMD_PSE);
    for (int i = 0; i < 50; i++) { if (op_r(c, OP_USBSTS) & STS_PS) break; pause_ms(1); }
    c->periodic_an = 1;
}

static void int_qtd_scharf(struct ehci_ctrl* c, struct int_ep* e) {
    int ok = 1;
    struct stufe s = { TOK_PID_IN, e->dt, phys32(e->puffer, &ok), e->mps > 64 ? 64 : e->mps };
    qtd_fuellen(e->qtd, &s, QTD_T, QTD_T, 0);
    barriere();
    e->qh->ov_next = phys32(e->qtd, &ok);
    e->qh->ov_alt = QTD_T;
    e->qh->ov_token = 0;
    barriere();
}

static int ehci_interrupt_einrichten(uint8_t adresse, uint8_t ep, uint16_t mps, uint8_t intervall) {
    (void)intervall;
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return 0;
    struct ehci_dev* d = &devs[adresse];
    struct ehci_ctrl* c = &ctrls[d->ctrl];
    struct int_ep* e = 0;
    for (int i = 0; i < EHCI_MAX_INT; i++) if (!c->ints[i].used) { e = &c->ints[i]; break; }
    if (!e) return 0;
    memset(e, 0, sizeof(*e));
    e->qh = (struct qh*)dma_alloc(sizeof(struct qh), 32);
    e->qtd = (struct qtd*)dma_alloc(sizeof(struct qtd), 32);
    e->puffer = (uint8_t*)dma_alloc(64, 64);
    if (!e->qh || !e->qtd || !e->puffer) return 0;
    memset(e->qh, 0, sizeof(struct qh)); memset(e->qtd, 0, sizeof(struct qtd)); memset(e->puffer, 0, 64);
    e->adresse = adresse; e->ep = (uint8_t)(ep & 0xF); e->mps = mps; e->speed = d->speed;
    e->tt_addr = d->tt_addr; e->tt_port = d->tt_port; e->dt = 0;

    uint32_t ec = (uint32_t)adresse | ((uint32_t)e->ep << 8) | ((uint32_t)d->speed << 12) | (1u << 14) | ((uint32_t)mps << 16);
    uint32_t caps = (1u << 30) | 0x01u;   /* Mult=1, S-Mask: Mikroframe 0 */
    if (d->speed != SPD_HS) caps |= (0x1Cu << 8) | ((uint32_t)d->tt_addr << 16) | ((uint32_t)d->tt_port << 23);
    e->qh->ep_char = ec;
    e->qh->ep_caps = caps;
    e->qh->link = QTD_T;
    e->qh->ov_next = QTD_T; e->qh->ov_alt = QTD_T; e->qh->ov_token = 0;
    int_qtd_scharf(c, e);

    /* ans Ende der Kette haengen */
    int ok = 1;
    uint32_t qp = phys32(e->qh, &ok);
    if (!ok) return 0;
    barriere();
    c->int_ende->link = qp | LINK_QH;
    c->int_ende = e->qh;
    barriere();
    e->used = 1;
    periodic_an(c);
    return 1;
}

static int ehci_interrupt_abholen(uint8_t adresse, uint8_t ep, void* puffer, uint16_t max_laenge) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return -1;
    struct ehci_ctrl* c = &ctrls[devs[adresse].ctrl];
    for (int i = 0; i < EHCI_MAX_INT; i++) {
        struct int_ep* e = &c->ints[i];
        if (!e->used || e->adresse != adresse || e->ep != (ep & 0xF)) continue;
        uint32_t tk = e->qtd->token;
        if (tk & TOK_ACTIVE) return 0;
        if (tk & (TOK_HALTED | TOK_ERRMASK)) {   /* Fehler: neu scharf machen (Toggle neu) */
            e->dt = 0;
            int_qtd_scharf(c, e);
            return 0;
        }
        uint32_t len = (e->mps > 64 ? 64u : e->mps) - ((tk >> 16) & 0x7FFF);
        if (len > max_laenge) len = max_laenge;
        memcpy(puffer, e->puffer, len);
        e->dt ^= 1;
        int_qtd_scharf(c, e);
        return (int)len;
    }
    return -1;
}


/* ─── Einmaliger, nicht blockierender Bulk-IN-Empfang (usb_net.c) ─── */
static struct rx_ep* rx_finden(struct ehci_ctrl* c, uint8_t adresse, uint8_t ep, int anlegen) {
    int ci = (int)(c - ctrls);
    for (int i = 0; i < EHCI_MAX_RX; i++)
        if (rxs[ci][i].used && rxs[ci][i].adresse == adresse && rxs[ci][i].ep == (ep & 0xF)) return &rxs[ci][i];
    if (!anlegen) return 0;
    for (int i = 0; i < EHCI_MAX_RX; i++) {
        struct rx_ep* r = &rxs[ci][i];
        if (r->used) continue;
        if (!r->qh) {
            r->qh = (struct qh*)dma_alloc(sizeof(struct qh), 32);
            r->qtd = (struct qtd*)dma_alloc(sizeof(struct qtd), 32);
            if (!r->qh || !r->qtd) { r->qh = 0; return 0; }
        }
        memset(r->qh, 0, sizeof(struct qh)); memset(r->qtd, 0, sizeof(struct qtd));
        r->adresse = adresse; r->ep = (uint8_t)(ep & 0xF); r->armed = 0;
        return r;
    }
    return 0;
}

static int ehci_bulk_in_starten(uint8_t adresse, uint8_t ep, void* daten, uint32_t laenge) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used || laenge == 0 || laenge > 16384) return 0;
    struct ehci_dev* d = &devs[adresse];
    struct ehci_ctrl* c = &ctrls[d->ctrl];
    struct rx_ep* r = rx_finden(c, adresse, ep, 1);
    if (!r || r->armed) return 0;
    int ok = 1;
    uint32_t phys = phys32(daten, &ok);
    uint32_t qp = phys32(r->qh, &ok), tp = phys32(r->qtd, &ok);
    if (!ok) return 0;
    uint16_t mps = d->bulk_mps_in ? d->bulk_mps_in : ((d->speed == SPD_HS) ? 512 : 64);
    uint32_t bit = 1u << ((ep & 0xF) + 16);
    if (!r->used) {
        r->qh->ep_char = (uint32_t)adresse | ((uint32_t)(ep & 0xF) << 8) | ((uint32_t)d->speed << 12) | (1u << 14) | ((uint32_t)mps << 16);
        r->qh->ep_caps = (1u << 30);
        if (d->speed != SPD_HS) r->qh->ep_caps |= ((uint32_t)d->tt_addr << 16) | ((uint32_t)d->tt_port << 23);
        r->qh->ov_next = QTD_T; r->qh->ov_alt = QTD_T; r->qh->ov_token = 0;
        r->qh->link = c->async_head->link;
        barriere();
        c->async_head->link = qp | LINK_QH;
        barriere();
        r->used = 1;
    }
    struct stufe s = { TOK_PID_IN, (d->dt_mask & bit) ? 1 : 0, phys, laenge };
    qtd_fuellen(r->qtd, &s, QTD_T, QTD_T, 0);
    barriere();
    r->qh->ov_next = tp;
    r->qh->ov_alt = QTD_T;
    r->qh->ov_token = 0;
    barriere();
    r->laenge = laenge;
    r->armed = 1;
    return 1;
}

static int ehci_bulk_in_ergebnis(uint8_t adresse, uint8_t ep) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return -1;
    struct ehci_dev* d = &devs[adresse];
    struct ehci_ctrl* c = &ctrls[d->ctrl];
    struct rx_ep* r = rx_finden(c, adresse, ep, 0);
    if (!r || !r->armed) return -1;
    uint32_t tk = r->qtd->token;
    if (tk & TOK_ACTIVE) return 0;
    uint32_t bit = 1u << ((ep & 0xF) + 16);
    r->armed = 0;
    if (tk & (TOK_HALTED | TOK_ERRMASK)) { d->dt_mask &= ~bit; return -1; }
    uint32_t get = r->laenge - ((tk >> 16) & 0x7FFF);
    uint16_t mps = d->bulk_mps_in ? d->bulk_mps_in : ((d->speed == SPD_HS) ? 512 : 64);
    uint32_t pakete = get == 0 ? 1 : (get + mps - 1) / mps;
    if (pakete & 1) d->dt_mask ^= bit;
    return get ? (int)get : -2;
}

static void rx_loesen(struct ehci_ctrl* c, uint8_t adresse) {
    int ci = (int)(c - ctrls);
    int geaendert = 0;
    for (int i = 0; i < EHCI_MAX_RX; i++) {
        struct rx_ep* r = &rxs[ci][i];
        if (!r->used || r->adresse != adresse) continue;
        struct qh* v = c->async_head;
        uint32_t qp = phys32(r->qh, 0);
        int guard = 0;
        while (guard++ < 64) {
            uint32_t l = v->link & ~0x1Fu;
            if (l == qp) { v->link = r->qh->link; break; }
            struct qh* nx = 0;
            for (int k = 0; k < EHCI_MAX_RX; k++)
                if (rxs[ci][k].used && l == phys32(rxs[ci][k].qh, 0)) { nx = rxs[ci][k].qh; break; }
            if (!nx) break;
            v = nx;
        }
        r->used = 0; r->armed = 0;
        geaendert = 1;
    }
    if (geaendert) { barriere(); async_warten_iaa(c); }
}

/* ─── Entfernen ─── */
static void ehci_geraet_entfernen(uint8_t adresse) {
    if (adresse == 0 || adresse >= 128 || !devs[adresse].used) return;
    struct ehci_ctrl* c = &ctrls[devs[adresse].ctrl];
    rx_loesen(c, adresse);
    for (int i = 0; i < EHCI_MAX_INT; i++) {
        struct int_ep* e = &c->ints[i];
        if (!e->used || e->adresse != adresse) continue;
        /* aus der Kette loesen (Vorgaenger suchen) */
        struct qh* v = c->int_anker;
        uint32_t qp = phys32(e->qh, 0);
        int guard = 0;
        while (v && guard++ < 32) {
            uint32_t l = v->link;
            if (!(l & QTD_T) && (l & ~0x1Fu) == qp) {
                v->link = e->qh->link;
                if (c->int_ende == e->qh) c->int_ende = v;
                break;
            }
            if (l & QTD_T) break;
            /* naechste QH finden: unter den Endpunkten */
            struct qh* nx = 0;
            for (int k = 0; k < EHCI_MAX_INT; k++)
                if (c->ints[k].used && (l & ~0x1Fu) == phys32(c->ints[k].qh, 0)) { nx = c->ints[k].qh; break; }
            v = nx;
        }
        barriere();
        pause_ms(3);   /* ein Frame, bis die Hardware die QH sicher nicht mehr besucht */
        e->used = 0;
    }
    memset(&devs[adresse], 0, sizeof(devs[adresse]));
}

const struct usb_hc_ops ehci_ops = {
    .control_transfer = ehci_control_transfer,
    .port_anzahl = ehci_port_anzahl,
    .port_verbunden = ehci_port_verbunden,
    .port_lowspeed = ehci_port_lowspeed,
    .port_highspeed = ehci_port_highspeed,
    .port_reset = ehci_port_reset,
    .interrupt_endpunkt_einrichten = ehci_interrupt_einrichten,
    .interrupt_bericht_abholen = ehci_interrupt_abholen,
    .hub_kind_adressieren = ehci_hub_kind,
    .hc_slot_lesen = ehci_slot_lesen,
    .bulk_endpunkt_einrichten = ehci_bulk_einrichten,
    .bulk_transfer = ehci_bulk_transfer,
    .geraet_entfernen = ehci_geraet_entfernen,
    .bulk_in_starten = ehci_bulk_in_starten,
    .bulk_in_ergebnis = ehci_bulk_in_ergebnis,
};

const char* ehci_info(int i) {
    (void)i;
    return "";
}


/* ─── Ruhezustand (S3): nach dem Aufwachen jeden Controller neu starten ────────────────────
 * Alle USB-Geraete sind vorher abgezogen worden (usb_s3_ruhen), die Listen enthalten also nichts
 * mehr, was noch gebraucht wird. Die Speicherbereiche (Frame-Liste, QHs, qTDs) bleiben dieselben. */
void ehci_s3_wecken(void) {
    for (int ci = 0; ci < ctrl_anzahl; ci++) {
        struct ehci_ctrl* c = &ctrls[ci];
        if (!c->used) continue;
        pci_bus_mastering_aktivieren(c->pci);
        bios_uebergabe(c);
        uint32_t hcs = *(volatile uint32_t*)(c->cap + 0x04);
        int ppc = (hcs >> 4) & 1;

        op_w(c, OP_USBCMD, op_r(c, OP_USBCMD) & ~CMD_RS);
        for (int i = 0; i < 100 && !(op_r(c, OP_USBSTS) & STS_HALTED); i++) pause_ms(1);
        op_w(c, OP_USBCMD, CMD_HCRESET);
        int ok = 0;
        for (int i = 0; i < 100; i++) { if (!(op_r(c, OP_USBCMD) & CMD_HCRESET)) { ok = 1; break; } pause_ms(1); }
        if (!ok) { serial_debug_print("[ehci] S3: HC-Reset haengt.\n"); continue; }

        /* Listen auf Grundzustand */
        uint32_t ah = phys32(c->async_head, 0), an = phys32(c->int_anker, 0);
        memset(c->tmp_qh, 0, sizeof(struct qh));
        memset(c->qtds, 0, sizeof(struct qtd) * QTD_POOL);
        c->async_head->link = ah | LINK_QH;
        c->async_head->ov_next = QTD_T; c->async_head->ov_alt = QTD_T; c->async_head->ov_token = 0;
        c->int_anker->link = QTD_T;
        c->int_ende = c->int_anker;
        for (int i = 0; i < 1024; i++) c->frame_list[i] = an | LINK_QH;
        c->periodic_an = 0;
        memset(c->ints, 0, sizeof(c->ints));
        memset(rxs[ci], 0, sizeof(rxs[ci]));

        op_w(c, OP_USBINTR, 0);
        op_w(c, 0x10, 0);
        op_w(c, OP_PERIODICBASE, phys32(c->frame_list, 0));
        op_w(c, OP_ASYNCLIST, ah);
        barriere();
        op_w(c, OP_USBCMD, CMD_RS | CMD_ASE | (8u << 16));
        for (int i = 0; i < 100; i++) { if (!(op_r(c, OP_USBSTS) & STS_HALTED)) break; pause_ms(1); }
        op_w(c, OP_CONFIGFLAG, 1);
        pause_ms(5);
        if (ppc) for (int p = 0; p < c->nports; p++) port_w(c, p, port_r(c, p) | PORT_PP);
        pause_ms(30);
        serial_debug_print("[ehci] S3: Controller wieder gestartet.\n");
    }
    memset(devs, 0, sizeof(devs));
}
