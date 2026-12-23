/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * bt_mtk.c - MediaTek-Bluetooth (MT7922 / RZ616, auch MT7961, MT7902) ueber USB.
 *
 * Diese Chips melden sich zwar als normaler HCI-Adapter (Klasse E0/01/01), antworten aber erst
 * auf HCI-Befehle, nachdem eine Firmware ("Patch") hochgeladen wurde. Das geschieht ueber MediaTeks
 * eigene "WMT"-Befehle (HCI-Opcode 0xFC6F); die Antworten kommen NICHT ueber den Interrupt-Endpunkt,
 * sondern muessen ueber die Steuerleitung (Vendor-Request 1, wValue 48) abgefragt werden.
 *
 * Ablauf (nach dem Vorbild des Linux-Treibers btmtk.c):
 *   1. Chip-Kennung ueber Vendor-Register lesen
 *   2. Firmwaredatei C:\BT7922.BIN oeffnen (die Datei BT_RAM_CODE_MT7922_1_1_hdr.bin aus dem
 *      linux-firmware-Paket, unter 8.3-Namen abgelegt) und Kopf/Abschnittsliste lesen
 *   3. je Abschnitt: Ankuendigung (52 Byte Abschnittsbeschreibung), dann Daten in 250-Byte-Bloecken
 *   4. kurz warten, Endpunkte zuruecksetzen, Bluetooth-Funktion einschalten
 *   5. danach laeuft die normale HCI-Initialisierung (bt_hci.c)
 *
 * Alles ist eine Zustandsmaschine, die aus bt_tick() weitergeschaltet wird; pro Aufruf werden nur
 * wenige Bloecke uebertragen, damit Oberflaeche und Eingabe nicht stehen bleiben. Das Warten auf eine
 * einzelne Antwort ist auf 300 ms begrenzt.
 *
 * NICHT an echter Hardware getestet (QEMU hat kein MediaTek-Bluetooth): Die Diagnose-Ausgaben
 * ([bt] ... auf COM1) zeigen, an welcher Stelle es haengt.
 */
#include "vfs.h"
#include "bt.h"
#include "usb.h"
#include "serial.h"
#include "string.h"
#include "timer.h"
#include "treiber.h"
#include "fat32.h"

#define MTK_VID 0x0E8D

#define WMT_PATCH_DWNLD 0x01
#define WMT_FUNC_CTRL   0x06

#define REG_EP_RST_OPT  0x74011890u
#define EP_RST_IN_OUT   0x00010001u

#define DATEINAME "BT7922.BIN"

/* Eingebundene Firmware (kernel/bt_mtk_firmware_blob.asm); Laenge 0 = Platzhalter, dann C:\BT7922.BIN */
extern const uint8_t bt_mtk_fw_start[];
extern const uint8_t bt_mtk_fw_end[];
#define KOPF_GROESSE 32
#define GD_GROESSE   64
#define SEK_GROESSE  64
#define BLOCK        250

enum {
    M_AUS = 0,
    M_ID,
    M_DATEI,          /* Datei suchen (mit Wiederholung) */
    M_SEKTION,        /* naechsten Abschnitt ankuendigen */
    M_SEKTION_WARTE,  /* Chip meldet "in Arbeit": 100 ms warten */
    M_DATEN,
    M_AKTIV_WARTE,
    M_RESET_WARTE,    /* nach Chip-Reset: Chip neu starten lassen, dann von vorn */
    M_FEHLER
};

static struct {
    struct usb_geraet* g;
    int zustand;
    uint64_t warte_bis;
    uint32_t dev_id;
    uint32_t datei_groesse;
    int eingebaut;
    uint32_t sek_n, sek_i;
    uint32_t sek_off, sek_rest, sek_pos;
    uint32_t gesamt, geladen;
    int erst_block;
    int retry;
    int letzte_prozent;
    uint8_t sm[SEK_GROESSE];
} M;

/* Neuversuche je Start (ueberleben pruefen()/memset, damit eine Neuaufzaehlung nach dem Reset
 * keine Endlosschleife aus Reset und Laden ergibt). */
#define MAX_NEUVERSUCHE 2
static int g_neuversuche = 0;

static uint8_t win[4096];
static uint32_t win_off = 0xFFFFFFFFu;

static uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void zahl_text(char* out, uint32_t v) {
    char t[12]; int n = 0;
    if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    int p = 0; while (n) out[p++] = t[--n];
    out[p] = 0;
}

