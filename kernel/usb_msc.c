/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "usb_msc.h"
#include "usb.h"
#include "vfs.h"
#include "blockdev.h"
#include "serial.h"
#include "string.h"
#include "timer.h"
#include "dma.h"
#include "gpt.h"
#include "treiber.h"
#include "xhci.h"

/*
 * Siehe usb_msc.h fuer die Einordnung. Bulk-Only Transport (BOT) in
 * drei Schritten pro Kommando: Command Block Wrapper (CBW) per Bulk-
 * OUT senden, Nutzdaten per Bulk-IN/-OUT uebertragen (falls welche
 * angefordert), Command Status Wrapper (CSW) per Bulk-IN lesen. Genau
 * die drei Schritte, die usb_msc_kommando() unten kapselt — jeder
 * SCSI-Befehl darunter ist nur noch ein Aufruf davon mit einem
 * anderen CDB (Command Descriptor Block).
 */

#define USB_MSC_MAX_LAUFWERKE 4
#define USB_MSC_DRIVE_BASIS   8   /* ata.c: 0-3 echtes ATA, 4-7 AHCI
                                   * (siehe ahci.h), USB-Laufwerke
                                   * fangen danach an */

#define CBW_SIGNATUR 0x43425355u   /* "USBC", little-endian im Puffer */
#define CSW_SIGNATUR 0x53425355u   /* "USBS" */

struct usb_msc_laufwerk {
    int aktiv;
    struct usb_geraet* g;
    uint8_t  lun;             /* logische Einheit (Kartenleser: je Einschub eine) */
    uint32_t sektor_groesse;
    uint64_t sektor_anzahl;   /* nur informativ (Anzeige, Blockgeraet) */
    uint32_t max_sektoren;    /* pro SCSI-Kommando (siehe MSC_DATEN_MAX) */
    int      fehler_gesamt;   /* Kommandos, die auch nach Wiederholung scheiterten */
    int      fehler_folge;    /* ... davon in Folge (0 nach jedem Erfolg) */
    uint64_t gestoert_bis;    /* timer-Ticks; solange nicht erreicht: sofort Fehler statt erneut zu warten */
    char     buchstaben[8];   /* eingehaengte Laufwerksbuchstaben (0-terminiert) */
    char     ven[9], prod[17], rev[5];   /* INQUIRY: Hersteller, Produkt, Version (fuer Windows-Programme, windows_geraet.c) */
};

static struct usb_msc_laufwerk laufwerke[USB_MSC_MAX_LAUFWERKE];
static uint32_t naechster_cbw_tag = 1;

/* ─── Kleine Helfer: Little-Endian in einen Bytepuffer schreiben/lesen —
 * dieselbe Handarbeit wie ueberall sonst in diesem Projekt (kein
 * memcpy auf potenziell falsch ausgerichtete Structs). ─── */
static void le32_schreiben(uint8_t* p, uint32_t wert) {
    p[0] = (uint8_t)(wert & 0xFF);
    p[1] = (uint8_t)((wert >> 8) & 0xFF);
    p[2] = (uint8_t)((wert >> 16) & 0xFF);
    p[3] = (uint8_t)((wert >> 24) & 0xFF);
}

static uint32_t le32_lesen(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* SCSI READ CAPACITY(10)/READ(10)/WRITE(10) benutzen Big-Endian
 * (Netzwerk-Bytereihenfolge) — anders als USB selbst (Little-Endian).
 * Getrennte Helfer, um Verwechslungen zu vermeiden. */
/* READ/WRITE-Befehl bauen: unterhalb von 2 TB READ(10)/WRITE(10) wie bisher, darueber READ(16)/WRITE(16).
 * Rueckgabe: CDB-Laenge (10 oder 16). */
static void be32_schreiben(uint8_t* p, uint32_t wert);
static uint8_t rw_cdb(uint8_t* cdb, int lesen, uint64_t lba, uint32_t n) {
    memset(cdb, 0, 16);
    if (lba + n <= 0x100000000ull && n <= 0xFFFF) {
        cdb[0] = lesen ? 0x28 : 0x2A;
        be32_schreiben(cdb + 2, (uint32_t)lba);
        cdb[7] = (uint8_t)(n >> 8); cdb[8] = (uint8_t)n;
        return 10;
    }
    cdb[0] = lesen ? 0x88 : 0x8A;
    be32_schreiben(cdb + 2, (uint32_t)(lba >> 32)); be32_schreiben(cdb + 6, (uint32_t)lba);
    be32_schreiben(cdb + 10, n);
    return 16;
}
static void be32_schreiben(uint8_t* p, uint32_t wert) {
    p[0] = (uint8_t)((wert >> 24) & 0xFF);
    p[1] = (uint8_t)((wert >> 16) & 0xFF);
    p[2] = (uint8_t)((wert >> 8) & 0xFF);
    p[3] = (uint8_t)(wert & 0xFF);
}

static uint32_t be32_lesen(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Kleine Hex-Ausgabe fuer Diagnosezwecke — gleiches Muster wie in
 * usb_hub.c/xhci.c. */
static void seriell_hex_wert(const char* praefix, int32_t wert) {
    const char* hex = "0123456789ABCDEF";
    char zeile[48];
    int p = 0;
    int i = 0;
    while (praefix[i]) zeile[p++] = praefix[i++];
    uint32_t uwert = (uint32_t)wert;
    for (int nib = 7; nib >= 0; nib--) zeile[p++] = hex[(int)((uwert >> (nib * 4)) & 0xF)];
    zeile[p] = 0;
    serial_debug_print(zeile);
    serial_debug_putc('\n');
}

/* Ein Endpunkt-Halt aus Sicht des GERAETS aufheben — CLEAR_FEATURE
 * (ENDPOINT_HALT), eine STANDARD-USB-Kontrollanfrage (bmRequestType
 * 0x02 = Host-zu-Geraet, Standard, Empfaenger Endpoint). Wichtig: das
 * ist etwas anderes als xHCI's Reset Endpoint Command (siehe xhci.c/
 * bulk_endpoint_zuruecksetzen()) — jenes setzt nur unsere EIGENE
 * Ring-Verfolgung im Host-Controller zurueck, sagt dem Geraet selbst
 * aber nichts. Ein gestallter Endpunkt bleibt aus Geraetesicht
 * gestallt, bis GENAU diese Anfrage kommt — ohne sie stallt der
 * naechste Versuch auf demselben Endpunkt sofort wieder, auch wenn
 * xHCI intern schon zurueckgesetzt wurde. */
static void endpunkt_halt_aufheben(struct usb_geraet* g, uint8_t ep_adresse) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x02, 0x01, 0, ep_adresse, 0);
    usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, 0, 0, 0, g->lowspeed);
}


/* ─── DMA-Puffer ───
 * CBW, CSW und Nutzdaten laufen ueber EINEN 64-KB-ausgerichteten Puffer. Grund: viele echte
 * xHCI-Controller vertragen keine Transfer-Puffer, die eine 64-KB-Grenze ueberschreiten
 * (QEMU ist da grosszuegig, Intel-Hardware nicht unbedingt). Mit 64-KB-Ausrichtung und
 * hoechstens 32 KB Daten ab Offset 4 KB kann das nie passieren.
 *   +0     CBW (31 Byte)
 *   +512   CSW (13 Byte)
 *   +4096  Nutzdaten, hoechstens MSC_DATEN_MAX Byte */
