/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * bt_realtek.c - Realtek-Bluetooth (RTL8822B/C, 8821A/C, 8723A/B/D, 8761A/B/C, 8852A/B/C u. a.) ueber USB.
 *
 * Realtek-Adapter melden sich als normaler HCI-Adapter (Klasse E0/01/01), haben aber nur ein ROM:
 * ohne nachgeladenen Patch ("Firmware") koppeln und verbinden sie nicht zuverlaessig. Der Ablauf
 * folgt dem Linux-Treiber (btrtl.c / btusb.c) als Protokollvorlage, der Code ist eigen:
 *
 *   1. HCI_Read_Local_Version (0x1001): lmp_subver / hci_rev / hci_ver bestimmen den Chip (Tabelle
 *      unten). Passt nichts, ist es kein (ungepatchter) Realtek-Chip -> normale HCI-Initialisierung.
 *      Bei bekannten Realtek-Herstellernummern wird einmal der Hersteller-Reset 0xFC66 gesendet und
 *      neu gefragt (ein beim Neustart schon gepatchter Chip meldet sonst andere Werte).
 *   2. ROM-Version (0xFC6D) und Schluessel-Nummer (0xFC61, Register 0xB0AD00A4) lesen.
 *   3. Firmwaredatei (rtl_bt/<chip>_fw.bin) und Konfiguration (<chip>_config.bin) suchen.
 *   4. Patch aus der Datei herausziehen ("Realtech" Version 1 oder "RTBTCore" Version 2, mit
 *      Pruefung der Projektnummer gegen den Chip), Konfiguration anhaengen.
 *   5. Per Hersteller-Befehl 0xFC20 in Stuecken zu 252 Byte senden (Index zaehlt 0..0x7E, 1..0x7E,
 *      letztes Stueck mit Bit 0x80), danach Version erneut lesen, dann laeuft die normale
 *      HCI-Initialisierung (bt_hci.c).
 *
 * Firmwaredateien (linux-firmware, Ordner rtl_bt/) liegen eingebunden im Projekt (firmware/rtl*_fw.bin,
 * Makefile + tools/gen_rtlbt_blob.sh -> kernel/bt_realtek_fw_blob.asm) oder auf der Platte im
 * Hauptverzeichnis von C: (z. B. C:\rtl8822b_fw.bin). Fehlt sie, steht der Dateiname unter
 * Systemsteuerung > Treiber > Bluetooth.
 *
 * NICHT an echter Hardware getestet (QEMU kann keinen Realtek-Chip nachbilden). Im Test laeuft ein
 * Dongle-Modell (tools/bt_dongle) mit den Realtek-Befehlen durch; ob der echte Chip die Dateien
 * annimmt, zeigt erst der Versuch.
 */
#include "vfs.h"
#include "bt.h"
#include "usb.h"
#include "serial.h"
#include "string.h"
#include "timer.h"
#include "treiber.h"
#include "fat32.h"
#include "heap.h"

#define OP_READ_LOCAL_VERSION 0x1001
#define OP_RTL_ROM_VERSION    0xFC6D
#define OP_RTL_READ_REG16     0xFC61
#define OP_RTL_DOWNLOAD       0xFC20
#define OP_RTL_RESET          0xFC66

#define RTL_FRAG_LEN 252

struct fw_eintrag { const char* name; const uint8_t* start; const uint8_t* ende; };
extern const struct fw_eintrag bt_realtek_fw_tabelle[];

struct ic_eintrag {
    uint16_t lmp_subver;
    uint16_t hci_rev;
    uint8_t  hci_ver;
    uint8_t  config_noetig;
    uint8_t  rom_version;     /* Chip kennt Befehl 0xFC6D */
    const char* fw_name;      /* ohne ".bin" */
    const char* cfg_name;
    const char* hw_info;
};

