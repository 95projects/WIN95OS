/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HID_REPORT_PARSER_H
#define HID_REPORT_PARSER_H

#include <stdint.h>

/*
 * Gemeinsamer minimaler HID-Report-Deskriptor-Parser + Touch-
 * Zustandsmaschine — von USB-Touchpads (usb_hid_touchpad.c) UND
 * I2C-Touchpads (i2c_hid_touchpad.c) benutzt. Die Bit-Sprache eines
 * HID-Report-Deskriptors ist TRANSPORTUNABHAENGIG — USB und I2C
 * benutzen exakt dasselbe Format (siehe HID-Spezifikation) — nur
 * WIE der Deskriptor/die Berichte abgeholt werden, unterscheidet
 * sich (Kontrolltransfer vs. Registerlesen), das bleibt jeweils im
 * transportspezifischen Modul.
 *
 * Siehe usb_hid_touchpad.h fuer den vollen Umfang/die bewussten
 * Einschraenkungen dieses Parsers (Windows-Precision-Touchpad-
 * Felder, kein Push/Pop, keine Usage-Bereiche ueber mehrere Felder).
 */

struct hid_feld {
    int gefunden;
    uint8_t report_id;
    uint32_t bit_offset;    /* ab Berichtsanfang, NACH einem evtl. Report-ID-Byte */
    uint32_t bit_groesse;
    int32_t logical_min;
    int32_t logical_max;
};

struct hid_touch_felder {
    struct hid_feld x, y, tip, button, contact_count;
    struct hid_feld x2, y2, tip2;   /* zweiter Finger (zweite "Finger"-Sammlung desselben Berichts), nur fuer Zwei-Finger-Scrollen am Touchscreen */
    int touchscreen;   /* 1 = oberste Anwendungs-Sammlung ist "Touch Screen" (Digitizer 0x04) -> absolute Zeigerposition;
                        * 0 = Touchpad (relative Bewegung) */

    /* -- Nov 2026 (Surface Go 2: Type Cover = Tastatur + Touchpad in EINER HID-Schnittstelle) -- */
    uint16_t touch_bericht_bytes;     /* Laenge des Touch-Eingabeberichts inkl. Report-ID-Byte (0 = unbekannt) */
    uint16_t max_eingabe_bytes;       /* laengster Eingabebericht des ganzen Deskriptors inkl. Report-ID */
    /* Eingabemodus (Digitizer 0x52 in "Device Configuration" 0x0E): Precision-Touchpads melden sich nach dem
     * Einschalten als einfache Maus, erst Wert 3 schaltet die Fingerdaten frei (Touchscreens: 2). */
    struct hid_feld eingabemodus;
    uint16_t eingabemodus_bytes;      /* Laenge dieses Feature-Berichts inkl. Report-ID */
    struct hid_feld flaechenschalter, tastenschalter;   /* Surface Switch 0x57 / Button Switch 0x58 (auf 1 setzen) */
    uint16_t schalter_bytes;
    /* Maus-Sammlung (Generic Desktop Mouse 0x02 / Pointer 0x01): Tasten 1..5, X/Y, Rad */
    struct hid_feld maus_knopf[5], maus_x, maus_y, maus_rad;
    int maus_relativ;                 /* 1 = X/Y relativ (normale Maus), 0 = absolut */
    /* Tastatur-Sammlung (Generic Desktop Keyboard 0x06): Umschalttasten E0..E7 als Einzelbits, Tasten als Feld */
    struct hid_feld tast_mod[8];      /* E0..E7 */
    struct hid_feld tast_feld;        /* Array: je Eintrag eine Usage-ID (bit_groesse je Eintrag) */
    int tast_anzahl;                  /* Eintraege im Array */
    int32_t tast_usage_min;           /* Usage-ID, die dem Feldwert logical_min entspricht */
    struct hid_feld tast_bits;        /* NKRO-Tastaturen: eine Bitreihe statt Array (Bit i = Usage tast_bits_usage0 + i) */
    int32_t tast_bits_usage0;
    int tast_bits_anzahl;
    struct hid_feld tast_led;         /* Ausgabe: LED Num Lock (Page 0x08 Usage 1); Caps/Scroll folgen als Bits */
    uint16_t tast_led_bytes;          /* Laenge des LED-Ausgabeberichts inkl. Report-ID */
    /* Stift (Dez 2026): Digitizer-Seite 0x0D, Anwendung "Pen" 0x02 (oder "Digitizer" 0x01): absolute Position, Spitze, Stifttaste, Naehe, Radierer, Druck */
    struct hid_feld stift_x, stift_y, stift_tip, stift_taste, stift_nah, stift_radierer, stift_druck;
    uint16_t stift_bericht_bytes;     /* Laenge des Stift-Eingabeberichts inkl. Report-ID (0 = unbekannt) */
};

/* Was der Deskriptor enthaelt (nach hid_deskriptor_parsen) */
static inline int hid_hat_stift(const struct hid_touch_felder* f) { return f->stift_x.gefunden && f->stift_y.gefunden && f->stift_tip.gefunden; }
static inline int hid_hat_touch(const struct hid_touch_felder* f) { return (f->x.gefunden && f->y.gefunden && f->tip.gefunden) || hid_hat_stift(f); }
static inline int hid_hat_maus(const struct hid_touch_felder* f) { return f->maus_x.gefunden && f->maus_y.gefunden; }
static inline int hid_hat_tastatur(const struct hid_touch_felder* f) { return f->tast_feld.gefunden || f->tast_bits.gefunden; }

