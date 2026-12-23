/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "hid_report_parser.h"
#include "mouse.h"
#include "framebuffer.h"
#include "timer.h"
#include "string.h"

/* ─── HID-Usage-Konstanten (nur was wir brauchen) ─── */
#define HID_PAGE_GENERIC_DESKTOP 0x01
#define HID_PAGE_BUTTON          0x09
#define HID_PAGE_DIGITIZER       0x0D

#define HID_USAGE_X            0x30
#define HID_USAGE_Y            0x31
#define HID_USAGE_TIP_SWITCH   0x42
#define HID_USAGE_CONTACT_CNT  0x54
#define HID_USAGE_BUTTON1      0x01
#define HID_USAGE_TOUCHSCREEN  0x04
#define HID_USAGE_TOUCHPAD     0x05
#define HID_USAGE_FINGER       0x22
#define HID_USAGE_PEN          0x02
#define HID_USAGE_DIGITIZER    0x01

/* Tippen-als-Klick — dieselben Schwellwerte/dieselbe Begruendung wie
 * touchpad.c (PS/2), nur die Bewegungsschwelle ist relativ zum
 * gemeldeten Logical-Maximum/Minimum statt eines festen Werts (siehe
 * hid_report_parser.h: das Bit-Layout ist geraeteabhaengig, ein
 * fester Absolutwert waere nur zufaellig fuer irgendein Geraet
 * richtig). */
#define HIDTOUCH_TAP_MAX_TICKS 10
#define HIDTOUCH_TAP_MAX_BEWEGUNG_PROZENT 2
#define HIDTOUCH_KLICK_HALTEDAUER_TICKS 5
/* Touchscreen: Bewegung ab dieser Pixelzahl (Summe |dx|+|dy|) = Ziehen statt Tippen; Halten ohne Bewegung ab
 * dieser Tickzahl (100 Hz) = Rechtsklick. */
#define HIDTOUCH_ABS_ZIEH_SCHWELLE_PX 12
#define HIDTOUCH_ABS_LANGER_DRUCK_TICKS 80
/* Zwei-Finger-Scrollen: so viele logische Pixel Fingerweg = eine Mausrad-Raste. */
#define HIDTOUCH_SCROLL_PX_PRO_RASTE 24

static int32_t hid_wert_vorzeichenbehaftet(uint32_t roh, uint32_t byte_anzahl) {
    if (byte_anzahl == 1) return (int32_t)(int8_t)roh;
    if (byte_anzahl == 2) return (int32_t)(int16_t)roh;
    return (int32_t)roh;
}

/*
 * HID-Report-Deskriptor parsen (Nov 2026 neu geschrieben, Hardware-Befund Surface Go 2).
 *
 * Der fruehere Parser kannte nur Felder mit Report Count 1 und genau einer Usage. Echte Precision-Touchpads
 * (z. B. das Type Cover) legen aber "Confidence + Tip Switch" als EIN Feld mit Report Count 2 und zwei Usages an,
 * und Maeuse "X + Y" ebenso -- dort wurde nichts gefunden. Jetzt nach HID-Spezifikation 1.11, Abschnitt 6.2.2:
 *  - Usage-Liste (bis 32) und Usage Minimum/Maximum; das i-te Element eines variablen Feldes bekommt die i-te Usage
 *    (die letzte wiederholt sich), bei einem Bereich Minimum + i;
 *  - Push/Pop der globalen Werte; Logical Maximum ohne Vorzeichen, wenn Logical Minimum >= 0 ist;
 *  - Bitzaehler je Berichtstyp (Eingabe/Ausgabe/Feature) UND je Report-ID (frueher einer fuer alles, der bei jeder
 *    Report-ID-Angabe auf 0 ging -- falsch, sobald eine ID zweimal vorkommt);
 *  - zusaetzlich erkannt: Maus-, Tastatur- und Eingabemodus-Felder (siehe hid_report_parser.h).
 */
#define HID_MAX_USAGES 32
struct hid_global { uint32_t seite; int32_t lmin; uint32_t lmax_roh; uint32_t lmax_bytes; uint32_t groesse, anzahl; uint8_t id; };

static int32_t hid_lmax(const struct hid_global* g) {
    int32_t s = hid_wert_vorzeichenbehaftet(g->lmax_roh, g->lmax_bytes);
    if (g->lmin >= 0 && s < g->lmin) return (int32_t)g->lmax_roh;   /* ohne Vorzeichen gemeint (z.B. 0..255) */
    return s;
}

static void feld_setzen(struct hid_feld* f, const struct hid_global* g, uint32_t bitpos) {
    if (f->gefunden) return;
    f->gefunden = 1; f->report_id = g->id; f->bit_offset = bitpos; f->bit_groesse = g->groesse;
    f->logical_min = g->lmin; f->logical_max = hid_lmax(g);
}