#define MSC_DATEN_MAX   32768u
#define MSC_OFF_CBW     0u
#define MSC_OFF_CSW     512u
#define MSC_OFF_DATEN   4096u
struct uas_ctx;
static struct uas_ctx* uas_von(struct usb_geraet* g);
static int uas_kommando(struct uas_ctx* u, uint8_t lun, const uint8_t* cdb, uint8_t cdb_laenge,
                        void* daten, uint32_t laenge, int richtung_in);
static uint8_t* dma_puf = 0;
static int dma_puf_versucht = 0;

static uint8_t* dma_puffer(void) {
    if (!dma_puf && !dma_puf_versucht) {
        dma_puf_versucht = 1;
        dma_puf = (uint8_t*)dma_alloc(65536, 65536);
        if (!dma_puf) serial_debug_print("[msc] Kein ausgerichteter DMA-Puffer - arbeite ohne.\n");
    }
    return dma_puf;
}

/* Ein SCSI-Kommando, ein Versuch: CBW senden, Nutzdaten, CSW lesen und pruefen.
 * 0 = Erfolg (CSW "Passed"), -1 sonst. daten_laenge <= MSC_DATEN_MAX. */
static int usb_msc_kommando_versuch(struct usb_geraet* g, uint8_t lun,
                                    const uint8_t* cdb, uint8_t cdb_laenge,
                                    void* daten, uint32_t daten_laenge, int richtung_in) {
    if (g->uas_aktiv) {
        struct uas_ctx* u = uas_von(g);
        return u ? uas_kommando(u, lun, cdb, cdb_laenge, daten, daten_laenge, richtung_in) : -1;
    }
    uint8_t cbw_lokal[31], csw_lokal[13];
    uint8_t* dp = dma_puffer();
    uint8_t* cbw = dp ? dp + MSC_OFF_CBW : cbw_lokal;
    uint8_t* csw = dp ? dp + MSC_OFF_CSW : csw_lokal;
    uint8_t* dbuf = (dp && daten_laenge <= MSC_DATEN_MAX) ? dp + MSC_OFF_DATEN : (uint8_t*)daten;

    memset(cbw, 0, 31);
    le32_schreiben(cbw + 0, CBW_SIGNATUR);
    uint32_t tag = naechster_cbw_tag++;
    le32_schreiben(cbw + 4, tag);
    le32_schreiben(cbw + 8, daten_laenge);
    cbw[12] = (uint8_t)(daten_laenge > 0 && richtung_in ? 0x80 : 0x00);   /* bmCBWFlags */
    cbw[13] = lun;   /* bCBWLUN */
    if (cdb_laenge > 16) cdb_laenge = 16;   /* CBWCB-Feld ist fest 16 Byte */
    cbw[14] = (uint8_t)(cdb_laenge & 0x1F);   /* bCBWCBLength */
    memcpy(cbw + 15, cdb, cdb_laenge);

    {
        int r = usb_bulk_transfer(g, g->bulk_out_ep_adresse, cbw, 31, 0);
        if (r != 31) {
            serial_debug_print("[msc] CBW-Versand fehlgeschlagen.\n");
            seriell_hex_wert("[msc]   Rueckgabewert=", r);
            return -1;
        }
    }

    if (daten_laenge > 0 && daten) {
        uint8_t ep = richtung_in ? g->bulk_in_ep_adresse : g->bulk_out_ep_adresse;
        if (!richtung_in && dbuf != daten) memcpy(dbuf, daten, daten_laenge);
        int n = usb_bulk_transfer(g, ep, dbuf, daten_laenge, richtung_in);
        if (n < 0) {
            serial_debug_print("[msc] Datenphase fehlgeschlagen.\n");
            seriell_hex_wert("[msc]   Rueckgabewert=", n);
            seriell_hex_wert("[msc]   angeforderte_Laenge=", (int32_t)daten_laenge);
            return -1;
        }
        /* Ein Geraet, das weniger liefert als angefordert, ist normal; das Ergebnis steht im CSW. */
        if (richtung_in && dbuf != daten) memcpy(daten, dbuf, daten_laenge);
    }

    int n = usb_bulk_transfer(g, g->bulk_in_ep_adresse, csw, 13, 1);
    if (n != 13) {
        serial_debug_print("[msc] CSW-Empfang fehlgeschlagen/unvollstaendig.\n");
        return -1;
    }
    if (le32_lesen(csw + 0) != CSW_SIGNATUR || le32_lesen(csw + 4) != tag) {
        serial_debug_print("[msc] CSW-Signatur oder -Tag stimmt nicht.\n");
        return -1;
    }
    if (csw[12] != 0) {   /* 0 = Passed, 1 = Failed, 2 = Phase Error */
        serial_debug_print("[msc] Kommando fehlgeschlagen (CSW-Status != 0).\n");
        return csw[12] == 1 ? 1 : -1;   /* 1 = sauber abgelehnt (Failed), -1 = Phasenfehler */
    }
    return 0;
}

/* ═══ USB Attached SCSI (UAS) ═══ Nov 2026
 *
 * Schnellere USB-3-Gehaeuse/-SSDs bieten neben Bulk-Only (BOT) eine zweite Interface-Einstellung
 * mit Protokoll 0x62. Statt CBW/Daten/CSW nacheinander gibt es vier Pipes (Befehl, Status,
 * Daten IN, Daten OUT); an SuperSpeed laufen Status und Daten ueber Streams, Stream-ID = Tag.
 * Damit stehen bis zu sieben Befehle gleichzeitig an, und jeder Befehl darf 64 KB statt 32 KB
 * bewegen. Ablauf je Befehl (Stream-Modus): Status-Empfang und Datenphase auf Stream t
 * bereitlegen, dann die Befehls-IU senden. Ohne Streams (USB 2.0): Befehl senden, das Geraet
 * meldet "Read Ready"/"Write Ready", dann Datenphase und Sense-IU.
 * Klappt die erste Abfrage (INQUIRY) ueber UAS nicht, bleibt es beim bisherigen BOT-Weg.
 * IU-Formate wie in der UAS-Spezifikation (T10/2095-D) bzw. Linux include/linux/usb/uas.h. */
#define UAS_TAGS_MAX  7
#define UAS_STUECK    65536u
#define UAS_IU_BEFEHL 0x01
#define UAS_IU_SENSE  0x03
#define UAS_IU_ANTWORT 0x04
#define UAS_IU_LESEBEREIT 0x06
#define UAS_IU_SCHREIBBEREIT 0x07

struct uas_ctx {
    struct usb_geraet* g;
    uint8_t* puf;            /* 7 x 64 KB Daten + 64 KB fuer Befehls-/Status-IUs */
    int streams;             /* 0 = ohne Streams (USB 2.0), sonst nutzbare Tags 1..streams */
    uint8_t sense_key, sense_asc;
    uint32_t befehle, stapel_max;   /* Statistik fuer die Details */
};
static struct uas_ctx uas_ctxe[2];

static struct uas_ctx* uas_von(struct usb_geraet* g) {
    for (int i = 0; i < 2; i++) if (uas_ctxe[i].g == g && g) return &uas_ctxe[i];
    return 0;
}
static uint8_t* uas_daten(struct uas_ctx* u, int t) { return u->puf + (uint32_t)t * UAS_STUECK; }
static uint8_t* uas_bef(struct uas_ctx* u, int t)   { return u->puf + 7u * UAS_STUECK + (uint32_t)t * 64u; }
static uint8_t* uas_stat(struct uas_ctx* u, int t)  { return u->puf + 7u * UAS_STUECK + 1024u + (uint32_t)t * 256u; }

