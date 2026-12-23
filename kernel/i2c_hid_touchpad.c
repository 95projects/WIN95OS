/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "i2c_hid_touchpad.h"
#include "i2c_designware.h"
#include "acpi.h"
#include "aml.h"
#include "aml_crs.h"
#include "acpi_power.h"
#include "hid_report_parser.h"
#include "timer.h"
#include "serial.h"
#include "string.h"
#include "mouse.h"

/*
 * NEU (Stufe 4 des AML-Interpreters, siehe Chat-Verlauf/AML_STATUS.md):
 * die I2C-Adressensammlung laeuft jetzt ZUERST ueber den validierten
 * _CRS-Weg (aml_crs_i2c_suchen(), Stufe 4) auf dem kompletten
 * Stufe-1-Geraetekatalog — strukturiert geparst mit Plausibilitaets-
 * pruefungen, statt roh nach dem Bytemuster 0x8E zu suchen. Als
 * Fallback bleibt die urspruengliche Rohsuche unten erhalten (siehe
 * Chat-Verlauf zum Fallback-Prinzip) fuer den Fall, dass der
 * AML-Katalog leer ist oder die _CRS-Auswertung an einer Stelle
 * scheitert, die die Rohsuche trotzdem noch findet.
 *
 * Als Nebenprodukt wird jetzt auch der GPIO-Interrupt-Deskriptor
 * geloggt, falls einer gefunden wird — NOCH NICHT fuer echten
 * interruptgesteuerten Betrieb genutzt (bleibt bei reinem Abfragen
 * per i2c_hid_touchpad_tick()), aber die Information liegt jetzt vor
 * und koennte spaeter genutzt werden. Die Controller/Register-
 * Ratelogik unten bleibt unveraendert -- die ACPI-I2C-Bus-Gerätepfad-
 * Angabe aus _CRS (z.B. "\_SB.PCI0.I2C1") wird noch nicht auf einen
 * unserer per PCI-Klasse erkannten Controller abgebildet (bräuchte
 * eine ACPI-Pfad-zu-PCI-BDF-Aufloesung ueber _ADR, die es noch nicht
 * gibt) -- wir probieren also weiterhin alle erkannten Controller mit
 * der (jetzt exakten statt geratenen) Adresse durch.
 */

#define I2C_HID_MAX_ADRESSEN 24
#define I2C_HID_MAX_SSDT 16
#define I2C_HID_REPORT_DESC_MAXLEN 4096   /* Nov 2026: vorher 512 -- echte Touchscreen-Deskriptoren sind laenger, das Geraet wurde dann verworfen */
#define I2C_HID_MAX_INPUT_LEN 512

/* Duplikat von acpi.c:struct sdt_header — siehe akku.c/deckel.c fuer
 * dasselbe Prinzip (unabhaengig lesbare Module), nur die Groesse
 * wird gebraucht, um zu den AML-Bytes nach dem Tabellenkopf zu
 * springen. NUR noch fuer den Fallback-Pfad gebraucht. */