#define U(seite, usage) (((uint32_t)(seite) << 16) | (usage))

void hid_deskriptor_parsen(const uint8_t* d, uint32_t len, struct hid_touch_felder* felder) {
    static uint32_t off_ein[256], off_aus[256], off_feat[256];
    for (int k = 0; k < 256; k++) off_ein[k] = off_aus[k] = off_feat[k] = 0;
    struct hid_global g; memset(&g, 0, sizeof g);
    struct hid_global stapel[4]; int sp = 0;
    uint32_t usages[HID_MAX_USAGES]; int n_us = 0;
    uint32_t umin = 0, umax = 0; int hat_min = 0, hat_max = 0;
    int tiefe = 0;
    uint32_t anwendung = 0;
    int finger_idx = -1;
    int touch_id = -1;
    int stift_id = -1;
    int touch_anwendung_screen = 0;

    uint32_t i = 0;
    while (i < len) {
        uint8_t praefix = d[i];
        if (praefix == 0xFE) {   /* Long Item: ueberspringen */
            if (i + 1 >= len) break;
            i += 3 + d[i + 1];
            continue;
        }
        uint8_t groesse_code = praefix & 0x03;
        uint8_t typ = (uint8_t)((praefix >> 2) & 0x03);
        uint8_t tag = (uint8_t)((praefix >> 4) & 0x0F);
        uint32_t dl = (groesse_code == 3) ? 4u : groesse_code;
        if (i + 1 + dl > len) break;
        uint32_t wert = 0;
        for (uint32_t b = 0; b < dl; b++) wert |= ((uint32_t)d[i + 1 + b]) << (b * 8);

        if (typ == 1) {   /* Global */
            switch (tag) {
                case 0x0: g.seite = wert; break;
                case 0x1: g.lmin = hid_wert_vorzeichenbehaftet(wert, dl); break;
                case 0x2: g.lmax_roh = wert; g.lmax_bytes = dl; break;
                case 0x7: g.groesse = wert; break;
                case 0x8: g.id = (uint8_t)wert; break;
                case 0x9: g.anzahl = wert; break;
                case 0xA: if (sp < 4) stapel[sp++] = g; break;   /* Push */
                case 0xB: if (sp > 0) g = stapel[--sp]; break;   /* Pop */
                default: break;
            }
        } else if (typ == 2) {   /* Local */
            uint32_t voll = (dl == 4) ? wert : U(g.seite, wert & 0xFFFF);
            if (tag == 0x0 && n_us < HID_MAX_USAGES) usages[n_us++] = voll;
            else if (tag == 0x1) { umin = voll; hat_min = 1; }
            else if (tag == 0x2) { umax = voll; hat_max = 1; }
        } else if (typ == 0) {   /* Main */
            if (tag == 0xA) {   /* Collection */
                uint32_t u = n_us ? usages[0] : (hat_min ? umin : 0);
                uint8_t art = (uint8_t)(wert & 0xFF);
                if (tiefe == 0 && art == 0x01) { anwendung = u; finger_idx = -1; }
                if (tiefe >= 1 && (art == 0x02 || art == 0x00) && u == U(HID_PAGE_DIGITIZER, HID_USAGE_FINGER)) finger_idx++;
                tiefe++;
            } else if (tag == 0xC) {   /* End Collection */
                if (tiefe > 0) tiefe--;
                if (tiefe == 0) anwendung = 0;
            } else if (tag == 0x8 || tag == 0x9 || tag == 0xB) {   /* Input / Output / Feature */
                uint32_t* off = (tag == 0x8) ? &off_ein[g.id] : (tag == 0x9) ? &off_aus[g.id] : &off_feat[g.id];
                int konstant = wert & 1, variabel = (wert >> 1) & 1, relativ = (wert >> 2) & 1;
                int touch_app = anwendung == U(HID_PAGE_DIGITIZER, HID_USAGE_TOUCHSCREEN) || anwendung == U(HID_PAGE_DIGITIZER, HID_USAGE_TOUCHPAD);
                int stift_app = anwendung == U(HID_PAGE_DIGITIZER, HID_USAGE_PEN) || anwendung == U(HID_PAGE_DIGITIZER, HID_USAGE_DIGITIZER);
                int maus_app = anwendung == U(HID_PAGE_GENERIC_DESKTOP, 0x02) || anwendung == U(HID_PAGE_GENERIC_DESKTOP, 0x01);
                int tast_app = anwendung == U(HID_PAGE_GENERIC_DESKTOP, 0x06);
                if (!konstant && g.groesse > 0 && g.groesse <= 32) {
                    if (variabel) {
                        /* NKRO-Tastatur: Bitreihe ueber einen Usage-Bereich der Seite 7 unterhalb E0 */
                        if (tag == 0x8 && tast_app && hat_min && (umin >> 16) == 0x07 && (umin & 0xFFFF) < 0xE0 && g.groesse == 1 &&
                            !felder->tast_bits.gefunden) {
                            feld_setzen(&felder->tast_bits, &g, *off);
                            felder->tast_bits_usage0 = (int32_t)(umin & 0xFFFF);
                            uint32_t n = hat_max ? (umax - umin + 1) : g.anzahl;
                            felder->tast_bits_anzahl = (int)(n < g.anzahl ? n : g.anzahl);
                        }
                        for (uint32_t k = 0; k < g.anzahl && k < 256; k++) {
                            uint32_t u;
                            if (hat_min) { u = umin + k; if (hat_max && u > umax) break; }
                            else if (n_us > 0) u = usages[k < (uint32_t)n_us ? k : (uint32_t)n_us - 1];
                            else break;
                            uint32_t bitpos = *off + k * g.groesse;
                            if (tag == 0x8 && touch_app) {
                                struct hid_feld* ziel = 0;
                                if (finger_idx == 1) {
                                    if (u == U(1, HID_USAGE_X)) ziel = &felder->x2;
                                    else if (u == U(1, HID_USAGE_Y)) ziel = &felder->y2;
                                    else if (u == U(HID_PAGE_DIGITIZER, HID_USAGE_TIP_SWITCH)) ziel = &felder->tip2;
                                } else if (finger_idx <= 0) {
                                    if (u == U(1, HID_USAGE_X)) ziel = &felder->x;
                                    else if (u == U(1, HID_USAGE_Y)) ziel = &felder->y;
                                    else if (u == U(HID_PAGE_DIGITIZER, HID_USAGE_TIP_SWITCH)) {
                                        ziel = &felder->tip;
                                        if (touch_id < 0) { touch_id = g.id; touch_anwendung_screen = anwendung == U(HID_PAGE_DIGITIZER, HID_USAGE_TOUCHSCREEN); }
                                    }
                                    else if (u == U(HID_PAGE_BUTTON, HID_USAGE_BUTTON1)) ziel = &felder->button;
                                    else if (u == U(HID_PAGE_DIGITIZER, HID_USAGE_CONTACT_CNT)) ziel = &felder->contact_count;
                                }
                                if (ziel) feld_setzen(ziel, &g, bitpos);
                            } else if (tag == 0x8 && stift_app) {
                                struct hid_feld* sz = 0;
                                if (u == U(1, HID_USAGE_X)) sz = &felder->stift_x;
                                else if (u == U(1, HID_USAGE_Y)) sz = &felder->stift_y;
                                else if (u == U(HID_PAGE_DIGITIZER, HID_USAGE_TIP_SWITCH)) { sz = &felder->stift_tip; if (stift_id < 0) stift_id = g.id; }
                                else if (u == U(HID_PAGE_DIGITIZER, 0x44) || u == U(HID_PAGE_DIGITIZER, 0x5A)) sz = &felder->stift_taste;   /* Barrel Switch / Secondary Barrel */
                                else if (u == U(HID_PAGE_DIGITIZER, 0x32)) sz = &felder->stift_nah;      /* In Range */
                                else if (u == U(HID_PAGE_DIGITIZER, 0x45)) sz = &felder->stift_radierer;   /* Eraser */
                                else if (u == U(HID_PAGE_DIGITIZER, 0x30)) sz = &felder->stift_druck;    /* Tip Pressure (nur ausgelesen) */
                                if (sz && !sz->gefunden) feld_setzen(sz, &g, bitpos);
                            } else if (tag == 0x8 && maus_app) {
                                if ((u >> 16) == HID_PAGE_BUTTON && (u & 0xFFFF) >= 1 && (u & 0xFFFF) <= 5) feld_setzen(&felder->maus_knopf[(u & 0xFFFF) - 1], &g, bitpos);
                                else if (u == U(1, HID_USAGE_X)) { if (!felder->maus_x.gefunden) felder->maus_relativ = relativ; feld_setzen(&felder->maus_x, &g, bitpos); }
                                else if (u == U(1, HID_USAGE_Y)) feld_setzen(&felder->maus_y, &g, bitpos);
                                else if (u == U(1, 0x38)) feld_setzen(&felder->maus_rad, &g, bitpos);
                            } else if (tag == 0x8 && tast_app) {
                                if ((u >> 16) == 0x07 && (u & 0xFFFF) >= 0xE0 && (u & 0xFFFF) <= 0xE7) feld_setzen(&felder->tast_mod[(u & 0xFFFF) - 0xE0], &g, bitpos);
                            } else if (tag == 0x9 && tast_app) {
                                if (u == U(0x08, 0x01)) { feld_setzen(&felder->tast_led, &g, bitpos); }
                            } else if (tag == 0xB) {
                                if (u == U(HID_PAGE_DIGITIZER, 0x52)) feld_setzen(&felder->eingabemodus, &g, bitpos);
                                else if (u == U(HID_PAGE_DIGITIZER, 0x57)) feld_setzen(&felder->flaechenschalter, &g, bitpos);
                                else if (u == U(HID_PAGE_DIGITIZER, 0x58)) feld_setzen(&felder->tastenschalter, &g, bitpos);
                            }
                        }
                    } else if (tag == 0x8 && tast_app && !felder->tast_feld.gefunden) {
                        /* Array: Tastencodes (Seite 7). Der Feldwert v steht fuer Usage umin + (v - Logical Minimum). */
                        uint32_t seite = hat_min ? (umin >> 16) : (n_us ? usages[0] >> 16 : g.seite);
                        if (seite == 0x07) {
                            feld_setzen(&felder->tast_feld, &g, *off);
                            felder->tast_anzahl = (int)g.anzahl;
                            felder->tast_usage_min = hat_min ? (int32_t)(umin & 0xFFFF) : 0;
                        }
                    }
                }
                *off += g.groesse * g.anzahl;
            }
            n_us = 0; hat_min = hat_max = 0;   /* Local-Items gelten nur bis zum naechsten Main-Item */
        }
        i += 1 + dl;
    }

    felder->touchscreen = touch_anwendung_screen;
    uint32_t max_bits = 0; int max_id = 0;
    for (int k = 0; k < 256; k++) if (off_ein[k] > max_bits) { max_bits = off_ein[k]; max_id = k; }
    felder->max_eingabe_bytes = (uint16_t)((max_bits + 7) / 8 + (max_id ? 1 : 0));
    if (stift_id >= 0) felder->stift_bericht_bytes = (uint16_t)((off_ein[stift_id] + 7) / 8 + (stift_id ? 1 : 0));
    if (touch_id >= 0) felder->touch_bericht_bytes = (uint16_t)((off_ein[touch_id] + 7) / 8 + (touch_id ? 1 : 0));
    if (felder->eingabemodus.gefunden) {
        uint8_t id = felder->eingabemodus.report_id;
        felder->eingabemodus_bytes = (uint16_t)((off_feat[id] + 7) / 8 + 1);
    }
    if (felder->flaechenschalter.gefunden || felder->tastenschalter.gefunden) {
        uint8_t id = felder->flaechenschalter.gefunden ? felder->flaechenschalter.report_id : felder->tastenschalter.report_id;
        felder->schalter_bytes = (uint16_t)((off_feat[id] + 7) / 8 + 1);
    }
    if (felder->tast_led.gefunden) felder->tast_led_bytes = (uint16_t)((off_aus[felder->tast_led.report_id] + 7) / 8 + 1);
}


