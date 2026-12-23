/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * bt_intel.c - Intel-Bluetooth (AX200/AX201/AX210/AX211, 9260/9560 u.a.) ueber USB.
 *
 * Intel-Adapter melden sich als normaler HCI-Adapter (Klasse E0/01/01), laufen aber zunaechst im
 * "Bootloader" und brauchen eine Firmware (.sfi). Der Ablauf folgt dem Linux-Treiber (btintel.c /
 * btusb.c) als Protokollvorlage, der Code ist eigen:
 *
 *   1. HCI_Intel_Read_Version (0xFC05, Parameter 0xFF). Antwort entweder "alt" (10 Byte, Plattform 0x37)
 *      oder als TLV-Liste (AX210/AX211 und neuer).
 *   2. Laeuft schon die Betriebsfirmware (fw_variant 0x23 bzw. Bildtyp 3): nichts laden.
 *   3. Bootloader: Boot-Parameter lesen (0xFC0D, nur "alt"), Firmwaredatei suchen (Namen siehe
 *      dateiname_alt()/dateiname_tlv()), Kopf (CSS/RSA/ECDSA) und Befehlsstrom per "Secure Send"
 *      (0xFC09) in Stuecken zu 252 Byte senden, auf das Ergebnis-Ereignis (0xFF/0x06) warten.
 *   4. Intel-Reset mit Startadresse (0xFC01), auf das Bootup-Ereignis (0xFF/0x02) warten.
 *      Bei neueren Chips (Bildtyp 2 = Zwischenlader) wiederholt sich 3. und 4. mit der naechsten Datei.
 *   5. Optional: DDC-Parameter (.ddc) einspielen (0xFC8B), Ereignismaske (0xFC52), dann laeuft die
 *      normale HCI-Initialisierung (bt_hci.c).
 *
 * Nicht umgesetzt (Linux macht es optional): Treiberstaerke DSBR, Offload-Codecs, SAR/PPAG-Tabellen,
 * Neuladen einer veralteten Betriebsfirmware (laeuft sie schon, wird sie genutzt), Debug-Funktionen.
 * Alte "ROM"-Chips (hw_variant 7/8) werden nicht unterstuetzt.
 *
 * Die Firmware (linux-firmware, Ordner intel/) liegt NICHT im Projekt. Sie wird gefunden
 *   a) eingebunden: Dateien firmware/ibt-*.sfi / *.ddc werden beim Bauen eingebunden (Makefile,
 *      tools/gen_ibt_blob.sh -> kernel/bt_intel_fw_blob.asm), oder
 *   b) auf der Platte: im Hauptverzeichnis von C: unter dem langen Namen (z. B. C:\ibt-0041-0041.sfi).
 * Fehlt sie, steht der gesuchte Dateiname unter Treiber/Bluetooth.
 *
 * NICHT an echter Hardware getestet. Im Test (QEMU, Bumble-Controller als USB-Dongle, Dongle in
 * tools/bt_dongle/dongle.py, Umgebungsvariable INTEL=legacy|tlv|tlv2) laufen beide Wege (alt und TLV) bis zum Ende.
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

#define INTEL_VID 0x8087

#define OP_INTEL_RESET      0xFC01
#define OP_INTEL_VERSION    0xFC05
#define OP_INTEL_SECURE     0xFC09
#define OP_INTEL_BOOTPAR    0xFC0D
#define OP_INTEL_WRITE_BOOT 0xFC0E
#define OP_INTEL_EVMASK     0xFC52
#define OP_INTEL_DDC        0xFC8B

/* Stueckgroesse je Secure-Send-Befehl (Linux: 252) */
#ifndef BT_INTEL_STUECK
#define BT_INTEL_STUECK 252
#endif
#define RSA_KOPF       644
#define ECDSA_KOPF     320
#define CSS_VERSION    8
#define CSS_RSA        0x00010000u
#define CSS_ECDSA      0x00020000u
#define CSS_HYBRID     0x00069700u
#define HYBRID_BEFEHLE 2116

/* Eingebundene Firmwaredateien (kernel/bt_intel_fw_blob.asm, vom Makefile erzeugt) */
struct fw_eintrag { const char* name; const uint8_t* start; const uint8_t* ende; };
extern const struct fw_eintrag bt_intel_fw_tabelle[];