static void fehler(const char* text, uint32_t wert) {
    bt_log(text, wert);
    treiber_eintragen("bluetooth", "1.0", text, TR_FEHLER, TK_ANSCHLUESSE);
    M.zustand = M_FEHLER;
}

/* ─── Vendor-Register (MediaTek) ─── */
static int reg_lesen(uint32_t reg, uint32_t* val) {
    uint8_t setup[8], b[4] = {0};
    usb_setup_paket_bauen(setup, 0xC0, 0x63, (uint16_t)(reg >> 16), (uint16_t)(reg & 0xFFFF), 4);
    int r = usb_control_transfer(M.g->adresse, M.g->max_paketgroesse0, setup, b, 4, 1, M.g->lowspeed);
    if (r < 4) return -1;
    *val = le32(b);
    return 0;
}

static int uhw_schreiben(uint32_t reg, uint32_t val) {
    uint8_t setup[8], b[4];
    b[0] = (uint8_t)val; b[1] = (uint8_t)(val >> 8); b[2] = (uint8_t)(val >> 16); b[3] = (uint8_t)(val >> 24);
    usb_setup_paket_bauen(setup, 0x5E, 0x02, (uint16_t)(reg >> 16), (uint16_t)(reg & 0xFFFF), 4);
    return usb_control_transfer(M.g->adresse, M.g->max_paketgroesse0, setup, b, 4, 0, M.g->lowspeed) < 0 ? -1 : 0;
}

static int uhw_lesen(uint32_t reg, uint32_t* val) {
    uint8_t setup[8], b[4] = {0};
    usb_setup_paket_bauen(setup, 0xDE, 0x01, (uint16_t)(reg >> 16), (uint16_t)(reg & 0xFFFF), 4);
    int r = usb_control_transfer(M.g->adresse, M.g->max_paketgroesse0, setup, b, 4, 1, M.g->lowspeed);
    if (r < 4) return -1;
    *val = le32(b);
    return 0;
}

#define REG_BT_SUBSYS_RST 0x70002610u

/* Chip-Reset des Bluetooth-Teils (MT7922), Abfolge nach Linux btmtk_usb_subsys_reset():
 * Reset-Bits setzen, Endpunkte zuruecksetzen, Reset ausloesen, 100 ms warten. */
static int chip_reset(void) {
    uint32_t v = 0;
    if (uhw_lesen(REG_BT_SUBSYS_RST, &v) < 0) return -1;
    if (uhw_schreiben(REG_BT_SUBSYS_RST, v | 0x00002020u) < 0) return -1;
    if (uhw_schreiben(REG_EP_RST_OPT, EP_RST_IN_OUT) < 0) return -1;
    if (uhw_lesen(REG_BT_SUBSYS_RST, &v) < 0) return -1;
    if (uhw_schreiben(REG_BT_SUBSYS_RST, v | 1u) < 0) return -1;
    timer_busy_delay_ms(100);
    return 0;
}

/* Laufzeitfehler beim Laden/Einschalten: erst Chip zuruecksetzen und neu laden (bis MAX_NEUVERSUCHE),
 * erst danach als Fehler melden. Fehler der Datei selbst (fehlt/falsches Format) gehen direkt in fehler(). */
static void neuversuch_oder_fehler(const char* text, uint32_t wert) {
    if (M.dev_id == 0x7922 && g_neuversuche < MAX_NEUVERSUCHE) {
        bt_log(text, wert);
        g_neuversuche++;
        bt_log("MediaTek: Neuversuch nach Chip-Reset", (uint32_t)g_neuversuche);
        char t[48] = "MediaTek-BT: Neuversuch # nach Chip-Reset";
        t[24] = (char)('0' + g_neuversuche);
        treiber_aktualisieren("bluetooth", t, TR_LAEUFT);
        if (chip_reset() == 0) {
            M.sek_n = M.sek_i = M.sek_off = M.sek_rest = M.sek_pos = 0;
            M.gesamt = M.geladen = 0;
            M.erst_block = 0; M.retry = 0; M.letzte_prozent = 0;
            M.zustand = M_RESET_WARTE;
            M.warte_bis = timer_get_ticks() + 30;      /* 300 ms: Chip neu starten lassen */
            return;
        }
        bt_log("MediaTek: Chip-Reset nicht moeglich", 0);
    } else if (g_neuversuche > 0) {
        bt_log("MediaTek: Fehler auch nach Neuversuchen, Anzahl", (uint32_t)g_neuversuche);
    }
    fehler(text, wert);
}

