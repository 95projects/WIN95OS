/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Gespraechston, siehe anrufton.h. */
#include "anrufton.h"
#include "bt_sco.h"
#include "bt_hfp.h"
#include "mobilfunk.h"
#include "modem.h"
#include "usb_seriell.h"
#include "timer.h"
#include "string.h"
#include "serial.h"

#define BLOCK 1600                    /* laut Quectel: alle 100 ms 1600 Byte an das Modul */

static int an_, port = -1, pend_ein;
static unsigned n_vom, n_zum;
static const char* fehler_ = "";

int anrufton_laeuft(void) { return an_; }
const char* anrufton_fehlertext(void) { return fehler_; }
void anrufton_zahlen(unsigned* a, unsigned* b) { *a = n_vom; *b = n_zum; }

/* NMEA-Schnittstelle desselben Geraets wie die AT-Schnittstelle */
static int port_suchen(void) {
    int at = modem_platz();
    if (at < 0 || usb_seriell_vid(at) != 0x2C7C) return -1;
    int adr = usb_seriell_geraet_adresse(at);
    for (int i = 0; i < USB_SER_MAX; i++)
        if (usb_seriell_geraet_adresse(i) == adr && usb_seriell_schnittstelle(i) == 1 && i != at) return i;
    return -1;
}

/* Ergebnisse abholen, damit die Plaetze in der Modem-Warteschlange frei werden */
static void abholen(int* kennung, int ist_ein) {
    if (!*kennung) return;
    int kl = 0, code = 0;
    if (!modem_ergebnis(*kennung, &kl, &code, 0, 0)) return;
    *kennung = 0;
    if (ist_ein && kl != 1 /* MAT_OK */ && an_) fehler_ = "Das Modem liefert den Gespraechston nicht ueber USB.";
}

static void starten(void) {
    port = port_suchen();
    if (port < 0) { fehler_ = "Dieses Modem liefert den Gespraechston nicht ueber USB."; return; }
    if (usb_seriell_oeffnen(port, 115200, 8, 0, 1) != 0) { fehler_ = "Die Ton-Schnittstelle des Modems liess sich nicht oeffnen."; port = -1; return; }
    usb_seriell_modem_markieren(port, 1);
    int k = modem_anfrage("AT+QGPSCFG=\"outport\",\"none\"", 0);      /* die Schnittstelle darf keine GPS-Saetze senden */
    if (k) modem_vergessen(k);
    pend_ein = modem_anfrage("AT+QPCMV=1,0", 0);
    an_ = 1; fehler_ = ""; n_vom = n_zum = 0;
    serial_debug_print("[ton] Gespraechston: an.\n");
}

static void stoppen(void) {
    an_ = 0;
    int k = modem_anfrage("AT+QPCMV=0", 0);
    if (k) modem_vergessen(k);
    if (port >= 0 && usb_seriell_vorhanden(port)) usb_seriell_schliessen(port);
    port = -1;
    serial_debug_print("[ton] Gespraechston: aus.\n");
}

void anrufton_dtmf(char ton) {
    char c[] = "AT+VTS=\"0\"";
    c[8] = ton;
    int k = modem_anfrage(c, 0);
    if (k) modem_vergessen(k);
}

void anrufton_tick(void) {
    static struct mobil_status ms;
    static uint64_t pruef;
    static int anruf, versucht;
    uint64_t jetzt = timer_get_ticks();
    if (jetzt >= pruef) {
        pruef = jetzt + 10;
        ms.groesse = (int32_t)sizeof ms;
        anruf = mobilfunk_status(&ms) == 0 && ms.vorhanden ? ms.anruf : ANRUF_KEINER;
    }
    abholen(&pend_ein, 1);
    /* Das Modul soll den USB-Ton VOR dem Waehlen/Annehmen kennen: schon beim Klingeln einschalten */
    int soll = anruf != ANRUF_KEINER && bt_hfp_zustand() == HFP_VERBUNDEN;
    if (!soll) { versucht = 0; if (an_) stoppen(); if (anruf == ANRUF_KEINER) fehler_ = ""; return; }
    if (!an_ && !versucht) { versucht = 1; starten(); }
    if (!an_) return;
    if (!usb_seriell_vorhanden(port)) { an_ = 0; port = -1; return; }
    /* Modem -> Headset */
    static uint8_t puf[BLOCK];
    for (int i = 0; i < 8; i++) {
        int n = usb_seriell_lesen(port, puf, sizeof puf);
        if (n <= 0) break;
        n_vom += (unsigned)n;
        bt_sco_schreiben(puf, n);            /* ohne Sprachkanal wird verworfen */
    }
    /* Headset -> Modem */
    while (bt_sco_wartend() > 4 * BLOCK) bt_sco_lesen(puf, BLOCK);       /* Rueckstand verwerfen */
    if (bt_sco_wartend() >= BLOCK && !modem_pcm_besetzt()) {
        bt_sco_lesen(puf, BLOCK);
        if (usb_seriell_senden(port, puf, BLOCK) > 0) n_zum += BLOCK;
    }
}
