/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "uhci.h"
#include "pci.h"
#include "dma.h"
#include "io.h"
#include "timer.h"
#include "string.h"
#include "serial.h"

/*
 * Siehe uhci.h fuer die Uebersicht. Register-Layout und TD/QH-Format
 * folgen der offiziellen UHCI-Spezifikation (Intel, 1996) — stabiler,
 * seit Jahrzehnten unveraenderter Standard, hier aus Fachwissen
 * umgesetzt statt nachgeschlagen.
 */

/* ─── I/O-Register-Offsets (16-Bit I/O-Space, BAR4) ─── */
#define UHCI_USBCMD     0x00
#define UHCI_USBSTS     0x02
#define UHCI_USBINTR    0x04
#define UHCI_FRNUM      0x06
#define UHCI_FRBASEADD  0x08
#define UHCI_SOFMOD     0x0C
#define UHCI_PORTSC1    0x10
#define UHCI_PORTSC2    0x12

#define UHCI_CMD_RUN       (1 << 0)
#define UHCI_CMD_HCRESET   (1 << 1)
#define UHCI_CMD_GRESET    (1 << 2)
#define UHCI_CMD_CF        (1 << 7)   /* Configure Flag */

#define UHCI_STS_HALTED    (1 << 5)

#define UHCI_PORTSC_CONNECT        (1 << 0)
#define UHCI_PORTSC_CONNECT_CHANGE (1 << 1)
#define UHCI_PORTSC_ENABLE         (1 << 2)
#define UHCI_PORTSC_ENABLE_CHANGE  (1 << 3)
#define UHCI_PORTSC_LOWSPEED       (1 << 8)
#define UHCI_PORTSC_RESET          (1 << 9)

/* ─── Transfer-Deskriptor (16 Byte, 16-Byte-ausgerichtet) ─── */
struct uhci_td {
    uint32_t link;      /* Bit0=Terminate, Bit1=QH(1)/TD(0), Bit2=Depth-First */
    uint32_t status;    /* Active, IOC, Error-Zaehler, Actual Length, ... */
    uint32_t token;     /* PID, Adresse, Endpoint, Toggle, Max Length */
    uint32_t puffer;    /* physische Adresse der Nutzdaten */
};

#define TD_LINK_TERMINATE  (1 << 0)
#define TD_LINK_QH         (1 << 1)
#define TD_LINK_DEPTH_FIRST (1 << 2)

#define TD_STATUS_ACTUAL_LEN_MASK 0x7FF
#define TD_STATUS_STALLED    (1 << 22)
#define TD_STATUS_ACTIVE     (1 << 23)
#define TD_STATUS_IOC        (1 << 24)
#define TD_STATUS_LOWSPEED   (1 << 26)
#define TD_STATUS_ERRCNT_SHIFT 27
#define TD_STATUS_SPD        (1 << 29)   /* Short Packet Detect */

#define TD_TOKEN_PID_IN    0x69
#define TD_TOKEN_PID_OUT   0xE1
#define TD_TOKEN_PID_SETUP 0x2D

/* ─── Queue Head (8 Byte, 16-Byte-ausgerichtet) ─── */
struct uhci_qh {
    uint32_t head_link;     /* naechstes Element in der Frame-Liste/QH-Kette */
    uint32_t element_link;  /* erstes TD dieser Warteschlange, oder Terminate = leer */
};

#define QH_LINK_TERMINATE (1 << 0)
#define QH_LINK_QH        (1 << 1)

/* ─── Zustand ─── */
static uint16_t io_basis = 0;
static struct pci_device* controller = 0;

static uint32_t* frame_liste = 0;         /* 1024 Eintraege, virt == phys (Identity-Map) */
static struct uhci_qh* async_qh = 0;      /* dauerhaft in jedem Frame verlinkt */

/* ─── Kleine Hilfsfunktionen fuer TD/QH-Erzeugung ─── */