static uint32_t hid_bits_lesen(const uint8_t* buf, int buf_len, uint32_t bit_start, uint32_t bit_len) {
    uint32_t wert = 0;
    for (uint32_t b = 0; b < bit_len && b < 32; b++) {
        uint32_t bitpos = bit_start + b;
        uint32_t byte_idx = bitpos / 8;
        if ((int)byte_idx >= buf_len) break;
        uint32_t bit_idx = bitpos % 8;
        if (buf[byte_idx] & (1u << bit_idx)) wert |= (1u << b);
    }
    return wert;
}

int hid_feld_lesen(const struct hid_feld* f, const uint8_t* bericht, int laenge, uint32_t* wert_out) {
    if (!f->gefunden) return 0;
    int versatz_byte = 0;
    if (f->report_id != 0) {
        if (laenge < 1 || bericht[0] != f->report_id) return 0;   /* dieser Bericht hat eine andere Report-ID — betrifft uns nicht */
        versatz_byte = 1;
    }
    *wert_out = hid_bits_lesen(bericht + versatz_byte, laenge - versatz_byte, f->bit_offset, f->bit_groesse);
    return 1;
}

/* Position eines Fingers (Felder fx/fy) als logische Bildschirmkoordinate -- beruecksichtigt Skalierung und Drehung. */
static int hid_beruehrung_position(const struct hid_feld* fx, const struct hid_feld* fy,
                                   const uint8_t* bericht, int laenge, int* px, int* py) {
    uint32_t xw = 0, yw = 0;
    if (!hid_feld_lesen(fx, bericht, laenge, &xw)) return 0;
    if (!hid_feld_lesen(fy, bericht, laenge, &yw)) return 0;
    int32_t xmin = fx->logical_min, xmax = fx->logical_max;
    int32_t ymin = fy->logical_min, ymax = fy->logical_max;
    int32_t xr = xmax - xmin, yr = ymax - ymin;
    if (xr <= 0 || yr <= 0) return 0;
    int64_t xv = (int64_t)(int32_t)xw - xmin, yv = (int64_t)(int32_t)yw - ymin;
    if (xv < 0) xv = 0; if (yv < 0) yv = 0; if (xv > xr) xv = xr; if (yv > yr) yv = yr;
    fb_beruehrung_abbilden(xv, xr, yv, yr, px, py);
    return 1;
}

