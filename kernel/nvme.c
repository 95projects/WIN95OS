/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "nvme.h"
#include "trim.h"
#include "pci.h"
#include "dma.h"
#include "vmm.h"
#include "timer.h"
#include "serial.h"
#include "string.h"
#include "blockdev.h"

/*
 * Siehe nvme.h fuer die Einordnung und bewussten Vereinfachungen.
 */

/* ─── Controller-Register (Offsets ab BAR0/1) ─── */
#define NVME_REG_CAP   0x00   /* 8 Byte */
#define NVME_REG_VS    0x08   /* 4 Byte */
#define NVME_REG_CC    0x14   /* 4 Byte — Controller Configuration */
#define NVME_REG_CSTS  0x1C   /* 4 Byte — Controller Status */
#define NVME_REG_AQA   0x24   /* 4 Byte — Admin Queue Attributes */
#define NVME_REG_ASQ   0x28   /* 8 Byte — Admin Submission Queue Base */
#define NVME_REG_ACQ   0x30   /* 8 Byte — Admin Completion Queue Base */
#define NVME_REG_DOORBELLS 0x1000

#define NVME_CC_EN     (1u << 0)
#define NVME_CSTS_RDY  (1u << 0)

#define NVME_SEITE 4096u

/* Admin-Opcodes */
#define NVME_ADMIN_DELETE_SQ   0x00
#define NVME_ADMIN_CREATE_SQ   0x01
#define NVME_ADMIN_DELETE_CQ   0x04
#define NVME_ADMIN_CREATE_CQ   0x05
#define NVME_ADMIN_IDENTIFY    0x06
#define NVME_ADMIN_GET_LOG     0x02

/* NVM-Kommando-Opcodes (I/O-Warteschlange) */
#define NVME_CMD_WRITE 0x01
#define NVME_CMD_READ  0x02

#define NVME_QUEUE_TIEFE_WUNSCH 64   /* Eintraege pro Warteschlange, unser
                                     * Wunschwert — wird in
                                     * laufwerk_initialisieren() auf
                                     * CAP.MQES begrenzt, falls der
                                     * Controller weniger unterstuetzt
                                     * (siehe dort). NICHT mehr direkt
                                     * benutzen, siehe struct
                                     * nvme_queue.tiefe. */

/* ─── Kommando (Submission-Queue-Eintrag), 64 Byte ─── */
struct nvme_cmd {
    uint32_t cdw0;     /* Bits 7:0 OPC, 9:8 FUSE, 15:14 PSDT, 31:16 CID */
    uint32_t nsid;
    uint32_t cdw2, cdw3;
    uint64_t mptr;     /* Metadata-Zeiger — ungenutzt */
    uint64_t prp1;
    uint64_t prp2;
    uint32_t cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
} __attribute__((packed));

/* ─── Ergebnis (Completion-Queue-Eintrag), 16 Byte ─── */
struct nvme_cpl {
    uint32_t dw0;
    uint32_t rsvd;
    uint16_t sq_head;
    uint16_t sq_id;
    uint16_t cid;
    uint16_t status;   /* Bit 0 = Phase Tag, Bits 15:1 = Status Field */
} __attribute__((packed));

struct nvme_queue {
    struct nvme_cmd* sq;      /* Submission Queue */
    struct nvme_cpl* cq;      /* Completion Queue */
    uint32_t tiefe;           /* tatsaechlich benutzte Eintragsanzahl —
                               * siehe laufwerk_initialisieren(): auf
                               * CAP.MQES begrenzt, nicht blind
                               * NVME_QUEUE_TIEFE_WUNSCH */
    uint32_t sq_tail;
    uint32_t cq_head;
    int      phase;           /* erwarteter Phase-Tag, wechselt bei jedem Umlauf */
    uint32_t sq_doorbell_offset;
    uint32_t cq_doorbell_offset;
};

struct nvme_laufwerk {
    int      vorhanden;
    uint8_t* mmio_basis;
    uint32_t doorbell_stride;   /* in Byte */
    struct nvme_queue admin;
    struct nvme_queue io;
    uint16_t naechste_cid;
    uint64_t sektor_anzahl;
    uint32_t max_sektoren;      /* je Befehl: aus MDTS (Identify Controller), hoechstens 256 KB (PRP-Liste) */
    uint32_t max_bytes;
    uint32_t sb;                /* Sektorgroesse in Byte (LBA-Format des Namespace: 512 oder 4096 "4Kn"), Nov 2026 */
    int      dsm;               /* Identify Controller ONCS Bit 2: Dataset Management (Deallocate/TRIM) */
    char     modell[41];        /* Identify Controller, Bytes 24-63 (MN), ohne Leerzeichen am Ende */
};

static struct nvme_laufwerk laufwerke[NVME_MAX_LAUFWERKE];
static int laufwerke_gesamt = 0;

static uint32_t reg_r32(struct nvme_laufwerk* l, uint32_t off) {
    return *(volatile uint32_t*)(l->mmio_basis + off);
}
static void reg_w32(struct nvme_laufwerk* l, uint32_t off, uint32_t wert) {
    *(volatile uint32_t*)(l->mmio_basis + off) = wert;
}
/* 64-Bit-Register als ZWEI 32-Bit-Zugriffe — nicht als einen 8-Byte-
 * Zugriff (siehe FreeBSD/NetBSD-Vergleich bei xHCI: mehrere reale
 * xHCI-Treiber machen 64-Bit-Register-Zugriffe grundsaetzlich so,
 * NIE als einen einzigen 8-Byte-Zugriff — manche Emulationen/
 * Hardware implementieren nur 4-Byte-breite MMIO-Zugriffe zuverlaessig).
 * Genau das war hier vermutlich die Ursache fuer "Invalid Queue Size":
 * ein als 8-Byte-Zugriff gelesenes CAP-Register lieferte vermutlich
 * einen falschen/unvollstaendigen Wert, wodurch MQES falsch
 * extrahiert wurde. */