static struct uhci_td* td_neu(void) {
    struct uhci_td* td = (struct uhci_td*)dma_alloc(sizeof(struct uhci_td), 16);
    return td;
}

static void td_fuellen(struct uhci_td* td, uint8_t pid, uint8_t adresse,
                       uint8_t endpoint, int toggle, uint16_t laenge,
                       void* puffer, int lowspeed) {
    td->link = TD_LINK_TERMINATE;   /* wird vom Aufrufer ggf. noch verkettet */

    uint32_t status = TD_STATUS_ACTIVE | (3u << TD_STATUS_ERRCNT_SHIFT);
    if (lowspeed) status |= TD_STATUS_LOWSPEED;
    td->status = status;

    uint32_t max_len_feld = (laenge == 0) ? 0x7FF : (uint32_t)(laenge - 1);
    uint32_t token = pid
                    | ((uint32_t)(adresse & 0x7F) << 8)
                    | ((uint32_t)(endpoint & 0xF) << 15)
                    | ((uint32_t)(toggle & 1) << 19)
                    | (max_len_feld << 21);
    td->token = token;

    td->puffer = puffer ? dma_phys(puffer) : 0;
}

/* ─── Zaehlschleifen-Delay statt Timer ───
 *
 * timer_sleep_ms()/timer_get_ticks() haengen vom PIT-Interrupt ab.
 * uhci_init() und der Boot-Zeit-Port-Reset laufen aber VOR sti()
 * (siehe kernel.c, Interrupts werden erst ganz am Ende des Boot-
 * Ablaufs eingeschaltet) — mit abgeschalteten Interrupts wuerde
 * timer_sleep_ms()s "hlt" fuer immer schlafen, weil nie ein Interrupt
 * kommt, der aufweckt. Deshalb hier dieselbe reine Zaehlschleife wie
 * ata_delay()/ata_wait_ready() an genau derselben Boot-Stelle schon
 * benutzen — funktioniert unabhaengig vom Interrupt-Zustand.
 *
 * Nicht praezise auf echte Millisekunden kalibriert (dafuer bräuchte
 * es einen bekannten CPU-Takt) — die Werte sind grosszuegig nach oben
 * abgeschaetzt. Sollten Ports auf echter Hardware unzuverlaessig
 * erkannt werden, waere eine zu kurze Wartezeit hier der erste
 * Verdaechtige. */
static void busy_delay(uint32_t iterationen) {
    volatile uint32_t x = 0;
    for (uint32_t i = 0; i < iterationen; i++) x++;
    (void)x;
}

/* ─── Registerzugriff ─── */

static uint16_t reg_r16(uint16_t offset) { return inw((uint16_t)(io_basis + offset)); }
static void reg_w16(uint16_t offset, uint16_t wert) { outw((uint16_t)(io_basis + offset), wert); }
static void reg_w32(uint16_t offset, uint32_t wert) { outl((uint16_t)(io_basis + offset), wert); }

/* ─── Initialisierung ─── */