/* Nur USB-Ausfuehrungen (wie Linux, hci_bus == USB) */
static const struct ic_eintrag IC[] = {
    { 0x1200, 0x000b, 0x06, 0, 0, "rtl8723a_fw",   0,                 "RTL8723AU" },
    { 0x8723, 0x000b, 0x06, 0, 1, "rtl8723b_fw",   "rtl8723b_config", "RTL8723BU" },
    { 0x8723, 0x000d, 0x08, 1, 1, "rtl8723d_fw",   "rtl8723d_config", "RTL8723DU" },
    { 0x8821, 0x000a, 0x06, 0, 1, "rtl8821a_fw",   "rtl8821a_config", "RTL8821AU" },
    { 0x8821, 0x000c, 0x08, 0, 1, "rtl8821c_fw",   "rtl8821c_config", "RTL8821CU" },
    { 0x8761, 0x000a, 0x06, 0, 1, "rtl8761a_fw",   "rtl8761a_config", "RTL8761AU" },
    { 0x8761, 0x000b, 0x0a, 0, 1, "rtl8761bu_fw",  "rtl8761bu_config","RTL8761BU" },
    { 0x8761, 0x000e, 0x00, 0, 1, "rtl8761cu_fw",  "rtl8761cu_config","RTL8761CU" },
    { 0x8822, 0x000c, 0x0a, 0, 1, "rtl8822cu_fw",  "rtl8822cu_config","RTL8822CU" },
    { 0x8822, 0x000b, 0x07, 1, 1, "rtl8822b_fw",   "rtl8822b_config", "RTL8822B" },
    { 0x8852, 0x000a, 0x0b, 0, 1, "rtl8852au_fw",  "rtl8852au_config","RTL8852AU" },
    { 0x8852, 0x000b, 0x0b, 0, 1, "rtl8852bu_fw",  "rtl8852bu_config","RTL8852BU" },
    { 0x8852, 0x000c, 0x0c, 0, 1, "rtl8852cu_fw",  "rtl8852cu_config","RTL8852CU" },
    { 0x8851, 0x000b, 0x0c, 0, 1, "rtl8851bu_fw",  "rtl8851bu_config","RTL8851BU" },
    { 0x8922, 0x000a, 0x0c, 0, 1, "rtl8922au_fw",  "rtl8922au_config","RTL8922AU" },
    { 0x8852, 0x0087, 0x0c, 0, 1, "rtl8852btu_fw", "rtl8852btu_config","RTL8852BTU" },
};
#define IC_N ((int)(sizeof(IC) / sizeof(IC[0])))

/* Projektnummer in der Firmwaredatei -> erwarteter lmp_subver */
static const struct { uint16_t lmp; uint8_t id; } PROJEKT[] = {
    { 0x1200, 0 }, { 0x8723, 1 }, { 0x8821, 2 }, { 0x8761, 3 }, { 0x8703, 7 }, { 0x8822, 8 },
    { 0x8723, 9 }, { 0x8821, 10 }, { 0x8822, 13 }, { 0x8761, 14 }, { 0x8852, 18 }, { 0x8852, 20 },
    { 0x8852, 25 }, { 0x8851, 36 }, { 0x8922, 44 }, { 0x8852, 47 }, { 0x8761, 51 },
};
#define PROJEKT_N ((int)(sizeof(PROJEKT) / sizeof(PROJEKT[0])))

/* Herstellernummern (USB-VID), bei denen Realtek-Chips ueblich sind: nur dort wird der Reset 0xFC66
 * versucht, wenn der Chip nicht erkannt wird. Die Erkennung selbst haengt NICHT von der VID ab. */
static const uint16_t REALTEK_VID[] = { 0x0BDA, 0x0489, 0x04CA, 0x13D3, 0x0B05, 0x0930, 0x7392, 0x2357,
                                        0x04C5, 0x0CB8, 0x0DF6, 0x2C0A, 0x1358, 0x2B89, 0x6655 };

enum {
    R_AUS = 0,
    R_START,      /* Version lesen, Chip bestimmen */
    R_DATEI,      /* Dateien suchen (mit Wiederholung, falls C: noch nicht da) */
    R_SENDEN,     /* Stuecke senden */
    R_ENDE,       /* Version erneut lesen, HCI starten */
    R_FERTIG,
    R_FEHLER
};

static struct {
    struct usb_geraet* g;
    int zustand;
    const struct ic_eintrag* ic;
    uint16_t lmp_subver, hci_rev;
    uint8_t  hci_ver;
    uint8_t  rom_version;
    uint8_t  key_id;
    uint64_t warte_bis;
    int versuche;
    int datei_versuche;
    /* Dateien */
    const uint8_t* fw;  uint32_t fw_n;  int fw_heap;
    const uint8_t* cfg; uint32_t cfg_n; int cfg_heap;
    char fw_name[64];
    /* Zu sendender Patch */
    uint8_t* patch; uint32_t patch_n;
    uint32_t pos;
    uint32_t frag_nr, frag_ges;
    uint8_t  idx;
    int letzte_prozent;
} R;