static void uas_befehl_bauen(struct uas_ctx* u, int t, uint16_t tag, uint8_t lun, const uint8_t* cdb, uint8_t cdb_laenge) {
    uint8_t* c = uas_bef(u, t);
    memset(c, 0, 32);
    c[0] = UAS_IU_BEFEHL;
    c[2] = (uint8_t)(tag >> 8); c[3] = (uint8_t)tag;
    c[4] = 0;                 /* Task-Attribut SIMPLE */
    c[9] = lun;               /* LUN im SAM-Format (einstellig) */
    if (cdb_laenge > 16) cdb_laenge = 16;
    memcpy(c + 16, cdb, cdb_laenge);
}

/* Sense-IU auswerten: 0 = GOOD, 1 = CHECK CONDITION (Sense gemerkt), -1 = sonst/kaputt. */
static int uas_status_werten(struct uas_ctx* u, const uint8_t* s, int n, uint16_t tag) {
    if (n < 16 || s[0] != UAS_IU_SENSE || ((s[2] << 8) | s[3]) != tag) return -1;
    if (s[6] == 0) return 0;
    uint16_t sl = (uint16_t)((s[12] << 8) | s[13]);
    u->sense_key = sl >= 3 && n >= 19 ? (uint8_t)(s[16 + 2] & 0x0F) : 0;
    u->sense_asc = sl >= 13 && n >= 29 ? s[16 + 12] : 0;
    return s[6] == 2 ? 1 : -1;
}

struct uas_bef { const uint8_t* cdb; uint8_t cdb_laenge; uint8_t lun; uint32_t laenge; int richtung_in; int ergebnis; };

/* Bis zu u->streams Befehle (Stream-Modus) oder genau einen (ohne Streams). Die Daten liegen
 * schon in uas_daten(u, i) (Schreiben) bzw. landen dort (Lesen). Rueckgabe 0 = alle Befehle
 * mit Ergebnis (je Befehl 0/1/-1 in b[i].ergebnis), -1 = Uebertragung gescheitert. */
static int uas_stapel(struct uas_ctx* u, struct uas_bef* b, int n) {
    struct usb_geraet* g = u->g;
    struct xhci_sep_auftrag a[3 * UAS_TAGS_MAX];
    int k = 0;
    u->befehle += (uint32_t)n;
    if ((uint32_t)n > u->stapel_max) u->stapel_max = (uint32_t)n;
    if (u->streams) {
        for (int i = 0; i < n; i++) {
            uint16_t tag = (uint16_t)(i + 1);
            uas_befehl_bauen(u, i, tag, b[i].lun, b[i].cdb, b[i].cdb_laenge);
            memset(uas_stat(u, i), 0, 256);
            a[k++] = (struct xhci_sep_auftrag){ .ep_adresse = g->uas_ep[1], .stream = tag, .daten = uas_stat(u, i), .laenge = 256, .muss = 1 };
            if (b[i].laenge)
                a[k++] = (struct xhci_sep_auftrag){ .ep_adresse = b[i].richtung_in ? g->uas_ep[2] : g->uas_ep[3], .stream = tag,
                                                    .daten = uas_daten(u, i), .laenge = b[i].laenge, .muss = 0 };
        }
        for (int i = 0; i < n; i++)
            a[k++] = (struct xhci_sep_auftrag){ .ep_adresse = g->uas_ep[0], .daten = uas_bef(u, i), .laenge = 32, .muss = 1 };
        if (xhci_sep_transfers(g->adresse, a, k, 3000) != 0) { xhci_sep_zuruecksetzen(g->adresse); return -1; }
        int abbruch = 0;
        for (int i = 0, j = 0; i < n; i++) {
            struct xhci_sep_auftrag* st = &a[j++];
            struct xhci_sep_auftrag* da = b[i].laenge ? &a[j++] : 0;
            b[i].ergebnis = st->ergebnis > 0 ? uas_status_werten(u, uas_stat(u, i), st->ergebnis, (uint16_t)(i + 1)) : -1;
            if (da && !da->fertig) { abbruch = 1; if (b[i].ergebnis == 0) b[i].ergebnis = -1; }
            if (da && da->fertig && da->ergebnis < 0 && b[i].ergebnis == 0) b[i].ergebnis = -1;
        }
        if (abbruch) xhci_sep_zuruecksetzen(g->adresse);   /* liegengebliebene Datenphasen verwerfen */
        return 0;
    }
    /* ohne Streams: ein Befehl, Tag 1 */
    uas_befehl_bauen(u, 0, 1, b[0].lun, b[0].cdb, b[0].cdb_laenge);
    memset(uas_stat(u, 0), 0, 256);
    a[0] = (struct xhci_sep_auftrag){ .ep_adresse = g->uas_ep[1], .daten = uas_stat(u, 0), .laenge = 256, .muss = 1 };
    a[1] = (struct xhci_sep_auftrag){ .ep_adresse = g->uas_ep[0], .daten = uas_bef(u, 0), .laenge = 32, .muss = 1 };
    if (xhci_sep_transfers(g->adresse, a, 2, 3000) != 0) { xhci_sep_zuruecksetzen(g->adresse); return -1; }
    uint8_t* s = uas_stat(u, 0);
    if (a[0].ergebnis >= 4 && (s[0] == UAS_IU_LESEBEREIT || s[0] == UAS_IU_SCHREIBBEREIT)) {
        if (!b[0].laenge || (s[0] == UAS_IU_LESEBEREIT) != (b[0].richtung_in != 0)) { xhci_sep_zuruecksetzen(g->adresse); return -1; }
        memset(s, 0, 256);
        a[0] = (struct xhci_sep_auftrag){ .ep_adresse = b[0].richtung_in ? g->uas_ep[2] : g->uas_ep[3], .daten = uas_daten(u, 0), .laenge = b[0].laenge, .muss = 1 };
        a[1] = (struct xhci_sep_auftrag){ .ep_adresse = g->uas_ep[1], .daten = s, .laenge = 256, .muss = 1 };
        if (xhci_sep_transfers(g->adresse, a, 2, 3000) != 0) { xhci_sep_zuruecksetzen(g->adresse); return -1; }
        b[0].ergebnis = uas_status_werten(u, s, a[1].ergebnis, 1);
        return 0;
    }
    b[0].ergebnis = a[0].ergebnis > 0 ? uas_status_werten(u, s, a[0].ergebnis, 1) : -1;
    return 0;
}

/* Ein einzelner SCSI-Befehl ueber UAS (gleiche Rueckgabe wie usb_msc_kommando_versuch). */
static int uas_kommando(struct uas_ctx* u, uint8_t lun, const uint8_t* cdb, uint8_t cdb_laenge,
                        void* daten, uint32_t laenge, int richtung_in) {
    if (laenge > UAS_STUECK) return -1;
    struct uas_bef b = { cdb, cdb_laenge, lun, daten ? laenge : 0, richtung_in, -1 };
    if (b.laenge && !richtung_in) memcpy(uas_daten(u, 0), daten, laenge);
    if (uas_stapel(u, &b, 1) != 0) return -1;
    if (b.ergebnis == 0 && b.laenge && richtung_in) memcpy(daten, uas_daten(u, 0), laenge);
    return b.ergebnis;
}

/* Nach einem Fehler: Host-Seite der vier Endpunkte leeren, Geraeteseite entstallen. */
static void uas_wiederherstellen(struct usb_geraet* g) {
    xhci_sep_zuruecksetzen(g->adresse);
    for (int i = 0; i < 4; i++) endpunkt_halt_aufheben(g, g->uas_ep[i]);
}