enum {
    I_AUS = 0,
    I_START,        /* Version lesen */
    I_VERSION,      /* auswerten, Firmware waehlen */
    I_DATEI,        /* Datei suchen (mit Wiederholung, falls C: noch nicht da) */
    I_SENDEN,       /* Kopf und Befehlsstrom senden */
    I_ERGEBNIS,     /* auf Ereignis 0xFF/0x06 warten */
    I_BOOT,         /* Reset senden, auf 0xFF/0x02 warten */
    I_BOOT_WARTE,
    I_NACH_BOOT,    /* DDC, Ereignismaske, HCI starten */
    I_FERTIG,
    I_FEHLER
};

struct version_tlv {
    uint32_t cnvi_top, cnvr_top, cnvi_bt, cnvr_bt;
    uint8_t  img_type, secure_boot, sbe_type, limited_cce;
    uint8_t  fw_id[65];
    int      ok;
};

static struct {
    struct usb_geraet* g;
    int zustand;
    int tlv;                 /* 1 = TLV-Version */
    int hw_variant;
    uint8_t hw_platform, hw_revision, fw_variant, fw_revision;
    uint16_t dev_revid;
    struct version_tlv v;
    /* Datei */
    const uint8_t* fw;
    uint32_t fw_n;
    int fw_heap;
    char fw_name[96];
    uint64_t warte_bis;
    int such_versuche;
    /* Senden */
    uint32_t pos;            /* aktuelle Stelle im Befehlsstrom */
    uint32_t strom_start;
    int kopf_fertig;
    uint32_t boot_addr;
    int ergebnis_da, ergebnis_ok;
    int bootup_da;
    int runde;
    uint32_t gesamt;
    int letzte_prozent;
    int ddc_geladen;
} I;

/* Neuversuche ueberleben pruefen()/memset (Reset -> Neuaufzaehlung -> pruefen() erneut) */
#define MAX_NEUVERSUCHE 2
static int g_neuversuche = 0;

/* ─── kleine Helfer ─── */
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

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

static void fehler(const char* text, uint32_t wert) {
    I.zustand = I_FEHLER;
    bt_log(text, wert);
    status_text(text, TR_FEHLER);
}

static void fehler_datei(const char* was) {
    char t[160]; int p = 0;
    p = t_an(t, p, sizeof t, "Intel-BT: Firmware fehlt: ");
    p = t_an(t, p, sizeof t, I.fw_name);
    (void)was;
    I.zustand = I_FEHLER;
    serial_debug_print("[bt] "); serial_debug_print(t); serial_debug_print("\n");
    treiber_eintragen("bluetooth", "1.0", t, TR_FEHLER, TK_ANSCHLUESSE);
}

static void fw_freigeben(void) {
    if (I.fw && I.fw_heap) kfree((void*)I.fw);
    I.fw = 0; I.fw_n = 0; I.fw_heap = 0;
}