static int g_reset_versucht = 0;     /* ueberlebt Neuaufzaehlung (pruefen() mit memset) */
static int g_firmware_geladen = 0;

/* ─── Helfer ─── */
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static int t_an(char* b, int p, int max, const char* s) { while (*s && p < max - 1) b[p++] = *s++; b[p] = 0; return p; }
static int dez_an(char* b, int p, int max, uint32_t v) {
    char t[11]; int n = 0;
    if (v == 0) t[n++] = '0';
    while (v > 0 && n < 11) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0 && p < max - 1) b[p++] = t[--n];
    b[p] = 0; return p;
}
static int hex4_an(char* b, int p, int max, uint32_t v) {
    static const char hx[] = "0123456789abcdef";
    for (int s = 12; s >= 0 && p < max - 1; s -= 4) b[p++] = hx[(v >> s) & 15];
    b[p] = 0; return p;
}

static void status_text(const char* t, enum treiber_status st) {
    treiber_eintragen("bluetooth", "1.0", t, st, TK_ANSCHLUESSE);
}

static void patch_freigeben(void) {
    if (R.patch) kfree(R.patch);
    R.patch = 0; R.patch_n = 0;
    if (R.fw && R.fw_heap) kfree((void*)R.fw);
    if (R.cfg && R.cfg_heap) kfree((void*)R.cfg);
    R.fw = R.cfg = 0; R.fw_n = R.cfg_n = 0; R.fw_heap = R.cfg_heap = 0;
}

static void fehler(const char* text, uint32_t wert) {
    R.zustand = R_FEHLER;
    patch_freigeben();
    bt_log(text, wert);
    status_text(text, TR_FEHLER);
}

/* Ohne Firmware-Laden weiter: normale HCI-Initialisierung (kein Realtek-Chip oder nicht noetig) */
static void normal_weiter(void) {
    R.zustand = R_FERTIG;
    patch_freigeben();
    bt_hci_init_starten();
}

static int vid_realtek(uint16_t vid) {
    for (unsigned i = 0; i < sizeof(REALTEK_VID) / sizeof(REALTEK_VID[0]); i++) if (REALTEK_VID[i] == vid) return 1;
    return 0;
}

/* ─── Dateien ─── */
/* 1 = gefunden, 0 = (noch) nicht da, -1 = Lesefehler */
static int datei_suchen(const char* name, const uint8_t** data, uint32_t* n, int* heap) {
    for (int i = 0; bt_realtek_fw_tabelle[i].name; i++) {
        if (strcmp(bt_realtek_fw_tabelle[i].name, name) != 0) continue;
        uint32_t len = (uint32_t)(bt_realtek_fw_tabelle[i].ende - bt_realtek_fw_tabelle[i].start);
        if (len == 0) continue;
        *data = bt_realtek_fw_tabelle[i].start; *n = len; *heap = 0;
        return 1;
    }
    /* Datei im Hauptverzeichnis von C: (ueber das VFS: C: kann FAT32 oder exFAT sein) */
    char pfad[VFS_MAX_PATH]; int p = 0; const char* pre = "C:\\";
    while (*pre) pfad[p++] = *pre++;
    for (int i = 0; name[i] && p < VFS_MAX_PATH - 1; i++) pfad[p++] = name[i];
    pfad[p] = 0;
    struct vfs_dirent st;
    if (vfs_stat(pfad, &st) != 0 || (st.attributes & VFS_ATTR_DIRECTORY)) return 0;
    if (st.groesse == 0 || st.groesse > 1024u * 1024) return -1;
    uint32_t len = (uint32_t)st.groesse;
    uint8_t* buf = (uint8_t*)kmalloc(len);
    if (!buf) return -1;
    int fd = vfs_open(pfad);
    if (fd < 0) { kfree(buf); return -1; }
    int gelesen = vfs_read(fd, buf, len);
    vfs_close(fd);
    if (gelesen != (int)len) { kfree(buf); return -1; }
    *data = buf; *n = len; *heap = 1;
    return 1;
}