/* UAS einschalten, wenn moeglich. 1 = laeuft ueber UAS, 0 = bleibt bei BOT. */
static int uas_starten(struct usb_geraet* g) {
    if (!g->uas_vorhanden || !usb_hc_ist_xhci()) return 0;
    struct uas_ctx* u = 0;
    for (int i = 0; i < 2; i++) if (!uas_ctxe[i].g || uas_ctxe[i].g == g) { u = &uas_ctxe[i]; break; }
    if (!u) { serial_debug_print("[uas] schon zwei UAS-Laufwerke aktiv - dieses ueber BOT.\n"); return 0; }
    if (!u->puf) u->puf = (uint8_t*)dma_alloc(8u * UAS_STUECK, 65536);
    if (!u->puf) return 0;
    int will_streams = g->uas_streams_log2[1] && g->uas_streams_log2[2] && g->uas_streams_log2[3];
    int wunsch = 0;
    if (will_streams) { int m = g->uas_streams_log2[2] >= 3 ? 8 : (1 << g->uas_streams_log2[2]); wunsch = m - 1 > UAS_TAGS_MAX ? UAS_TAGS_MAX : m - 1; if (wunsch < 1) wunsch = 1; }
    if (will_streams && xhci_streams_moeglich(g->adresse) < 2) {
        serial_debug_print("[uas] Controller ohne Streams - bleibe bei BOT.\n");
        return 0;
    }

    uint8_t setup[8];
    int nur_uas = g->interface_protokoll == 0x62;   /* Einstellung 0 ist schon UAS, kein BOT da */
    usb_setup_paket_bauen(setup, 0x01, 0x0B, g->uas_alt, g->interface_nummer, 0);   /* SET_INTERFACE */
    if (!nur_uas && usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, 0, 0, 0, g->lowspeed) < 0) {
        serial_debug_print("[uas] SET_INTERFACE abgelehnt - bleibe bei BOT.\n");
        return 0;
    }
    uint8_t w[4] = { 0, (uint8_t)wunsch, (uint8_t)wunsch, (uint8_t)wunsch };
    int ist = 0;
    int ok = xhci_sep_einrichten(g->adresse, 4, g->uas_ep, g->uas_mps, g->uas_burst, w, &ist);
    if (ok && will_streams && ist < 2) ok = 0;
    if (ok) {
        u->g = g; u->streams = will_streams ? ist : 0; u->befehle = 0; u->stapel_max = 0;
        uint8_t cdb_inq[6] = { 0x12, 0, 0, 0, 36, 0 };
        uint8_t inq[36];
        int r = -1;
        for (int v = 0; v < 2 && r != 0; v++) {
            r = uas_kommando(u, 0, cdb_inq, 6, inq, 36, 1);
            if (r != 0) uas_wiederherstellen(g);
        }
        if (r == 0) {
            g->uas_aktiv = 1;
            serial_debug_print(u->streams ? "[uas] Laufwerk laeuft ueber UAS mit Streams\n" : "[uas] Laufwerk laeuft ueber UAS (ohne Streams)\n");
            return 1;
        }
        serial_debug_print("[uas] INQUIRY ueber UAS gescheitert - zurueck zu BOT.\n");
        u->g = 0;
    }
    /* Rueckfall: UAS-Endpunkte abmelden, Einstellung 0, BOT-Endpunkte neu anmelden */
    xhci_sep_entfernen(g->adresse);
    if (nur_uas) return 0;
    usb_setup_paket_bauen(setup, 0x01, 0x0B, 0, g->interface_nummer, 0);
    usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, 0, 0, 0, g->lowspeed);
    int a = xhci_bulk_endpunkt_einrichten(g->adresse, g->bulk_in_ep_adresse, g->bulk_in_ep_max_paket, 1);
    int b = xhci_bulk_endpunkt_einrichten(g->adresse, g->bulk_out_ep_adresse, g->bulk_out_ep_max_paket, 0);
    if (!a || !b) g->bulk_eps_eingerichtet = 0;
    return 0;
}

/* Lesen/Schreiben in 64-KB-Befehlen, im Stream-Modus bis zu sieben gleichzeitig. */
static int uas_transfer(struct usb_msc_laufwerk* l, int lesen, uint64_t lba, uint32_t count, uint8_t* p) {
    struct uas_ctx* u = uas_von(l->g);
    if (!u) return -1;
    uint32_t je = UAS_STUECK / l->sektor_groesse;
    if (je < 1) return -1;
    int tags = u->streams ? u->streams : 1;
    while (count > 0) {
        struct uas_bef b[UAS_TAGS_MAX];
        uint8_t cdb[UAS_TAGS_MAX][16];
        uint8_t* ziel[UAS_TAGS_MAX];
        int n = 0;
        while (n < tags && count > 0) {
            uint32_t s = count < je ? count : je;
            uint8_t cl = rw_cdb(cdb[n], lesen, lba, s);
            b[n] = (struct uas_bef){ cdb[n], cl, l->lun, s * l->sektor_groesse, lesen, -1 };
            ziel[n] = p;
            if (!lesen) memcpy(uas_daten(u, n), p, b[n].laenge);
            p += b[n].laenge; lba += s; count -= s; n++;
        }
        if (uas_stapel(u, b, n) != 0) return -1;
        for (int i = 0; i < n; i++) {
            if (b[i].ergebnis != 0) return -1;
            if (lesen) memcpy(ziel[i], uas_daten(u, i), b[i].laenge);
        }
    }
    return 0;
}

static int an_zahl(char* b, int p, int max, uint32_t v);
int usb_msc_uas_info(char* aus, int max) {
    int p = 0; aus[0] = 0;
    for (int i = 0; i < 2; i++) {
        struct uas_ctx* u = &uas_ctxe[i];
        if (!u->g || !u->g->uas_aktiv) continue;
        const char* t = u->streams ? "UAS mit Streams, bis " : "UAS ohne Streams";
        while (*t && p < max - 1) aus[p++] = *t++;
        if (u->streams) {
            if (p < max - 1) aus[p++] = (char)('0' + u->streams);
            t = " Befehle gleichzeitig (bisher hoechstens "; while (*t && p < max - 1) aus[p++] = *t++;
            p = an_zahl(aus, p, max, u->stapel_max);
            t = ")"; while (*t && p < max - 1) aus[p++] = *t++;
        }
        aus[p] = 0;
        return 1;
    }
    return 0;
}

/* Bulk-Only Mass Storage Reset (Klassen-Anfrage 0xFF, USB-MSC-BOT 3.1) + beide Halts loesen.
 * Das ist die vorgeschriebene "Reset Recovery" nach einem Phasenfehler/Zeitueberschreitung. */
static void bot_reset_recovery(struct usb_geraet* g) {
    if (g->uas_aktiv) { uas_wiederherstellen(g); return; }
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x21, 0xFF, 0, g->interface_nummer, 0);
    usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, 0, 0, 0, g->lowspeed);
    endpunkt_halt_aufheben(g, g->bulk_in_ep_adresse);
    endpunkt_halt_aufheben(g, g->bulk_out_ep_adresse);
}

/* Bis zu 3 Versuche. Nach jedem Fehlschlag: erst Entstallen (billig), beim dritten Mal
 * volle Reset Recovery. Mehr wird NICHT versucht — ein Geraet, das so nicht antwortet,
 * wird vom Aufrufer als "antwortet nicht" markiert statt endlos zu warten. */