/* ─── Firmwaredatei (Fenster-Cache, damit keine 517 KB am Stueck im Speicher liegen muessen) ─── */
static int fw_lesen(uint32_t off, uint8_t* out, uint32_t n) {
    if (M.eingebaut) {
        if ((uint64_t)off + n > M.datei_groesse) return -1;
        memcpy(out, bt_mtk_fw_start + off, n);
        return 0;
    }
    for (uint32_t i = 0; i < n; ) {
        uint32_t fo = (off + i) & ~4095u;
        if (fo != win_off) {
            uint32_t cnt = M.datei_groesse - fo > 4096 ? 4096 : M.datei_groesse - fo;
            if (fo >= M.datei_groesse) return -1;
            {   /* ueber das VFS: C: kann FAT32 oder exFAT sein */
                int fd = vfs_open("C:\\" DATEINAME), ok = 0;
                if (fd >= 0) { ok = vfs_seek(fd, (int64_t)fo, 0) == 0 && vfs_read(fd, win, cnt) == (int)cnt; vfs_close(fd); }
                if (!ok) { win_off = 0xFFFFFFFFu; return -1; }
            }
            win_off = fo;
        }
        uint32_t im = (off + i) - fo;
        uint32_t k = 4096 - im;
        if (k > n - i) k = n - i;
        if (off + i + k > M.datei_groesse) return -1;
        memcpy(out + i, win + im, k);
        i += k;
    }
    return 0;
}

/* ─── WMT-Befehl senden und Antwort abwarten ─── */
struct wmt_antwort { uint8_t flag; int hat_status; uint16_t status; };

static int wmt(uint8_t op, uint8_t flag, const uint8_t* data, uint16_t dlen, struct wmt_antwort* a) {
    uint8_t buf[3 + 5 + 252];
    if (dlen > 250) return -1;
    uint8_t plen = (uint8_t)(5 + dlen);
    buf[0] = 0x6F; buf[1] = 0xFC; buf[2] = plen;
    buf[3] = 1;                         /* dir */
    buf[4] = op;
    buf[5] = (uint8_t)((dlen + 1) & 0xFF); buf[6] = (uint8_t)((dlen + 1) >> 8);
    buf[7] = flag;
    if (dlen) memcpy(buf + 8, data, dlen);
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x20, 0x00, 0, M.g->interface_nummer, (uint16_t)(3 + plen));
    if (usb_control_transfer(M.g->adresse, M.g->max_paketgroesse0, setup, buf, (uint16_t)(3 + plen), 0, M.g->lowspeed) < 0)
        return -2;

    uint64_t ende = timer_get_ticks() + 30;      /* 300 ms */
    int fehl = 0;
    for (;;) {
        uint8_t e[64];
        usb_setup_paket_bauen(setup, 0xC0, 0x01, 48, 0, 64);
        int n = usb_control_transfer(M.g->adresse, M.g->max_paketgroesse0, setup, e, 64, 1, M.g->lowspeed);
        if (n >= 7 && e[0] == 0xE4) {
            if (e[3] != op) return -4;
            if (a) {
                a->flag = e[6];
                a->hat_status = n >= 9;
                a->status = a->hat_status ? (uint16_t)((e[7] << 8) | e[8]) : 0;
            }
            return 0;
        }
        if (n < 0 && ++fehl > 50) return -3;
        if (timer_get_ticks() > ende) return -5;
        if (n <= 0) timer_busy_delay_ms(1);
    }
}

static void interrupt_leeren(void) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc || !hc->interrupt_bericht_abholen || !M.g || !M.g->interrupt_ep_eingerichtet) return;
    uint8_t b[64];
    for (int i = 0; i < 64; i++) if (hc->interrupt_bericht_abholen(M.g->adresse, M.g->interrupt_ep_adresse, b, sizeof(b)) <= 0) break;
}

static void fertig(void) {
    struct usb_geraet* g = M.g;
    interrupt_leeren();
    M.zustand = M_AUS;
    g_neuversuche = 0;
    bt_log("MediaTek: Firmware aktiv, starte HCI", 0);
    bt_hci_nach_firmware(g);
}

/* ─── Einstieg ─── */
int bt_mtk_pruefen(struct usb_geraet* g) {
    if (!g || g->dev_desc.idVendor != MTK_VID) return 0;
    if (M.zustand != M_AUS && M.zustand != M_FEHLER) return 1;
    memset(&M, 0, sizeof(M));
    win_off = 0xFFFFFFFFu;
    M.g = g;
    M.zustand = M_ID;
    bt_log("MediaTek-Bluetooth erkannt, PID", g->dev_desc.idProduct);
    treiber_eintragen("bluetooth", "1.0", "MediaTek-BT: Firmware wird vorbereitet", TR_LAEUFT, TK_ANSCHLUESSE);
    return 1;
}