int uhci_init(void) {
    serial_debug_print("[uhci] Suche Controller...\n");
    controller = pci_finde_klasse(0x0C, 0x03, 0);
    /* Prog-IF 0x00 = UHCI pruefen — Subklasse 0x03 (USB) kann auch
     * OHCI(0x10)/EHCI(0x20)/xHCI(0x30) sein, siehe pci.h-Kommentar. */
    while (controller && controller->prog_if != 0x00) {
        int naechster_index = 0;
        for (int i = 0; i < pci_geraete_anzahl(); i++) {
            if (pci_geraet_get(i) == controller) { naechster_index = i + 1; break; }
        }
        controller = pci_finde_klasse(0x0C, 0x03, naechster_index);
    }
    if (!controller) {
        serial_debug_print("[uhci] Kein UHCI-Controller gefunden.\n");
        return 0;
    }
    serial_debug_print("[uhci] Controller gefunden.\n");

    /* UHCI liegt konventionell an BAR4, im I/O-Space. */
    uint32_t bar4 = controller->bar[4];
    if (pci_bar_ist_mmio(bar4)) {
        serial_debug_print("[uhci] BAR4 ist MMIO statt I/O -- unerwartet, abgebrochen.\n");
        return 0;
    }
    io_basis = (uint16_t)pci_bar_io_port(bar4);
    if (io_basis == 0) {
        serial_debug_print("[uhci] BAR4 ist 0 -- kein I/O-Bereich zugewiesen.\n");
        return 0;
    }
    serial_debug_print("[uhci] I/O-Basis ermittelt.\n");

    pci_bus_mastering_aktivieren(controller);
    serial_debug_print("[uhci] Bus Mastering aktiviert.\n");

    /* Globaler Reset, dann kurz warten (Spezifikation: mind. 1 ms,
     * grosszuegig aufgerundet). */
    reg_w16(UHCI_USBCMD, UHCI_CMD_GRESET);
    busy_delay(2000000);
    reg_w16(UHCI_USBCMD, 0);
    serial_debug_print("[uhci] Globaler Reset fertig.\n");

    /* Host-Controller-Reset — setzt Register auf Standardwerte zurueck. */
    reg_w16(UHCI_USBCMD, UHCI_CMD_HCRESET);
    for (uint32_t i = 0; i < 2000000; i++) {
        if (!(reg_r16(UHCI_USBCMD) & UHCI_CMD_HCRESET)) break;
    }
    serial_debug_print("[uhci] Host-Controller-Reset fertig.\n");

    /* Frame-Liste: 1024 x 4 Byte = genau eine 4KB-Seite, von Natur
     * aus 4KB-ausgerichtet (siehe dma_alloc_page()). */
    frame_liste = (uint32_t*)dma_alloc_page();
    if (!frame_liste) {
        serial_debug_print("[uhci] Frame-Liste konnte nicht allokiert werden.\n");
        return 0;
    }
    serial_debug_print("[uhci] Frame-Liste allokiert.\n");

    /* Async-QH: dauerhaft leer (Element = Terminate), wird bei jedem
     * Control-Transfer kurzzeitig mit einer TD-Kette befuellt, siehe
     * uhci_control_transfer(). In JEDEN Frame-Listen-Eintrag verlinkt,
     * damit er garantiert innerhalb von maximal 1ms besucht wird —
     * bewusst vereinfacht (keine echte Intervall-Baum-Planung wie bei
     * Interrupt-Transfers spaeter noetig, siehe uhci.h). */
    async_qh = (struct uhci_qh*)dma_alloc(sizeof(struct uhci_qh), 16);
    if (!async_qh) {
        serial_debug_print("[uhci] Async-QH konnte nicht allokiert werden.\n");
        return 0;
    }
    async_qh->head_link = QH_LINK_TERMINATE;
    async_qh->element_link = QH_LINK_TERMINATE;

    uint32_t qh_phys = dma_phys(async_qh) | QH_LINK_QH;
    for (int i = 0; i < 1024; i++) frame_liste[i] = qh_phys;
    serial_debug_print("[uhci] Async-QH angelegt, Frame-Liste befuellt.\n");

    reg_w32(UHCI_FRBASEADD, dma_phys(frame_liste));
    reg_w16(UHCI_FRNUM, 0);
    outb((uint16_t)(io_basis + UHCI_SOFMOD), 0x40);   /* Standard-SOF-Wert laut Spezifikation */
    serial_debug_print("[uhci] Register FRBASEADD/FRNUM/SOFMOD gesetzt.\n");

    /* Controller starten. */
    reg_w16(UHCI_USBCMD, UHCI_CMD_RUN | UHCI_CMD_CF);
    serial_debug_print("[uhci] Run/Stop gesetzt, warte auf Anlauf...\n");

    {
        for (uint32_t i = 0; i < 2000000; i++) {
            if (!(reg_r16(UHCI_USBSTS) & UHCI_STS_HALTED)) break;
        }
    }
    serial_debug_print("[uhci] Warteschleife nach Run/Stop beendet.\n");

    int laeuft = (reg_r16(UHCI_USBSTS) & UHCI_STS_HALTED) ? 0 : 1;
    serial_debug_print(laeuft ? "[uhci] Controller laeuft.\n" : "[uhci] Controller haengt im Halted-Zustand.\n");
    return laeuft;
}