static int kommando_intern(struct usb_geraet* g, uint8_t lun,
                            const uint8_t* cdb, uint8_t cdb_laenge,
                            void* daten, uint32_t daten_laenge, int richtung_in) {
    for (int versuch = 0; versuch < 3; versuch++) {
        if (usb_msc_kommando_versuch(g, lun, cdb, cdb_laenge, daten, daten_laenge, richtung_in) == 0) return 0;
        if (g->uas_aktiv) { uas_wiederherstellen(g); continue; }
        if (versuch == 0) {
            serial_debug_print("[msc] Entstalle beide Bulk-Endpunkte und wiederhole das Kommando...\n");
            endpunkt_halt_aufheben(g, g->bulk_in_ep_adresse);
            endpunkt_halt_aufheben(g, g->bulk_out_ep_adresse);
        } else if (versuch == 1) {
            serial_debug_print("[msc] Reset Recovery und letzter Versuch...\n");
            bot_reset_recovery(g);
        }
    }
    return -1;
}

/* Alle Kommandos teilen sich EINEN DMA-Puffer — deshalb eine Sperre, damit die
 * Medienabfrage in usb_msc_tick() nicht in einen laufenden Transfer hineinfunkt. */
static volatile int msc_sperre;
static void msc_sperren(void)   { while (__sync_lock_test_and_set(&msc_sperre, 1)) { } }
static void msc_freigeben(void) { __sync_lock_release(&msc_sperre); }

static int usb_msc_kommando(struct usb_geraet* g, uint8_t lun,
                            const uint8_t* cdb, uint8_t cdb_laenge,
                            void* daten, uint32_t daten_laenge, int richtung_in) {
    msc_sperren();
    int r = kommando_intern(g, lun, cdb, cdb_laenge, daten, daten_laenge, richtung_in);
    msc_freigeben();
    return r;
}

/* Ein einziger Versuch ohne Wiederholungen: 0 = ok, 1 = sauber abgelehnt (z.B. "kein Medium"),
 * -1 = Uebertragungsfehler (dann wurde Reset Recovery gemacht). Fuer Medienabfragen. */
static int befehl_einmal(struct usb_geraet* g, uint8_t lun,
                         const uint8_t* cdb, uint8_t cdb_laenge,
                         void* daten, uint32_t daten_laenge, int richtung_in) {
    msc_sperren();
    int r = usb_msc_kommando_versuch(g, lun, cdb, cdb_laenge, daten, daten_laenge, richtung_in);
    if (r < 0) bot_reset_recovery(g);
    msc_freigeben();
    return r;
}

/* Sense-Daten nach einem abgelehnten Kommando: Schluessel (0-15) und ASC. */
static void sense_lesen(struct usb_geraet* g, uint8_t lun, int* key, int* asc) {
    uint8_t cdb[6] = { 0x03, 0, 0, 0, 18, 0 };
    uint8_t d[18];
    memset(d, 0, sizeof(d));
    *key = 0; *asc = 0;
    if (g->uas_aktiv) {   /* UAS liefert die Sense-Daten mit der Sense-IU */
        struct uas_ctx* u = uas_von(g);
        if (u) { *key = u->sense_key; *asc = u->sense_asc; }
        return;
    }
    if (befehl_einmal(g, lun, cdb, sizeof(cdb), d, sizeof(d), 1) == 0) {
        *key = d[2] & 0x0F;
        *asc = d[12];
    }
}

/* Maximale LUN-Nummer (Klassenanfrage Get Max LUN, 0xA1/0xFE). Geraete ohne Multi-LUN
 * antworten mit STALL -> 0. */
static int max_lun_lesen(struct usb_geraet* g) {
    if (g->uas_aktiv) return 0;   /* Get Max LUN ist eine BOT-Anfrage */
    uint8_t setup[8];
    uint8_t* dp = dma_puffer();
    uint8_t lokal[4] = { 0, 0, 0, 0 };
    uint8_t* buf = dp ? dp + MSC_OFF_CSW + 64 : lokal;
    buf[0] = 0;
    usb_setup_paket_bauen(setup, 0xA1, 0xFE, 0, g->interface_nummer, 1);
    msc_sperren();
    int r = usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, buf, 1, 1, g->lowspeed);
    int m = (r >= 1) ? buf[0] : 0;
    msc_freigeben();
    if (m < 0 || m > 3) m = (m > 3) ? 3 : 0;
    return m;
}

/* ─── Kleine Text-Helfer fuer die Statuszeile im Geraete-Manager ─── */
static int an_text(char* b, int p, int max, const char* t) {
    while (*t && p < max - 1) b[p++] = *t++;
    b[p] = 0;
    return p;
}
static int an_zahl(char* b, int p, int max, uint32_t v) {
    char t[12]; int n = 0;
    if (v == 0) t[n++] = '0';
    while (v && n < 11) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n && p < max - 1) b[p++] = t[--n];
    b[p] = 0;
    return p;
}

static void status_aktualisieren(int platz) {
    struct usb_msc_laufwerk* l = &laufwerke[platz];
    static const char* tnamen[USB_MSC_MAX_LAUFWERKE] = { "usb-msc0", "usb-msc1", "usb-msc2", "usb-msc3" };
    char info[48]; int p = 0;
    p = an_text(info, p, 48, "usb");
    p = an_zahl(info, p, 48, (uint32_t)platz);
    p = an_text(info, p, 48, ": ");
    int gestoert = l->gestoert_bis != 0;
    if (gestoert) {
        p = an_text(info, p, 48, "antwortet nicht (");
        p = an_zahl(info, p, 48, (uint32_t)l->fehler_gesamt);
        p = an_text(info, p, 48, " Fehler)");
    } else {
        uint64_t mb = (uint64_t)l->sektor_anzahl * l->sektor_groesse / (1024 * 1024);
        if (mb >= 10240) { p = an_zahl(info, p, 48, (uint32_t)(mb / 1024)); p = an_text(info, p, 48, " GB"); }
        else             { p = an_zahl(info, p, 48, (uint32_t)mb);          p = an_text(info, p, 48, " MB"); }
        if (l->buchstaben[0]) {
            p = an_text(info, p, 48, ", ");
            for (int i = 0; l->buchstaben[i] && p < 44; i++) { info[p++] = l->buchstaben[i]; info[p++] = ':'; }
            info[p] = 0;
        } else {
            p = an_text(info, p, 48, ", kein FAT32 erkannt");
        }
        if (l->fehler_gesamt) {
            p = an_text(info, p, 48, ", ");
            p = an_zahl(info, p, 48, (uint32_t)l->fehler_gesamt);
            an_text(info, p, 48, " Fehler");
        }
    }
    treiber_eintragen(tnamen[platz], "1.1", info, gestoert ? TR_FEHLER : TR_LAEUFT, TK_LAUFWERKCONTROLLER);
}

/* ─── Einhaengen: Superfloppy (FAT32 ab LBA 0), sonst MBR/GPT-Partitionen ─── */
static int letzter_buchstabe_frei(char* out) {
    for (char b = 'D'; b <= 'Z'; b++) if (!vfs_laufwerk_gemountet(b)) { *out = b; return 1; }
    return 0;
}

static int partition_schon_gemountet(int ata_drive, uint64_t lba) {
    for (char b = 'C'; b <= 'Z'; b++) {
        if (!vfs_laufwerk_gemountet(b)) continue;
        if (vfs_laufwerk_ata_drive(b) == ata_drive && vfs_laufwerk_partition_lba(b) == (int64_t)lba) return 1;
    }
    return 0;
}

static void partition_einhaengen(struct usb_msc_laufwerk* l, int ata_drive, uint64_t lba) {
    if (partition_schon_gemountet(ata_drive, lba)) return;   /* z.B. die Boot-Partition dieses Sticks ist schon C: */
    char b;
    if (!letzter_buchstabe_frei(&b)) return;
    if (vfs_laufwerk_mounten(b, ata_drive, lba) == 0) {
        int n = 0; while (l->buchstaben[n]) n++;
        if (n < (int)sizeof(l->buchstaben) - 1) { l->buchstaben[n] = b; l->buchstaben[n + 1] = 0; }
        serial_debug_print("[msc] Als Laufwerksbuchstabe eingehaengt.\n");
    }
}

