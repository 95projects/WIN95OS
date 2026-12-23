/* SPDX-License-Identifier: MPL-2.0 */
/* Copyright (c) 2026 Quadrat */
#include "zusatzgeraete.h"
#include "pci.h"
#include "usb.h"
#include "acpi.h"
#include "treiber.h"
#include "timer.h"
#include "string.h"
#include "usb_hid_touchpad.h"
#include "hid_report_parser.h"

#define MAX_Z 8
#define ZEILE 72
static char g_z[ZG_ANZ][MAX_Z][ZEILE];
static int  g_n[ZG_ANZ];
static int  g_usb_gemeldet[16];   /* Kennungen (vid<<16|pid) schon im Geraete-Manager eingetragener USB-Fingerleser */
static int  g_usb_gm_n = 0;

static const char HX[] = "0123456789ABCDEF";
static int an(char* b, int p, const char* t) { while (*t && p < ZEILE - 1) b[p++] = *t++; b[p] = 0; return p; }
static int hex(char* b, int p, unsigned v, int st) { for (int s = (st - 1) * 4; s >= 0 && p < ZEILE - 1; s -= 4) b[p++] = HX[(v >> s) & 0xF]; b[p] = 0; return p; }
static void id_text(char* z, int p, unsigned v, unsigned d) { p = an(z, p, " ("); p = hex(z, p, v, 4); p = an(z, p, ":"); p = hex(z, p, d, 4); an(z, p, ")"); }

static void neu(enum zg_art a, const char* name, unsigned v, unsigned d, const char* ort) {
    if (g_n[a] >= MAX_Z) return;
    char* z = g_z[a][g_n[a]++]; z[0] = 0;
    int p = an(z, 0, name); id_text(z, p, v, d); p = (int)strlen(z); p = an(z, p, " - "); an(z, p, ort);
}

/* ---- Tabellen (Kennungen aus oeffentlichen Treiberlisten; unbekannte Modelle fehlen, dann erscheint das Geraet unter "Unbekannt") ---- */
static const uint16_t ISH_IDS[] = { 0x22D8, 0x0AA2, 0x5AA2, 0x9D35, 0x9DFC, 0x31A2, 0xA37C, 0x34FC, 0xA135, 0x02FC, 0x06FC, 0x4BB3,
                                    0xA0FC, 0x43FC, 0x7AF8, 0x51FC, 0x54FC, 0x7A78, 0x7E45, 0x7745, 0x7F78, 0xA845 };
static const uint16_t TBT_INTEL[] = { 0x1575, 0x1577, 0x15BF, 0x15D2, 0x15D9, 0x15DC, 0x15DD, 0x15E8, 0x15EF, 0x8A17, 0x8A0D, 0x9A1B, 0x9A1D,
                                      0x463E, 0x466D, 0xA73E, 0xA76D, 0x7EC2, 0x7EC3, 0x1137 };

static const struct { uint16_t vid; const char* name; } FP_USB[] = {
    { 0x27C6, "Goodix" }, { 0x138A, "Validity/Synaptics" }, { 0x1C7A, "Egis/LighTuning" }, { 0x147E, "Upek" },
    { 0x08FF, "AuthenTec" }, { 0x10A5, "FPC" }, { 0x2808, "FocalTech" },
};

static int in_liste(const uint16_t* l, int n, uint16_t v) { for (int i = 0; i < n; i++) if (l[i] == v) return 1; return 0; }

/* Byte-Folge in einer ACPI-Tabelle suchen (Namen wie "USBC000" stehen im AML als Text) */
static int tabelle_enthaelt(uint64_t phys, const char* s) {
    if (!phys) return 0;
    uint32_t len = *(volatile uint32_t*)(uintptr_t)(phys + 4);
    if (len < 36 || len > 4u * 1024 * 1024) return 0;
    const uint8_t* t = (const uint8_t*)(uintptr_t)phys;
    uint32_t n = (uint32_t)strlen(s);
    for (uint32_t i = 36; i + n <= len; i++) if (t[i] == (uint8_t)s[0] && memcmp(t + i, s, n) == 0) return 1;
    return 0;
}