/* ─── Ports ─── */

int uhci_port_anzahl(void) { return 2; }

static uint16_t portsc_offset(int port) {
    return (port == 0) ? UHCI_PORTSC1 : UHCI_PORTSC2;
}

uint16_t uhci_port_status_roh(int port) {
    if (port < 0 || port > 1) return 0;
    return reg_r16(portsc_offset(port));
}

int uhci_port_geraet_verbunden(int port) {
    return (uhci_port_status_roh(port) & UHCI_PORTSC_CONNECT) != 0;
}

int uhci_port_ist_lowspeed(int port) {
    return (uhci_port_status_roh(port) & UHCI_PORTSC_LOWSPEED) != 0;
}

void uhci_port_reset_und_aktivieren(int port) {
    if (port < 0 || port > 1) return;
    uint16_t off = portsc_offset(port);

    /* Reset-Signal setzen, >=50ms halten (USB-Spezifikation) — siehe
     * busy_delay()-Kommentar oben zur Begruendung fuer Zaehlschleife
     * statt Timer. Grosszuegig bemessen. */
    reg_w16(off, UHCI_PORTSC_RESET);
    busy_delay(20000000);
    reg_w16(off, 0);
    busy_delay(3000000);   /* kurze Erholzeit, uebliche Praxis */

    /* Aenderungs-Bits quittieren (durch Zurueckschreiben geloescht)
     * und Port aktivieren, falls ein Geraet angeschlossen ist. */
    uint16_t status = reg_r16(off);
    status |= UHCI_PORTSC_CONNECT_CHANGE | UHCI_PORTSC_ENABLE_CHANGE;
    reg_w16(off, status);

    if (uhci_port_geraet_verbunden(port)) {
        status = reg_r16(off);
        reg_w16(off, status | UHCI_PORTSC_ENABLE);
        busy_delay(3000000);
    }
}

/* ─── Control-Transfer ─── */