/* ─── Firmware-Datei auswerten ─── */
/* Rueckgabe: Laenge des Patches in R.patch (ohne Konfiguration) oder < 0 */
static int projekt_pruefen(void) {
    static const uint8_t ext_sig[4] = { 0x51, 0x04, 0xfd, 0x77 };
    const uint8_t* fw = R.fw;
    uint32_t n = R.fw_n;
    int v2;
    if (n <= 8) return -1;
    if (!memcmp(fw, "Realtech", 8)) v2 = 0;
    else if (!memcmp(fw, "RTBTCore", 8)) v2 = 1;
    else return -2;
    uint32_t kopf = v2 ? 20 : 14;
    if (n < kopf + 4 + 3) return -3;
    if (memcmp(fw + n - 4, ext_sig, 4) != 0) return -4;

    /* Anweisungen von hinten lesen, bis die Projektnummer kommt */
    const uint8_t* p = fw + n - 4;
    int projekt = -1;
    while (p >= fw + 14 + 3) {
        uint8_t opcode = *--p;
        uint8_t laenge = *--p;
        uint8_t daten  = *--p;
        if (opcode == 0xff) break;
        if (laenge == 0) return -5;
        if (opcode == 0 && laenge == 1) { projekt = daten; break; }
        p -= laenge;
    }
    if (projekt < 0) return -6;
    int i;
    for (i = 0; i < PROJEKT_N; i++) if (PROJEKT[i].id == projekt) break;
    if (i >= PROJEKT_N) return -7;
    if (PROJEKT[i].lmp != R.ic->lmp_subver) return -8;
    return v2;
}

#define SUB_MAX 48
struct subsec { uint32_t opcode, len; uint8_t prio; const uint8_t* data; };

static int abschnitt_lesen(uint32_t opcode, const uint8_t* d, uint32_t n, struct subsec* tab, int* tn, uint32_t* gesamt) {
    if (n < 4) return -1;
    uint16_t num = le16(d);
    const uint8_t* p = d + 4;
    const uint8_t* ende = d + n;
    for (int i = 0; i < num; i++) {
        if (p + 8 > ende) break;
        uint8_t eco = p[0], prio = p[1], key = p[2];
        uint32_t len = le32(p + 4);
        p += 8;
        if (len > (uint32_t)(ende - p)) break;
        const uint8_t* daten = p;
        p += len;
        if (eco != R.rom_version + 1) continue;
        if (opcode == 3 && key != R.key_id) continue;
        if (*tn >= SUB_MAX) return -2;
        /* geordnet einfuegen: vor dem ersten Eintrag mit prio >= neu (wie Linux) */
        int pos = 0;
        while (pos < *tn && tab[pos].prio < prio) pos++;
        for (int k = *tn; k > pos; k--) tab[k] = tab[k - 1];
        tab[pos].opcode = opcode; tab[pos].len = len; tab[pos].prio = prio; tab[pos].data = daten;
        (*tn)++;
        *gesamt += len;
    }
    return 0;
}

static int patch_v2_bauen(void) {
    struct subsec tab[SUB_MAX];
    int tn = 0;
    uint32_t gesamt = 0;
    const uint8_t* fw = R.fw;
    uint32_t n = R.fw_n - 7;
    if (n < 20) return -1;
    uint32_t sektionen = le32(fw + 16);
    const uint8_t* p = fw + 20;
    const uint8_t* ende = fw + n;
    for (uint32_t i = 0; i < sektionen; i++) {
        if (p + 8 > ende) break;
        uint32_t opcode = le32(p), len = le32(p + 4);
        p += 8;
        if (len > (uint32_t)(ende - p)) break;
        const uint8_t* d = p;
        p += len;
        int rc = 0;
        if (opcode == 1 || opcode == 2) rc = abschnitt_lesen(opcode, d, len, tab, &tn, &gesamt);
        else if (opcode == 3) { if (!R.key_id) continue; rc = abschnitt_lesen(opcode, d, len, tab, &tn, &gesamt); }
        else continue;
        if (rc < 0) return -2;
    }
    if (!gesamt) return -3;
    R.patch = (uint8_t*)kmalloc(gesamt + (R.cfg_n ? R.cfg_n : 0) + 8);
    if (!R.patch) return -4;
    uint32_t o = 0;
    for (int i = 0; i < tn; i++) { memcpy(R.patch + o, tab[i].data, tab[i].len); o += tab[i].len; }
    R.patch_n = o;
    return 0;
}