void bt_mtk_entfernt(struct usb_geraet* g) {
    if (M.g == g && M.zustand != M_AUS) {
        M.zustand = M_AUS; M.g = 0;
        treiber_eintragen("bluetooth", "1.0", "Bluetooth-Adapter: entfernt", TR_KEIN_GERAET, TK_ANSCHLUESSE);
    }
}

static void fortschritt(void) {
    if (!M.gesamt) return;
    int p = (int)((uint64_t)M.geladen * 100 / M.gesamt);
    if (p / 5 == M.letzte_prozent / 5 && p < 100) return;
    M.letzte_prozent = p;
    char t[80]; const char* k = "MediaTek-BT: Firmware wird geladen, ";
    int q = 0; while (k[q]) { t[q] = k[q]; q++; }
    char z[12]; zahl_text(z, (uint32_t)p);
    for (int i = 0; z[i]; i++) t[q++] = z[i];
    t[q++] = ' '; t[q++] = '%'; t[q] = 0;
    treiber_aktualisieren("bluetooth", t, TR_LAEUFT);
}

void bt_mtk_tick(void) {
    if (M.zustand == M_AUS || M.zustand == M_FEHLER || !M.g) return;
    uint64_t jetzt = timer_get_ticks();

    switch (M.zustand) {
    case M_ID: {
        uint32_t v = 0, fwv = 0, flav = 0;
        if (reg_lesen(0x80000008u, &v) < 0) { fehler("MediaTek-BT: Chip-Kennung nicht lesbar", 0); return; }
        if (reg_lesen(0x70010200u, &M.dev_id) < 0) { fehler("MediaTek-BT: Chip-Kennung nicht lesbar", 1); return; }
        reg_lesen(0x80021004u, &fwv);
        reg_lesen(0x70010020u, &flav);
        bt_log("MediaTek dev_id", M.dev_id);
        bt_log("MediaTek fw_version", fwv);
        bt_log("MediaTek flavor", flav);
        if (M.dev_id != 0x7922 && M.dev_id != 0x7961 && M.dev_id != 0x7902) {
            fehler("MediaTek-BT: Chip-Variante nicht unterstuetzt", M.dev_id);
            return;
        }
        M.zustand = M_DATEI;
        return;
    }
    case M_DATEI: {
        if (jetzt < M.warte_bis) return;
        uint32_t eing = (uint32_t)(bt_mtk_fw_end - bt_mtk_fw_start);
        if (eing > 0) {
            M.eingebaut = 1;
            M.datei_groesse = eing;
        } else {
            struct vfs_dirent e;
            if (vfs_stat("C:\\" DATEINAME, &e) != 0 || (e.attributes & VFS_ATTR_DIRECTORY) || e.groesse > 0xFFFFFFFFu) {
                treiber_eintragen("bluetooth", "1.0", "MediaTek-BT: C:\\" DATEINAME " fehlt", TR_FEHLER, TK_ANSCHLUESSE);
                M.warte_bis = jetzt + 500;
                return;
            }
            M.datei_groesse = (uint32_t)e.groesse;
        }
        uint8_t kopf[KOPF_GROESSE + GD_GROESSE];
        if (M.datei_groesse < sizeof(kopf) + SEK_GROESSE || fw_lesen(0, kopf, sizeof(kopf)) < 0) {
            fehler("MediaTek-BT: Firmware nicht lesbar/zu klein", M.datei_groesse);
            return;
        }
        M.sek_n = le32(kopf + KOPF_GROESSE + 12);
        char dt[17]; memcpy(dt, kopf, 16); dt[16] = 0;
        serial_debug_print("[bt] Firmware Bauzeit: "); serial_debug_print(dt); serial_debug_print("\n");
        bt_log("Firmware hw/sw", (uint32_t)(kopf[20] | (kopf[21] << 8)) << 16 | (uint32_t)(kopf[22] | (kopf[23] << 8)));
        bt_log("Firmware Abschnitte", M.sek_n);
        if (M.sek_n == 0 || M.sek_n > 8) { fehler("MediaTek-BT: Firmware hat unerwartetes Format", M.sek_n); return; }
        /* Gesamtgroesse fuer die Fortschrittsanzeige */
        for (uint32_t i = 0; i < M.sek_n; i++) {
            uint8_t sm[SEK_GROESSE];
            if (fw_lesen(KOPF_GROESSE + GD_GROESSE + SEK_GROESSE * i, sm, SEK_GROESSE) < 0) { fehler("MediaTek-BT: Abschnittsliste nicht lesbar", i); return; }
            M.gesamt += le32(sm + 16);
        }
        M.sek_i = 0;
        M.zustand = M_SEKTION;
        return;
    }
    case M_RESET_WARTE:
        if (jetzt >= M.warte_bis) M.zustand = M_ID;
        return;
    case M_SEKTION_WARTE:
        if (jetzt >= M.warte_bis) M.zustand = M_SEKTION;
        return;
    case M_SEKTION: {
        if (M.sek_i >= M.sek_n) { M.zustand = M_AKTIV_WARTE; M.warte_bis = jetzt + 12; return; }
        if (!M.retry) M.retry = 20;
        if (fw_lesen(KOPF_GROESSE + GD_GROESSE + SEK_GROESSE * M.sek_i, M.sm, SEK_GROESSE) < 0) { fehler("MediaTek-BT: Abschnitt nicht lesbar", M.sek_i); return; }
        uint32_t off = le32(M.sm + 4), dl = le32(M.sm + 16);
        if (dl == 0) { M.sek_i++; M.retry = 0; return; }
        if ((uint64_t)off + dl > M.datei_groesse) { fehler("MediaTek-BT: Firmware ist abgeschnitten", off); return; }
        uint8_t cmd[53];
        cmd[0] = 0;                     /* 0 = klassischer Lademodus */
        memcpy(cmd + 1, M.sm + 12, 52);
        struct wmt_antwort a;
        int r = wmt(WMT_PATCH_DWNLD, 0, cmd, sizeof(cmd), &a);
        if (r < 0) { neuversuch_oder_fehler("MediaTek-BT: Chip antwortet nicht (Abschnitt)", (uint32_t)-r); return; }
        bt_log("Abschnitt Ankuendigung flag", a.flag);
        if (a.flag == 2) { M.sek_i++; M.retry = 0; return; }     /* schon geladen */
        if (a.flag == 1) {                                        /* in Arbeit */
            if (--M.retry <= 0) { neuversuch_oder_fehler("MediaTek-BT: Chip bleibt 'in Arbeit'", 0); return; }
            M.zustand = M_SEKTION_WARTE; M.warte_bis = jetzt + 10;
            return;
        }
        M.sek_off = off; M.sek_rest = dl; M.sek_pos = 0; M.erst_block = 1; M.retry = 0;
        M.zustand = M_DATEN;
        return;
    }
    case M_DATEN: {
        for (int n = 0; n < 16 && M.sek_rest > 0; n++) {
            uint16_t dlen = M.sek_rest > BLOCK ? BLOCK : (uint16_t)M.sek_rest;
            uint8_t flag;
            if (M.erst_block) { flag = 1; M.erst_block = 0; }
            else if (M.sek_rest - dlen == 0) flag = 3;
            else flag = 2;
            uint8_t blk[BLOCK];
            if (fw_lesen(M.sek_off + M.sek_pos, blk, dlen) < 0) { fehler("MediaTek-BT: Firmware nicht lesbar", M.sek_pos); return; }
            struct wmt_antwort a;
            int r = wmt(WMT_PATCH_DWNLD, flag, blk, dlen, &a);
            if (r < 0) { neuversuch_oder_fehler("MediaTek-BT: Uebertragung abgebrochen", M.geladen); return; }
            if (a.flag == 1) { neuversuch_oder_fehler("MediaTek-BT: Chip meldet 'in Arbeit' beim Laden", M.geladen); return; }
            M.sek_rest -= dlen; M.sek_pos += dlen; M.geladen += dlen;
            if (timer_get_ticks() - jetzt >= 2) break;
        }
        fortschritt();
        if (M.sek_rest == 0) { M.sek_i++; M.zustand = M_SEKTION; }
        return;
    }
    case M_AKTIV_WARTE: {
        if (jetzt < M.warte_bis) return;
        if (uhw_schreiben(REG_EP_RST_OPT, EP_RST_IN_OUT) < 0) { neuversuch_oder_fehler("MediaTek-BT: Endpunkt-Reset fehlgeschlagen", 0); return; }
        uint8_t one = 1;
        struct wmt_antwort a;
        int r = wmt(WMT_FUNC_CTRL, 0, &one, 1, &a);
        if (r < 0) { neuversuch_oder_fehler("MediaTek-BT: Einschalten fehlgeschlagen", (uint32_t)-r); return; }
        bt_log("Einschalten flag/status", (uint32_t)(a.flag << 16) | a.status);
        fertig();
        return;
    }
    default: return;
    }
}