/* Touchscreen: absolute Zeigerposition. Tippen = Klick an der Stelle (beim Loslassen), Wischen mit einem Finger = Ziehen mit
 * gehaltener linker Taste ab dem Aufsetzpunkt, Halten ohne Bewegung = Rechtsklick, zwei Finger auf- oder abwaerts = Mausrad
 * (Inhalt folgt den Fingern). Ein Finger bleibt wie bei der Maus: Ziehen, nicht Scrollen. */
static void hid_touchscreen_bericht(const struct hid_touch_felder* felder, struct hid_touch_zustand* z,
                                    const uint8_t* bericht, int laenge, int finger_unten) {
    uint32_t t2 = 0;
    int zweiter = felder->tip2.gefunden && hid_feld_lesen(&felder->tip2, bericht, laenge, &t2) && t2 != 0;
    int n = (finger_unten ? 1 : 0) + (zweiter ? 1 : 0);
    mouse_touch_unten_setzen(n > 0);

    if (z->scroll_modus) {
        if (n == 0) { z->scroll_modus = 0; z->abs_phase = 0; z->finger_war_unten = 0; return; }
        int ax, ay, bx, by;
        if (n >= 2 && hid_beruehrung_position(&felder->x, &felder->y, bericht, laenge, &ax, &ay) &&
            hid_beruehrung_position(&felder->x2, &felder->y2, bericht, laenge, &bx, &by)) {
            int mitte = (ay + by) / 2;
            z->scroll_rest += mitte - z->scroll_y;
            z->scroll_y = mitte;
            int raster = z->scroll_rest / HIDTOUCH_SCROLL_PX_PRO_RASTE;
            if (raster) {
                z->scroll_rest -= raster * HIDTOUCH_SCROLL_PX_PRO_RASTE;
                mouse_wheel_inject(-raster);   /* Finger nach oben = Inhalt nach oben = nach unten scrollen */
            }
        }
        return;   /* nach dem Scrollen kein Tippen/Ziehen, bis alle Finger oben sind */
    }
    if (n >= 2 && felder->x2.gefunden && felder->y2.gefunden) {
        int ax, ay, bx, by;
        if (hid_beruehrung_position(&felder->x, &felder->y, bericht, laenge, &ax, &ay) &&
            hid_beruehrung_position(&felder->x2, &felder->y2, bericht, laenge, &bx, &by)) {
            if (z->abs_phase == 2) mouse_position_inject(z->abs_x, z->abs_y, 0);   /* begonnenes Ziehen loslassen */
            z->abs_phase = 0;
            z->klick_status = 0;
            z->scroll_modus = 1;
            z->scroll_y = (ay + by) / 2;
            z->scroll_rest = 0;
            mouse_position_inject((ax + bx) / 2, (ay + by) / 2, 0);   /* Zeiger zwischen die Finger: das Fenster darunter scrollt */
            return;
        }
    }

    if (!finger_unten) {
        if (z->abs_phase == 1) { z->klick_taste = MOUSE_LEFT; z->klick_status = 1; mouse_position_inject(z->abs_start_x, z->abs_start_y, 0); }
        else if (z->abs_phase == 2) mouse_position_inject(z->abs_x, z->abs_y, 0);
        else if (z->abs_phase == 3) { /* Rechtsklick laeuft ueber hid_touch_tick() aus */ }
        z->abs_phase = 0; z->finger_war_unten = 0;
        return;
    }
    int px, py;
    if (!hid_beruehrung_position(&felder->x, &felder->y, bericht, laenge, &px, &py)) return;

    if (!z->finger_war_unten) {
        z->finger_war_unten = 1;
        z->abs_phase = 1;
        z->abs_start_x = z->abs_x = px; z->abs_start_y = z->abs_y = py;
        z->beruehrung_start = timer_get_ticks();
        mouse_position_inject(px, py, 0);   /* Zeiger springt unter den Finger */
        return;
    }
    z->abs_x = px; z->abs_y = py;
    if (z->abs_phase == 1) {
        int dx = px - z->abs_start_x, dy = py - z->abs_start_y;
        if ((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) > HIDTOUCH_ABS_ZIEH_SCHWELLE_PX) {
            z->abs_phase = 2;
            mouse_position_inject(z->abs_start_x, z->abs_start_y, MOUSE_LEFT);   /* Taste am Aufsetzpunkt druecken ... */
            mouse_position_inject(px, py, MOUSE_LEFT);                           /* ... und mitziehen */
        }
    } else if (z->abs_phase == 2) {
        mouse_position_inject(px, py, MOUSE_LEFT);
    }
}