static int patch_v1_bauen(void) {
    const uint8_t* fw = R.fw;
    uint32_t n = R.fw_n;
    uint16_t num = le16(fw + 12);
    uint32_t fw_version = le32(fw + 8);
    uint32_t min = 14 + 4 + 3 + 8u * num;
    if (n < min) return -1;
    const uint8_t* chip_ids = fw + 14;
    const uint8_t* laengen = chip_ids + 2u * num;
    const uint8_t* offsets = laengen + 2u * num;
    uint32_t off = 0; uint16_t len = 0;
    for (int i = 0; i < num; i++) {
        if (le16(chip_ids + 2 * i) == (uint16_t)(R.rom_version + 1)) {
            len = le16(laengen + 2 * i);
            off = le32(offsets + 4 * i);
            break;
        }
    }
    if (!off) return -2;
    if (len < 4 || off > n || len > n - off) return -3;
    R.patch = (uint8_t*)kmalloc((uint32_t)len + R.cfg_n + 8);
    if (!R.patch) return -4;
    memcpy(R.patch, fw + off, (uint32_t)len - 4);
    R.patch[len - 4] = (uint8_t)fw_version; R.patch[len - 3] = (uint8_t)(fw_version >> 8);
    R.patch[len - 2] = (uint8_t)(fw_version >> 16); R.patch[len - 1] = (uint8_t)(fw_version >> 24);
    R.patch_n = len;
    return 0;
}

/* Patch (+ Konfiguration) fuer den Download aufbauen. 0 = ok */
static int patch_bauen(void) {
    if (R.ic->lmp_subver == 0x1200) {
        /* 8723A: Datei unveraendert, ohne Epatch-Kopf */
        if (R.fw_n >= 8 && !memcmp(R.fw, "Realtech", 8)) return -10;
        R.patch = (uint8_t*)kmalloc(R.fw_n + 8);
        if (!R.patch) return -11;
        memcpy(R.patch, R.fw, R.fw_n);
        R.patch_n = R.fw_n;
        return 0;
    }
    int v2 = projekt_pruefen();
    if (v2 < 0) return v2 - 20;
    int rc = v2 ? patch_v2_bauen() : patch_v1_bauen();
    if (rc < 0) return rc - 40;
    if (R.cfg_n && !R.key_id) { memcpy(R.patch + R.patch_n, R.cfg, R.cfg_n); R.patch_n += R.cfg_n; }
    return 0;
}

/* ─── Senden ─── */
static int befehl(uint16_t op, const void* par, uint8_t len, uint8_t* ret, uint8_t* rn, uint32_t ticks) {
    return bt_befehl_sync(op, par, len, ret, rn, ticks);
}

static void fortschritt(void) {
    if (!R.patch_n) return;
    int p = (int)((uint64_t)R.pos * 100 / R.patch_n);
    if (p > 100) p = 100;
    if (p / 5 == R.letzte_prozent / 5 && p < 100) return;
    R.letzte_prozent = p;
    char t[80]; int q = t_an(t, 0, sizeof t, "Realtek-BT: Firmware wird geladen, ");
    q = dez_an(t, q, sizeof t, (uint32_t)p);
    t_an(t, q, sizeof t, " %");
    treiber_aktualisieren("bluetooth", t, TR_LAEUFT);
}

/* Je Aufruf bis zu "budget" Stuecke. 1 = alles gesendet, 0 = weiter, -1 = Fehler */
static int stuecke_senden(int budget) {
    while (budget-- > 0) {
        uint8_t buf[1 + RTL_FRAG_LEN];
        uint32_t k = RTL_FRAG_LEN;
        uint8_t index = R.idx;                 /* Linux: index = j++; bei 0x7f springt der Zaehler auf 1 */
        int letztes = (R.frag_nr == R.frag_ges - 1);
        uint8_t sendeindex = index;
        if (letztes) { sendeindex |= 0x80; k = R.patch_n % RTL_FRAG_LEN; }
        buf[0] = sendeindex;
        if (k) memcpy(buf + 1, R.patch + R.pos, k);
        uint8_t ret[16], rn = 0;
        int r = befehl(OP_RTL_DOWNLOAD, buf, (uint8_t)(k + 1), ret, &rn, 200);
        if (r == -2) return 0;                 /* HCI-Kern beschaeftigt: dasselbe Stueck beim naechsten Mal */
        if (r != 0 || rn < 1 || ret[0] != 0) {
            bt_log("Realtek: Firmware-Stueck abgelehnt/ohne Antwort", (uint32_t)(r & 0xFFFF) | ((uint32_t)(rn ? ret[0] : 0xFF) << 16));
            return -1;
        }
        R.idx = (index == 0x7f) ? 1 : (uint8_t)(index + 1);
        R.pos += k;
        R.frag_nr++;
        if (letztes) { R.pos = R.patch_n; return 1; }
    }
    return 0;
}