/* Feature-Bericht bauen, der den Eingabemodus setzt (wert: Touchpad 3, Touchscreen 2). puffer[0] = Report-ID
 * (auch wenn sie 0 ist -- Aufrufer laesst sie dann weg). Rueckgabe: Laenge inkl. ID-Byte, 0 = nicht vorhanden. */
int hid_eingabemodus_bericht(const struct hid_touch_felder* f, uint32_t wert, uint8_t* puffer, int max);
/* dasselbe fuer Surface/Button Switch (beide auf 1). 0 = nicht vorhanden. */
int hid_schalter_bericht(const struct hid_touch_felder* f, uint8_t* puffer, int max);
/* Tastaturbericht (Berichtsmodus) in das 8-Byte-Boot-Format umsetzen. 1 = war ein Tastaturbericht. */
int hid_tastatur_als_boot(const struct hid_touch_felder* f, const uint8_t* bericht, int laenge, uint8_t boot[8]);
/* LED-Ausgabebericht bauen (Bit 0 Num, 1 Caps, 2 Scroll). puffer[0] = Report-ID. Laenge inkl. ID, 0 = keine LEDs. */
int hid_led_bericht(const struct hid_touch_felder* f, uint8_t leds, uint8_t* puffer, int max);
/* Maus-Bericht (Berichtsmodus) verarbeiten: 1 = war ein Mausbericht. */
int hid_maus_bericht_verarbeiten(const struct hid_touch_felder* f, const uint8_t* bericht, int laenge);

/* Deskriptor parsen, gesuchte Felder in *felder eintragen (nur der
 * jeweils ERSTE Treffer je Usage — reicht fuer Einzelfinger-
 * Zeigerbewegung, siehe usb_hid_touchpad.h). *felder muss vorher
 * genullt sein (memset), damit "!gefunden" korrekt startet. */
void hid_deskriptor_parsen(const uint8_t* d, uint32_t len, struct hid_touch_felder* felder);

/* Ein einzelnes Feld aus einem Eingabebericht lesen. 0 = Feld nicht
 * gefunden ODER dieser Bericht hat eine andere Report-ID (betrifft
 * uns nicht), sonst 1 und *wert_out gesetzt. */
int hid_feld_lesen(const struct hid_feld* f, const uint8_t* bericht, int laenge, uint32_t* wert_out);

/* ─── Touch-Zustandsmaschine (Delta-Bildung + Tippen-als-Klick) ───
 * Transportunabhaengig — ruft mouse_inject() direkt auf, genau wie
 * touchpad.c (PS/2). Vor der ersten Benutzung nullen (memset). */
struct hid_touch_zustand {
    int letzter_x, letzter_y;
    int finger_war_unten;
    uint64_t beruehrung_start;
    int beruehrung_max_versatz;
    int klick_status;             /* 0 = nichts, 1 = anmelden, 2 = gerade gedrueckt */
    uint64_t klick_loslassen_bei;
    /* nur Touchscreen (absolute Position): */
    int abs_phase;                /* 0 = kein Finger, 1 = aufgesetzt (noch nicht bewegt), 2 = zieht (linke Taste gehalten), 3 = langer Druck (Rechtsklick ausgeloest) */
    int abs_start_x, abs_start_y; /* Bildschirmpixel beim Aufsetzen */
    int abs_x, abs_y;             /* letzte Bildschirmposition */
    uint8_t klick_taste;          /* 0 = links, sonst MOUSE_*-Maske des anstehenden Klicks */
    int scroll_modus;             /* Touchscreen: 1 = Zwei-Finger-Scrollen laeuft (bis alle Finger oben sind) */
    uint8_t stift_knoepfe;        /* Stift: zuletzt gemeldete Maustasten (zum Loslassen, wenn der Stift die Naehe verlaesst) */
    int scroll_y, scroll_rest;    /* letzte mittlere Y-Position der beiden Finger (logisch), uebriger Weg bis zur naechsten Rasterstufe */
};

/* Einen frisch abgeholten Eingabebericht auswerten (liest tip/x/y/
 * button ueber felder, bildet Deltas zum letzten Bericht, ruft
 * mouse_inject() auf) — NUR aufrufen, wenn felder->x/.y/.tip alle
 * gefunden sind (Aufrufer prueft das vorher). */
void hid_touch_bericht_verarbeiten(const struct hid_touch_felder* felder,
                                   struct hid_touch_zustand* zustand,
                                   const uint8_t* bericht, int laenge);

/* Periodisch aufrufen (wie touchpad_tick()) — macht die Tippen-als-
 * Klick-Druecken/Loslassen-Flanke ueber mehrere Hauptschleifen-
 * Durchlaeufe hinweg fuer wm_handle_mouse() sichtbar. */
void hid_touch_tick(struct hid_touch_zustand* zustand);

#endif /* HID_REPORT_PARSER_H */