static uint64_t reg_r64(struct nvme_laufwerk* l, uint32_t off) {
    uint32_t lo = reg_r32(l, off);
    uint32_t hi = reg_r32(l, off + 4);
    return ((uint64_t)hi << 32) | lo;
}
static void reg_w64(struct nvme_laufwerk* l, uint32_t off, uint64_t wert) {
    reg_w32(l, off, (uint32_t)(wert & 0xFFFFFFFFu));
    reg_w32(l, off + 4, (uint32_t)(wert >> 32));
}

/* Dieselbe robuste NOCACHE-Behandlung wie bei xHCI/AHCI (siehe dort,
 * XHCI_REAL_HARDWARE_BUG.md) — kleine Dopplung statt gemeinsamer
 * Funktion, passt zum bisherigen Projektstil. */
static void mmio_bereich_mappen(uint64_t phys_basis, uint64_t groesse) {
    uint64_t start = phys_basis & ~0xFFFULL;
    uint64_t ende = (phys_basis + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t addr = start; addr < ende; addr += 0x1000ULL) {
        vmm_map_page(addr, addr, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
    }
}

/* PRP1/PRP2(+Liste) fuer einen Datenpuffer beliebiger Ausrichtung/
 * Laenge aufbauen (Physical Region Page, NVMe-Spezifikation 4.4).
 *
 * Frueher reichte PRP1+PRP2 allein, weil unsere Transfers nie mehr
 * als eine 4K-Seite brauchten — bis Phase 8.5s FSInfo-Zaehlschleife
 * anfing, bis zu 32 Sektoren (16 KB) auf einmal zu lesen. Ab mehr als
 * zwei Seiten braucht es eine ECHTE PRP-Liste (ein eigener,
 * seitenausgerichteter Puffer mit einem 8-Byte-Zeiger pro weiterer
 * Seite) — genau das baut diese Funktion jetzt zusaetzlich. */
#define NVME_PRP_LISTE_MAX_EINTRAEGE 64   /* bis zu 64*4KB=256KB —
                                           * grosszuegig ueber den
                                           * tatsaechlichen Bedarf
                                           * (Phase 8.5 braucht
                                           * hoechstens 16KB) hinaus */
static uint64_t* prp_liste = 0;

static int prp_bauen(void* daten, uint32_t laenge, uint64_t* prp1, uint64_t* prp2) {
    uint64_t phys = dma_phys(daten);
    *prp1 = phys;

    uint64_t seiten_rest = NVME_SEITE - (phys % NVME_SEITE);
    if (laenge <= seiten_rest) {
        *prp2 = 0;
        return 0;
    }

    uint64_t rest = laenge - seiten_rest;
    uint64_t zweite_seite = (phys - (phys % NVME_SEITE)) + NVME_SEITE;

    if (rest <= NVME_SEITE) {
        /* Passt noch direkt in PRP1+PRP2, keine Liste noetig. */
        *prp2 = zweite_seite;
        return 0;
    }

    /* Braucht eine echte PRP-Liste: PRP1 deckt weiterhin den ersten
     * (moeglicherweise nicht seitenausgerichteten) Teil ab, PRP2
     * zeigt jetzt auf die Liste statt direkt auf eine Datenseite —
     * die Liste selbst enthaelt die (ab hier garantiert
     * seitenausgerichteten) Adressen aller weiteren Seiten. */
    if (!prp_liste) {
        prp_liste = (uint64_t*)dma_alloc(NVME_PRP_LISTE_MAX_EINTRAEGE * sizeof(uint64_t), NVME_SEITE);
        if (!prp_liste) return -1;
    }

    uint32_t benoetigte_seiten = (uint32_t)((rest + NVME_SEITE - 1) / NVME_SEITE);
    if (benoetigte_seiten > NVME_PRP_LISTE_MAX_EINTRAEGE) return -1;   /* wirklich zu gross */

    for (uint32_t i = 0; i < benoetigte_seiten; i++) {
        prp_liste[i] = zweite_seite + (uint64_t)i * NVME_SEITE;
    }

    *prp2 = dma_phys(prp_liste);
    return 0;
}

static int warteschlange_anlegen(struct nvme_queue* q, uint32_t tiefe) {
    q->sq = (struct nvme_cmd*)dma_alloc((size_t)tiefe * sizeof(struct nvme_cmd), NVME_SEITE);
    q->cq = (struct nvme_cpl*)dma_alloc((size_t)tiefe * sizeof(struct nvme_cpl), NVME_SEITE);
    if (!q->sq || !q->cq) return -1;
    memset(q->sq, 0, (size_t)tiefe * sizeof(struct nvme_cmd));
    memset(q->cq, 0, (size_t)tiefe * sizeof(struct nvme_cpl));
    q->tiefe = tiefe;
    q->sq_tail = 0;
    q->cq_head = 0;
    q->phase = 1;   /* Hardware fuellt eine frische Warteschlange mit Phase=1 auf */
    return 0;
}

/* Ein Kommando in die Admin- oder I/O-Warteschlange einreihen,
 * Doorbell klingeln, auf die Antwort in der zugehoerigen Completion-
 * Queue POLLEN (kein Interrupt, siehe nvme.h) und deren Status-Feld
 * zurueckgeben (0 = Erfolg). */
static int kommando_ausfuehren(struct nvme_laufwerk* l, struct nvme_queue* q,
                               struct nvme_cmd* cmd) {
    uint16_t cid = l->naechste_cid++;
    cmd->cdw0 = (cmd->cdw0 & 0x0000FFFFu) | ((uint32_t)cid << 16);

    memcpy(&q->sq[q->sq_tail], cmd, sizeof(struct nvme_cmd));
    q->sq_tail = (q->sq_tail + 1) % q->tiefe;

    reg_w32(l, NVME_REG_DOORBELLS + q->sq_doorbell_offset, q->sq_tail);

    for (uint32_t i = 0; i < 20000000u; i++) {
        struct nvme_cpl* c = &q->cq[q->cq_head];
        int phase_bit = c->status & 1;
        if (phase_bit == q->phase) {
            uint16_t status_feld = (c->status >> 1) & 0x7FFFu;

            q->cq_head++;
            if (q->cq_head >= q->tiefe) {
                q->cq_head = 0;
                q->phase = !q->phase;   /* Umlauf — Phase-Tag dreht sich um */
            }
            reg_w32(l, NVME_REG_DOORBELLS + q->cq_doorbell_offset, q->cq_head);

            if (status_feld != 0) {
                /* Statuscode aufschluesseln (NVMe-Spezifikation 4.6.1):
                 * Bits 10:8 = Status Code Type (0=generisch, 1=Kommando-
                 * spezifisch, 2=Medienfehler, ...), Bits 7:0 = Status
                 * Code selbst — damit ist beim naechsten Fehlschlag auf
                 * Anhieb erkennbar, WAS genau der Controller ablehnt,
                 * statt nur "irgendwas war falsch". */
                uint8_t sc_typ = (uint8_t)((status_feld >> 8) & 0x7);
                uint8_t sc = (uint8_t)(status_feld & 0xFF);
                const char* hex = "0123456789ABCDEF";
                char zeile[64];
                int p = 0;
                const char* txt = "[nvme] Fehlerstatus: Typ="; int j = 0;
                while (txt[j]) zeile[p++] = txt[j++];
                zeile[p++] = hex[sc_typ & 0xF];
                const char* txt2 = " Code=0x"; j = 0;
                while (txt2[j]) zeile[p++] = txt2[j++];
                zeile[p++] = hex[(sc >> 4) & 0xF];
                zeile[p++] = hex[sc & 0xF];
                zeile[p] = 0;
                serial_debug_print(zeile);
                serial_debug_putc('\n');

                /* ZUSATZ (2026-09-27, siehe Chat-Verlauf "NVME
                 * speicherbug"): der User meldete Fehlerstatus
                 * Typ=0/Code=0x13 ("Invalid PRP Offset") auf echter
                 * Hardware, mitten im normalen Betrieb (Desktop schon
                 * sichtbar) -- die PRP-Aufbaulogik in prp_bauen() sieht
                 * bei Code-Durchsicht spezifikationskonform aus
                 * (Offset nur bei PRP1 erlaubt, alle Listeneintraege
                 * seitenausgerichtet), ein blinder Fix waere reine
                 * Vermutung. Deshalb hier zusaetzlich alle fuer die
                 * Diagnose noetigen Rohdaten des fehlgeschlagenen
                 * Kommandos ausgeben -- opcode, PRP1/PRP2 (die
                 * tatsaechlich an den Controller gesendeten
                 * Adressen) sowie LBA/NLB -- damit sich beim naechsten
                 * Auftreten sofort sehen laesst, ob z.B. PRP1 entgegen
                 * der Erwartung doch nicht seitenkonform ist oder ein
                 * Mapping-Fehler (dma_phys() liefert 0) vorliegt,
                 * statt erneut zu raten. */
                serial_debug_print("[nvme]   OPC="); serial_debug_put_hex(cmd->cdw0 & 0xFF, 2);
                serial_debug_print(" PRP1="); serial_debug_put_hex(cmd->prp1, 16);
                serial_debug_print(" PRP2="); serial_debug_put_hex(cmd->prp2, 16);
                serial_debug_print(" LBA="); serial_debug_put_hex(cmd->cdw10, 8);
                serial_debug_print(" NLB="); serial_debug_put_hex(cmd->cdw12 & 0xFFFF, 4);
                serial_debug_putc('\n');
            }
            return status_feld != 0 ? -1 : 0;
        }
    }

    serial_debug_print("[nvme] Kommando: Zeitlimit (keine Antwort im Completion-Queue).\n");
    return -1;
}

static int laufwerk_initialisieren(struct nvme_laufwerk* l, struct pci_device* controller) {
    uint64_t bar_phys = pci_bar_mmio_adresse(controller, 0);
    if (bar_phys == 0) {
        serial_debug_print("[nvme] BAR0 ungueltig.\n");
        return 0;
    }
    l->mmio_basis = (uint8_t*)(uintptr_t)bar_phys;
    mmio_bereich_mappen(bar_phys, 0x2000);   /* Register + Doorbells fuer Admin+eine I/O-Queue */

    pci_bus_mastering_aktivieren(controller);

    uint64_t cap = reg_r64(l, NVME_REG_CAP);
    uint32_t dstrd = (uint32_t)((cap >> 32) & 0xF);
    l->doorbell_stride = 4u << dstrd;
    uint32_t timeout_500ms = (uint32_t)((cap >> 24) & 0xFF);
    if (timeout_500ms == 0) timeout_500ms = 20;   /* grosszuegiger Ersatzwert (10s) */

    /* CAP.MQES (Bits 15:0, 0-basiert) — die groesste Warteschlangen-
     * groesse, die dieser Controller ueberhaupt zulaesst. Frueher hier
     * nie ausgelesen: es wurde blind NVME_QUEUE_TIEFE (64) angenommen,
     * per AQA UND beim Create-I/O-Queue-Kommando. Ein Controller mit
     * kleinerem MQES als 63 (0-basiert) haette das Create-I/O-Queue-
     * Kommando dann zurecht mit einem Fehlerstatus abgelehnt — genau
     * das gemeldete Symptom. */
    uint32_t mqes = (uint32_t)(cap & 0xFFFFu);
    uint32_t queue_tiefe = NVME_QUEUE_TIEFE_WUNSCH;
    if (mqes + 1 < queue_tiefe) queue_tiefe = mqes + 1;
    if (queue_tiefe < 2) queue_tiefe = 2;   /* Sicherheitsnetz, falls MQES=0 gemeldet wird */

    {
        const char* hex = "0123456789ABCDEF";
        char zeile[80];
        int p = 0;
        const char* txt = "[nvme] CAP="; int j = 0;
        while (txt[j]) zeile[p++] = txt[j++];
        for (int nib = 15; nib >= 0; nib--) zeile[p++] = hex[(int)((cap >> (nib * 4)) & 0xF)];
        const char* txt2 = " MQES="; j = 0;
        while (txt2[j]) zeile[p++] = txt2[j++];
        for (int nib = 3; nib >= 0; nib--) zeile[p++] = hex[(int)((mqes >> (nib * 4)) & 0xF)];
        const char* txt3 = " gewaehlte_Tiefe="; j = 0;
        while (txt3[j]) zeile[p++] = txt3[j++];
        for (int nib = 3; nib >= 0; nib--) zeile[p++] = hex[(int)((queue_tiefe >> (nib * 4)) & 0xF)];
        zeile[p] = 0;
        serial_debug_print(zeile);
        serial_debug_putc('\n');
    }

    /* Controller anhalten, falls er (z.B. von einem vorherigen
     * Bootversuch/BIOS) schon aktiv ist — CC/ASQ/ACQ duerfen laut
     * Spezifikation nur bei CC.EN=0 geschrieben werden. */
    if (reg_r32(l, NVME_REG_CC) & NVME_CC_EN) {
        reg_w32(l, NVME_REG_CC, reg_r32(l, NVME_REG_CC) & ~NVME_CC_EN);
        for (uint32_t i = 0; i < timeout_500ms * 50000u; i++) {
            if (!(reg_r32(l, NVME_REG_CSTS) & NVME_CSTS_RDY)) break;
        }
    }

    if (warteschlange_anlegen(&l->admin, queue_tiefe) != 0) {
        serial_debug_print("[nvme] Admin-Warteschlangen-Allokation fehlgeschlagen.\n");
        return 0;
    }
    l->admin.sq_doorbell_offset = 0;                          /* SQ0TDBL */
    l->admin.cq_doorbell_offset = l->doorbell_stride;         /* CQ0HDBL */

    reg_w32(l, NVME_REG_AQA, ((uint32_t)(queue_tiefe - 1) << 16)
                            | (uint32_t)(queue_tiefe - 1));
    reg_w64(l, NVME_REG_ASQ, dma_phys(l->admin.sq));
    reg_w64(l, NVME_REG_ACQ, dma_phys(l->admin.cq));

    /* Controller-Konfiguration: IOSQES=6 (2^6=64 Byte, Kommandogroesse),
     * IOCQES=4 (2^4=16 Byte, Ergebnisgroesse), MPS=0 (4096-Byte-Seiten,
     * passt zu unserer NVME_SEITE-Annahme), CSS=0 (NVM-Befehlssatz).
     *
     * IOSQES gehoert an Bit 16, IOCQES an Bit 20 (NVMe-Spezifikation
     * 3.1.5 bzw. z.B. Linux' nvme.h: NVME_CC_IOSQES_SHIFT=16,
     * NVME_CC_IOCQES_SHIFT=20) — hier standen beide Werte vertauscht:
     * IOSQES(6) landete auf Bit 20, IOCQES(4) auf Bit 16. QEMUs
     * nvme_create_cq() prueft beide Felder explizit gegen die fest
     * verdrahteten Werte 6/4 (siehe eigener Quelltext, hw/nvme/ctrl.c)
     * und lehnt bei Abweichung mit GENAU Typ=1/Code=0x02 ab — exakt
     * das gemeldete Symptom, unabhaengig von der tatsaechlichen
     * Warteschlangengroesse. */
    uint32_t cc = (4u << 20) | (6u << 16) | (0u << 7) | (0u << 4) | NVME_CC_EN;
    reg_w32(l, NVME_REG_CC, cc);

    int bereit = 0;
    for (uint32_t i = 0; i < timeout_500ms * 50000u; i++) {
        if (reg_r32(l, NVME_REG_CSTS) & NVME_CSTS_RDY) { bereit = 1; break; }
    }
    if (!bereit) {
        serial_debug_print("[nvme] Controller wurde nach CC.EN nicht bereit (CSTS.RDY).\n");
        return 0;
    }

    /* IDENTIFY CONTROLLER (CNS = 1): MDTS (Byte 77) = groesste Uebertragung je Befehl als
     * 2^MDTS Seiten der Mindestgroesse (CAP.MPSMIN, hier 4 KB), 0 = unbegrenzt. Bisher nicht
     * gelesen; die Befehle waren klein genug. Jetzt kommen groessere zusammenhaengende Lesungen
     * (fat32.c), deshalb wird hier geteilt. Ohne Antwort: vorsichtig 32 KB. */
    l->max_sektoren = 64;
    {
        static uint8_t idc[NVME_SEITE] __attribute__((aligned(4096)));
        memset(idc, 0, sizeof(idc));
        struct nvme_cmd c1;
        memset(&c1, 0, sizeof(c1));
        c1.cdw0 = NVME_ADMIN_IDENTIFY;
        uint64_t q1, q2;
        prp_bauen(idc, sizeof(idc), &q1, &q2);
        c1.prp1 = q1; c1.prp2 = q2;
        c1.cdw10 = 1;
        if (kommando_ausfuehren(l, &l->admin, &c1) == 0) {
            l->dsm = (idc[520] >> 2) & 1;
            uint32_t mdts = idc[77];
            uint32_t bytes = (mdts == 0 || mdts > 6) ? 256u * 1024u : (4096u << mdts);
            if (bytes > 256u * 1024u) bytes = 256u * 1024u;
            l->max_bytes = bytes;
            l->max_sektoren = bytes / 512u;
            int n = 40;
            for (int i = 0; i < 40; i++) { char c = (char)idc[24 + i]; l->modell[i] = (c >= 32 && c < 127) ? c : ' '; }
            while (n > 0 && l->modell[n - 1] == ' ') n--;
            l->modell[n] = 0;
        }
    }

    /* IDENTIFY NAMESPACE (NSID 1) — liefert u.a. NSZE (Gesamtzahl
     * logischer Bloecke). Nur EIN Namespace wird unterstuetzt, siehe
     * nvme.h. */
    static uint8_t identify_puffer[NVME_SEITE] __attribute__((aligned(4096)));
    memset(identify_puffer, 0, sizeof(identify_puffer));

    struct nvme_cmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0 = NVME_ADMIN_IDENTIFY;
    cmd.nsid = 1;
    uint64_t prp1, prp2;
    prp_bauen(identify_puffer, sizeof(identify_puffer), &prp1, &prp2);
    cmd.prp1 = prp1;
    cmd.prp2 = prp2;
    cmd.cdw10 = 0;   /* CNS = 0: Identify Namespace */

    if (kommando_ausfuehren(l, &l->admin, &cmd) != 0) {
        serial_debug_print("[nvme] IDENTIFY NAMESPACE fehlgeschlagen.\n");
        return 0;
    }

    uint64_t nsze;
    memcpy(&nsze, identify_puffer, 8);   /* NSZE: erste 8 Byte der Identify-Namespace-Struktur */
    if (nsze == 0) {
        serial_debug_print("[nvme] Namespace 1 existiert nicht (NSZE=0).\n");
        return 0;
    }
    l->sektor_anzahl = nsze;
    /* Nov 2026: Sektorgroesse aus dem aktiven LBA-Format (FLBAS Bits 3:0 -> LBAF-Tabelle ab Byte 128, LBADS Bits 23:16).
     * Vorher fest 512 - ein auf 4096 Byte formatierter Namespace las/schrieb dann das Achtfache in zu kleine Puffer. */
    {
        uint32_t fmt = identify_puffer[26] & 0x0F;
        uint32_t lbaf; memcpy(&lbaf, identify_puffer + 128 + fmt * 4, 4);
        uint32_t lbads = (lbaf >> 16) & 0xFF;
        l->sb = (lbads >= 9 && lbads <= 16) ? (1u << lbads) : 512u;
        if (l->sb != 512u) serial_debug_print("[nvme] Namespace mit 4096-Byte-Sektoren (4Kn) - wird umgerechnet.\n");
        uint32_t mb = l->max_bytes ? l->max_bytes : 256u * 1024u;
        l->max_sektoren = mb / l->sb; if (!l->max_sektoren) l->max_sektoren = 1;
    }

    /* I/O-Warteschlangenpaar anlegen — Queue-ID 1, siehe nvme.h
     * (bewusst nur eine). Reihenfolge laut Spezifikation: erst die
     * Completion-Queue, dann die Submission-Queue (die auf die CQ
     * verweist). */
    if (warteschlange_anlegen(&l->io, queue_tiefe) != 0) {
        serial_debug_print("[nvme] I/O-Warteschlangen-Allokation fehlgeschlagen.\n");
        return 0;
    }
    l->io.sq_doorbell_offset = 2u * l->doorbell_stride;   /* SQ1TDBL */
    l->io.cq_doorbell_offset = 3u * l->doorbell_stride;   /* CQ1HDBL */

    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0 = NVME_ADMIN_CREATE_CQ;
    cmd.prp1 = dma_phys(l->io.cq);
    cmd.cdw10 = ((uint32_t)(queue_tiefe - 1) << 16) | 1u;   /* QSIZE | QID=1 */
    cmd.cdw11 = 1u;   /* PC=1 (physisch zusammenhaengend), IEN=0 (kein Interrupt) */
    if (kommando_ausfuehren(l, &l->admin, &cmd) != 0) {
        serial_debug_print("[nvme] Create I/O Completion Queue fehlgeschlagen.\n");
        return 0;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0 = NVME_ADMIN_CREATE_SQ;
    cmd.prp1 = dma_phys(l->io.sq);
    cmd.cdw10 = ((uint32_t)(queue_tiefe - 1) << 16) | 1u;   /* QSIZE | QID=1 */
    cmd.cdw11 = (1u << 16) | 1u;   /* CQID=1 (Bits 31:16) | PC=1 */
    if (kommando_ausfuehren(l, &l->admin, &cmd) != 0) {
        serial_debug_print("[nvme] Create I/O Submission Queue fehlgeschlagen.\n");
        return 0;
    }

    l->vorhanden = 1;
    return 1;
}

void nvme_init(void) {
    memset(laufwerke, 0, sizeof(laufwerke));
    laufwerke_gesamt = 0;

    static const char* namen[NVME_MAX_LAUFWERKE] = { "nvme0n1", "nvme1n1", "nvme2n1", "nvme3n1" };

    int ab_index = 0;
    struct pci_device* controller;
    while (laufwerke_gesamt < NVME_MAX_LAUFWERKE &&
          (controller = pci_finde_klasse(0x01, 0x08, ab_index)) != 0) {
        /* Direkt HINTER den gerade gefundenen Eintrag weitersuchen —
         * NICHT einfach "1" fest setzen (das war der Bug: ab_index=1
         * fand denselben Controller bei jedem Schleifendurchlauf
         * erneut, wenn er nicht zufaellig an Listenposition 0 stand —
         * derselbe Controller wurde dadurch bis zu NVME_MAX_LAUFWERKE-
         * mal initialisiert). */
        ab_index = pci_geraet_index(controller) + 1;

        struct nvme_laufwerk* l = &laufwerke[laufwerke_gesamt];
        if (laufwerk_initialisieren(l, controller)) {
            blockdev_registrieren(namen[laufwerke_gesamt], l->sektor_anzahl,
                                  l->sb ? l->sb : 512, NVME_DRIVE_BASIS + laufwerke_gesamt);
            laufwerke_gesamt++;
        }
    }

    if (laufwerke_gesamt == 0) {
        serial_debug_print("[nvme] Kein NVMe-Laufwerk gefunden.\n");
    }
}

int nvme_device_present(int drive) {
    int idx = drive - NVME_DRIVE_BASIS;
    if (idx < 0 || idx >= laufwerke_gesamt) return 0;
    return laufwerke[idx].vorhanden;
}

uint64_t nvme_sektor_anzahl(int drive) {
    int idx = drive - NVME_DRIVE_BASIS;
    if (idx < 0 || idx >= laufwerke_gesamt) return 0;
    return laufwerke[idx].sektor_anzahl * ((laufwerke[idx].sb ? laufwerke[idx].sb : 512u) / 512u);   /* in 512-Byte-Einheiten */
}

static int nvme_transfer_roh(int drive, uint64_t lba, uint32_t count, void* buf, int schreiben);

/* Bounce-Puffer fuer nicht dword-ausgerichtete Aufrufer-Puffer.
 *
 * Echter Hardware-Befund (Foto, 2026-10-01): "[nvme] Fehlerstatus: Typ=0
 * Code=0x13" (Invalid PRP Offset) bei OPC=02 (Read), PRP1=...7E1FDE8D —
 * PRP1 endet auf ...D (Bits 1:0 = 01). Die NVMe-Spezifikation verlangt
 * fuer PRP1 einen DWORD-ausgerichteten Offset (Bits 1:0 muessen 0 sein);
 * die Seitenaufteilung in prp_bauen() war dagegen korrekt (PRP2 war die
 * naechste seitenausgerichtete Seite, wie erwartet). Der eigentliche
 * Fehler liegt beim AUFRUFER: irgendein Lesevorgang uebergibt einen
 * Puffer mit ungerader Adresse (z.B. ein Feld mitten in einer Struktur
 * oder ein Byte-Puffer an beliebigem Offset). Bei ATA/AHCI ist das
 * erlaubt bzw. wird toleriert, bei NVMe nicht -- und QEMUs NVMe-Emulation
 * prueft das nicht streng, deshalb nie in QEMU aufgefallen.
 *
 * Systemischer Fix im Treiber statt Suche nach jedem einzelnen Aufrufer:
 * ist die Adresse nicht durch 4 teilbar, laeuft der Transfer ueber einen
 * seitenausgerichteten Bounce-Puffer (bei Bedarf in Teilstuecken). */
#define NVME_BOUNCE_BYTES 32768u  /* 32 KB pro Teilstueck */
static uint8_t* nvme_bounce = 0;

/* lba/count in Sektoren des Namespace (512 oder 4096 Byte; ata.c rechnet bei 4Kn um) */
static int nvme_transfer(int drive, uint64_t lba, uint32_t count, void* buf, int schreiben) {
    if ((((uint64_t)(uintptr_t)buf) & 3u) == 0) {
        return nvme_transfer_roh(drive, lba, count, buf, schreiben);
    }
    int idx = drive - NVME_DRIVE_BASIS;
    if (idx < 0 || idx >= laufwerke_gesamt || !laufwerke[idx].vorhanden) return -1;
    uint32_t sb = laufwerke[idx].sb ? laufwerke[idx].sb : 512u;
    uint32_t je = NVME_BOUNCE_BYTES / sb;

    if (!nvme_bounce) {
        nvme_bounce = (uint8_t*)dma_alloc(NVME_BOUNCE_BYTES, NVME_SEITE);
        if (!nvme_bounce) {
            serial_debug_print("[nvme] Kein Bounce-Puffer fuer unausgerichteten Transfer.\n");
            return -1;
        }
    }

    uint8_t* b = (uint8_t*)buf;
    while (count > 0) {
        uint32_t n = (count > je) ? je : count;
        if (schreiben) {
            memcpy(nvme_bounce, b, n * sb);
            if (nvme_transfer_roh(drive, lba, n, nvme_bounce, 1) != 0) return -1;
        } else {
            if (nvme_transfer_roh(drive, lba, n, nvme_bounce, 0) != 0) return -1;
            memcpy(b, nvme_bounce, n * sb);
        }
        b += n * sb;
        lba += n;
        count -= n;
    }
    return 0;
}

static int nvme_transfer_roh(int drive, uint64_t lba, uint32_t count, void* buf, int schreiben) {
    int idx = drive - NVME_DRIVE_BASIS;
    if (idx < 0 || idx >= laufwerke_gesamt || !laufwerke[idx].vorhanden) return -1;
    struct nvme_laufwerk* l = &laufwerke[idx];

    /* groesser als MDTS/PRP-Liste erlaubt: in Teilbefehlen */
    uint32_t sb = l->sb ? l->sb : 512u;
    uint32_t maxs = l->max_sektoren ? l->max_sektoren : 64;
    while (count > maxs) {
        int r = nvme_transfer_roh(drive, lba, maxs, buf, schreiben);
        if (r != 0) return r;
        buf = (uint8_t*)buf + (uint64_t)maxs * sb; lba += maxs; count -= maxs;
    }

    uint64_t prp1, prp2;
    if (prp_bauen(buf, count * sb, &prp1, &prp2) != 0) {
        /* Nach dem PRP-Listen-Fix oben nur noch bei WIRKLICH riesigen
         * Transfers (> NVME_PRP_LISTE_MAX_EINTRAEGE Seiten, siehe
         * prp_bauen()) — bei unseren tatsaechlichen Aufrufgroessen
         * (FAT32-Cluster, Phase-8.5-Batch-Lesevorgaenge) sollte das
         * nicht mehr vorkommen. */
        serial_debug_print("[nvme] Transfer zu gross fuer PRP1+PRP2+Liste.\n");
        return -1;
    }

    struct nvme_cmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0 = schreiben ? NVME_CMD_WRITE : NVME_CMD_READ;
    cmd.nsid = 1;
    cmd.prp1 = prp1;
    cmd.prp2 = prp2;
    cmd.cdw10 = (uint32_t)(lba & 0xFFFFFFFFu);
    cmd.cdw11 = (uint32_t)(lba >> 32);   /* obere 32 Bit der LBA (Platten ueber 2 TB) */
    cmd.cdw12 = (count > 0) ? (count - 1) : 0;   /* NLB ist 0-basiert */

    return kommando_ausfuehren(l, &l->io, &cmd);
}

int nvme_read_sectors(int drive, uint64_t lba, uint32_t count, void* buf) {
    return nvme_transfer(drive, lba, count, buf, 0);
}

int nvme_write_sectors(int drive, uint64_t lba, uint32_t count, const void* buf) {
    return nvme_transfer(drive, lba, count, (void*)buf, 1);
}


/* TRIM (Dez 2026): NVMe Dataset Management, Attribut "Deallocate". Bereiche in echten Sektoren (Blocken) des Namespace.
 * Eigene Umsetzung nach NVMe-Spezifikation. Je Befehl bis 256 Bereiche zu 16 Byte (eine Seite). */
int nvme_trim_unterstuetzt(int drive) {
    int idx = drive - NVME_DRIVE_BASIS;
    return idx >= 0 && idx < laufwerke_gesamt && laufwerke[idx].vorhanden && laufwerke[idx].dsm;
}
int nvme_trim(int drive, const struct trim_bereich* r, int n) {
    int idx = drive - NVME_DRIVE_BASIS;
    if (idx < 0 || idx >= laufwerke_gesamt || !laufwerke[idx].vorhanden) return -1;
    struct nvme_laufwerk* l = &laufwerke[idx];
    if (!l->dsm) return -2;
    static uint8_t puf[NVME_SEITE] __attribute__((aligned(4096)));
    int ein = 0;
    for (int i = 0; i < n; ) {
        memset(puf, 0, sizeof(puf));
        int e = 0;
        while (i < n && e < 256) {
            uint64_t lba = r[i].lba, rest = r[i].anzahl;
            while (rest > 0 && e < 256) {
                uint32_t k = rest > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)rest;
                uint8_t* z = puf + e * 16;
                memcpy(z + 4, &k, 4);
                memcpy(z + 8, &lba, 8);
                e++; lba += k; rest -= k;
            }
            if (rest > 0) { /* voll: Rest als neuer erster Eintrag der naechsten Runde */
                ein = 1;
                struct nvme_cmd cmd; memset(&cmd, 0, sizeof(cmd));
                cmd.cdw0 = 0x09; cmd.nsid = 1;
                uint64_t p1, p2; prp_bauen(puf, sizeof(puf), &p1, &p2);
                cmd.prp1 = p1; cmd.prp2 = p2; cmd.cdw10 = (uint32_t)(e - 1); cmd.cdw11 = 1u << 2;
                if (kommando_ausfuehren(l, &l->io, &cmd) != 0) return -1;
                struct trim_bereich teil = { lba, rest };
                if (nvme_trim(drive, &teil, 1) != 0) return -1;
                if (i + 1 < n && nvme_trim(drive, r + i + 1, n - i - 1) != 0) return -1;
                return 0;
            }
            i++;
        }
        if (e == 0) break;
        ein = 1;
        struct nvme_cmd cmd; memset(&cmd, 0, sizeof(cmd));
        cmd.cdw0 = 0x09;   /* Dataset Management */
        cmd.nsid = 1;
        uint64_t p1, p2; prp_bauen(puf, sizeof(puf), &p1, &p2);
        cmd.prp1 = p1; cmd.prp2 = p2;
        cmd.cdw10 = (uint32_t)(e - 1);   /* NR: Anzahl Bereiche minus 1 */
        cmd.cdw11 = 1u << 2;             /* AD: Deallocate */
        if (kommando_ausfuehren(l, &l->io, &cmd) != 0) return -1;
    }
    (void)ein;
    return 0;
}

/* ─── Ruhezustand (S3, siehe s3.c) ───────────────────────────────────────────
 * Vor dem Schlafen: Flush, dann ordentliche Abschaltmeldung (CC.SHN=normal), wie NVMe-
 * Spezifikation 7.6.2 fuer Zustaende ohne Strom verlangt. */
void nvme_s3_ruhen(void) {
    for (int i = 0; i < laufwerke_gesamt; i++) {
        struct nvme_laufwerk* l = &laufwerke[i];
        if (!l->vorhanden) continue;
        struct nvme_cmd cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.cdw0 = 0x00;   /* NVM Flush */
        cmd.nsid = 1;
        if (kommando_ausfuehren(l, &l->io, &cmd) != 0) serial_debug_print("[nvme] S3: Flush fehlgeschlagen.\n");

        reg_w32(l, NVME_REG_CC, (reg_r32(l, NVME_REG_CC) & ~(3u << 14)) | (1u << 14));   /* SHN = 01 */
        for (int w = 0; w < 3000; w++) {
            if (((reg_r32(l, NVME_REG_CSTS) >> 2) & 3) == 2) break;   /* SHST = Shutdown complete */
            timer_busy_delay_ms(1);
        }
    }
}

/* Nach dem Aufwachen: Controller zuruecksetzen und wie in laufwerk_initialisieren() wieder
 * einrichten (Admin-Queues, danach I/O-Queue-Paar), ohne neue Speicherbereiche zu belegen. */
void nvme_s3_wecken(void) {
    for (int i = 0; i < laufwerke_gesamt; i++) {
        struct nvme_laufwerk* l = &laufwerke[i];
        if (!l->vorhanden) continue;

        uint64_t cap = reg_r64(l, NVME_REG_CAP);
        uint32_t t500 = (uint32_t)((cap >> 24) & 0xFF);
        if (t500 == 0) t500 = 20;

        reg_w32(l, NVME_REG_CC, 0);
        for (uint32_t w = 0; w < t500 * 500u; w++) {
            if (!(reg_r32(l, NVME_REG_CSTS) & NVME_CSTS_RDY)) break;
            timer_busy_delay_ms(1);
        }

        uint32_t tiefe = l->admin.tiefe;
        memset(l->admin.sq, 0, (size_t)tiefe * sizeof(struct nvme_cmd));
        memset(l->admin.cq, 0, (size_t)tiefe * sizeof(struct nvme_cpl));
        l->admin.sq_tail = 0; l->admin.cq_head = 0; l->admin.phase = 1;
        uint32_t tiefe_io = l->io.tiefe;
        memset(l->io.sq, 0, (size_t)tiefe_io * sizeof(struct nvme_cmd));
        memset(l->io.cq, 0, (size_t)tiefe_io * sizeof(struct nvme_cpl));
        l->io.sq_tail = 0; l->io.cq_head = 0; l->io.phase = 1;

        reg_w32(l, NVME_REG_AQA, ((tiefe - 1) << 16) | (tiefe - 1));
        reg_w64(l, NVME_REG_ASQ, dma_phys(l->admin.sq));
        reg_w64(l, NVME_REG_ACQ, dma_phys(l->admin.cq));
        reg_w32(l, NVME_REG_CC, (4u << 20) | (6u << 16) | NVME_CC_EN);
        int bereit = 0;
        for (uint32_t w = 0; w < t500 * 500u; w++) {
            if (reg_r32(l, NVME_REG_CSTS) & NVME_CSTS_RDY) { bereit = 1; break; }
            timer_busy_delay_ms(1);
        }
        if (!bereit) { serial_debug_print("[nvme] S3: Controller nicht bereit.\n"); l->vorhanden = 0; continue; }

        struct nvme_cmd cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.cdw0 = NVME_ADMIN_CREATE_CQ;
        cmd.prp1 = dma_phys(l->io.cq);
        cmd.cdw10 = ((tiefe_io - 1) << 16) | 1u;
        cmd.cdw11 = 1u;
        int r1 = kommando_ausfuehren(l, &l->admin, &cmd);
        memset(&cmd, 0, sizeof(cmd));
        cmd.cdw0 = NVME_ADMIN_CREATE_SQ;
        cmd.prp1 = dma_phys(l->io.sq);
        cmd.cdw10 = ((tiefe_io - 1) << 16) | 1u;
        cmd.cdw11 = (1u << 16) | 1u;
        int r2 = kommando_ausfuehren(l, &l->admin, &cmd);
        if (r1 || r2) { serial_debug_print("[nvme] S3: I/O-Queues nicht angelegt.\n"); l->vorhanden = 0; continue; }
        serial_debug_print("[nvme] S3: Controller wieder bereit.\n");
    }
}

/* ─── Gesundheit (SMART / Health Information, Log Page 02h) ─── Nov 2026
 * Get Log Page fuer den ganzen Controller (NSID FFFFFFFFh), 512 Byte. Felder nach
 * NVMe Base Specification, Abschnitt "SMART / Health Information": Byte 0 kritische
 * Warnungen, 1-2 Temperatur (Kelvin), 3 Reserve %, 4 Reserve-Schwelle %, 5 Abnutzung %,
 * 32/48 gelesene/geschriebene Dateneinheiten (je 1000 x 512 Byte), 112 Einschaltvorgaenge,
 * 128 Betriebsstunden, 144 unsichere Abschaltungen, 160 Medien-/Datenfehler. Die 128-Bit-
 * Zaehler werden auf ihre unteren 64 Bit gekuerzt. */
static uint64_t le64(const uint8_t* p) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = (v << 8) | p[i]; return v; }