/* ─── Dateien ─── */
/* Gibt 1 zurueck, wenn gefunden (Zeiger und Laenge gesetzt), 0 = nicht (noch) da, -1 = Lesefehler. */
static int datei_suchen(const char* name, const uint8_t** data, uint32_t* n, int* heap) {
    for (int i = 0; bt_intel_fw_tabelle[i].name; i++) {
        if (strcmp(bt_intel_fw_tabelle[i].name, name) != 0) continue;
        uint32_t len = (uint32_t)(bt_intel_fw_tabelle[i].ende - bt_intel_fw_tabelle[i].start);
        if (len == 0) continue;   /* Platzhalter */
        *data = bt_intel_fw_tabelle[i].start; *n = len; *heap = 0;
        return 1;
    }
    /* Datei im Hauptverzeichnis von C: (ueber das VFS: C: kann FAT32 oder exFAT sein) */
    char pfad[VFS_MAX_PATH]; int p = 0; const char* pre = "C:\\";
    while (*pre) pfad[p++] = *pre++;
    for (int i = 0; name[i] && p < VFS_MAX_PATH - 1; i++) pfad[p++] = name[i];
    pfad[p] = 0;
    struct vfs_dirent st;
    if (vfs_stat(pfad, &st) != 0 || (st.attributes & VFS_ATTR_DIRECTORY)) return 0;
    if (st.groesse == 0 || st.groesse > 4u * 1024 * 1024) return -1;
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

/* ─── Dateinamen ─── */
static void dateiname_alt(char* out, int max, const char* endung) {
    int p = 0;
    p = t_an(out, p, max, "ibt-");
    p = dez_an(out, p, max, (uint32_t)I.hw_variant);
    p = t_an(out, p, max, "-");
    if (I.hw_variant == 0x0b || I.hw_variant == 0x0c) {
        p = dez_an(out, p, max, I.dev_revid);
    } else {
        p = dez_an(out, p, max, I.hw_revision);
        p = t_an(out, p, max, "-");
        p = dez_an(out, p, max, I.fw_revision);
    }
    p = t_an(out, p, max, ".");
    t_an(out, p, max, endung);
}

static uint32_t cnv_packen(uint32_t top) {
    uint16_t v = (uint16_t)((((top & 0xFFF)) << 4) | ((top >> 24) & 0x0F));
    return (uint16_t)((v << 8) | (v >> 8));
}

static void dateiname_tlv(char* out, int max, const char* endung, int iml) {
    uint32_t cnvi = cnv_packen(I.v.cnvi_top), cnvr = cnv_packen(I.v.cnvr_top);
    int p = 0;
    p = t_an(out, p, max, "ibt-");
    p = hex4_an(out, p, max, cnvi);
    p = t_an(out, p, max, "-");
    p = hex4_an(out, p, max, cnvr);
    int variant = (I.v.cnvi_bt >> 16) & 0x3F;
    if (variant >= 0x1e) {
        if (iml) { p = t_an(out, p, max, "-iml"); }
        else if (I.v.fw_id[0]) { p = t_an(out, p, max, "-"); p = t_an(out, p, max, (const char*)I.v.fw_id); }
    }
    p = t_an(out, p, max, ".");
    t_an(out, p, max, endung);
}

/* ─── Antwort der Versionsabfrage ─── */
static int tlv_min(uint8_t t) {
    switch (t) {
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x1f: case 0x32: return 4;   /* CNVI/CNVR TOP/BT, BUILD_NUM, GIT_SHA1 */
    case 0x16: case 0x1d: return 2;                                                /* DEV_REV_ID, TIME_STAMP */
    case 0x1c: case 0x1e: case 0x28: case 0x2a: case 0x2b: case 0x2c: case 0x2e: case 0x2f: return 1;
    case 0x2d: return 3;                                                           /* MIN_FW */
    case 0x30: return 6;                                                           /* OTP_BDADDR */
    default: return 0;
    }
}

static int tlv_lesen(const uint8_t* r, int n, struct version_tlv* v) {
    memset(v, 0, sizeof(*v));
    if (n < 1) return -1;
    int p = 1;   /* Status ueberspringen */
    while (p < n) {
        if (n - p < 2) return -1;
        uint8_t typ = r[p], len = r[p + 1];
        if (n - p < 2 + len) return -1;
        if (len < tlv_min(typ)) return -1;
        const uint8_t* val = r + p + 2;
        switch (typ) {
        case 0x10: v->cnvi_top = le32(val); break;
        case 0x11: v->cnvr_top = le32(val); break;
        case 0x12: v->cnvi_bt = le32(val); break;
        case 0x13: v->cnvr_bt = le32(val); break;
        case 0x1c: v->img_type = val[0]; break;
        case 0x28: v->secure_boot = val[0]; break;
        case 0x2e: v->limited_cce = val[0]; break;
        case 0x2f: v->sbe_type = val[0]; break;
        case 0x50: {
            int k = len < 64 ? len : 64;
            memcpy(v->fw_id, val, (size_t)k); v->fw_id[k] = 0;
            break;
        }
        default: break;
        }
        p += 2 + len;
    }
    v->ok = 1;
    return 0;
}

/* ─── Senden ─── */
static int befehl(uint16_t op, const void* par, uint8_t len, uint8_t* ret, uint8_t* rn, uint32_t ticks) {
    return bt_befehl_sync(op, par, len, ret, rn, ticks);
}

static void fortschritt(void) {
    if (!I.gesamt) return;
    uint32_t fertig = I.pos > I.strom_start ? I.pos - I.strom_start : 0;
    int p = (int)((uint64_t)fertig * 100 / I.gesamt);
    if (p > 100) p = 100;
    if (p / 5 == I.letzte_prozent / 5 && p < 100) return;
    I.letzte_prozent = p;
    char t[80]; int q = t_an(t, 0, sizeof t, "Intel-BT: Firmware wird geladen, ");
    q = dez_an(t, q, sizeof t, (uint32_t)p);
    t_an(t, q, sizeof t, " %");
    treiber_aktualisieren("bluetooth", t, TR_LAEUFT);
}

/* Ein Stueck (Fragmenttyp + Daten) in Teilen zu je 252 Byte senden.
 * Rueckgabe: 0 = fertig, -1 = Fehler. (Je Aufruf ein 252-Byte-Befehl.) */
static int sicher_senden(uint8_t typ, const uint8_t* d, uint32_t n) {
    while (n > 0) {
        uint8_t buf[253];
        uint32_t k = n > BT_INTEL_STUECK ? BT_INTEL_STUECK : n;
        buf[0] = typ;
        memcpy(buf + 1, d, k);
        uint8_t ret[16], rn = 0;
        int r = befehl(OP_INTEL_SECURE, buf, (uint8_t)(k + 1), ret, &rn, 100);
        if (r != 0 || rn < 1 || ret[0] != 0) { bt_log("Intel: Secure-Send abgelehnt/ohne Antwort", (uint32_t)(r & 0xFFFF) | ((uint32_t)(rn ? ret[0] : 0xFF) << 16)); return -1; }
        d += k; n -= k;
    }
    return 0;
}

/* Befehlsstrom: zusammengehoerige Befehle mit Laenge durch 4 teilbar am Stueck senden (wie Linux).
 * Je Aufruf hoechstens "budget" Stuecke. Rueckgabe: 1 = Strom zu Ende, 0 = weiter, -1 = Fehler. */
static int strom_senden(int budget) {
    while (budget-- > 0) {
        if (I.pos >= I.fw_n) return 1;
        uint32_t frag = 0;
        for (;;) {
            if (I.pos + frag + 3 > I.fw_n) return -1;
            frag += 3u + I.fw[I.pos + frag + 2];
            if (I.pos + frag > I.fw_n) return -1;
            if (frag % 4 == 0) break;
        }
        if (sicher_senden(0x01, I.fw + I.pos, frag) != 0) return -1;
        I.pos += frag;
    }
    return I.pos >= I.fw_n ? 1 : 0;
}

/* Startadresse und Bauversion aus dem Befehlsstrom (Befehl 0xFC0E) lesen */
static int boot_adresse_suchen(uint32_t ab) {
    uint32_t p = ab;
    while (p + 3 <= I.fw_n) {
        uint16_t op = le16(I.fw + p);
        uint8_t pl = I.fw[p + 2];
        if (p + 3 + pl > I.fw_n) break;
        if (op == OP_INTEL_WRITE_BOOT && pl >= 4) { I.boot_addr = le32(I.fw + p + 3); return 0; }
        p += 3u + pl;
    }
    return -1;
}

/* Kopf je nach Chip/Dateiaufbau senden und Anfang des Befehlsstroms bestimmen */
static int kopf_senden(void) {
    const uint8_t* f = I.fw;
    if (I.fw_n < RSA_KOPF) return -1;
    uint32_t css = le32(f + CSS_VERSION);
    if (css != CSS_RSA && css != CSS_HYBRID) { bt_log("Intel: unbekannte CSS-Version", css); return -1; }
    int variant = I.tlv ? ((I.v.cnvi_bt >> 16) & 0x3F) : I.hw_variant;
    int sbe = I.tlv ? I.v.sbe_type : 0;

    if (variant <= 0x14 || (css == CSS_RSA && sbe == 0)) {
        if (sicher_senden(0x00, f, 128) || sicher_senden(0x03, f + 128, 256) || sicher_senden(0x02, f + 388, 256)) return -1;
        I.strom_start = RSA_KOPF + ((variant >= 0x17) ? ECDSA_KOPF : 0);
    } else if (variant >= 0x17 && css == CSS_RSA && sbe == 1) {
        if (I.fw_n < RSA_KOPF + ECDSA_KOPF) return -1;
        if (f[RSA_KOPF] != 0x06 || le32(f + RSA_KOPF + CSS_VERSION) != CSS_ECDSA) return -1;
        if (sicher_senden(0x00, f + 644, 128) || sicher_senden(0x03, f + 644 + 128, 96) || sicher_senden(0x02, f + 644 + 224, 96)) return -1;
        I.strom_start = RSA_KOPF + ECDSA_KOPF;
    } else if (variant >= 0x20 && css == CSS_HYBRID) {
        if (I.fw_n < HYBRID_BEFEHLE) return -1;
        /* CSS 128, ECDSA-Schluessel 96 (ab 128), -Signatur 96, LMS-Schluessel 52 (ab 320), -Signatur 1744 */
        if (sicher_senden(0x00, f, 128) || sicher_senden(0x03, f + 128, 96) || sicher_senden(0x02, f + 128 + 96, 96) ||
            sicher_senden(0x05, f + 320, 52) || sicher_senden(0x04, f + 320 + 52, 1744)) return -1;
        I.strom_start = HYBRID_BEFEHLE;
    } else {
        bt_log("Intel: Dateiaufbau passt nicht zum Chip", (uint32_t)variant);
        return -1;
    }
    if (I.strom_start >= I.fw_n) return -1;
    I.pos = I.strom_start;
    I.gesamt = I.fw_n - I.strom_start;
    return 0;
}

/* Neuversuch: Chip in den Bootloader zuruecksetzen (USB meldet sich neu an) oder aufgeben */
static void neuversuch_oder_fehler(const char* text, uint32_t wert) {
    fw_freigeben();
    if (g_neuversuche < MAX_NEUVERSUCHE) {
        g_neuversuche++;
        bt_log("Intel: Fehler, setze Chip zurueck, Versuch", (uint32_t)g_neuversuche);
        uint8_t par[8] = { 0x01, 0x01, 0x01, 0x00, 0, 0, 0, 0 };
        uint8_t r[8], rn = 0;
        befehl(OP_INTEL_RESET, par, 8, r, &rn, 100);
        I.zustand = I_FEHLER;   /* meldet sich der Chip neu an, ruft bt_intel_pruefen() einen neuen Versuch auf */
        status_text("Intel-BT: Firmware-Laden fehlgeschlagen (Adapter neu anstecken oder Firmware pruefen)", TR_FEHLER);
        return;
    }
    fehler(text, wert);
}

/* ─── Einstieg ─── */
int bt_intel_pruefen(struct usb_geraet* g) {
    if (!g || g->dev_desc.idVendor != INTEL_VID) return 0;
    if (I.zustand != I_AUS && I.zustand != I_FEHLER && I.zustand != I_FERTIG) return 1;
    memset(&I, 0, sizeof(I));
    I.g = g;
    I.zustand = I_START;
    bt_log("Intel-Bluetooth erkannt, PID", g->dev_desc.idProduct);
    status_text("Intel-BT: Firmware wird vorbereitet", TR_LAEUFT);
    return 1;
}

int bt_intel_aktiv(void) { return I.zustand != I_AUS && I.zustand != I_FERTIG && I.zustand != I_FEHLER; }

void bt_intel_entfernt(struct usb_geraet* g) {
    if (I.g == g && I.zustand != I_AUS) {
        fw_freigeben();
        I.zustand = I_AUS; I.g = 0;
    }
}

/* Hersteller-Ereignis (0xFF), p[0] = Unterereignis */
void bt_intel_ereignis(const uint8_t* p, uint8_t n) {
    if (I.zustand == I_AUS || n < 1) return;
    if (p[0] == 0x06 && n >= 5) {              /* Ergebnis des Firmware-Ladens: result, opcode(2), status */
        I.ergebnis_da = 1;
        I.ergebnis_ok = (p[1] == 0);
    } else if (p[0] == 0x02 && n >= 7) {       /* Bootup */
        I.bootup_da = 1;
    }
}

static void nach_version(void) {
    I.zustand = I_VERSION;
}

void bt_intel_tick(void) {
    if (I.zustand == I_AUS || I.zustand == I_FEHLER || I.zustand == I_FERTIG || !I.g) return;
    uint64_t jetzt = timer_get_ticks();
    uint8_t ret[255]; uint8_t rn = 0;

    switch (I.zustand) {
    case I_START: {
        if (jetzt < I.warte_bis) return;
        /* Manche Adapter beantworten den ersten Befehl nicht ordentlich: einmal HCI-Reset vorweg */
        uint16_t pid = I.g->dev_desc.idProduct;
        if ((pid == 0x07dc || pid == 0x0a2a) && !I.runde) {
            I.runde = 1;
            uint8_t r2[8], n2 = 0;
            befehl(0x0C03, 0, 0, r2, &n2, 100);
        }
        uint8_t par = 0xFF;
        int r = befehl(OP_INTEL_VERSION, &par, 1, ret, &rn, 100);
        if (r == -2) return;                        /* HCI-Kern noch beschaeftigt: naechster Durchlauf */
        if (r != 0) {
            if (++I.such_versuche < 3) { I.warte_bis = jetzt + 50; return; }
            fehler("Intel-BT: Versionsabfrage ohne Antwort", (uint32_t)(r & 0xFFFF));
            return;
        }
        if (rn < 1 || ret[0] != 0) { fehler("Intel-BT: Versionsabfrage abgelehnt", rn ? ret[0] : 0xFF); return; }
        if (rn == 10 && ret[1] == 0x37) {
            I.tlv = 0;
            I.hw_platform = ret[1]; I.hw_variant = ret[2]; I.hw_revision = ret[3];
            I.fw_variant = ret[4]; I.fw_revision = ret[5];
            bt_log("Intel (alt) hw_variant", (uint32_t)I.hw_variant);
            bt_log("Intel (alt) fw_variant", (uint32_t)I.fw_variant);
            switch (I.hw_variant) {
            case 0x0b: case 0x0c: case 0x11: case 0x12: case 0x13: case 0x14: break;
            default: fehler("Intel-BT: Chip-Variante nicht unterstuetzt", (uint32_t)I.hw_variant); return;
            }
        } else {
            if (tlv_lesen(ret, rn, &I.v) != 0) { fehler("Intel-BT: Versionsantwort nicht lesbar", rn); return; }
            I.tlv = 1;
            int plattform = (I.v.cnvi_bt >> 8) & 0xFF;
            I.hw_variant = (I.v.cnvi_bt >> 16) & 0x3F;
            bt_log("Intel (TLV) hw_variant", (uint32_t)I.hw_variant);
            bt_log("Intel (TLV) Bildtyp", I.v.img_type);
            if (plattform != 0x37) { fehler("Intel-BT: Plattform nicht unterstuetzt", (uint32_t)plattform); return; }
            switch (I.hw_variant) {
            case 0x11: case 0x12: case 0x13: case 0x14:
                /* Alte Bootloader-Chips: die TLV-Antwort reicht nicht fuer den Dateinamen, "alt" abfragen */
                I.tlv = 0;
                {
                    int r2 = befehl(OP_INTEL_VERSION, 0, 0, ret, &rn, 100);
                    if (r2 != 0 || rn != 10 || ret[0] != 0) { fehler("Intel-BT: Versionsabfrage (alt) fehlgeschlagen", (uint32_t)(r2 & 0xFFFF)); return; }
                    I.hw_platform = ret[1]; I.hw_variant = ret[2]; I.hw_revision = ret[3];
                    I.fw_variant = ret[4]; I.fw_revision = ret[5];
                }
                break;
            case 0x17: case 0x18: case 0x19: case 0x1b: case 0x1c: case 0x1d: case 0x1e:
            case 0x1f: case 0x20: case 0x21: case 0x22: break;
            default: fehler("Intel-BT: Chip-Variante nicht unterstuetzt", (uint32_t)I.hw_variant); return;
            }
        }
        nach_version();
        return;
    }

    case I_VERSION: {
        int betrieb = I.tlv ? (I.v.img_type == 0x03) : (I.fw_variant == 0x23);
        if (betrieb) {
            bt_log("Intel: Betriebsfirmware laeuft schon", 0);
            I.zustand = I_NACH_BOOT;
            return;
        }
        if (!I.tlv) {
            /* Boot-Parameter */
            int r = befehl(OP_INTEL_BOOTPAR, 0, 0, ret, &rn, 100);
            if (r != 0 || rn != 23 || ret[0] != 0) { fehler("Intel-BT: Boot-Parameter nicht lesbar", (uint32_t)(r & 0xFFFF) | ((uint32_t)rn << 16)); return; }
            I.dev_revid = le16(ret + 4);
            if (ret[21] != 0) { fehler("Intel-BT: Ladeverfahren nicht unterstuetzt", ret[21]); return; }   /* limited_cce */
            dateiname_alt(I.fw_name, sizeof I.fw_name, "sfi");
        } else {
            if (I.v.limited_cce != 0) { fehler("Intel-BT: Ladeverfahren nicht unterstuetzt", I.v.limited_cce); return; }
            dateiname_tlv(I.fw_name, sizeof I.fw_name, "sfi", I.v.img_type == 0x01);
        }
        serial_debug_print("[bt] Intel: suche Firmware "); serial_debug_print(I.fw_name); serial_debug_print("\n");
        I.such_versuche = 0; I.warte_bis = 0;
        I.zustand = I_DATEI;
        return;
    }

    case I_DATEI: {
        if (jetzt < I.warte_bis) return;
        int r = datei_suchen(I.fw_name, &I.fw, &I.fw_n, &I.fw_heap);
        if (r <= 0) {
            /* C: kann beim Start noch nicht da sein: ein paar Sekunden weitersuchen */
            if (r == 0 && I.such_versuche < 8) { I.such_versuche++; I.warte_bis = jetzt + 100; return; }
            if (r < 0) { fehler("Intel-BT: Firmwaredatei nicht lesbar", 0); return; }
            fehler_datei(I.fw_name);
            return;
        }
        bt_log("Intel: Firmware gefunden, Groesse", I.fw_n);
        if (I.fw_n < RSA_KOPF) { fw_freigeben(); fehler("Intel-BT: Firmwaredatei zu klein", I.fw_n); return; }
        I.kopf_fertig = 0;
        I.zustand = I_SENDEN;
        return;
    }

    case I_SENDEN: {
        if (!I.kopf_fertig) {
            I.ergebnis_da = 0; I.ergebnis_ok = 0;
            if (kopf_senden() != 0) { neuversuch_oder_fehler("Intel-BT: Firmware-Kopf abgelehnt", 0); return; }
            if (boot_adresse_suchen(I.strom_start) != 0) { fw_freigeben(); fehler("Intel-BT: keine Startadresse in der Firmware", 0); return; }
            bt_log("Intel: Startadresse", I.boot_addr);
            I.kopf_fertig = 1;
            I.letzte_prozent = -10;
            return;
        }
        int r = strom_senden(6);
        fortschritt();
        if (r < 0) { neuversuch_oder_fehler("Intel-BT: Firmware-Daten abgelehnt", I.pos); return; }
        if (r == 1) {
            I.warte_bis = jetzt + 500;      /* 5 s auf das Ergebnis */
            I.zustand = I_ERGEBNIS;
        }
        return;
    }

    case I_ERGEBNIS: {
        if (I.ergebnis_da) {
            if (!I.ergebnis_ok) { neuversuch_oder_fehler("Intel-BT: Chip meldet Firmwarefehler", 0); return; }
            fw_freigeben();
            I.bootup_da = 0;
            I.zustand = I_BOOT;
            return;
        }
        if (jetzt > I.warte_bis) neuversuch_oder_fehler("Intel-BT: keine Rueckmeldung nach dem Laden", 0);
        return;
    }

    case I_BOOT: {
        uint8_t par[8] = { 0x00, 0x01, 0x00, 0x01, (uint8_t)I.boot_addr, (uint8_t)(I.boot_addr >> 8), (uint8_t)(I.boot_addr >> 16), (uint8_t)(I.boot_addr >> 24) };
        int r = befehl(OP_INTEL_RESET, par, 8, ret, &rn, 100);
        if (r == -2) return;
        if (r != 0) { neuversuch_oder_fehler("Intel-BT: Start-Befehl ohne Antwort", (uint32_t)(r & 0xFFFF)); return; }
        I.warte_bis = jetzt + 500;
        I.zustand = I_BOOT_WARTE;
        return;
    }

    case I_BOOT_WARTE: {
        if (!I.bootup_da) {
            if (jetzt > I.warte_bis) neuversuch_oder_fehler("Intel-BT: Chip startet nicht", 0);
            return;
        }
        bt_log("Intel: Firmware gestartet", 0);
        if (!I.tlv) {
            /* nach dem Start die neue Version lesen (nur zur Kontrolle im Protokoll) */
            uint8_t par = 0xFF;
            int r = befehl(OP_INTEL_VERSION, &par, 1, ret, &rn, 100);
            if (r == 0 && rn == 10 && ret[0] == 0) { I.fw_variant = ret[4]; I.fw_revision = ret[5]; bt_log("Intel: fw_variant jetzt", ret[4]); }
            I.zustand = I_NACH_BOOT;
            return;
        }
        /* TLV: Version neu lesen; kam ein Zwischenlader (Bildtyp 2), folgt die naechste Datei */
        uint8_t par = 0xFF;
        int r = befehl(OP_INTEL_VERSION, &par, 1, ret, &rn, 100);
        if (r != 0 || rn < 1 || ret[0] != 0 || tlv_lesen(ret, rn, &I.v) != 0) {
            fehler("Intel-BT: Version nach dem Start nicht lesbar", (uint32_t)(r & 0xFFFF));
            return;
        }
        bt_log("Intel: Bildtyp jetzt", I.v.img_type);
        if (I.v.img_type == 0x03) { I.zustand = I_NACH_BOOT; return; }
        if (++I.runde > 3) { fehler("Intel-BT: Chip bleibt im Lader", I.v.img_type); return; }
        dateiname_tlv(I.fw_name, sizeof I.fw_name, "sfi", I.v.img_type == 0x01);
        serial_debug_print("[bt] Intel: suche Firmware "); serial_debug_print(I.fw_name); serial_debug_print("\n");
        I.such_versuche = 0; I.warte_bis = 0;
        I.zustand = I_DATEI;
        return;
    }

    case I_NACH_BOOT: {
        /* DDC-Parameter (optional) */
        char ddc[96];
        if (I.tlv) dateiname_tlv(ddc, sizeof ddc, "ddc", 0);
        else dateiname_alt(ddc, sizeof ddc, "ddc");
        const uint8_t* d = 0; uint32_t dn = 0; int dheap = 0;
        if (datei_suchen(ddc, &d, &dn, &dheap) == 1) {
            uint32_t p = 0; int ok = 1;
            while (p < dn) {
                uint32_t pl = d[p] + 1u;
                if (pl < 3 || pl > 255 || p + pl > dn) { ok = 0; break; }
                uint8_t r2[8], n2 = 0;
                if (befehl(OP_INTEL_DDC, d + p, (uint8_t)pl, r2, &n2, 100) != 0) { ok = 0; break; }
                p += pl;
            }
            bt_log(ok ? "Intel: DDC-Parameter eingespielt" : "Intel: DDC-Parameter fehlerhaft", dn);
            if (dheap) kfree((void*)d);
        } else {
            serial_debug_print("[bt] Intel: keine DDC-Datei ("); serial_debug_print(ddc); serial_debug_print("), weiter ohne\n");
        }
        uint8_t mask[8] = { 0x87, 0x0c, 0, 0, 0, 0, 0, 0 };
        befehl(OP_INTEL_EVMASK, mask, 8, ret, &rn, 100);
        g_neuversuche = 0;
        I.zustand = I_FERTIG;
        bt_log("Intel: bereit, starte HCI", 0);
        bt_hci_init_starten();
        return;
    }
    default: return;
    }
}