/* Stift: absolute Zeigerposition auch im Schweben. Spitze = linke Taste (Ziehen = Schreiben/Malen), Stifttaste = rechte Taste, Radierer-Ende = keine Taste.
 * Verlaesst der Stift die Naehe, werden gehaltene Tasten losgelassen. */
static void hid_stift_bericht(const struct hid_touch_felder* f, struct hid_touch_zustand* z, const uint8_t* bericht, int laenge) {
    uint32_t tip = 0, taste = 0, nah = 1, radierer = 0;
    hid_feld_lesen(&f->stift_tip, bericht, laenge, &tip);
    if (f->stift_taste.gefunden) hid_feld_lesen(&f->stift_taste, bericht, laenge, &taste);
    if (f->stift_nah.gefunden) hid_feld_lesen(&f->stift_nah, bericht, laenge, &nah);
    if (f->stift_radierer.gefunden) hid_feld_lesen(&f->stift_radierer, bericht, laenge, &radierer);
    int px, py;
    if (!nah || !hid_beruehrung_position(&f->stift_x, &f->stift_y, bericht, laenge, &px, &py)) {
        if (z->stift_knoepfe) { mouse_position_inject(z->abs_x, z->abs_y, 0); z->stift_knoepfe = 0; }
        return;
    }
    uint8_t k = 0;
    if (taste) k = MOUSE_RIGHT;
    else if (tip && !radierer) k = MOUSE_LEFT;
    mouse_position_inject(px, py, k);
    z->abs_x = px; z->abs_y = py; z->stift_knoepfe = k;
}