void zusatzgeraete_init(void) {
    memset(g_n, 0, sizeof g_n);
    for (int i = 0; i < pci_geraete_anzahl(); i++) {
        struct pci_device* d = pci_geraet_get(i);
        if (!d) continue;
        if (d->vendor_id == 0x8086 && in_liste(ISH_IDS, (int)(sizeof ISH_IDS / 2), d->device_id) && d->class_code != 0x06) {
            neu(ZG_ISH, "Intel Integrated Sensor Hub", d->vendor_id, d->device_id, "PCI");
            pci_beanspruchen(d);
            treiber_eintragen("ish", "-", g_z[ZG_ISH][g_n[ZG_ISH] - 1], TR_KEIN_TREIBER, TK_SYSTEMGERAETE);
        } else if ((d->class_code == 0x0C && d->subclass == 0x40) || (d->vendor_id == 0x8086 && in_liste(TBT_INTEL, (int)(sizeof TBT_INTEL / 2), d->device_id))) {
            neu(ZG_THUNDERBOLT, "Thunderbolt/USB4-Hostrouter", d->vendor_id, d->device_id, "PCI");
            pci_beanspruchen(d);
            treiber_eintragen("usb4", "-", g_z[ZG_THUNDERBOLT][g_n[ZG_THUNDERBOLT] - 1], TR_KEIN_TREIBER, TK_USB_CONTROLLER);
        }
    }
    /* USB-C (UCSI): ACPI-Geraet "USBC000" in DSDT oder einer SSDT */
    int ucsi = tabelle_enthaelt(acpi_get_dsdt(), "USBC000");
    if (!ucsi) {
        uint64_t t[16]; int n = acpi_alle_tabellen_sammeln("SSDT", t, 16);
        for (int i = 0; i < n && !ucsi; i++) ucsi = tabelle_enthaelt(t[i], "USBC000");
    }
    if (ucsi && g_n[ZG_USBC] < MAX_Z) {
        an(g_z[ZG_USBC][g_n[ZG_USBC]++], 0, "USB-C-Steuerung (UCSI) laut ACPI - ACPI");
        treiber_eintragen("ucsi", "-", "USB-C-Steuerung (UCSI), ACPI USBC000", TR_KEIN_TREIBER, TK_SYSTEMGERAETE);
    }
}

void zusatzgeraete_tick(void) {
    static uint64_t naechste = 0;
    uint64_t jetzt = timer_get_ticks();
    if (jetzt < naechste) return;
    naechste = jetzt + 200;   /* ~2 s */
    g_n[ZG_FINGER] = 0; g_n[ZG_STIFT] = 0;
    for (int i = 0; i < usb_geraete_anzahl(); i++) {
        struct usb_geraet* g = usb_geraet_get(i);
        if (!g) continue;
        unsigned v = g->dev_desc.idVendor, p = g->dev_desc.idProduct;
        for (unsigned k = 0; k < sizeof FP_USB / sizeof FP_USB[0]; k++) {
            if (FP_USB[k].vid != v) continue;
            neu(ZG_FINGER, FP_USB[k].name, v, p, "USB");
            unsigned key = (v << 16) | p; int bekannt = 0;
            for (int j = 0; j < g_usb_gm_n; j++) if ((unsigned)g_usb_gemeldet[j] == key) bekannt = 1;
            if (!bekannt && g_usb_gm_n < 16) {
                g_usb_gemeldet[g_usb_gm_n++] = (int)key;
                treiber_eintragen("fingerabdruck", "-", g_z[ZG_FINGER][g_n[ZG_FINGER] - 1], TR_KEIN_TREIBER, TK_SYSTEMGERAETE);
            }
        }
        const struct hid_touch_felder* f = usb_hid_berichtsmodus(usb_geraet_index(g));
        if (f && hid_hat_stift(f)) neu(ZG_STIFT, "Stift/Digitizer", v, p, "USB");
    }
}

int zg_anzahl(enum zg_art a) { return (a >= 0 && a < ZG_ANZ) ? g_n[a] : 0; }
const char* zg_zeile(enum zg_art a, int i) { return (a >= 0 && a < ZG_ANZ && i >= 0 && i < g_n[a]) ? g_z[a][i] : ""; }
int zg_treiber(enum zg_art a) { return a == ZG_STIFT; }