struct sdt_header_kopie3 {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

/* Gaengige HID-Deskriptor-Register-Werte, die in freier Wildbahn
 * beobachtet wurden (siehe i2c_hid_touchpad.h Punkt 3) — bewusst
 * eine KURZE Liste, kein Durchsuchen des gesamten 16-Bit-Adressraums
 * (siehe dortiger Kommentar zum Sondierungsrisiko bei unbekannten
 * I2C-Geraeten). */
static const uint16_t g_register_kandidaten[] = {
    0x0001, 0x0005, 0x000A, 0x0020, 0x0058, 0x0100, 0x1000, 0x2000, 0x3000
};
#define I2C_HID_REGISTER_KANDIDATEN_ANZAHL (int)(sizeof(g_register_kandidaten) / sizeof(g_register_kandidaten[0]))

static struct i2c_dw_controller g_controller[I2C_DW_MAX_CONTROLLER];
static int g_controller_anzahl = 0;

/* Mehrere HID-Geraete moeglich (Touchpad UND Touchscreen haengen oft am selben oder an benachbarten I2C-Bussen). */
#define I2C_HID_MAX_GERAETE 4
struct i2c_hid_geraet {
    struct i2c_dw_controller* controller;
    uint8_t adresse;
    uint16_t input_register;
    uint32_t max_input_laenge;
    struct hid_touch_felder felder;
    struct hid_touch_zustand zustand;
    uint16_t cmd_register;   /* HID-over-I2C: Kommandoregister (SET_POWER, RESET) -- auch fuer das Aufwachen */
    uint16_t data_register;  /* HID-over-I2C: Datenregister (SET_REPORT) */
    uint32_t lese_laenge;    /* so viele Bytes je Abfrage (Laengenfeld + Touch-Bericht), nicht wMaxInputLength */
    uint16_t desk_laenge;
    int      modus_gesetzt;  /* Eingabemodus: 1 gesetzt, -1 abgelehnt, 0 nicht vorhanden */
};
static struct i2c_hid_geraet g_geraete[I2C_HID_MAX_GERAETE];
static int g_geraete_anzahl = 0;
static int g_touchpad_anzahl = 0;
static int g_touchscreen_anzahl = 0;
static uint64_t g_letzte_abfrage_ticks = 0;

/* NEU: I2C-Adressen ueber den validierten Stufe-4-_CRS-Weg sammeln,
 * ueber ALLE per Stufe 1 katalogisierten Geraete hinweg. Dedupliziert
 * nicht (siehe alte Rohsuche unten fuer die gleiche Begruendung). */
static int ist_hid_i2c(const struct aml_geraet* g) {
    if (!strcmp(g->hid, "PNP0C50") || !strcmp(g->hid, "ACPI0C50")) return 1;
    for (int k = 0; k < g->cid_anzahl; k++) if (!strcmp(g->cid[k], "PNP0C50") || !strcmp(g->cid[k], "ACPI0C50")) return 1;
    return 0;
}

static int adresse_dazu(uint8_t* a, int n, int max, uint8_t neu) {
    if (neu == 0 || neu >= 0x78) return n;   /* reservierte 7-Bit-Adressen */
    for (int k = 0; k < n; k++) if (a[k] == neu) return n;
    if (n < max) a[n++] = neu;
    return n;
}

/* Nov 2026: Geraete mit _HID/_CID "PNP0C50" (HID ueber I2C) zuerst, dann alle anderen. Ohne diese Reihenfolge
 * konnte die feste Obergrenze mit Kamera-/Sensor-Adressen voll sein, bevor der Touchscreen an die Reihe kam. */
static int aml_i2c_adressen_sammeln(uint8_t* adressen_out, int max) {
    int gefunden = 0;
    int anzahl = aml_geraet_anzahl();
    for (int runde = 0; runde < 2; runde++)
    for (int i = 0; i < anzahl && gefunden < max; i++) {
        const struct aml_geraet* g = aml_geraet_get(i);
        if (!g) continue;
        if (ist_hid_i2c(g) != (runde == 0)) continue;
        struct aml_crs_i2c i2c;
        if (!aml_crs_i2c_suchen(g, &i2c)) continue;
        gefunden = adresse_dazu(adressen_out, gefunden, max, (uint8_t)i2c.slave_adresse);

        struct aml_crs_gpio_interrupt gpio;
        if (aml_crs_gpio_interrupt_suchen(g, &gpio)) {
            char meldung[128];
            int p = 0;
            const char* txt = "[i2c_hid_touchpad] GPIO-Interrupt fuer moeglichen Touchpad gefunden: Pin ";
            int j = 0; while (txt[j]) meldung[p++] = txt[j++];
            const char* hex = "0123456789ABCDEF";
            for (int nib = 3; nib >= 0; nib--) meldung[p++] = hex[(gpio.pin_nummer >> (nib*4)) & 0xF];
            const char* txt2 = " (noch nicht genutzt, bleibt bei Abfragebetrieb).\n";
            j = 0; while (txt2[j]) meldung[p++] = txt2[j++];
            meldung[p] = 0;
            serial_debug_print(meldung);
        }
    }
    return gefunden;
}

/* Alte, rohe Byte-Suche — bleibt als Fallback erhalten (siehe oben).
 * ACPI-DSDT/SSDT-AML nach I2C-Serial-Bus-Verbindungsdeskriptoren
 * durchsuchen ("_CRS"-Inhalt, ein STATISCHER Buffer). Ein
 * I2C-Serial-Bus-Deskriptor beginnt mit dem Large-Item-Tag 0x8E
 * (Serial Bus Connection Descriptor), Byte 5 relativ dazu ist der
 * Serial-Bus-Typ (1 = I2C), die Slave-Adresse steht bei allen I2C-
 * Deskriptoren dieser Version an FESTEM Offset 16-17 relativ zum
 * Tag-Byte (ACPI-Spezifikation 6.4.3.8.2 — Type-Specific-Flags/
 * -Revision/-Datalaenge davor sind feste Groessen, unabhaengig von
 * evtl. folgenden Vendor-Daten/Resource-Source-String). Sammelt
 * Adressen in adressen_out (Kapazitaet max), gibt die Anzahl zurueck
 * (dedupliziert nicht — ein paar doppelte Eintraege kosten beim
 * Sondieren praktisch nichts). */
static int acpi_i2c_adressen_in_tabelle_suchen(uint64_t tabellen_addr, uint8_t* adressen_out, int max, int schon_gefunden) {
    if (!tabellen_addr) return schon_gefunden;

    struct sdt_header_kopie3* h = (struct sdt_header_kopie3*)tabellen_addr;
    uint8_t* aml = (uint8_t*)(tabellen_addr + sizeof(struct sdt_header_kopie3));
    uint32_t aml_len = h->length - sizeof(struct sdt_header_kopie3);

    int gefunden = schon_gefunden;
    for (uint32_t i = 0; i + 18 < aml_len && gefunden < max; i++) {
        if (aml[i] != 0x8E) continue;             /* Large Item Tag: Serial Bus Connection Descriptor */
        if (aml[i + 5] != 0x01) continue;          /* Serial Bus Type: 1 = I2C */

        uint8_t adresse = aml[i + 16];             /* SlaveAddress, unteres Byte (7-Bit-Adressen passen hier rein) */
        gefunden = adresse_dazu(adressen_out, gefunden, max, adresse);
    }
    return gefunden;
}

static int acpi_i2c_adressen_sammeln(uint8_t* adressen_out, int max, int anzahl) {

    uint64_t dsdt_addr = acpi_get_dsdt();
    anzahl = acpi_i2c_adressen_in_tabelle_suchen(dsdt_addr, adressen_out, max, anzahl);

    uint64_t ssdt_adressen[I2C_HID_MAX_SSDT];
    int ssdt_anzahl = acpi_alle_tabellen_sammeln("SSDT", ssdt_adressen, I2C_HID_MAX_SSDT);
    for (int i = 0; i < ssdt_anzahl; i++) {
        anzahl = acpi_i2c_adressen_in_tabelle_suchen(ssdt_adressen[i], adressen_out, max, anzahl);
    }

    return anzahl;
}

/* Einen einzelnen Kandidaten (Controller, Adresse, Register) pruefen
 * — liest die vollen 30 Byte auf einmal (NICHT nur die ersten 2, um
 * das Laengenfeld zu lesen, dann den Rest — manche Geraete-Firmware
 * haengt sich bei einem Teil-Lesevorgang auf, siehe Linux-Kernel-Fix
 * "i2c-hid: hid report descriptor retrieval changes", 2014). Gibt 1
 * zurueck und fuellt *hid_desc_out bei einem gueltigen V1.00-
 * Deskriptor. */
static int i2c_hid_deskriptor_pruefen(struct i2c_dw_controller* c, uint8_t adresse, uint16_t reg,
                                      uint8_t hid_desc_out[30]) {
    if (!i2c_dw_register_lesen(c, adresse, reg, hid_desc_out, 30)) return 0;

    uint16_t w_hid_desc_len = (uint16_t)(hid_desc_out[0] | (hid_desc_out[1] << 8));
    uint16_t bcd_version = (uint16_t)(hid_desc_out[2] | (hid_desc_out[3] << 8));

    return (w_hid_desc_len == 30 && bcd_version == 0x0100);
}

static int g_adressen_anzahl = 0;

/* SET_REPORT(Feature) ueber das Kommandoregister (HID over I2C 7.2.2): [cmdReg] [Typ<<4|ID] [0x03] ([ID>=15])
 * [dataReg] [Laenge inkl. Laengenfeld] [ID] [Daten]. puffer[0] = Report-ID. */
static int i2c_hid_feature_setzen(struct i2c_hid_geraet* g, const uint8_t* puffer, int n) {
    if (n < 2 || !g->data_register) return 0;
    uint8_t id = puffer[0];
    uint8_t b[96]; int p = 0;
    int daten = n - 1 + (id ? 1 : 0);
    if (daten + 12 > (int)sizeof b) return 0;
    b[p++] = (uint8_t)(g->cmd_register & 0xFF); b[p++] = (uint8_t)(g->cmd_register >> 8);
    b[p++] = (uint8_t)(0x30 | (id < 15 ? id : 15)); b[p++] = 0x03;
    if (id >= 15) b[p++] = id;
    b[p++] = (uint8_t)(g->data_register & 0xFF); b[p++] = (uint8_t)(g->data_register >> 8);
    b[p++] = (uint8_t)((daten + 2) & 0xFF); b[p++] = (uint8_t)((daten + 2) >> 8);
    if (id) b[p++] = id;
    for (int k = 1; k < n; k++) b[p++] = puffer[k];
    return i2c_dw_schreiben(g->controller, g->adresse, b, (uint32_t)p);
}

static int i2c_hid_eingabemodus_setzen(struct i2c_hid_geraet* g) {
    uint8_t fb[64];
    int m = hid_eingabemodus_bericht(&g->felder, g->felder.touchscreen ? 2 : 3, fb, sizeof fb);
    if (!m) return 0;
    int ok = i2c_hid_feature_setzen(g, fb, m);
    int s = hid_schalter_bericht(&g->felder, fb, sizeof fb);
    if (s) (void)i2c_hid_feature_setzen(g, fb, s);
    return ok ? 1 : -1;
}

void i2c_hid_touchpad_init(void) {
    g_geraete_anzahl = 0; g_touchpad_anzahl = 0; g_touchscreen_anzahl = 0;

    /* Nov 2026: Geraete "HID ueber I2C" samt ihren Eltern (I2C-Controller) per ACPI in D0 bringen (_PR0/_PS0),
     * wie Linux vor dem Ansprechen -- manche Touchscreens haengen an einer Stromversorgung oder Reset-Leitung, die
     * erst _PS0 freigibt. */
    for (int i = 0; i < aml_geraet_anzahl(); i++) {
        const struct aml_geraet* ag = aml_geraet_get(i);
        if (ag && ist_hid_i2c(ag)) (void)acpi_power_kette_d0(ag->pfad);
    }

    g_controller_anzahl = i2c_dw_alle_initialisieren(g_controller);
    if (g_controller_anzahl == 0) {
        serial_debug_print("[i2c_hid_touchpad] Kein I2C-Controller (DesignWare, PCI-Klasse 0x0C80 oder Intel 0x1180) gefunden.\n");
        return;
    }

    uint8_t adressen[I2C_HID_MAX_ADRESSEN];
    int adressen_anzahl = aml_i2c_adressen_sammeln(adressen, I2C_HID_MAX_ADRESSEN);
    /* Nov 2026: die Rohsuche IMMER ergaenzen -- ein _CRS, das als Methode geschrieben ist (haeufig bei Touch-Geraeten:
     * Return(ConcatenateResTemplate(...))), sieht der AML-Katalog nicht, die Rohsuche schon. */
    adressen_anzahl = acpi_i2c_adressen_sammeln(adressen, I2C_HID_MAX_ADRESSEN, adressen_anzahl);
    g_adressen_anzahl = adressen_anzahl;
    if (adressen_anzahl == 0) {
        serial_debug_print("[i2c_hid_touchpad] Keine I2C-Serial-Bus-Adresse gefunden (weder ueber den AML-Geraetekatalog noch die Rohsuche).\n");
        return;
    }

    static uint8_t report_desc_puffer[I2C_HID_REPORT_DESC_MAXLEN];

    for (int ci = 0; ci < g_controller_anzahl; ci++) {
        if (!g_controller[ci].aktiv) continue;

        for (int ai = 0; ai < adressen_anzahl && g_geraete_anzahl < I2C_HID_MAX_GERAETE; ai++) {
            /* dieselbe (Controller, Adresse) nicht doppelt aufnehmen (ACPI nennt Adressen teils mehrfach) */
            int schon = 0;
            for (int k = 0; k < g_geraete_anzahl; k++)
                if (g_geraete[k].controller == &g_controller[ci] && g_geraete[k].adresse == adressen[ai]) schon = 1;
            if (schon) continue;

            for (int ri = 0; ri < I2C_HID_REGISTER_KANDIDATEN_ANZAHL; ri++) {
                uint8_t hid_desc[30];
                if (!i2c_hid_deskriptor_pruefen(&g_controller[ci], adressen[ai], g_register_kandidaten[ri], hid_desc)) {
                    continue;
                }

                uint16_t report_desc_len = (uint16_t)(hid_desc[4] | (hid_desc[5] << 8));
                uint16_t report_desc_reg = (uint16_t)(hid_desc[6] | (hid_desc[7] << 8));
                uint16_t input_reg = (uint16_t)(hid_desc[8] | (hid_desc[9] << 8));
                uint16_t max_input_len = (uint16_t)(hid_desc[10] | (hid_desc[11] << 8));
                uint16_t cmd_reg = (uint16_t)(hid_desc[16] | (hid_desc[17] << 8));

                uint16_t data_reg = (uint16_t)(hid_desc[18] | (hid_desc[19] << 8));
                if (report_desc_len == 0 || report_desc_len > I2C_HID_REPORT_DESC_MAXLEN) continue;
                if (max_input_len < 2) continue;

                if (!i2c_dw_register_lesen(&g_controller[ci], adressen[ai], report_desc_reg,
                                          report_desc_puffer, report_desc_len)) {
                    continue;
                }

                struct i2c_hid_geraet* g = &g_geraete[g_geraete_anzahl];
                memset(g, 0, sizeof(*g));
                hid_deskriptor_parsen(report_desc_puffer, report_desc_len, &g->felder);

                if (hid_hat_touch(&g->felder)) {
                    g->controller = &g_controller[ci];
                    g->adresse = adressen[ai];
                    g->input_register = input_reg;
                    g->cmd_register = cmd_reg;
                    g->data_register = data_reg;
                    g->max_input_laenge = max_input_len;
                    g->desk_laenge = report_desc_len;
                    g->zustand.letzter_x = -1;
                    g->zustand.letzter_y = -1;
                    /* Nur so viel lesen, wie der Touch-Bericht braucht (+2 Byte Laengenfeld): wMaxInputLength kann wegen
                     * eines Hersteller-Berichts hunderte Byte gross sein, und jede Abfrage liest Byte fuer Byte. */
                    uint32_t bl = g->felder.touch_bericht_bytes > g->felder.stift_bericht_bytes ? g->felder.touch_bericht_bytes : g->felder.stift_bericht_bytes;
                    uint32_t l = bl ? bl + 2u : max_input_len;
                    if (l > max_input_len) l = max_input_len;
                    if (l > I2C_HID_MAX_INPUT_LEN) l = I2C_HID_MAX_INPUT_LEN;
                    g->lese_laenge = l;

                    /* HID-over-I2C 7.2: SET_POWER(ON) und RESET fuer jedes Geraet, wie der Linux-Treiber (vorher nur fuer
                     * Touchscreens und ohne RESET), danach den Eingabemodus setzen (Touchpad 3, Touchscreen 2). */
                    uint8_t on[4] = { (uint8_t)(cmd_reg & 0xFF), (uint8_t)(cmd_reg >> 8), 0x00, 0x08 };
                    uint8_t rs[4] = { (uint8_t)(cmd_reg & 0xFF), (uint8_t)(cmd_reg >> 8), 0x00, 0x01 };
                    (void)i2c_dw_schreiben(g->controller, g->adresse, on, sizeof on);
                    timer_busy_delay_ms(20);
                    (void)i2c_dw_schreiben(g->controller, g->adresse, rs, sizeof rs);
                    timer_busy_delay_ms(100);
                    {   /* Antwort auf RESET (Bericht der Laenge 0) abholen */
                        uint8_t tmp[4];
                        (void)i2c_dw_register_lesen(g->controller, g->adresse, input_reg, tmp, 2);
                    }
                    g->modus_gesetzt = i2c_hid_eingabemodus_setzen(g);

                    if (g->felder.touchscreen) g_touchscreen_anzahl++;
                    else g_touchpad_anzahl++;
                    g_geraete_anzahl++;

                    char meldung[160];
                    int p = 0;
                    const char* txt = g->felder.touchscreen ? "[i2c_hid_touchpad] TOUCHSCREEN erkannt (I2C-Adresse 0x" : "[i2c_hid_touchpad] Touchpad erkannt (I2C-Adresse 0x";
                    int j = 0; while (txt[j]) meldung[p++] = txt[j++];
                    const char* hex = "0123456789ABCDEF";
                    meldung[p++] = hex[(adressen[ai] >> 4) & 0xF];
                    meldung[p++] = hex[adressen[ai] & 0xF];
                    const char* txt2 = ", HID-Deskriptor-Register 0x";
                    j = 0; while (txt2[j]) meldung[p++] = txt2[j++];
                    for (int nib = 3; nib >= 0; nib--) meldung[p++] = hex[(g_register_kandidaten[ri] >> (nib * 4)) & 0xF];
                    meldung[p++] = ')'; meldung[p++] = '.'; meldung[p++] = '\n'; meldung[p] = 0;
                    serial_debug_print(meldung);
                }
                break;   /* dieses Geraet ist abgehandelt, kein weiteres Register-Kandidat noetig */
            }
        }
    }

    if (g_geraete_anzahl == 0) {
        serial_debug_print("[i2c_hid_touchpad] Kein I2C-HID-Touchpad/-Touchscreen gefunden (alle Controller/Adressen/Register-Kandidaten durchprobiert).\n");
    }
}

int i2c_hid_touchpad_vorhanden(void) { return g_touchpad_anzahl > 0; }
int i2c_hid_touchscreen_vorhanden(void) { return g_touchscreen_anzahl > 0; }

void i2c_hid_touchpad_tick(void) {
    if (g_geraete_anzahl == 0) return;

    /* Ratenbegrenzung -- alle 2 Ticks (bei 100 Hz PIT = 20 ms) reicht fuer fluessige Zeigerbewegung, ohne den
     * I2C-Bus unnoetig oft zu belasten (kein Interrupt, siehe i2c_designware.h). */
    uint64_t jetzt = timer_get_ticks();
    int abfragen = (jetzt - g_letzte_abfrage_ticks >= 2);
    if (abfragen) g_letzte_abfrage_ticks = jetzt;

    for (int i = 0; i < g_geraete_anzahl; i++) {
        struct i2c_hid_geraet* g = &g_geraete[i];
        if (abfragen) {
            uint8_t puffer[I2C_HID_MAX_INPUT_LEN];
            uint32_t lesen = g->lese_laenge;
            if (lesen > sizeof(puffer)) lesen = sizeof(puffer);
            if (i2c_dw_register_lesen(g->controller, g->adresse, g->input_register, puffer, lesen)) {
                uint16_t bericht_laenge = (uint16_t)(puffer[0] | (puffer[1] << 8));
                /* 0 oder 0xFFFF = "keine neuen Daten" (HID-over-I2C-Spezifikation) */
                if (bericht_laenge > 2 && bericht_laenge != 0xFFFF) {
                    uint32_t nutzlast_laenge = bericht_laenge - 2;
                    if (nutzlast_laenge > lesen - 2) nutzlast_laenge = lesen - 2;
                    hid_touch_bericht_verarbeiten(&g->felder, &g->zustand, puffer + 2, (int)nutzlast_laenge);
                }
            }
        }
        hid_touch_tick(&g->zustand);
    }
}

/* Ruhezustand: Controller-Register sichern/zurueckschreiben, danach jedes HID-Geraet wieder einschalten (SET_POWER ON) und
 * zuruecksetzen (RESET, Antwort ist ein Bericht der Laenge 0, den die Abfrage ohnehin ueberliest) -- wie der Linux-Treiber
 * beim Aufwachen. Das Beruehrungszustand wird verworfen (ein beim Einschlafen "gehaltener" Finger darf keine Taste festhalten). */
void i2c_hid_touchpad_s3_ruhen(void) {
    for (int ci = 0; ci < g_controller_anzahl; ci++) i2c_dw_s3_sichern(&g_controller[ci]);
}

void i2c_hid_touchpad_s3_wecken(void) {
    if (g_geraete_anzahl == 0) return;
    for (int ci = 0; ci < g_controller_anzahl; ci++) i2c_dw_s3_wiederherstellen(&g_controller[ci]);
    for (int i = 0; i < g_geraete_anzahl; i++) {
        struct i2c_hid_geraet* g = &g_geraete[i];
        uint8_t on[4]    = { (uint8_t)(g->cmd_register & 0xFF), (uint8_t)(g->cmd_register >> 8), 0x00, 0x08 };
        uint8_t reset[4] = { (uint8_t)(g->cmd_register & 0xFF), (uint8_t)(g->cmd_register >> 8), 0x00, 0x01 };
        (void)i2c_dw_schreiben(g->controller, g->adresse, on, sizeof on);
        timer_busy_delay_ms(20);
        (void)i2c_dw_schreiben(g->controller, g->adresse, reset, sizeof reset);
        timer_busy_delay_ms(50);
        if (g->modus_gesetzt) (void)i2c_hid_eingabemodus_setzen(g);
        memset(&g->zustand, 0, sizeof g->zustand);
        g->zustand.letzter_x = -1;
        g->zustand.letzter_y = -1;
    }
    mouse_touch_unten_setzen(0);
    mouse_inject(0, 0, 0);   /* keine Taste festhalten */
    serial_debug_print("[i2c_hid_touchpad] nach Ruhezustand wieder eingerichtet.\n");
}

/* Hardwarebericht (Nov 2026): was die I2C-Suche gefunden hat -- damit sich ein Fehlschlag auf fremder Hardware
 * aus C:\WIN95OS\Hardware.log nachvollziehen laesst. */
void i2c_hid_hardwarebericht(void (*t)(const char*), void (*nl)(void)) {
    static const char H[] = "0123456789ABCDEF";
    char z[16];
#define HX(v, n) do { int _n = (n); for (int _i = 0; _i < _n; _i++) z[_i] = H[((v) >> ((_n - 1 - _i) * 4)) & 15]; z[_n] = 0; t(z); } while (0)
#define DZ(v) do { uint32_t _v = (uint32_t)(v); char _r[12]; int _k = 0; if (!_v) _r[_k++] = '0'; while (_v) { _r[_k++] = (char)('0' + _v % 10); _v /= 10; } int _j = 0; while (_k) z[_j++] = _r[--_k]; z[_j] = 0; t(z); } while (0)
    t("Moegliche I2C-Controller auf dem PCI-Bus: "); DZ(i2c_dw_kandidaten()); t(", davon DesignWare-I2C: "); DZ(g_controller_anzahl); nl();
    for (int ci = 0; ci < g_controller_anzahl; ci++) {
        struct i2c_dw_controller* c = &g_controller[ci];
        t("  "); HX(c->pci_bus, 2); t(":"); HX(c->pci_dev, 2); t("."); HX(c->pci_fn, 1); t(" ");
        HX(c->vendor, 4); t(":"); HX(c->device, 4);
        t(c->war_im_reset ? " (war im Reset, eingeschaltet)" : ""); t(c->aktiv ? "" : " (nicht aktiv)"); nl();
    }
    int hid = 0;
    for (int i = 0; i < aml_geraet_anzahl(); i++) {
        const struct aml_geraet* g = aml_geraet_get(i);
        if (!g || !ist_hid_i2c(g)) continue;
        if (!hid) { t("ACPI-Geraete \"HID ueber I2C\" (PNP0C50):"); nl(); }
        hid++;
        struct aml_crs_i2c i2c;
        t("  "); t(g->pfad); t(" "); t(g->hid);
        if (aml_crs_i2c_suchen(g, &i2c)) { t(", Adresse 0x"); HX(i2c.slave_adresse, 2); }
        else t(g->crs_laenge ? ", _CRS ohne I2C-Angabe" : ", _CRS nicht als feste Angabe (Methode)");
        nl();
    }
    if (!hid) { t("ACPI-Katalog: kein Geraet mit PNP0C50 ("); DZ(aml_geraet_anzahl()); t(" Geraete im Katalog)"); nl(); }
    t("Gepruefte I2C-Adressen: "); DZ(g_adressen_anzahl); t(", erkannte Geraete: "); DZ(g_geraete_anzahl); nl();
    for (int i = 0; i < g_geraete_anzahl; i++) {
        struct i2c_hid_geraet* g = &g_geraete[i];
        t("  Adresse 0x"); HX(g->adresse, 2); t(g->felder.touchscreen ? ": Touchscreen" : ": Touchpad");
        t(", Report-Deskriptor "); DZ(g->desk_laenge); t(" Byte, je Abfrage "); DZ(g->lese_laenge); t(" Byte");
        t(g->modus_gesetzt == 1 ? ", Eingabemodus gesetzt" : g->modus_gesetzt == -1 ? ", Eingabemodus abgelehnt" : ""); nl();
    }
#undef HX
#undef DZ
}