void hid_touch_bericht_verarbeiten(const struct hid_touch_felder* felder,
                                   struct hid_touch_zustand* z,
                                   const uint8_t* bericht, int laenge) {
    uint32_t tip_wert = 0;
    if (felder->stift_tip.gefunden && hid_feld_lesen(&felder->stift_tip, bericht, laenge, &tip_wert)) { hid_stift_bericht(felder, z, bericht, laenge); return; }
    if (!hid_feld_lesen(&felder->tip, bericht, laenge, &tip_wert)) return;   /* anderes Report-ID in diesem Bericht */

    uint32_t knopf_wert = 0;
    int knopf_gedrueckt = felder->button.gefunden && hid_feld_lesen(&felder->button, bericht, laenge, &knopf_wert) && knopf_wert != 0;

    int finger_unten = (tip_wert != 0);

    if (felder->touchscreen) {
        hid_touchscreen_bericht(felder, z, bericht, laenge, finger_unten);
        return;
    }

    if (!finger_unten) {
        if (z->finger_war_unten) {
            uint64_t dauer = timer_get_ticks() - z->beruehrung_start;
            if (dauer <= HIDTOUCH_TAP_MAX_TICKS) {
                int32_t bereich_x = felder->x.logical_max - felder->x.logical_min;
                int schwelle = (bereich_x > 0) ? (bereich_x * HIDTOUCH_TAP_MAX_BEWEGUNG_PROZENT / 100) : 0;
                if (z->beruehrung_max_versatz <= schwelle) {
                    z->klick_status = 1;   /* siehe hid_touch_tick() fuer die zeitversetzte Flanke */
                }
            }
        }
        z->finger_war_unten = 0;
        z->letzter_x = -1;
        z->letzter_y = -1;
        mouse_inject(0, 0, (uint8_t)(knopf_gedrueckt ? MOUSE_LEFT : 0));
        return;
    }

    uint32_t x_wert = 0, y_wert = 0;
    if (!hid_feld_lesen(&felder->x, bericht, laenge, &x_wert)) return;
    if (!hid_feld_lesen(&felder->y, bericht, laenge, &y_wert)) return;
    int x = (int)x_wert;
    int y = (int)y_wert;

    if (!z->finger_war_unten) {
        z->finger_war_unten = 1;
        z->beruehrung_start = timer_get_ticks();
        z->beruehrung_max_versatz = 0;
        z->letzter_x = x;
        z->letzter_y = y;
        mouse_inject(0, 0, (uint8_t)(knopf_gedrueckt ? MOUSE_LEFT : 0));
        return;
    }

    int dx = x - z->letzter_x;
    int dy = y - z->letzter_y;
    z->letzter_x = x;
    z->letzter_y = y;

    int versatz = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    if (versatz > z->beruehrung_max_versatz) z->beruehrung_max_versatz = versatz;

    /* HID/Digitizer: Y positiv = Bildschirm nach unten, wie bei einer
     * normalen USB-Boot-Protocol-Maus — keine Umkehr. UNGETESTET,
     * siehe HID_TOUCHPAD_STATUS.md. */
    mouse_inject(dx, dy, (uint8_t)(knopf_gedrueckt ? MOUSE_LEFT : 0));
}