int nvme_gesundheit_lesen(int drive, struct nvme_gesundheit* g) {
    int idx = drive - NVME_DRIVE_BASIS;
    memset(g, 0, sizeof(*g));
    if (idx < 0 || idx >= laufwerke_gesamt || !laufwerke[idx].vorhanden) return -1;
    struct nvme_laufwerk* l = &laufwerke[idx];
    static uint8_t log[NVME_SEITE] __attribute__((aligned(4096)));
    memset(log, 0, sizeof(log));
    struct nvme_cmd c;
    memset(&c, 0, sizeof(c));
    c.cdw0 = NVME_ADMIN_GET_LOG;
    c.nsid = 0xFFFFFFFFu;
    uint64_t q1, q2;
    prp_bauen(log, 512, &q1, &q2);
    c.prp1 = q1; c.prp2 = q2;
    c.cdw10 = 0x02u | ((512u / 4u - 1u) << 16);   /* LID 02h, NUMDL */
    if (kommando_ausfuehren(l, &l->admin, &c) != 0) return -1;
    g->gueltig = 1;
    g->warnung = log[0];
    uint32_t kelvin = (uint32_t)log[1] | ((uint32_t)log[2] << 8);
    g->temperatur_c = kelvin ? (int)kelvin - 273 : -1000;
    g->reserve = log[3];
    g->reserve_schwelle = log[4];
    g->abnutzung = log[5];
    g->gelesen_einheiten = le64(log + 32);
    g->geschrieben_einheiten = le64(log + 48);
    g->einschaltvorgaenge = le64(log + 112);
    g->betriebsstunden = le64(log + 128);
    g->unsicher_aus = le64(log + 144);
    g->medienfehler = le64(log + 160);
    return 0;
}

const char* nvme_modell(int drive) {
    int idx = drive - NVME_DRIVE_BASIS;
    if (idx < 0 || idx >= laufwerke_gesamt) return "";
    return laufwerke[idx].modell;
}
