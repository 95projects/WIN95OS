/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_H
#define BT_H

#include <stdint.h>
#include "usb.h"

/*
 * Bluetooth-Stapel (Host-Seite). Ein Adapter am USB (Klasse E0/01/01, "HCI over USB"), darauf:
 *   bt_hci.c    HCI: Transport, Befehlswarteschlange, Ereignisse, ACL, Geraetesuche, Verbindungen
 *   bt_l2cap.c  L2CAP: Kanaele (klassisch + LE), Konfiguration
 *   ...
 * Alles laeuft kooperativ aus der Hauptschleife (bt_tick()), nichts blockiert laenger als ein paar
 * Millisekunden - Ablaeufe sind Zustandsautomaten, die von Ereignissen weitergeschaltet werden.
 */

#define BT_VERB_MAX 6
#define BT_FUND_MAX 24

#define BT_ADDR_PUBLIC  0
#define BT_ADDR_RANDOM  1

struct bt_verb {
    uint8_t  aktiv;
    uint8_t  le;               /* 1 = LE-Verbindung, 0 = BR/EDR */
    uint8_t  addr_typ;         /* LE: 0 public, 1 random */
    uint8_t  eingehend;        /* 1 = Gegenstelle hat verbunden */
    uint8_t  rolle;            /* LE: 0 = Central (wir), 1 = Peripheral */
    uint8_t  verschluesselt;
    uint16_t handle;
    uint8_t  addr[6];          /* wie im HCI: niedrigstwertiges Byte zuerst */
};

struct bt_fund {
    uint8_t  da;
    uint8_t  le;
    uint8_t  addr_typ;
    uint8_t  addr[6];
    uint32_t cod;              /* klassisch: Class of Device */
    uint16_t erscheinung;      /* LE: Appearance (0 = unbekannt) */
    uint8_t  hid_dienst;       /* LE: Werbung nennt den HID-Dienst (0x1812) */
    uint8_t  audio_dienst;     /* LE/EIR: nennt Audio-Senke (0x110B) */
    uint8_t  name_gefragt;     /* intern: Namensabfrage wurde gestellt */
    uint8_t  uhr_dienst;       /* LE: Werbung nennt den Uhr-Dienst (128-Bit-UUID aus uhr_protokoll.h) */
    int8_t   rssi;
    char     name[32];
};

/* ─── HCI ─── */
void bt_hci_geraet_gefunden(struct usb_geraet* g);   /* aus usb.c: Klasse E0/01/01 */
void bt_hci_geraet_entfernt(struct usb_geraet* g);
/* MediaTek (bt_mtk.c): Firmware vor der HCI-Initialisierung laden */
int  bt_mtk_pruefen(struct usb_geraet* g);           /* 1 = MediaTek-Adapter, Firmwarephase laeuft */
void bt_mtk_tick(void);
void bt_mtk_entfernt(struct usb_geraet* g);
void bt_hci_nach_firmware(struct usb_geraet* g);     /* HCI-Start, wenn die Firmware aktiv ist */
/* Intel (bt_intel.c): HCI-Kern laeuft zuerst ohne Initialisierung, bt_intel laedt die Firmware ueber
 * Hersteller-Befehle und startet danach mit bt_hci_init_starten(). */
int  bt_intel_pruefen(struct usb_geraet* g);         /* 1 = Intel-Adapter, Firmwarephase laeuft */
int  bt_intel_aktiv(void);                           /* Intel-Firmwarephase laeuft noch */
void bt_intel_tick(void);
void bt_intel_entfernt(struct usb_geraet* g);
void bt_intel_ereignis(const uint8_t* p, uint8_t n); /* Hersteller-Ereignis 0xFF (p[0] = Unterereignis) */
/* Realtek (bt_realtek.c): fragt die Version ab; erkannte Realtek-Chips bekommen ihren Patch, alle anderen
 * laufen danach ganz normal weiter (bt_hci_init_starten()). */
int  bt_realtek_pruefen(struct usb_geraet* g);       /* 1 = Pruefphase laeuft */
int  bt_realtek_aktiv(void);
int  bt_realtek_geladen(void);                       /* Firmware wurde in diesem Lauf geladen */
void bt_realtek_tick(void);
void bt_realtek_entfernt(struct usb_geraet* g);
void bt_hci_start_ohne_init(struct usb_geraet* g);
void bt_hci_init_starten(void);
/* Befehl sofort senden und die Antwort (Command Complete, inkl. Status-Byte) abwarten.
 * 0 = ok, -1 = Adapter nicht aktiv, -2 = anderer Befehl laeuft/ist eingereiht (spaeter nochmal), -3 = Zeitablauf. */
int  bt_befehl_sync(uint16_t opcode, const void* par, uint8_t len, uint8_t* ret, uint8_t* ret_n, uint32_t timeout_ticks);
void bt_tick(void);                                  /* Hauptschleife */
int  bt_bereit(void);                                /* Adapter initialisiert */
struct usb_geraet* bt_hci_usb_geraet(void);          /* USB-Geraet des Adapters, 0 = keiner (bt_sco.c) */
const uint8_t* bt_adapter_adresse(void);

/* Befehl einreihen (wird nacheinander gesendet, jeweils nach dem Abschluss des vorigen). */
int  bt_befehl(uint16_t opcode, const void* par, uint8_t len);

/* Geraetesuche (klassisch + LE gleichzeitig) */
void bt_suche_starten(void);
void bt_suche_stoppen(void);
int  bt_suche_laeuft(void);
int  bt_fund_anzahl(void);
const struct bt_fund* bt_fund_lesen(int i);

/* Verbindungen. typ: 0 = klassisch, 1 = LE (Adresse public), 2 = LE (Adresse random) */
int  bt_verbinden(const uint8_t* addr, int typ);
void bt_trennen(uint16_t handle);
struct bt_verb* bt_verb_von_handle(uint16_t handle);
struct bt_verb* bt_verb_von_addr(const uint8_t* addr, int le);
struct bt_verb* bt_verb_nr(int i);

/* Daten: komplette L2CAP-PDU (Laenge+CID+Nutzdaten); fragmentiert nach Adapter-Puffergroesse. 0 = ok */
int  bt_acl_senden(uint16_t handle, const void* l2cap_pdu, uint16_t len);

/* Ereignis-Haken: schwache Standardimplementierungen in bt_hci.c, die Module ueberschreiben. */
void bt_l2cap_rx(uint16_t handle, uint8_t pb, const uint8_t* d, uint16_t n);
void bt_verbindung_neu(struct bt_verb* v, uint8_t status, uint16_t handle);   /* status != 0: gescheitert (v = 0) */
void bt_verbindung_weg(struct bt_verb* v, uint8_t grund);                     /* vor dem Freigeben */
void bt_hci_ereignis(uint8_t code, const uint8_t* p, uint8_t n);              /* alle Ereignisse, nachdem bt_hci sie verarbeitet hat */
void bt_befehl_fertig(uint16_t opcode, uint8_t status, const uint8_t* ret, uint8_t n);

/* Hilfen */
int  bt_spur_zeile(int i, char* buf, int max);       /* Ereignis-Spur fuer die Details-Anzeige, 0 = Ende */
void bt_log(const char* text, uint32_t wert);        /* Seriell, nur mit Details */
void bt_adr_text(const uint8_t* a, char* out);     /* "AA:BB:CC:DD:EE:FF" (17 Zeichen + 0) */

#endif