static struct gpt_platte gpt_puffer;
static uint8_t sektor0[4096];

static void laufwerk_einhaengen(struct usb_msc_laufwerk* l, int ata_drive) {
    /* 1. "Superfloppy": FAT32 direkt ab LBA 0 */
    partition_einhaengen(l, ata_drive, 0);
    if (l->buchstaben[0]) return;

    /* 2. GPT */
    if (gpt_lesen(ata_drive, &gpt_puffer) && gpt_puffer.gueltig) {
        for (int i = 0; i < gpt_puffer.anzahl_partitionen; i++) {
            enum gpt_partitionstyp t = gpt_puffer.partitionen[i].typ;
            if (t == GPT_TYP_MS_RESERVIERT || t == GPT_TYP_WINDOWS_WIEDERHERSTELLUNG) continue;
            partition_einhaengen(l, ata_drive, gpt_puffer.partitionen[i].start_lba);
        }
        return;
    }

    /* 3. MBR */
    if (l->sektor_groesse <= sizeof(sektor0) &&
        usb_msc_read_sectors(ata_drive, 0, 1, sektor0) == 0 &&
        sektor0[510] == 0x55 && sektor0[511] == 0xAA) {
        for (int i = 0; i < 4; i++) {
            const uint8_t* e = sektor0 + 446 + i * 16;
            uint8_t typ = e[4];
            if (typ == 0x0B || typ == 0x0C || typ == 0x1B || typ == 0x1C || typ == 0xEF || typ == 0x07) {   /* 0x07: exFAT */
                uint64_t start = le32_lesen(e + 8);   /* in Geraetesektoren; nach oben gilt 512 (ata.c rechnet um) */
                if (start) partition_einhaengen(l, ata_drive, start * (l->sektor_groesse / 512u));
            }
        }
    }
}

/* ─── Logische Einheiten, die auf Medien warten bzw. ueberwacht werden ───
 * Kartenleser melden je Einschub eine LUN, auch ohne Karte. Fuer solche Geraete (und fuer Leser
 * mit einer LUN, die gerade leer sind) fuehren wir hier Buch: leer -> alle Sekunde nachsehen, ob
 * eine Karte steckt; belegt -> nachsehen, ob sie noch da ist. Normale Sticks (eine LUN, Medium
 * vorhanden) stehen NICHT hier und werden nicht abgefragt. */
#define MSC_LUNS_MAX 8
struct msc_lun {
    int aktiv;
    struct usb_geraet* g;
    uint8_t lun;
    int platz;               /* Index in laufwerke[], -1 = kein Medium */
    int warnung_voll;        /* "keine freie Laufwerksnummer" nur einmal melden */
};
static struct msc_lun luns[MSC_LUNS_MAX];
static uint64_t tick_letzter;

static const char* const tn_slot[USB_MSC_MAX_LAUFWERKE] = { "usb-msc0", "usb-msc1", "usb-msc2", "usb-msc3" };
static const char* const tn_leser[MSC_LUNS_MAX] = { "usb-leser0", "usb-leser1", "usb-leser2", "usb-leser3",
                                                    "usb-leser4", "usb-leser5", "usb-leser6", "usb-leser7" };

static void leser_status(int idx, int karte) {
    char info[40]; int p = 0;
    p = an_text(info, p, 40, "USB-Wechseldatentraeger, Einschub ");
    p = an_zahl(info, p, 40, (uint32_t)luns[idx].lun);
    an_text(info, p, 40, karte ? ": Karte eingelegt" : ": keine Karte");
    treiber_eintragen(tn_leser[idx], "1.0", info, karte ? TR_LAEUFT : TR_KEIN_GERAET, TK_LAUFWERKCONTROLLER);
}

static int lun_eintragen(struct usb_geraet* g, uint8_t lun) {
    for (int i = 0; i < MSC_LUNS_MAX; i++) {
        if (luns[i].aktiv) continue;
        luns[i].aktiv = 1; luns[i].g = g; luns[i].lun = lun; luns[i].platz = -1; luns[i].warnung_voll = 0;
        return i;
    }
    return -1;
}

/* Medium in dieser LUN einrichten (Kapazitaet lesen, Slot belegen, einhaengen).
 * 0 = ok (*platz_out gesetzt), -1 = Fehler, -2 = keine freie Laufwerksnummer. */