/* ─── Einstieg ─── */
int bt_realtek_pruefen(struct usb_geraet* g) {
    if (!g) return 0;
    if (R.zustand != R_AUS && R.zustand != R_FEHLER && R.zustand != R_FERTIG) return 1;
    int rest = g_reset_versucht;
    memset(&R, 0, sizeof(R));
    g_reset_versucht = rest;
    R.g = g;
    R.zustand = R_START;
    R.warte_bis = rest ? timer_get_ticks() + 100 : 0;
    return 1;
}

int bt_realtek_aktiv(void) { return R.zustand != R_AUS && R.zustand != R_FERTIG && R.zustand != R_FEHLER; }
int bt_realtek_geladen(void) { return g_firmware_geladen; }

void bt_realtek_entfernt(struct usb_geraet* g) {
    if (R.g == g && R.zustand != R_AUS) {
        patch_freigeben();
        R.zustand = R_AUS; R.g = 0;
    }
}

static const struct ic_eintrag* ic_finden(uint16_t lmp, uint16_t rev, uint8_t ver) {
    for (int i = 0; i < IC_N; i++)
        if (IC[i].lmp_subver == lmp && IC[i].hci_rev == rev && IC[i].hci_ver == ver) return &IC[i];
    return 0;
}

void bt_realtek_tick(void) {
    if (R.zustand == R_AUS || R.zustand == R_FEHLER || R.zustand == R_FERTIG || !R.g) return;
    uint64_t jetzt = timer_get_ticks();
    uint8_t ret[255]; uint8_t rn = 0;

    switch (R.zustand) {
    case R_START: {
        if (jetzt < R.warte_bis) return;
        int r = befehl(OP_READ_LOCAL_VERSION, 0, 0, ret, &rn, 100);
        if (r == -2) return;
        if (r != 0 || rn < 9 || ret[0] != 0) {
            if (++R.versuche < 3) { R.warte_bis = jetzt + 50; return; }
            /* Kein Ergebnis: normale Initialisierung versuchen, sie meldet den Fehler selbst */
            bt_log("Realtek-Pruefung: Versionsabfrage ohne Antwort", (uint32_t)(r & 0xFFFF));
            normal_weiter();
            return;
        }
        R.hci_ver = ret[1];
        R.hci_rev = le16(ret + 2);
        R.lmp_subver = le16(ret + 7);
        bt_log("Local Version: lmp_subver", R.lmp_subver);
        bt_log("Local Version: hci_rev", R.hci_rev);
        bt_log("Local Version: hci_ver", R.hci_ver);
        R.ic = ic_finden(R.lmp_subver, R.hci_rev, R.hci_ver);
        if (!R.ic) {
            if (vid_realtek(R.g->dev_desc.idVendor) && !g_reset_versucht) {
                /* Moeglicherweise schon gepatcht (Warmstart): Hersteller-Reset, danach neu fragen */
                g_reset_versucht = 1;
                uint8_t r2[8], n2 = 0;
                befehl(OP_RTL_RESET, 0, 0, r2, &n2, 30);
                R.versuche = 0;
                R.warte_bis = jetzt + 200;
                return;
            }
            normal_weiter();            /* kein ungepatchter Realtek-Chip */
            return;
        }
        if (R.ic->rom_version) {
            r = befehl(OP_RTL_ROM_VERSION, 0, 0, ret, &rn, 100);
            if (r == -2) return;
            if (r != 0 || rn < 2 || ret[0] != 0) { fehler("Realtek-BT: ROM-Version nicht lesbar", (uint32_t)(r & 0xFFFF)); return; }
            R.rom_version = ret[1];
        }
        {
            static const uint8_t reg[5] = { 0x10, 0xA4, 0xAD, 0x00, 0xB0 };
            r = befehl(OP_RTL_READ_REG16, reg, 5, ret, &rn, 100);
            if (r == 0 && rn >= 3 && ret[0] == 0) R.key_id = ret[1];
        }
        bt_log("Realtek erkannt, ROM-Version", R.rom_version);
        {
            char t[96]; int p = t_an(t, 0, sizeof t, "Realtek-BT (");
            p = t_an(t, p, sizeof t, R.ic->hw_info);
            t_an(t, p, sizeof t, "): Firmware wird vorbereitet");
            status_text(t, TR_LAEUFT);
        }
        /* Dateiname */
        { int p = t_an(R.fw_name, 0, sizeof R.fw_name, R.ic->fw_name); t_an(R.fw_name, p, sizeof R.fw_name, ".bin"); }
        R.zustand = R_DATEI;
        return;
    }
    case R_DATEI: {
        if (jetzt < R.warte_bis) return;
        int rf = datei_suchen(R.fw_name, &R.fw, &R.fw_n, &R.fw_heap);
        if (rf == 0 && ++R.datei_versuche < 20) { R.warte_bis = jetzt + 50; return; }   /* C: kommt evtl. spaeter */
        if (rf <= 0) {
            char t[140]; int p = t_an(t, 0, sizeof t, "Realtek-BT: Firmware fehlt: ");
            t_an(t, p, sizeof t, R.fw_name);
            R.zustand = R_FEHLER;
            bt_log("Realtek-Firmware fehlt", 0);
            status_text(t, TR_FEHLER);
            return;
        }
        if (R.ic->cfg_name) {
            char cn[64]; int p = t_an(cn, 0, sizeof cn, R.ic->cfg_name); t_an(cn, p, sizeof cn, ".bin");
            int rc = datei_suchen(cn, &R.cfg, &R.cfg_n, &R.cfg_heap);
            if (rc <= 0) { R.cfg = 0; R.cfg_n = 0; }
            if (R.ic->config_noetig && R.cfg_n == 0) {
                /* Linux bricht hier ab. USB-Chips laufen aber ohne Konfiguration (Standardwerte), also weiter */
                bt_log("Realtek: Konfigurationsdatei fehlt, weiter mit Standardwerten", 0);
            }
        }
        int rc = patch_bauen();
        if (rc < 0) {
            char t[140]; int p = t_an(t, 0, sizeof t, "Realtek-BT: Firmware-Datei passt nicht (Code ");
            p = dez_an(t, p, sizeof t, (uint32_t)(-rc));
            t_an(t, p, sizeof t, ")");
            fehler(t, (uint32_t)(-rc));
            return;
        }
        R.frag_ges = R.patch_n / RTL_FRAG_LEN + 1;
        R.frag_nr = 0; R.pos = 0; R.idx = 0; R.letzte_prozent = -10;
        bt_log("Realtek: Patch bereit, Bytes", R.patch_n);
        R.zustand = R_SENDEN;
        return;
    }
    case R_SENDEN: {
        int r = stuecke_senden(6);
        if (r < 0) {
            char t[140]; int p = t_an(t, 0, sizeof t, "Realtek-BT: Firmware-Laden fehlgeschlagen bei Stueck ");
            p = dez_an(t, p, sizeof t, R.frag_nr);
            t_an(t, p, sizeof t, " (Adapter neu anstecken)");
            fehler(t, R.frag_nr);
            return;
        }
        fortschritt();
        if (r == 1) R.zustand = R_ENDE;
        return;
    }
    case R_ENDE: {
        int r = befehl(OP_READ_LOCAL_VERSION, 0, 0, ret, &rn, 100);
        if (r == -2) return;
        if (r == 0 && rn >= 9 && ret[0] == 0) {
            bt_log("Realtek: Firmware aktiv, lmp_subver", le16(ret + 7));
            bt_log("Realtek: Firmware aktiv, hci_rev", le16(ret + 2));
        } else {
            bt_log("Realtek: Version nach dem Laden nicht lesbar", (uint32_t)(r & 0xFFFF));
        }
        g_firmware_geladen = 1;
        patch_freigeben();
        R.zustand = R_FERTIG;
        bt_hci_init_starten();
        return;
    }
    default: return;
    }
}