void hid_touch_tick(struct hid_touch_zustand* z) {
    if (z->abs_phase == 1 && timer_get_ticks() - z->beruehrung_start >= HIDTOUCH_ABS_LANGER_DRUCK_TICKS) {
        z->abs_phase = 3;   /* langer Druck ohne Bewegung = Rechtsklick */
        z->klick_taste = MOUSE_RIGHT; z->klick_status = 1;
    }
    if (z->klick_status == 1) {
        uint8_t taste = z->klick_taste ? z->klick_taste : MOUSE_LEFT;
        if (z->abs_start_x || z->abs_start_y || z->abs_x || z->abs_y) mouse_position_inject(z->abs_start_x, z->abs_start_y, taste);
        else mouse_inject(0, 0, taste);
        z->klick_loslassen_bei = timer_get_ticks() + HIDTOUCH_KLICK_HALTEDAUER_TICKS;
        z->klick_status = 2;
    } else if (z->klick_status == 2 && timer_get_ticks() >= z->klick_loslassen_bei) {
        mouse_inject(0, 0, 0);
        z->klick_status = 0;
        z->klick_taste = 0;
    }
}

/* ─── Nov 2026: Berichtsmodus (Tastatur + Maus + Touchpad in einer Schnittstelle, Eingabemodus) ─── */

static void hid_bits_schreiben(uint8_t* buf, int buf_len, uint32_t bit_start, uint32_t bit_len, uint32_t wert) {
    for (uint32_t b = 0; b < bit_len && b < 32; b++) {
        uint32_t pos = bit_start + b;
        if ((int)(pos / 8) >= buf_len) return;
        if (wert & (1u << b)) buf[pos / 8] |= (uint8_t)(1u << (pos % 8));
        else buf[pos / 8] &= (uint8_t)~(1u << (pos % 8));
    }
}

static int32_t hid_feld_wert(const struct hid_feld* f, uint32_t roh) {
    if (f->logical_min < 0 && f->bit_groesse > 0 && f->bit_groesse < 32 && (roh & (1u << (f->bit_groesse - 1))))
        return (int32_t)(roh | ~((1u << f->bit_groesse) - 1));   /* Vorzeichen erweitern */
    return (int32_t)roh;
}

/* puffer[0] = Report-ID, Nutzdaten ab puffer[1] */
static int hid_feature_bauen(uint16_t bytes, uint8_t id, uint8_t* puffer, int max) {
    if (bytes < 2 || bytes > max) return 0;
    for (int k = 0; k < bytes; k++) puffer[k] = 0;
    puffer[0] = id;
    return bytes;
}

int hid_eingabemodus_bericht(const struct hid_touch_felder* f, uint32_t wert, uint8_t* puffer, int max) {
    if (!f->eingabemodus.gefunden) return 0;
    int n = hid_feature_bauen(f->eingabemodus_bytes, f->eingabemodus.report_id, puffer, max);
    if (n) hid_bits_schreiben(puffer + 1, n - 1, f->eingabemodus.bit_offset, f->eingabemodus.bit_groesse, wert);
    return n;
}

int hid_schalter_bericht(const struct hid_touch_felder* f, uint8_t* puffer, int max) {
    const struct hid_feld* a = f->flaechenschalter.gefunden ? &f->flaechenschalter : &f->tastenschalter;
    if (!a->gefunden) return 0;
    int n = hid_feature_bauen(f->schalter_bytes, a->report_id, puffer, max);
    if (!n) return 0;
    if (f->flaechenschalter.gefunden && f->flaechenschalter.report_id == a->report_id)
        hid_bits_schreiben(puffer + 1, n - 1, f->flaechenschalter.bit_offset, f->flaechenschalter.bit_groesse, 1);
    if (f->tastenschalter.gefunden && f->tastenschalter.report_id == a->report_id)
        hid_bits_schreiben(puffer + 1, n - 1, f->tastenschalter.bit_offset, f->tastenschalter.bit_groesse, 1);
    return n;
}