static int medium_einrichten(struct usb_geraet* g, uint8_t lun, int* platz_out) {
    int platz = -1;
    for (int i = 0; i < USB_MSC_MAX_LAUFWERKE; i++) {
        if (!laufwerke[i].aktiv) { platz = i; break; }
    }
    if (platz < 0) return -2;

    uint8_t cdb_capacity[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    uint8_t antwort[8];
    if (usb_msc_kommando(g, lun, cdb_capacity, sizeof(cdb_capacity), antwort, sizeof(antwort), 1) != 0) {
        serial_debug_print("[msc] READ CAPACITY(10) fehlgeschlagen, ueberspringe.\n");
        treiber_eintragen(tn_slot[platz], "1.1", "USB-Speicher: Kapazitaet nicht lesbar", TR_FEHLER, TK_LAUFWERKCONTROLLER);
        return -1;
    }
    uint64_t letzter_sektor = be32_lesen(antwort);
    uint32_t sektor_groesse = be32_lesen(antwort + 4);
    if (letzter_sektor == 0xFFFFFFFFull) {   /* ueber 2 TB: READ CAPACITY(16) (SERVICE ACTION IN 0x9E/0x10) */
        uint8_t cdb16[16] = { 0x9E, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0, 0 };
        uint8_t a16[32];
        if (usb_msc_kommando(g, lun, cdb16, sizeof cdb16, a16, sizeof a16, 1) == 0) {
            letzter_sektor = ((uint64_t)be32_lesen(a16) << 32) | be32_lesen(a16 + 4);
            sektor_groesse = be32_lesen(a16 + 8);
        }
    }
    if (sektor_groesse == 0) sektor_groesse = 512;   /* Sicherheitsnetz gegen Division/Null */

    laufwerke[platz].g = g;
    laufwerke[platz].lun = lun;
    laufwerke[platz].sektor_groesse = sektor_groesse;
    laufwerke[platz].sektor_anzahl = letzter_sektor + 1;
    laufwerke[platz].max_sektoren = MSC_DATEN_MAX / sektor_groesse;
    if (laufwerke[platz].max_sektoren < 1) laufwerke[platz].max_sektoren = 1;
    laufwerke[platz].fehler_gesamt = 0;
    laufwerke[platz].fehler_folge = 0;
    laufwerke[platz].gestoert_bis = 0;
    laufwerke[platz].buchstaben[0] = 0;
    {   /* Hersteller/Produkt fuer Geraeteabfragen (Rufus u. a. zeigen sie an); scheitert INQUIRY, bleiben sie leer */
        uint8_t cdb_inq[6] = { 0x12, 0, 0, 0, 36, 0 }; uint8_t inq[36];
        struct usb_msc_laufwerk* l = &laufwerke[platz];
        l->ven[0] = l->prod[0] = l->rev[0] = 0;
        if (usb_msc_kommando(g, lun, cdb_inq, sizeof cdb_inq, inq, sizeof inq, 1) == 0) {
            int n;
            for (n = 0; n < 8; n++) l->ven[n] = (char)inq[8 + n]; l->ven[8] = 0;
            for (n = 0; n < 16; n++) l->prod[n] = (char)inq[16 + n]; l->prod[16] = 0;
            for (n = 0; n < 4; n++) l->rev[n] = (char)inq[32 + n]; l->rev[4] = 0;
            for (n = 7; n >= 0 && l->ven[n] == ' '; n--) l->ven[n] = 0;
            for (n = 15; n >= 0 && l->prod[n] == ' '; n--) l->prod[n] = 0;
            for (n = 3; n >= 0 && l->rev[n] == ' '; n--) l->rev[n] = 0;
        }
    }
    laufwerke[platz].aktiv = 1;

    serial_debug_print("[msc] USB-Laufwerk erkannt.\n");

    {
        static const char* namen[USB_MSC_MAX_LAUFWERKE] = { "usb0", "usb1", "usb2", "usb3" };
        blockdev_registrieren(namen[platz], laufwerke[platz].sektor_anzahl,
                              sektor_groesse, USB_MSC_DRIVE_BASIS + platz);
    }

    laufwerk_einhaengen(&laufwerke[platz], USB_MSC_DRIVE_BASIS + platz);
    status_aktualisieren(platz);
    *platz_out = platz;
    return 0;
}

static void slot_freigeben(int i, const char* text) {
    for (int k = 0; laufwerke[i].buchstaben[k]; k++) vfs_laufwerk_aushaengen(laufwerke[i].buchstaben[k]);
    laufwerke[i].buchstaben[0] = 0;
    laufwerke[i].aktiv = 0;
    blockdev_entfernen(USB_MSC_DRIVE_BASIS + i);
    treiber_eintragen(tn_slot[i], "1.1", text, TR_KEIN_GERAET, TK_LAUFWERKCONTROLLER);
}

void usb_msc_geraet_gefunden(struct usb_geraet* g) {
    if (!g) return;

    if (g->uas_vorhanden && !uas_starten(g) && g->interface_protokoll == 0x62) {
        serial_debug_print("[msc] Nur-UAS-Geraet, UAS nicht moeglich - ueberspringe.\n");
        return;
    }
    if (!g->bulk_eps_eingerichtet && !g->uas_aktiv) {
        serial_debug_print("[msc] Bulk-Endpunkte nicht eingerichtet "
                           "(Host-Controller unterstuetzt das evtl. nicht), "
                           "ueberspringe Mass-Storage-Geraet.\n");
        return;
    }

    int max_lun = max_lun_lesen(g);
    uint8_t cdb_test_ready[6] = { 0x00, 0, 0, 0, 0, 0 };

    if (max_lun > 0) {
        /* Mehrere Einheiten (typisch: Kartenleser mit mehreren Einschueben). Jede LUN einzeln;
         * leere Einschuebe werden beobachtet, bis eine Karte steckt. */
        serial_debug_print("[msc] Geraet mit mehreren LUNs (Kartenleser).\n");
        for (int lun = 0; lun <= max_lun; lun++) {
            int idx = lun_eintragen(g, (uint8_t)lun);
            if (idx < 0) break;
            int bereit = 0;
            for (int versuch = 0; versuch < 2 && !bereit; versuch++) {
                if (befehl_einmal(g, (uint8_t)lun, cdb_test_ready, sizeof(cdb_test_ready), 0, 0, 0) == 0) bereit = 1;
                else timer_busy_delay_ms(100);
            }
            int platz;
            if (bereit && medium_einrichten(g, (uint8_t)lun, &platz) == 0) {
                luns[idx].platz = platz;
                leser_status(idx, 1);
            } else {
                leser_status(idx, 0);
            }
        }
        return;
    }

    /* Genau eine Einheit — wie bisher; ein leerer Leser (kein Medium) wird zusaetzlich beobachtet. */
    int platz = -1;
    for (int i = 0; i < USB_MSC_MAX_LAUFWERKE; i++) {
        if (!laufwerke[i].aktiv) { platz = i; break; }
    }
    if (platz < 0) {
        serial_debug_print("[msc] Laufwerksliste voll (USB_MSC_MAX_LAUFWERKE), "
                           "ueberspringe.\n");
        return;
    }

    /* TEST UNIT READY — manche Sticks melden sich beim ersten Versuch "Not Ready". */
    int bereit = 0;
    int kein_medium = 0;
    for (int versuch = 0; versuch < 5; versuch++) {
        int tr = befehl_einmal(g, 0, cdb_test_ready, sizeof(cdb_test_ready), 0, 0, 0);
        if (tr == 0) {
            bereit = 1;
            break;
        }
        int key = 0, asc = 0;
        if (tr > 0) sense_lesen(g, 0, &key, &asc);
        if (asc == 0x3A) { kein_medium = 1; break; }   /* "Medium nicht vorhanden" */
        timer_busy_delay_ms(200);
    }
    if (!bereit && kein_medium) {
        serial_debug_print("[msc] Kartenleser ohne Karte - beobachte den Einschub.\n");
        int idx = lun_eintragen(g, 0);
        if (idx >= 0) leser_status(idx, 0);
        return;
    }
    if (!bereit) {
        serial_debug_print("[msc] Geraet meldet sich nicht als bereit "
                           "(TEST UNIT READY), ueberspringe.\n");
        treiber_eintragen(tn_slot[platz], "1.1", "USB-Speicher: meldet sich nicht bereit", TR_FEHLER, TK_LAUFWERKCONTROLLER);
        return;
    }

    /* INQUIRY: "Removable Medium"-Bit -> Wechseldatentraeger (Kartenleser mit einem Einschub). Nur dann
     * wird das Medium spaeter regelmaessig abgefragt; normale Sticks bleiben unbeobachtet. */
    int wechselbar = 0;
    {
        uint8_t cdb_inq[6] = { 0x12, 0, 0, 0, 36, 0 };
        uint8_t inq[36];
        memset(inq, 0, sizeof(inq));
        if (usb_msc_kommando(g, 0, cdb_inq, sizeof(cdb_inq), inq, sizeof(inq), 1) == 0) wechselbar = (inq[1] & 0x80) != 0;
    }
    int p2;
    if (medium_einrichten(g, 0, &p2) == 0 && wechselbar) {
        int idx = lun_eintragen(g, 0);
        if (idx >= 0) { luns[idx].platz = p2; leser_status(idx, 1); }
    }
}

/* Aus der Hauptschleife: leere Einschuebe auf neue Karten, belegte auf entnommene pruefen. */
void usb_msc_tick(void) {
    uint64_t jetzt = timer_get_ticks();
    if (jetzt < tick_letzter + 100) return;
    tick_letzter = jetzt;
    for (int i = 0; i < MSC_LUNS_MAX; i++) {
        if (!luns[i].aktiv) continue;
        if (msc_sperre) return;   /* ein Transfer laeuft gerade — naechste Runde */
        struct usb_geraet* g = luns[i].g;
        uint8_t cdb_test_ready[6] = { 0x00, 0, 0, 0, 0, 0 };
        int r = befehl_einmal(g, luns[i].lun, cdb_test_ready, sizeof(cdb_test_ready), 0, 0, 0);
        if (luns[i].platz < 0) {
            if (r != 0) continue;
            int platz;
            int e = medium_einrichten(g, luns[i].lun, &platz);
            if (e == 0) {
                luns[i].platz = platz;
                luns[i].warnung_voll = 0;
                leser_status(i, 1);
                serial_debug_print("[msc] Karte eingelegt.\n");
            } else if (e == -2 && !luns[i].warnung_voll) {
                luns[i].warnung_voll = 1;
                serial_debug_print("[msc] Karte eingelegt, aber keine freie Laufwerksnummer.\n");
            }
        } else if (r != 0) {
            int key, asc;
            sense_lesen(g, luns[i].lun, &key, &asc);
            if (asc == 0x3A || asc == 0x28) {   /* Medium entnommen bzw. gewechselt */
                serial_debug_print("[msc] Karte entnommen.\n");
                slot_freigeben(luns[i].platz, "USB-Speicher: Karte entnommen");
                luns[i].platz = -1;
                leser_status(i, 0);
            }
        }
    }
}

/* Fuer das Abziehen im laufenden Betrieb: Laufwerk aus der Liste nehmen, Buchstaben aushaengen. */
void usb_msc_geraet_entfernt(struct usb_geraet* g) {
    { struct uas_ctx* u = uas_von(g); if (u) u->g = 0; }
    for (int i = 0; i < USB_MSC_MAX_LAUFWERKE; i++) {
        if (!laufwerke[i].aktiv || laufwerke[i].g != g) continue;
        slot_freigeben(i, "USB-Speicher: entfernt");
    }
    for (int i = 0; i < MSC_LUNS_MAX; i++) {
        if (!luns[i].aktiv || luns[i].g != g) continue;
        luns[i].aktiv = 0;
        treiber_eintragen(tn_leser[i], "1.0", "USB-Wechseldatentraeger: entfernt", TR_KEIN_GERAET, TK_LAUFWERKCONTROLLER);
    }
}

static struct usb_msc_laufwerk* laufwerk_lesen(int drive) {
    int idx = drive - USB_MSC_DRIVE_BASIS;
    if (idx < 0 || idx >= USB_MSC_MAX_LAUFWERKE) return 0;
    if (!laufwerke[idx].aktiv) return 0;
    return &laufwerke[idx];
}

int usb_msc_device_present(int drive) {
    return laufwerk_lesen(drive) != 0;
}

uint32_t usb_msc_sektor_groesse(int drive) {
    struct usb_msc_laufwerk* l = laufwerk_lesen(drive);
    return l ? l->sektor_groesse : 0;
}

/* Ergebnis eines Zugriffs verbuchen. Zwei Fehlschlaege in Folge -> "antwortet nicht": fuer
 * 3 Sekunden kommt jeder Zugriff sofort mit Fehler zurueck (statt jedes Mal erneut mehrere
 * Sekunden zu warten); danach wird wieder ein Versuch gemacht. Ein Erfolg hebt es auf. */
static void ergebnis_verbuchen(struct usb_msc_laufwerk* l, int ok) {
    int idx = (int)(l - laufwerke);
    if (ok) {
        int war_gestoert = l->gestoert_bis != 0;
        l->fehler_folge = 0;
        l->gestoert_bis = 0;
        if (war_gestoert) status_aktualisieren(idx);
        return;
    }
    l->fehler_gesamt++;
    l->fehler_folge++;
    if (l->fehler_folge >= 2) {
        l->gestoert_bis = timer_get_ticks() + 300;   /* 100 Hz -> 3 s */
        if (l->gestoert_bis == 0) l->gestoert_bis = 1;
    }
    status_aktualisieren(idx);
}

static int sofort_fehler(struct usb_msc_laufwerk* l) {
    return l->gestoert_bis != 0 && timer_get_ticks() < l->gestoert_bis;
}

static int transfer_in_stuecken(struct usb_msc_laufwerk* l, int lesen, uint64_t lba, uint32_t count, void* buf) {
    if (sofort_fehler(l)) return -1;
    if (l->g->uas_aktiv) {
        msc_sperren();
        int r = uas_transfer(l, lesen, lba, count, (uint8_t*)buf);
        if (r != 0) {   /* einmal wiederherstellen und den ganzen Auftrag wiederholen */
            uas_wiederherstellen(l->g);
            r = uas_transfer(l, lesen, lba, count, (uint8_t*)buf);
        }
        msc_freigeben();
        ergebnis_verbuchen(l, r == 0);
        return r;
    }
    uint8_t* p = (uint8_t*)buf;
    while (count > 0) {
        uint32_t n = count < l->max_sektoren ? count : l->max_sektoren;
        uint8_t cdb[16];
        uint8_t cl = rw_cdb(cdb, lesen, lba, n);   /* READ(10)/WRITE(10), ueber 2 TB READ(16)/WRITE(16) */
        uint32_t laenge = n * l->sektor_groesse;
        if (usb_msc_kommando(l->g, l->lun, cdb, cl, p, laenge, lesen) != 0) {
            ergebnis_verbuchen(l, 0);
            return -1;
        }
        p += laenge; lba += n; count -= n;
    }
    ergebnis_verbuchen(l, 1);
    return 0;
}

int usb_msc_read_sectors(int drive, uint64_t lba, uint32_t count, void* buf) {
    struct usb_msc_laufwerk* l = laufwerk_lesen(drive);
    if (!l) return -1;
    if (serial_debug_viel) seriell_hex_wert("[msc] READ LBA=", (int32_t)lba);
    return transfer_in_stuecken(l, 1, lba, count, buf);
}

int usb_msc_write_sectors(int drive, uint64_t lba, uint32_t count, const void* buf) {
    struct usb_msc_laufwerk* l = laufwerk_lesen(drive);
    if (!l) return -1;
    if (serial_debug_viel) seriell_hex_wert("[msc] WRITE LBA=", (int32_t)lba);
    return transfer_in_stuecken(l, 0, lba, count, (void*)buf);
}

/* Windows-Programme (windows_geraet.c): USB-Kennung und INQUIRY-Texte eines Laufwerks. 1 = USB-Laufwerk */
/* Windows-Programme (IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX, windows_geraet.c): Geraetebeschreibung (18 Byte),
 * Adresse und Geschwindigkeit (0 low, 1 full, 2 high, 3 super nach bcdUSB) des USB-Geraets hinter einem Laufwerk */
int w_dt_usb_desc(int ata_drive, uint8_t* desc18, uint16_t* adresse, uint8_t* tempo) {
    int i = ata_drive - USB_MSC_DRIVE_BASIS;
    if (i < 0 || i >= USB_MSC_MAX_LAUFWERKE || !laufwerke[i].aktiv || !laufwerke[i].g) return 0;
    const struct usb_geraet* g = laufwerke[i].g; const uint8_t* q = (const uint8_t*)&g->dev_desc;
    for (int k = 0; k < 18; k++) desc18[k] = q[k];
    *adresse = g->adresse;
    *tempo = g->lowspeed ? 0 : g->dev_desc.bcdUSB >= 0x0300 ? 3 : g->highspeed ? 2 : 1;
    return 1;
}
int w_dt_usb_info(int ata_drive, uint16_t* vid, uint16_t* pid, char* ven, char* prod, char* rev) {
    int i = ata_drive - USB_MSC_DRIVE_BASIS;
    if (i < 0 || i >= USB_MSC_MAX_LAUFWERKE || !laufwerke[i].aktiv || !laufwerke[i].g) return 0;
    *vid = laufwerke[i].g->dev_desc.idVendor; *pid = laufwerke[i].g->dev_desc.idProduct;
    for (int k = 0; k < 9; k++) ven[k] = laufwerke[i].ven[k];
    for (int k = 0; k < 17; k++) prod[k] = laufwerke[i].prod[k];
    for (int k = 0; k < 5; k++) rev[k] = laufwerke[i].rev[k];
    if (!ven[0]) { const char* d = "USB"; int k = 0; while (d[k]) { ven[k] = d[k]; k++; } ven[k] = 0; }
    if (!prod[0]) { const char* d = "Flash Disk"; int k = 0; while (d[k]) { prod[k] = d[k]; k++; } prod[k] = 0; }
    return 1;
}
