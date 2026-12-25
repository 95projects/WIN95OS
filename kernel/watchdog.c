/* SPDX-License-Identifier: MPL-2.0 */
/* Copyright (c) 2026 Quadrat */
#include "watchdog.h"
#include "pci.h"
#include "vmm.h"
#include "timer.h"
#include "serial.h"
#include "config.h"
#include "io.h"

/* AMD-"EFCH"-Watchdog (Ryzen-Plattformen). Eigene Umsetzung; Register und Reihenfolge wurden als Hardware-Beschreibung
 * aus dem Linux-Treiber sp5100_tco (GPL-2.0) gelesen, kein Quelltext uebernommen (siehe HERKUNFT.md).
 *   PM-Register (MMIO 0xFED80300+i): 0x00 DECODEEN (Bit7 = Watchdog-Fenster an), 0x03 DECODEEN3 (Bits3:2 = gesperrt, Bits1:0 = Zeitaufloesung),
 *                                    0x04 ISACONTROL (Bit1 = ACPI-MMIO an)
 *   Watchdog-Register (an 0xFEB00000 oder 0xFED80B00): +0x00 Steuerung, +0x04 Zaehler (Sekunden). */
#define PM_MMIO        0xFED80300ull
#define WDT_ALT        0xFED80B00ull
#define WDT_PRIMAER    0xFEB00000ull
#define W_START   0x01u
#define W_FIRED   0x02u
#define W_RESET   0x04u
#define W_DISABLED 0x08u
#define W_TRIGGER 0x80u
#define DAT_PFAD "C:\\WIN95OS\\SYSTEM\\WATCHDOG.DAT"

static volatile uint8_t* wdt_reg = 0;
static int g_vorhanden = 0, g_laeuft = 0, g_ausgeloest = 0, g_wunsch = 1, g_geladen = 0, g_war_an = 0;
static const char* g_status = "Kein unterstuetzter Watchdog gefunden (nur AMD-Ryzen-Plattformen).";
static uint64_t g_letzter = 0;

static void map(uint64_t a) { vmm_map_page(a & ~0xFFFull, a & ~0xFFFull, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH); }
static uint32_t r32(uint32_t o) { return *(volatile uint32_t*)(wdt_reg + o); }
static void w32(uint32_t o, uint32_t v) { *(volatile uint32_t*)(wdt_reg + o) = v; }

static void einstellung_laden(void) {
    if (g_geladen) return;
    g_geladen = 1; g_wunsch = 1;
    struct config_datei cfg;
    if (config_laden(DAT_PFAD, &cfg) == 0) g_wunsch = config_wert_zahl(&cfg, "AN", 1) != 0;
}

static void starten(void) {
    if (!g_vorhanden || g_laeuft) return;
    w32(0x04, WATCHDOG_SEKUNDEN);
    uint32_t c = r32(0x00) | W_RESET;
    w32(0x00, c);
    w32(0x00, c | W_START);
    w32(0x00, r32(0x00) | W_TRIGGER);
    g_laeuft = 1; g_letzter = timer_get_ticks();
}
static void anhalten(void) {
    if (!g_vorhanden || !g_laeuft) return;
    w32(0x00, r32(0x00) & ~W_START);
    g_laeuft = 0;
}

void watchdog_init(void) {
    einstellung_laden();
    struct pci_device* sm = 0;
    for (int i = 0; i < pci_geraete_anzahl(); i++) {
        struct pci_device* d = pci_geraet_get(i);
        if (d && d->vendor_id == 0x1022 && d->device_id == 0x790B && d->revision >= 0x51) { sm = d; break; }
    }
    if (!sm) return;
    map(PM_MMIO);
    volatile uint8_t* pm = (volatile uint8_t*)PM_MMIO;
    if (!(pm[0x00] & 0x80)) pm[0x00] |= 0x80;           /* Watchdog-Fenster freigeben */
    if (!(pm[0x00] & 0x80)) { g_status = "Watchdog: Chipsatz nimmt die Freigabe nicht an."; return; }
    uint64_t basis = (pm[0x04] & 0x02) ? WDT_ALT : WDT_PRIMAER;
    pm[0x03] = (uint8_t)((pm[0x03] & ~0x0C) | 0x03);    /* nicht gesperrt, Aufloesung 1 s */
    map(basis);
    wdt_reg = (volatile uint8_t*)basis;
    uint32_t c = r32(0x00);
    if (c == 0xFFFFFFFFu) {   /* nichts antwortet: anderer Ort versuchen */
        basis = (basis == WDT_ALT) ? WDT_PRIMAER : WDT_ALT;
        map(basis); wdt_reg = (volatile uint8_t*)basis; c = r32(0x00);
        if (c == 0xFFFFFFFFu) { wdt_reg = 0; g_status = "Watchdog: Register nicht erreichbar."; return; }
    }
    if (c & W_DISABLED) { wdt_reg = 0; g_status = "Watchdog: vom BIOS gesperrt."; return; }
    if (c & W_FIRED) { g_ausgeloest = 1; w32(0x00, c & ~W_FIRED); }
    g_vorhanden = 1;
    if (g_ausgeloest) { g_status = "Der Watchdog hat beim letzten Lauf einen Neustart ausgeloest - in dieser Sitzung bleibt er aus."; return; }
    if (!g_wunsch) { g_status = "Watchdog vorhanden, vom Benutzer ausgeschaltet."; return; }
    starten();
    g_status = "Watchdog laeuft (Neustart nach 90 s ohne Lebenszeichen).";
    serial_debug_print("[wdt] AMD-Watchdog gestartet.\n");
}

void watchdog_kick(void) {
    if (!g_laeuft) return;
    uint64_t t = timer_get_ticks();
    if (t - g_letzter < 100 && t >= g_letzter) return;   /* ~1 s bei 100 Hz */
    g_letzter = t;
    w32(0x00, r32(0x00) | W_TRIGGER);
}
void watchdog_aus(void) { g_war_an = g_laeuft; anhalten(); }
void watchdog_wieder_an(void) { if (g_war_an && g_wunsch && !g_ausgeloest) { starten(); } g_war_an = 0; }
int watchdog_vorhanden(void) { return g_vorhanden; }
int watchdog_laeuft(void) { return g_laeuft; }
int watchdog_ausgeloest(void) { return g_ausgeloest; }
int watchdog_einstellung(void) { einstellung_laden(); return g_wunsch; }
void watchdog_einstellung_setzen(int an) {
    einstellung_laden();
    g_wunsch = an ? 1 : 0;
    struct config_datei cfg;
    config_laden(DAT_PFAD, &cfg);
    config_setzen_zahl(&cfg, "AN", g_wunsch);
    config_speichern(DAT_PFAD, &cfg);
    if (g_vorhanden && !g_ausgeloest) {
        if (g_wunsch) { starten(); g_status = "Watchdog laeuft (Neustart nach 90 s ohne Lebenszeichen)."; }
        else { anhalten(); g_status = "Watchdog vorhanden, vom Benutzer ausgeschaltet."; }
    }
}
const char* watchdog_status_text(void) { return g_status; }