int uhci_control_transfer(uint8_t adresse, uint8_t max_paketgroesse,
                          const void* setup_paket,
                          void* daten, uint16_t laenge, int richtung_in,
                          int lowspeed) {
    if (!async_qh) return -1;
    if (max_paketgroesse == 0) max_paketgroesse = 8;

    /* TD-Anzahl: 1 (Setup) + Datenphase-TDs + 1 (Status). Bei den
     * hier tatsaechlich vorkommenden Uebertragungen (Deskriptoren,
     * einige hundert Byte) reichen 16 Datenphase-TDs komfortabel
     * (16 * 64 Byte = 1024 Byte) — grosszuegig bemessen, ehrlich
     * geprueft statt stillschweigend anzunehmen. */
    #define UHCI_MAX_DATEN_TDS 16
    struct uhci_td* tds[2 + UHCI_MAX_DATEN_TDS];
    int td_anzahl = 0;

    /* Setup-Stufe — immer OUT, Toggle 0, 8 Byte. */
    struct uhci_td* setup_td = td_neu();
    if (!setup_td) return -1;
    td_fuellen(setup_td, TD_TOKEN_PID_SETUP, adresse, 0, 0, 8, (void*)setup_paket, lowspeed);
    tds[td_anzahl++] = setup_td;

    /* Datenstufe — in max_paketgroesse-Haeppchen aufgeteilt,
     * abwechselnder Toggle, beginnend bei 1. */
    int toggle = 1;
    uint16_t rest = laenge;
    uint8_t* daten_zeiger = (uint8_t*)daten;
    uint8_t daten_pid = richtung_in ? TD_TOKEN_PID_IN : TD_TOKEN_PID_OUT;

    while (rest > 0 && td_anzahl < 1 + UHCI_MAX_DATEN_TDS) {
        uint16_t stueck = (rest > max_paketgroesse) ? max_paketgroesse : rest;
        struct uhci_td* td = td_neu();
        if (!td) return -1;
        td_fuellen(td, daten_pid, adresse, 0, toggle, stueck, daten_zeiger, lowspeed);
        tds[td_anzahl++] = td;

        daten_zeiger += stueck;
        rest = (uint16_t)(rest - stueck);
        toggle ^= 1;
    }
    if (rest > 0) return -1;   /* Datenmenge zu gross fuer UHCI_MAX_DATEN_TDS */

    /* Statusstufe — Gegenrichtung zur Datenstufe (oder IN, wenn keine
     * Datenstufe da war), Toggle immer 1, Laenge 0. */
    uint8_t status_pid = (laenge > 0 && richtung_in) ? TD_TOKEN_PID_OUT : TD_TOKEN_PID_IN;
    struct uhci_td* status_td = td_neu();
    if (!status_td) return -1;
    td_fuellen(status_td, status_pid, adresse, 0, 1, 0, 0, lowspeed);
    /* Letztes TD der Kette bekommt IOC — nicht ausgewertet (wir
     * pollen), aber ehrlich gesetzt, falls spaeter mal ein
     * Interrupt-Handler dazukommt. */
    status_td->status |= TD_STATUS_IOC;
    tds[td_anzahl++] = status_td;

    /* TDs zu einer Kette verketten — Depth-First, damit der
     * Controller sie der Reihe nach abarbeitet statt zur naechsten
     * Frame-Liste-Position zu springen. */
    for (int i = 0; i < td_anzahl - 1; i++) {
        tds[i]->link = dma_phys(tds[i + 1]) | TD_LINK_DEPTH_FIRST;
    }
    tds[td_anzahl - 1]->link = TD_LINK_TERMINATE;

    /* Diagnose: alle vier Felder jedes TDs VOR dem Start ausgeben —
     * bleibt vorerst drin, wie die Status-Ausgabe danach. */
    {
        const char* hex = "0123456789ABCDEF";
        for (int i = 0; i < td_anzahl; i++) {
            char zeile[80];
            int p = 0;
            const char* txt = "[uhci]   TD "; int j = 0;
            while (txt[j]) zeile[p++] = txt[j++];
            zeile[p++] = (char)('0' + i);
            const char* felder[4] = { " link=", " status=", " token=", " puffer=" };
            uint32_t werte[4] = { tds[i]->link, tds[i]->status, tds[i]->token, tds[i]->puffer };
            for (int f = 0; f < 4; f++) {
                j = 0; while (felder[f][j]) zeile[p++] = felder[f][j++];
                for (int nib = 7; nib >= 0; nib--) zeile[p++] = hex[(werte[f] >> (nib * 4)) & 0xF];
            }
            zeile[p] = 0;
            serial_debug_print(zeile);
            serial_debug_putc('\n');
        }
    }

    /* In den Async-QH einhaengen — spaetestens beim naechsten Frame
     * (max. 1ms) faengt der Controller an. */
    async_qh->element_link = dma_phys(tds[0]);

    /* Warten bis fertig: letztes TD nicht mehr aktiv, ODER irgendein
     * TD einen Fehler zeigt. Zaehlschleife statt Timer — laeuft VOR
     * sti() (siehe busy_delay()-Kommentar oben), timer_get_ticks()
     * waere hier stehengeblieben und diese Schleife haette bei
     * echter Nicht-Antwort NIE aufgehoert. */
    int fehler = 0;
    int alle_fertig = 0;
    for (uint32_t iter = 0; iter < 5000000; iter++) {
        alle_fertig = 1;
        for (int i = 0; i < td_anzahl; i++) {
            uint32_t st = tds[i]->status;
            if (st & TD_STATUS_ACTIVE) { alle_fertig = 0; break; }
            if (st & TD_STATUS_STALLED) { fehler = 1; alle_fertig = 1; break; }
        }
        if (alle_fertig) break;
    }

    /* Diagnose: rohen Status jedes TDs ausgeben, bevor der Async-QH
     * geleert wird — hilft zu sehen, WORAN ein Transfer scheitert
     * (noch aktiv = Zeitlimit, Stall, CRC/Timeout, NAK, ...) statt
     * nur "hat nicht geklappt". Bleibt vorerst drin, waehrend wir
     * die ersten echten Geraete durchtesten — laesst sich spaeter
     * leicht wieder rausnehmen. */
    {
        const char* hex = "0123456789ABCDEF";
        for (int i = 0; i < td_anzahl; i++) {
            uint32_t st = tds[i]->status;
            char zeile[48];
            int p = 0;
            const char* txt = "[uhci]   TD ";
            int j = 0; while (txt[j]) zeile[p++] = txt[j++];
            zeile[p++] = (char)('0' + i);
            const char* txt2 = " status=";
            j = 0; while (txt2[j]) zeile[p++] = txt2[j++];
            for (int nib = 7; nib >= 0; nib--) {
                zeile[p++] = hex[(st >> (nib * 4)) & 0xF];
            }
            zeile[p] = 0;
            serial_debug_print(zeile);
            serial_debug_putc('\n');
        }
    }

    /* Async-QH wieder leeren, egal wie es ausging — sonst wuerde der
     * Controller beim naechsten Frame dieselbe (evtl. laengst
     * ueberschriebene) TD-Kette nochmal anfassen. */
    async_qh->element_link = QH_LINK_TERMINATE;

    if (fehler) {
        serial_debug_print("[uhci] Transfer: Stall erkannt.\n");
        return -1;
    }
    if (!alle_fertig) {
        serial_debug_print("[uhci] Transfer: Zeitlimit erreicht, keine Antwort.\n");
        return -1;
    }

    /* Uebertragene Datenmenge aus den Daten-TDs aufsummieren (nicht
     * Setup/Status, die zaehlen nicht zur Nutzdatenmenge). */
    int uebertragen = 0;
    for (int i = 1; i < td_anzahl - 1; i++) {
        uint32_t actual = tds[i]->status & TD_STATUS_ACTUAL_LEN_MASK;
        if (actual == TD_STATUS_ACTUAL_LEN_MASK) continue;   /* 0x7FF = 0 Byte laut Spezifikation */
        uebertragen += (int)(actual + 1);
    }
    return uebertragen;
}

/* Siehe uhci.h — fertiger usb_hc_ops-Satz fuer usb_hc_registrieren(). */
/* interrupt_endpunkt_einrichten/interrupt_bericht_abholen bleiben
 * NULL (nicht explizit gesetzt — Designated Initializers fuellen
 * fehlende Felder automatisch mit 0/NULL) — UHCI unterstuetzt noch
 * keine Interrupt-Transfers, siehe usb.h-Kommentar. usb_hid.c prueft
 * das selbst ab, kein Absturz, nur keine laufenden Eingaben ueber
 * UHCI. */
const struct usb_hc_ops uhci_ops = {
    .control_transfer = uhci_control_transfer,
    .port_anzahl = uhci_port_anzahl,
    .port_verbunden = uhci_port_geraet_verbunden,
    .port_lowspeed = uhci_port_ist_lowspeed,
    .port_reset = uhci_port_reset_und_aktivieren,
};