int hid_led_bericht(const struct hid_touch_felder* f, uint8_t leds, uint8_t* puffer, int max) {
    if (!f->tast_led.gefunden) return 0;
    int n = hid_feature_bauen(f->tast_led_bytes, f->tast_led.report_id, puffer, max);
    if (!n) return 0;
    for (uint32_t k = 0; k < 3; k++)   /* Num, Caps, Scroll folgen aufeinander (Usage 1..3) */
        hid_bits_schreiben(puffer + 1, n - 1, f->tast_led.bit_offset + k * f->tast_led.bit_groesse, 1, (leds >> k) & 1u);
    return n;
}

int hid_tastatur_als_boot(const struct hid_touch_felder* f, const uint8_t* bericht, int laenge, uint8_t boot[8]) {
    const struct hid_feld* erkennung = f->tast_feld.gefunden ? &f->tast_feld : &f->tast_bits;
    uint32_t v;
    if (!erkennung->gefunden || !hid_feld_lesen(erkennung, bericht, laenge, &v)) return 0;   /* andere Report-ID */
    for (int k = 0; k < 8; k++) boot[k] = 0;
    for (int k = 0; k < 8; k++)
        if (f->tast_mod[k].gefunden && hid_feld_lesen(&f->tast_mod[k], bericht, laenge, &v) && v) boot[0] |= (uint8_t)(1u << k);
    int j = 2;
    if (f->tast_feld.gefunden) {
        for (int k = 0; k < f->tast_anzahl && j < 8; k++) {
            struct hid_feld e = f->tast_feld;
            e.bit_offset += (uint32_t)k * e.bit_groesse;
            if (!hid_feld_lesen(&e, bericht, laenge, &v)) break;
            int32_t w = (int32_t)v;
            if (w < e.logical_min || w > e.logical_max) continue;
            int32_t usage = f->tast_usage_min + (w - e.logical_min);
            if (usage <= 0 || usage > 0xFF) continue;
            if (usage >= 0xE0 && usage <= 0xE7) { boot[0] |= (uint8_t)(1u << (usage - 0xE0)); continue; }
            boot[j++] = (uint8_t)usage;
        }
    }
    if (f->tast_bits.gefunden) {
        for (int k = 0; k < f->tast_bits_anzahl && j < 8; k++) {
            struct hid_feld e = f->tast_bits;
            e.bit_offset += (uint32_t)k;
            if (!hid_feld_lesen(&e, bericht, laenge, &v) || !v) continue;
            int32_t usage = f->tast_bits_usage0 + k;
            if (usage >= 4 && usage <= 0xFF) boot[j++] = (uint8_t)usage;
        }
    }
    return 1;
}

int hid_maus_bericht_verarbeiten(const struct hid_touch_felder* f, const uint8_t* bericht, int laenge) {
    uint32_t xr = 0, yr = 0, v = 0;
    if (!hid_hat_maus(f) || !hid_feld_lesen(&f->maus_x, bericht, laenge, &xr)) return 0;
    if (!hid_feld_lesen(&f->maus_y, bericht, laenge, &yr)) return 0;
    static const uint8_t maske[5] = { MOUSE_LEFT, MOUSE_RIGHT, MOUSE_MIDDLE, MOUSE_BACK, MOUSE_FORWARD };
    uint8_t knoepfe = 0;
    for (int k = 0; k < 5; k++)
        if (f->maus_knopf[k].gefunden && hid_feld_lesen(&f->maus_knopf[k], bericht, laenge, &v) && v) knoepfe |= maske[k];
    if (f->maus_relativ) {
        mouse_inject(hid_feld_wert(&f->maus_x, xr), hid_feld_wert(&f->maus_y, yr), knoepfe);
    } else {
        int32_t xmin = f->maus_x.logical_min, xmax = f->maus_x.logical_max, ymin = f->maus_y.logical_min, ymax = f->maus_y.logical_max;
        if (xmax > xmin && ymax > ymin) {
            int64_t xv = (int64_t)hid_feld_wert(&f->maus_x, xr) - xmin, yv = (int64_t)hid_feld_wert(&f->maus_y, yr) - ymin;
            if (xv < 0) xv = 0; if (yv < 0) yv = 0; if (xv > xmax - xmin) xv = xmax - xmin; if (yv > ymax - ymin) yv = ymax - ymin;
            int px, py;
            fb_beruehrung_abbilden(xv, xmax - xmin, yv, ymax - ymin, &px, &py);
            mouse_position_inject(px, py, knoepfe);
        }
    }
    if (f->maus_rad.gefunden && hid_feld_lesen(&f->maus_rad, bericht, laenge, &v)) {
        int32_t z = hid_feld_wert(&f->maus_rad, v);
        if (z) { if (z > 7 || z < -8) z = z < 0 ? -1 : 1; mouse_wheel_inject(-z); }
    }
    return 1;
}
