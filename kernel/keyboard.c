/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "spieleingabe.h"
#include "keyboard.h"
#include "treiber.h"
#include "wintasten.h"
#include "bildschirmfoto.h"
#include "pic.h"
#include "io.h"
#include "console.h"
#include "wm.h"

/*
 * PS/2 Keyboard — Scancode Set 1
 *
 * Key Down: Scancode (0x00-0x7F)
 * Key Up:   Scancode | 0x80 (Bit 7 gesetzt)
 */

/* Ring-Buffer für Tastendrücke */
#define KB_BUFFER_SIZE 256
static char kb_buffer[KB_BUFFER_SIZE];
static uint8_t kb_mods_buf[KB_BUFFER_SIZE];   /* Strg(1)/Shift(2) zum Zeitpunkt des Tastendrucks */
static uint8_t kb_letzte_mods;
static volatile uint32_t kb_read_pos  = 0;
static volatile uint32_t kb_write_pos = 0;

/* Modifier-Status */
/* Gedrueckte Modifier-Tasten als Bitmaske im HID-Format: 0 LStrg, 1 LUmsch, 2 LAlt, 3 LWin,
 * 4 RStrg, 5 RUmsch, 6 AltGr (rechte Alt), 7 RWin. PS/2 und USB/Bluetooth haben je eine eigene
 * Maske, wirksam ist die Oder-Verknuepfung. */
#include "kbd_layouts.h"
#include "timer.h"
static uint8_t mods_ps2 = 0, mods_usb = 0;
static uint8_t caps_lock = 0;
static uint8_t num_lock  = 1;       /* wie die meisten Desktop-Firmwares: an */
static uint8_t led_geaendert = 1;
static uint8_t aktuelles_layout = 0;   /* Index in kbd_layouts[], 0 = DE */
static uint8_t ps2_tastatur_da = 0;     /* siehe keyboard_ps2_pruefen() */
static uint8_t tot_akzent = 0;         /* wartende Tot-Taste (KBD_AKZ_*), 0 = keine */
static int8_t  idx_von_scan[0x60];     /* Set-1-Code -> Tabellenindex, -1 = nicht in der Tabelle */
static uint8_t idx_bereit = 0;
#define MOD_STRG   0x11
#define MOD_UMSCH  0x22
#define MOD_ALTGR  0x40
#define MOD_WIN    0x88
static inline uint8_t mods_alle(void) { return (uint8_t)(mods_ps2 | mods_usb); }

/*
 * ── Scancode-Set 2 → Set 1 ─────────────────────────────────────
 *
 * Normalerweise uebernimmt der 8042-Controller diese Uebersetzung
 * (Translation-Bit 0x40 im Config-Byte). Manche Firmware schaltet
 * sie aber ab — dann kaemen Set-2-Codes an und jede Taste waere
 * falsch. Diese Tabelle macht uns davon unabhaengig.
 *
 * Index = Set-2-Code, Wert = Set-1-Code.
 */
static const uint8_t set2_to_set1[128] = {
    0xFF, 0x43, 0x41, 0x3F, 0x3D, 0x3B, 0x3C, 0x58,
    0x64, 0x44, 0x42, 0x40, 0x3E, 0x0F, 0x29, 0x59,
    0x65, 0x38, 0x2A, 0x70, 0x1D, 0x10, 0x02, 0x5A,
    0x66, 0x71, 0x2C, 0x1F, 0x1E, 0x11, 0x03, 0x5B,
    0x67, 0x2E, 0x2D, 0x20, 0x12, 0x05, 0x04, 0x5C,
    0x68, 0x39, 0x2F, 0x21, 0x14, 0x13, 0x06, 0x5D,
    0x69, 0x31, 0x30, 0x23, 0x22, 0x15, 0x07, 0x5E,
    0x6A, 0x72, 0x32, 0x24, 0x16, 0x08, 0x09, 0x5F,
    0x6B, 0x33, 0x25, 0x17, 0x18, 0x0B, 0x0A, 0x60,
    0x6C, 0x34, 0x35, 0x26, 0x27, 0x19, 0x0C, 0x61,
    0x6D, 0x73, 0x28, 0x74, 0x1A, 0x0D, 0x62, 0x6E,
    0x3A, 0x36, 0x1C, 0x1B, 0x75, 0x2B, 0x63, 0x76,
    0x55, 0x56, 0x77, 0x78, 0x79, 0x7A, 0x0E, 0x7B,
    0x7C, 0x4F, 0x7D, 0x4B, 0x47, 0x7E, 0x7F, 0x6F,
    0x52, 0x53, 0x50, 0x4C, 0x4D, 0x48, 0x01, 0x45,
    0x57, 0x4E, 0x51, 0x4A, 0x37, 0x49, 0x46, 0x54,
};

/* Welchen Satz liefert die Tastatur? 1 = Set 1 (oder Controller
 * uebersetzt bereits), 2 = Set 1 muss selbst uebersetzt werden. */
static uint8_t kb_scancode_set = 1;

/* In Set 2 leitet 0xF0 ein Loslassen ein — Merker fuer das
 * naechste Byte. */
static uint8_t kb_release_next = 0;

/* 0xE0-Praefix (erweiterte Taste, z.B. Windows-Taste, Pfeiltasten,
 * Entf) — Merker fuer das naechste Byte. Nur fuer Scancode-Set 1
 * ausgewertet (der Standardfall, siehe kb_scancode_set-Default oben,
 * und auch das, was QEMU liefert). Fuer Set 2 haben erweiterte Tasten
 * andere Rohcodes als in Set 1 und braeuchten eine eigene kleine
 * Tabelle — bewusst nicht mitgebaut, um diese Ergaenzung klein zu
 * halten. Faellt in dem Fall auf "nichts passiert" zurueck (wie
 * bisher), keine falsche Taste, kein Absturz. */
static uint8_t kb_erweitert_naechste = 0;

#define SCANCODE_LWIN_SET1 0x5B   /* Windows-Taste (links), nach 0xE0 */

/* Bild-Auf/Bild-Ab, nach 0xE0 (Set-1-Rohcodes) — fuer die
 * Shell-Historie (siehe shell.c: shell_event() erwartet die
 * Steuerzeichen 0x0B/0x0C fuer diese beiden Tasten). */
#define SCANCODE_PAGE_UP_SET1   0x49
#define SCANCODE_PAGE_DOWN_SET1 0x51

uint8_t keyboard_get_scancode_set(void) { return kb_scancode_set; }
/* Der Controller uebersetzt ab jetzt nach Set 1 (Config-Bit 0x40 wurde gesetzt, z. B. von mouse_init) - sonst
 * wuerde der Treiber die schon uebersetzten Codes ein zweites Mal umrechnen. */
void keyboard_controller_uebersetzt(void) { kb_scancode_set = 1; }

#define SCANCODE_LSHIFT_DOWN  0x2A
#define SCANCODE_RSHIFT_DOWN  0x36
#define SCANCODE_LSHIFT_UP    0xAA
#define SCANCODE_RSHIFT_UP    0xB6
#define SCANCODE_CAPS_LOCK    0x3A
#define SCANCODE_LCTRL_DOWN   0x1D   /* linke Strg-Taste ohne Praefix;
                                      * rechte Strg-Taste sendet denselben
                                      * Code MIT 0xE0-Praefix davor — siehe
                                      * kb_erweitert_naechste-Block unten */
#define SCANCODE_LCTRL_UP     0x9D

static void kb_buffer_push(char c) {
    uint32_t next = (kb_write_pos + 1) % KB_BUFFER_SIZE;
    if (next != kb_read_pos) {  /* Buffer nicht voll */
        kb_buffer[kb_write_pos] = c;
        kb_mods_buf[kb_write_pos] = (uint8_t)((keyboard_ctrl_gehalten() ? 1 : 0) | (keyboard_shift_gehalten() ? 2 : 0));
        kb_write_pos = next;
    }
}

void keyboard_inject_char(char c) {
    kb_buffer_push(c);
}

/* COM1 Serial-Debug (sichtbar in QEMU -serial stdio) */
static inline void serial_dbg(char c) {
    outb(0x3F8, c);
}

/*
 * Config-Byte sicher auslesen — mit abgeschalteten Interrupts.
 *
 * Ohne cli faengt der Keyboard-Handler die Antwort ab und
 * verarbeitet sie als Scancode. Genau das ist mir bei der ersten
 * Diagnose passiert.
 *
 * Rueckgabe: das Config-Byte, oder 0xEE bei Zeitablauf.
 */
uint8_t keyboard_read_config(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags));

    int t = 100000;
    while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x64, 0x20);

    t = 200000;
    while (!(inb(0x64) & 0x01) && --t > 0);
    uint8_t cfg = (inb(0x64) & 0x01) ? inb(0x60) : 0xEE;

    /* Interrupt-Zustand wiederherstellen */
    if (flags & 0x200) __asm__ volatile("sti");

    return cfg;
}

/*
 * Scannen erneut einschalten (0xF4).
 * Rueckgabe: 1 wenn die Tastatur mit 0xFA bestaetigt.
 */
int keyboard_reenable_scanning(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags));

    /* Puffer leeren */
    int t = 1000;
    while ((inb(0x64) & 0x01) && --t > 0) inb(0x60);

    t = 100000;
    while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x60, 0xF4);

    t = 300000;
    while (!(inb(0x64) & 0x01) && --t > 0);
    uint8_t ack = (inb(0x64) & 0x01) ? inb(0x60) : 0;

    if (flags & 0x200) __asm__ volatile("sti");

    return (ack == 0xFA) ? 1 : 0;
}

/* Wiederholrate/-verzoegerung setzen — PS/2-Standardbefehl 0xF3
 * (Phase 6, Schritt 15). "byte" ist das Rohbyte nach PS/2-Spezifikation:
 *   Bits 0-4: Wiederholrate (0x00 = 30/s schnellster, 0x1F = 2/s langsamster)
 *   Bits 5-6: Verzoegerung bis Wiederholung beginnt
 *             (00=250ms, 01=500ms, 10=750ms, 11=1000ms)
 *   Bit 7: reserviert, muss 0 sein
 * Die konkreten Voreinstellungs-Werte (Kurz/Normal/Lang) waehlt das
 * Tastatur-Applet in programme.c — keyboard.c bleibt bewusst nah an
 * der Hardware-Spezifikation, ohne eigene Namensgebung. */
/* Die PS/2-Hardware kann die aktuelle Wiederholrate nicht zurueck-
 * melden — es gibt dafuer keinen Abfragebefehl. Deshalb hier selbst
 * gemerkt, analog zu Maus-Geschwindigkeit/Haendigkeit in mouse.c.
 * 0x2B ist die uebliche PS/2-Werksvorgabe (~10.9 Zeichen/s, 500ms
 * Verzoegerung). */
static uint8_t aktuelle_wiederholrate = 0x2B;

int keyboard_wiederholrate_setzen(uint8_t byte) {
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags));

    int t = 1000;
    while ((inb(0x64) & 0x01) && --t > 0) inb(0x60);

    /* Befehl 0xF3 */
    t = 100000;
    while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x60, 0xF3);

    t = 300000;
    while (!(inb(0x64) & 0x01) && --t > 0);
    uint8_t ack1 = (inb(0x64) & 0x01) ? inb(0x60) : 0;

    /* Parameter-Byte */
    t = 100000;
    while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x60, byte & 0x7F);

    t = 300000;
    while (!(inb(0x64) & 0x01) && --t > 0);
    uint8_t ack2 = (inb(0x64) & 0x01) ? inb(0x60) : 0;

    if (flags & 0x200) __asm__ volatile("sti");

    /* Die Wahl gilt immer: sie steuert auch die Wiederholung fuer USB-/Bluetooth-Tasten (keyboard_usb_wiederholung_tick).
     * Vorher wurde sie nur bei einer PS/2-Quittung (0xFA) gemerkt - ohne PS/2-Tastatur (oder wenn der Tastatur-Interrupt
     * eines anderen Kerns die Quittung abholte) blieb "Normal" stehen und die Schalter in Systemsteuerung -> Tastatur
     * reagierten scheinbar nicht. Rueckgabe: 1 = auch die PS/2-Tastatur hat den Wert bestaetigt. */
    aktuelle_wiederholrate = byte & 0x7F;
    return (ack1 == 0xFA && ack2 == 0xFA) ? 1 : 0;
}

uint8_t keyboard_wiederholrate_lesen(void) {
    return aktuelle_wiederholrate;
}

/* ── Gemeinsame Tastenschicht ──────────────────────────────────────────────
 * PS/2 (Scancode-Set 1), USB und Bluetooth (HID-Usage, siehe usb_hid.c) liefern beide
 * "Taste gedrueckt/losgelassen" im Set-1-Code (0x100 = erweitert, 0xE0-Praefix) hierher.
 * Aus Taste + Modifiern + gewaehltem Layout (kbd_layouts.c) entsteht EIN Zeichen (Latin-1,
 * 0x80 = Euro) oder ein Steuercode (keyboard.h). Tot-Tasten (z.B. ´ + e = é) werden hier
 * zusammengesetzt. */

static void idx_aufbauen(void) {
    for (int i = 0; i < 0x60; i++) idx_von_scan[i] = -1;
    for (int i = 0; i < KBD_TASTEN; i++) idx_von_scan[kbd_tasten_scan[i]] = (int8_t)i;
    idx_bereit = 1;
}

static char akzent_zeichen(int kind) {
    switch (kind) {
    case KBD_AKZ_AKUT:       return (char)0xB4;
    case KBD_AKZ_GRAVIS:     return '`';
    case KBD_AKZ_ZIRKUMFLEX: return '^';
    case KBD_AKZ_TREMA:      return (char)0xA8;
    case KBD_AKZ_TILDE:      return '~';
    case KBD_AKZ_RING:       return (char)0xB0;
    case KBD_AKZ_CEDILLE:    return (char)0xB8;
    }
    return 0;
}

/* Zeichen ausgeben; echo = auch auf die Konsole (wie bisher bei PS/2-Tasten). */
static void zeichen_senden(char c, int echo) {
    kb_buffer_push(c);
    if (echo) console_putchar(c);
}

/* Normales Zeichen (kein Steuercode) mit Tot-Tasten-Verarbeitung. */
static void zeichen_mit_tot(uint8_t c, int echo) {
    if (tot_akzent) {
        int t = tot_akzent; tot_akzent = 0;
        uint8_t r = (c == ' ') ? 0 : kbd_komponieren(t, c);
        if (r) { zeichen_senden((char)r, echo); return; }
        zeichen_senden(akzent_zeichen(t), echo);          /* keine Verbindung: Akzent selbst, dann das Zeichen */
        if (c == ' ') return;
    }
    zeichen_senden((char)c, echo);
}

static void tot_taste(int kind, int echo) {
    if (tot_akzent) {
        int t = tot_akzent; tot_akzent = 0;
        zeichen_senden(akzent_zeichen(t), echo);
        if (t == kind) return;                              /* zweimal dieselbe Tot-Taste = der Akzent selbst */
    }
    tot_akzent = (uint8_t)kind;
}

/* key: Set-1-Code | 0x100 (erweitert). down: 1 = gedrueckt (oder Wiederholung). quelle: 0 PS/2, 1 USB. */
static int win_kombi = 0;
extern int wm_fokus_linux_anzeige(void);
extern void linux_anzeige_roh(int key, int down, int fokus);
void keyboard_taste(int key, int down, int quelle) {
    linux_anzeige_roh(key, down, wm_fokus_linux_anzeige());
    spiel_taste_merken(key, down);
    if (!idx_bereit) idx_aufbauen();
    int echo = (quelle == 0);
    int ext = (key & 0x100) != 0, code = key & 0xFF;
    uint8_t* m = quelle ? &mods_usb : &mods_ps2;

    /* ── Modifier-Tasten ── */
    uint8_t bit = 0;
    if (!ext && code == 0x1D) bit = 0x01;
    else if (!ext && code == 0x2A) bit = 0x02;
    else if (!ext && code == 0x38) bit = 0x04;
    else if (ext && code == 0x5B) bit = 0x08;
    else if (ext && code == 0x1D) bit = 0x10;
    else if (!ext && code == 0x36) bit = 0x20;
    else if (ext && code == 0x38) bit = 0x40;
    else if (ext && code == 0x5C) bit = 0x80;
    if (bit) {
        uint8_t alt = *m;
        if (down) *m |= bit; else *m &= (uint8_t)~bit;
        if (down && !(alt & bit) && (bit == 0x08 || bit == 0x80)) win_kombi = 0;   /* Windows-Taste neu gedrueckt */
        /* Windows-Taste: Startmenue beim LOSLASSEN, aber nur, wenn zwischendurch keine andere Taste kam (Win+S = Bildschirmfoto) */
        if (!down && (alt & bit) && (bit == 0x08 || bit == 0x80) && !win_kombi && wm_modal_aktiv() < 0) {
            wm_start_menu_toggle();
            wm_mark_dirty();
        }
        return;
    }
    if (!down) return;                                       /* ab hier nur Tastendruecke */
    if (mods_alle() & (0x08 | 0x80)) {                       /* Windows-Taste gehalten */
        win_kombi = 1;
        if (!ext && code == 0x1F) { bildschirmfoto_anfordern(); return; }   /* Win+S */
        if (!ext && code == 0x13) { extern void ausfuehren_anfordern(void); ausfuehren_anfordern(); return; }   /* Win+R: Ausfuehren */
        /* weitere Kuerzel (wintasten.c); Scancodes = Tastenposition, unabhaengig vom Layout */
        int wt = 0;
        if (!ext) switch (code) {
            case 0x12: wt = WT_EXPLORER; break;                                        /* Win+E */
            case 0x21: wt = WT_SUCHEN; break;                                          /* Win+F */
            case 0x2E: wt = WT_CMD; break;                                             /* Win+C */
            case 0x20: wt = WT_DESKTOP; break;                                         /* Win+D */
            case 0x32: wt = (mods_alle() & MOD_UMSCH) ? WT_ZURUECK : WT_MIN; break;    /* Win+M / Win+Shift+M */
            case 0x0F: wt = WT_WECHSEL; break;                                         /* Win+Tab */
            case 0x3B: wt = WT_HILFE; break;                                           /* Win+F1 */
            case 0x26: wt = WT_SPERREN; break;                                         /* Win+L */
        } else if (code == 0x46) wt = WT_SYSTEM;                                       /* Win+Pause */
        if (wt) { wintaste_anfordern(wt); return; }
    }
    if (ext && code == 0x37) { bildschirmfoto_anfordern(); return; }         /* Druck-Taste */
    /* Strg+Alt+Entf (auch Ziffernblock-Entf): Task-Manager, wie unter Windows 95 */
    if (code == 0x53 && (mods_alle() & (0x01 | 0x10)) && (mods_alle() & (0x04 | 0x40))) { wintaste_anfordern(WT_TASKMGR); return; }

    int umsch = (mods_alle() & MOD_UMSCH) != 0;
    int altgr = (mods_alle() & MOD_ALTGR) != 0;

    if (!ext && code == 0x3A) { caps_lock = !caps_lock; led_geaendert = 1; return; }
    if (!ext && code == 0x45) { num_lock = !num_lock; led_geaendert = 1; return; }

    /* ── Steuer- und Sondertasten ── */
    if (ext) {
        switch (code) {
        case 0x49: zeichen_senden((char)0x0B, 0); return;
        case 0x51: zeichen_senden((char)0x0C, 0); return;
        case 0x48: zeichen_senden((char)KEY_CODE_HOCH, 0); return;
        case 0x50: zeichen_senden((char)KEY_CODE_RUNTER, 0); return;
        case 0x4B: zeichen_senden((char)KEY_CODE_LINKS, 0); return;
        case 0x4D: zeichen_senden((char)KEY_CODE_RECHTS, 0); return;
        case 0x47: zeichen_senden((char)KEY_CODE_POS1, 0); return;
        case 0x4F: zeichen_senden((char)KEY_CODE_ENDE, 0); return;
        case 0x52: zeichen_senden((char)KEY_CODE_EINFG, 0); return;
        case 0x53: zeichen_senden((char)KEY_CODE_ENTF, 0); return;
        case 0x35: zeichen_mit_tot('/', echo); return;       /* Ziffernblock / */
        case 0x1C: zeichen_senden('\n', echo); return;       /* Ziffernblock Enter */
        }
        return;                                              /* sonstige erweiterte Tasten: nichts */
    }
    if (code == 0x3B + 0 || (code >= 0x3B && code <= 0x44)) { zeichen_senden((char)(KEY_CODE_F1 + (code - 0x3B)), 0); return; }
    if (code == 0x57) { zeichen_senden((char)(KEY_CODE_F1 + 10), 0); return; }
    if (code == 0x58) { zeichen_senden((char)(KEY_CODE_F1 + 11), 0); return; }

    switch (code) {
    case 0x01: tot_akzent = 0; zeichen_senden(27, echo); return;
    case 0x0E: tot_akzent = 0; zeichen_senden('\b', echo); return;
    case 0x0F: tot_akzent = 0; zeichen_senden('\t', echo); return;
    case 0x1C: tot_akzent = 0; zeichen_senden('\n', echo); return;
    case 0x39: zeichen_mit_tot(' ', echo); return;
    case 0x37: zeichen_mit_tot('*', echo); return;           /* Ziffernblock * */
    case 0x4A: zeichen_mit_tot('-', echo); return;
    case 0x4E: zeichen_mit_tot('+', echo); return;
    }
    /* Ziffernblock: Ziffern bei NumLock (ohne Umschalt), sonst Navigation */
    if (code == 0x47 || code == 0x48 || code == 0x49 || code == 0x4B || code == 0x4C || code == 0x4D ||
        code == 0x4F || code == 0x50 || code == 0x51 || code == 0x52 || code == 0x53) {
        if (num_lock && !umsch) {
            static const char z[] = { 0x47,'7', 0x48,'8', 0x49,'9', 0x4B,'4', 0x4C,'5', 0x4D,'6',
                                      0x4F,'1', 0x50,'2', 0x51,'3', 0x52,'0' };
            for (unsigned i = 0; i < sizeof(z); i += 2)
                if (z[i] == code) { zeichen_mit_tot((uint8_t)z[i + 1], echo); return; }
            if (code == 0x53) zeichen_mit_tot(kbd_layouts[aktuelles_layout].dezimal, echo);
        } else {
            switch (code) {
            case 0x47: zeichen_senden((char)KEY_CODE_POS1, 0); break;
            case 0x48: zeichen_senden((char)KEY_CODE_HOCH, 0); break;
            case 0x49: zeichen_senden((char)0x0B, 0); break;
            case 0x4B: zeichen_senden((char)KEY_CODE_LINKS, 0); break;
            case 0x4D: zeichen_senden((char)KEY_CODE_RECHTS, 0); break;
            case 0x4F: zeichen_senden((char)KEY_CODE_ENDE, 0); break;
            case 0x50: zeichen_senden((char)KEY_CODE_RUNTER, 0); break;
            case 0x51: zeichen_senden((char)0x0C, 0); break;
            case 0x52: zeichen_senden((char)KEY_CODE_EINFG, 0); break;
            case 0x53: zeichen_senden((char)KEY_CODE_ENTF, 0); break;
            }
        }
        return;
    }

    /* ── Buchstaben-, Ziffern- und Zeichentasten nach Layout ── */
    if (code >= 0x60 || idx_von_scan[code] < 0) return;
    const uint16_t* e = kbd_layouts[aktuelles_layout].k[idx_von_scan[code]];
    int ebene;
    if (altgr) ebene = umsch ? 3 : 2;
    else {
        int u = umsch;
        if ((e[0] & KBD_CAPS) && caps_lock) u = !u;
        ebene = u ? 1 : 0;
    }
    uint16_t v = e[ebene];
    if (v & KBD_TOT) { tot_taste(v & 0xFF, echo); return; }
    uint8_t c = (uint8_t)(v & 0xFF);
    if (!c) return;
    zeichen_mit_tot(c, echo);
}

/* 0xE0-/0xE1-Praefix und Set-2-Umrechnung bleiben hier, der Rest steht in keyboard_taste(). */
static uint8_t kb_e1_ueberspringen = 0;

void keyboard_irq_handler(void) {
    uint8_t scancode = inb(0x60);
    ps2_tastatur_da = 1;   /* es kommen Tasten an: da ist eine Tastatur */

    if (kb_e1_ueberspringen) { kb_e1_ueberspringen--; return; }
    if (scancode == 0xE1) {   /* Pause: E1 1D 45 (druecken) E1 9D C5 (loslassen) -- als eine Taste (erweitert 0x46) melden */
        static int pause_zweite_haelfte;
        kb_e1_ueberspringen = 2;
        if (!pause_zweite_haelfte) keyboard_taste(0x146, 1, 0);
        pause_zweite_haelfte = !pause_zweite_haelfte;
        return;
    }

    /* Erweiterte Taste (0xE0-Praefix) — nur fuer Set 1. Muss vor der Set-2-Umrechnung
     * geprueft werden, sonst wuerde 0xE0 (=224, >=128) dort schon verworfen. */
    if (kb_scancode_set == 1 && scancode == 0xE0) {
        kb_erweitert_naechste = 1;
        return;
    }

    /* ── Set 2 auf Set 1 umrechnen ──
     * In Set 2 kommt vor jedem Loslassen ein 0xF0. Wir merken uns das und setzen stattdessen
     * Bit 7 — so wie es Set 1 macht. */
    if (kb_scancode_set == 2) {
        if (scancode == 0xF0) {       /* Loslassen folgt */
            kb_release_next = 1;
            return;
        }
        if (scancode == 0xE0) {       /* Erweiterte Taste */
            return;                    /* vorerst ignorieren */
        }
        if (scancode < 128) {
            scancode = set2_to_set1[scancode];
        } else {
            return;
        }
        if (kb_release_next) {
            scancode |= 0x80;
            kb_release_next = 0;
        }
    }

    int ext = kb_erweitert_naechste;
    kb_erweitert_naechste = 0;
    int code = scancode & 0x7F;
    if (ext && (code == 0x2A || code == 0x36)) return;       /* "falsche" Umschalt-Codes vor/nach Navigationstasten */
    keyboard_taste(code | (ext ? 0x100 : 0), !(scancode & 0x80), 0);
}

void keyboard_init(void) {
    kb_read_pos = 0;
    kb_write_pos = 0;
    mods_ps2 = 0;
    caps_lock = 0;
    tot_akzent = 0;

    /* Serial Hex-Helper */
    #define SH(b) do { \
        const char* _h = "0123456789ABCDEF"; \
        serial_dbg(_h[((b)>>4)&0xF]); serial_dbg(_h[(b)&0xF]); \
    } while(0)

    int timeout;

    /* ── Schritt 1: Port 1 deaktivieren während Konfiguration ── */
    serial_dbg('['); serial_dbg('1'); serial_dbg(']');
    while (inb(0x64) & 0x02);
    outb(0x64, 0xAD);   /* Disable Port 1 */
    while (inb(0x64) & 0x01) inb(0x60);   /* Buffer leeren */

    /* ── Schritt 2: Config Byte setzen ── */
    serial_dbg('['); serial_dbg('2'); serial_dbg(']');
    while (inb(0x64) & 0x02);
    outb(0x64, 0x20);
    timeout = 100000;
    while (!(inb(0x64) & 0x01) && --timeout > 0);
    uint8_t config = (inb(0x64) & 0x01) ? inb(0x60) : 0x00;
    serial_dbg('C'); SH(config);

    config |= 0x01;    /* IRQ1 an */
    config |= 0x02;    /* IRQ12 an */
    config |= 0x40;    /* Translation */
    config &= ~0x10;   /* Keyboard Clock frei */
    config &= ~0x20;   /* Mouse Clock frei */

    while (inb(0x64) & 0x02);
    outb(0x64, 0x60);
    while (inb(0x64) & 0x02);
    outb(0x60, config);

    /* ── Schritt 3: Port 1 wieder aktivieren ── */
    serial_dbg('['); serial_dbg('3'); serial_dbg(']');
    while (inb(0x64) & 0x02);
    outb(0x64, 0xAE);   /* Enable Port 1 */

    /* ── Schritt 4: Keyboard-GERÄT Reset (0xFF) ── */
    serial_dbg('['); serial_dbg('4'); serial_dbg(']');
    while (inb(0x64) & 0x02);
    outb(0x60, 0xFF);

    timeout = 500000;
    while (!(inb(0x64) & 0x01) && --timeout > 0);
    uint8_t ack = (inb(0x64) & 0x01) ? inb(0x60) : 0;
    serial_dbg('A'); SH(ack);   /* Erwartet: FA */

    timeout = 2000000;
    while (!(inb(0x64) & 0x01) && --timeout > 0);
    uint8_t st = (inb(0x64) & 0x01) ? inb(0x60) : 0;
    serial_dbg('S'); SH(st);    /* Erwartet: AA */

    /* ── Schritt 5: Scannen einschalten (0xF4) ── */
    serial_dbg('['); serial_dbg('5'); serial_dbg(']');
    while (inb(0x64) & 0x02);
    outb(0x60, 0xF4);

    timeout = 500000;
    while (!(inb(0x64) & 0x01) && --timeout > 0);
    uint8_t f4ack = (inb(0x64) & 0x01) ? inb(0x60) : 0;
    serial_dbg('F'); SH(f4ack); /* Erwartet: FA */

    /* ── Schritt 5b: Welchen Scancode-Satz liefert die Tastatur? ──
     * 0xF0 mit Parameter 0x00 fragt den aktuellen Satz ab. Ist im
     * Controller die Translation aktiv (Config-Bit 0x40), kommen
     * ohnehin Set-1-Codes an — dann ist die Antwort egal.
     * Andernfalls richten wir uns nach dem, was die Tastatur sagt. */
    serial_dbg('['); serial_dbg('5'); serial_dbg('b'); serial_dbg(']');

    if (config & 0x40) {
        kb_scancode_set = 1;            /* Controller uebersetzt */
        serial_dbg('T');                /* Translation aktiv */
    } else {
        while (inb(0x64) & 0x02);
        outb(0x60, 0xF0);
        timeout = 300000;
        while (!(inb(0x64) & 0x01) && --timeout > 0);
        if (inb(0x64) & 0x01) inb(0x60);       /* ACK */

        while (inb(0x64) & 0x02);
        outb(0x60, 0x00);                       /* 0 = abfragen */
        timeout = 300000;
        while (!(inb(0x64) & 0x01) && --timeout > 0);
        if (inb(0x64) & 0x01) inb(0x60);       /* ACK */

        timeout = 300000;
        while (!(inb(0x64) & 0x01) && --timeout > 0);
        uint8_t set = (inb(0x64) & 0x01) ? inb(0x60) : 0;

        if (set == 2)      kb_scancode_set = 2;
        else if (set == 1) kb_scancode_set = 1;
        else               kb_scancode_set = 2;  /* Set 2 ist Vorgabe */

        SH(set);
    }
    serial_dbg('S'); serial_dbg('0' + kb_scancode_set);

    /* ── Schritt 6: Buffer leeren + IRQ1 frei ── */
    while (inb(0x64) & 0x01) inb(0x60);
    serial_dbg('['); serial_dbg('6'); serial_dbg(']');

    pic_unmask(1);

    serial_dbg('O'); serial_dbg('K'); serial_dbg('\n');
    #undef SH
}

char keyboard_getchar(void) {
    if (kb_read_pos == kb_write_pos) return 0;  /* Buffer leer */

    char c = kb_buffer[kb_read_pos];
    kb_letzte_mods = kb_mods_buf[kb_read_pos];
    kb_read_pos = (kb_read_pos + 1) % KB_BUFFER_SIZE;
    return c;
}

int keyboard_ctrl_gehalten(void) {
    return (mods_alle() & MOD_STRG) != 0;
}

int keyboard_shift_gehalten(void) {
    return (mods_alle() & MOD_UMSCH) != 0;
}

char keyboard_wait_char(void) {
    while (kb_read_pos == kb_write_pos) {
        __asm__ volatile("hlt");
    }
    return keyboard_getchar();
}

/*
 * ═══════════════════════════════════════════════════════════
 * Vollstaendige Neuinitialisierung nach OVMF-Vorbild
 * ═══════════════════════════════════════════════════════════
 *
 * keyboard_init() ueberspringt die Selbsttests des Controllers.
 * OVMF fuehrt sie aus — und 0xAA setzt den Controller intern
 * zurueck. Wenn er in einem seltsamen Zustand haengt, ist das
 * der Weg heraus.
 *
 * Jeder Schritt wird auf COM1 gemeldet, damit man sieht, wo es
 * klemmt. Rueckgabe: 1 wenn alles bestaetigt wurde.
 */
int keyboard_full_reinit(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags));

    const char* hex = "0123456789ABCDEF";
    int alles_ok = 1;
    int t;

    #define WARTE_SCHREIB()  do { t = 200000; \
        while ((inb(0x64) & 0x02) && --t > 0); } while(0)

    #define LIES(var) do { t = 400000; \
        while (!(inb(0x64) & 0x01) && --t > 0); \
        (var) = (inb(0x64) & 0x01) ? inb(0x60) : 0xEE; \
        serial_dbg(hex[((var) >> 4) & 0xF]); \
        serial_dbg(hex[(var) & 0xF]); \
        serial_dbg(' '); } while(0)

    serial_dbg('\n');
    serial_dbg('R'); serial_dbg('E'); serial_dbg('I'); serial_dbg(':');
    serial_dbg(' ');

    uint8_t r;

    /* 1. Beide Ports abschalten */
    WARTE_SCHREIB(); outb(0x64, 0xAD);
    WARTE_SCHREIB(); outb(0x64, 0xA7);

    /* 2. Puffer leeren */
    t = 100;
    while ((inb(0x64) & 0x01) && --t > 0) inb(0x60);

    /* 3. Controller-Selbsttest — erwartet 0x55 */
    serial_dbg('a'); serial_dbg('a'); serial_dbg('=');
    WARTE_SCHREIB(); outb(0x64, 0xAA);
    LIES(r);
    if (r != 0x55) alles_ok = 0;

    /* 0xAA setzt den Controller zurueck — Config neu schreiben */

    /* 4. Port-1-Test — erwartet 0x00 */
    serial_dbg('a'); serial_dbg('b'); serial_dbg('=');
    WARTE_SCHREIB(); outb(0x64, 0xAB);
    LIES(r);
    if (r != 0x00) alles_ok = 0;

    /* 5. Port 1 einschalten */
    WARTE_SCHREIB(); outb(0x64, 0xAE);

    /* 6. Config setzen: IRQ1 an, Translation an, Takte frei */
    WARTE_SCHREIB(); outb(0x64, 0x20);
    uint8_t cfg;
    serial_dbg('c'); serial_dbg('=');
    LIES(cfg);

    cfg |= 0x01;      /* IRQ1 */
    cfg |= 0x02;      /* IRQ12 (Maus) */
    cfg |= 0x40;      /* Translation */
    cfg &= ~0x10;     /* Tastatur-Takt frei */
    cfg &= ~0x20;     /* Maus-Takt frei — 0xAA setzt das Bit! */

    WARTE_SCHREIB(); outb(0x64, 0x60);
    WARTE_SCHREIB(); outb(0x60, cfg);

    serial_dbg('>'); 
    serial_dbg(hex[(cfg >> 4) & 0xF]);
    serial_dbg(hex[cfg & 0xF]);
    serial_dbg(' ');

    /* 7. Geraet zuruecksetzen */
    serial_dbg('f'); serial_dbg('f'); serial_dbg('=');
    WARTE_SCHREIB(); outb(0x60, 0xFF);
    LIES(r);                       /* ACK  = FA */
    if (r != 0xFA) alles_ok = 0;
    LIES(r);                       /* Test = AA */
    if (r != 0xAA) alles_ok = 0;

    /* 8. Scannen einschalten */
    serial_dbg('f'); serial_dbg('4'); serial_dbg('=');
    WARTE_SCHREIB(); outb(0x60, 0xF4);
    LIES(r);
    if (r != 0xFA) alles_ok = 0;

    /* 9. Puffer leeren */
    t = 100;
    while ((inb(0x64) & 0x01) && --t > 0) inb(0x60);

    serial_dbg(alles_ok ? '+' : '-');
    serial_dbg('\n');

    #undef WARTE_SCHREIB
    #undef LIES

    if (flags & 0x200) __asm__ volatile("sti");
    return alles_ok;
}


/*
 * ═══════════════════════════════════════════════════════════
 * Sanfte Initialisierung — den Zustand der Firmware erben
 * ═══════════════════════════════════════════════════════════
 *
 * Der Gedanke dahinter:
 *
 * UEFI hatte die Tastatur zum Laufen. In der EFI-Shell kann man
 * tippen. Wenn danach in unserem Kernel keine Scancodes mehr
 * ankommen, obwohl Controller, PIC und Geraet alle korrekt
 * antworten, liegt der Verdacht nahe, dass unsere eigene
 * Initialisierung den funktionierenden Zustand zerstoert.
 *
 * Diese Variante fasst deshalb so wenig wie moeglich an:
 * Sie setzt NUR das IRQ1-Bit im Config-Byte und gibt IRQ1 am
 * PIC frei. Kein 0xAD, kein Geraete-Reset, kein 0xF4 — nichts,
 * was den Zustand veraendern koennte.
 *
 * Rueckgabe: das Config-Byte danach.
 */
uint8_t keyboard_init_sanft(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags));

    const char* hex = "0123456789ABCDEF";
    int t;

    serial_dbg('\n');
    serial_dbg('S'); serial_dbg('A'); serial_dbg('N'); serial_dbg('F');
    serial_dbg('T'); serial_dbg(':'); serial_dbg(' ');

    /* Config lesen — so wie UEFI es hinterlassen hat */
    t = 100000;
    while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x64, 0x20);

    t = 300000;
    while (!(inb(0x64) & 0x01) && --t > 0);
    uint8_t cfg = (inb(0x64) & 0x01) ? inb(0x60) : 0xEE;

    serial_dbg(hex[(cfg >> 4) & 0xF]);
    serial_dbg(hex[cfg & 0xF]);
    serial_dbg('>');

    if (cfg != 0xEE) {
        /* NUR das IRQ1-Bit setzen. Alles andere bleibt so,
         * wie die Firmware es eingestellt hat. */
        uint8_t neu = cfg | 0x01;

        if (neu != cfg) {
            t = 100000;
            while ((inb(0x64) & 0x02) && --t > 0);
            outb(0x64, 0x60);
            t = 100000;
            while ((inb(0x64) & 0x02) && --t > 0);
            outb(0x60, neu);
        }

        cfg = neu;
        serial_dbg(hex[(cfg >> 4) & 0xF]);
        serial_dbg(hex[cfg & 0xF]);

        /* Translation-Zustand uebernehmen, nicht erzwingen */
        kb_scancode_set = (cfg & 0x40) ? 1 : 2;
        serial_dbg(' ');
        serial_dbg('S');
        serial_dbg((char)('0' + kb_scancode_set));
    }

    serial_dbg('\n');

    if (flags & 0x200) __asm__ volatile("sti");

    pic_unmask(1);
    return cfg;
}

/* USB/Bluetooth: Modifier-Byte (HID-Format) uebernehmen; Aenderungen wirken wie Tastendruecke/-loslassen. */
void keyboard_usb_modifier_byte(uint8_t neu) {
    static const uint16_t keys[8] = { 0x1D, 0x2A, 0x38, 0x15B, 0x11D, 0x36, 0x138, 0x15C };
    uint8_t alt = mods_usb;
    for (int b = 0; b < 8; b++) {
        uint8_t m = (uint8_t)(1u << b);
        if ((alt ^ neu) & m) keyboard_taste(keys[b], (neu & m) != 0, 1);
    }
}

/* Selbstwiederholung fuer USB/Bluetooth-Tasten (PS/2-Tastaturen wiederholen selbst). */
static int rep_key = 0;
static uint64_t rep_naechste = 0;
/* Verzoegerung und Abstand aus dem PS/2-Wert (Bits 5-6: (n+1) * 250 ms; Bits 0-4: Abstand = (8 + A) * 2^B * 4,17 ms),
 * umgerechnet in Timer-Ticks (100 Hz = 10 ms). So gilt die Einstellung der Systemsteuerung auch fuer USB/Bluetooth. */
static uint64_t rep_verzoegerung_ticks(void) { return (uint64_t)(((aktuelle_wiederholrate >> 5) & 3) + 1) * 25; }
static uint64_t rep_abstand_ticks(void) {
    uint32_t a = aktuelle_wiederholrate & 7, b = (aktuelle_wiederholrate >> 3) & 3;
    uint32_t ms = (8 + a) * (1u << b) * 417 / 100;
    uint32_t t = (ms + 5) / 10; return t ? t : 1;
}
void keyboard_usb_taste(int key, int down) {
    if (down) { keyboard_taste(key, 1, 1); rep_key = key; rep_naechste = timer_get_ticks() + rep_verzoegerung_ticks(); }
    else { spiel_taste_merken(key, 0); if (key == rep_key) rep_key = 0; }
}
void keyboard_usb_wiederholung_tick(void) {
    if (!rep_key) return;
    uint64_t jetzt = timer_get_ticks();
    if (jetzt >= rep_naechste) { keyboard_taste(rep_key, 1, 1); rep_naechste = jetzt + rep_abstand_ticks(); }
}
void keyboard_usb_alle_losgelassen(void) { rep_key = 0; mods_usb = 0; spiel_tasten_vergessen(); }

/* ── Layout ── */
uint16_t keyboard_taste_beschriftung(int idx, int umsch, int altgr) {
    if (idx < 0 || idx >= KBD_TASTEN) return 0;
    const uint16_t* e = kbd_layouts[aktuelles_layout].k[idx];
    int ebene;
    if (altgr) ebene = umsch ? 3 : 2;
    else {
        int u = umsch;
        if ((e[0] & KBD_CAPS) && caps_lock) u = !u;
        ebene = u ? 1 : 0;
    }
    return e[ebene];
}

/* ── Ist eine Tastatur da? ──
 * PS/2: kann nicht aus dem Controller allein abgelesen werden (der 8042 meldet nur sich selbst). Beim Start schicken wir
 * dem Port 0xEE (Echo): eine Tastatur antwortet mit 0xEE. Zusaetzlich zaehlt jeder PS/2-Tastendruck als Beweis. */
extern int usb_hid_tastatur_anzahl(void);
extern int bt_hid_tastatur_anzahl(void);

void keyboard_ps2_pruefen(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags));
    if (inb(0x64) != 0xFF) {   /* 0xFF = kein Controller am Bus */
        int t = 1000;
        while ((inb(0x64) & 0x01) && --t > 0) inb(0x60);
        t = 100000;
        while ((inb(0x64) & 0x02) && --t > 0);
        outb(0x60, 0xEE);
        t = 300000;
        while (!(inb(0x64) & 0x01) && --t > 0);
        uint8_t r = (inb(0x64) & 0x01) ? inb(0x60) : 0;
        if (r == 0xEE || r == 0xFA) ps2_tastatur_da = 1;
        serial_dbg('E'); serial_dbg(ps2_tastatur_da ? '1' : '0');
    }
    if (flags & 0x200) __asm__ volatile("sti");
}

int keyboard_ps2_da(void) { return ps2_tastatur_da; }

/* Dez 2026: Geraete-Manager-Eintrag "keyboard" nachziehen, falls die Echo-Probe beim Start nichts fand, spaeter aber
 * doch PS/2-Tasten ankommen (keyboard_irq_handler setzt dann ps2_tastatur_da). Aus der Hauptschleife, nicht im IRQ. */
void keyboard_ps2_eintrag_tick(void) {
    static int gemeldet = 0;
    if (gemeldet || !ps2_tastatur_da) return;
    gemeldet = 1;
    treiber_aktualisieren("keyboard", keyboard_get_scancode_set() == 1 ? "PS/2, Scancode-Satz 1" : "PS/2, Scancode-Satz 2",
                          TR_LAEUFT);
}

int keyboard_physisch_da(void) {
    return ps2_tastatur_da || usb_hid_tastatur_anzahl() > 0 || bt_hid_tastatur_anzahl() > 0;
}

int keyboard_layout_anzahl(void) { return kbd_layout_anzahl; }
const char* keyboard_layout_name(int i) { return (i >= 0 && i < kbd_layout_anzahl) ? kbd_layouts[i].name : ""; }
const char* keyboard_layout_kurz(int i) { return (i >= 0 && i < kbd_layout_anzahl) ? kbd_layouts[i].kurz : ""; }
int keyboard_layout_aktuell(void) { return aktuelles_layout; }
int keyboard_layout_setzen(int i) {
    if (i < 0 || i >= kbd_layout_anzahl) return 0;
    aktuelles_layout = (uint8_t)i; tot_akzent = 0; return 1;
}
int keyboard_layout_suchen(const char* kurz) {
    for (int i = 0; i < kbd_layout_anzahl; i++) {
        const char* a = kbd_layouts[i].kurz; const char* b = kurz; int ok = 1;
        while (*a || *b) { if (*a++ != *b++) { ok = 0; break; } }
        if (ok) return i;
    }
    return -1;
}

/* ── LEDs (Num/Caps) ── */
int keyboard_led_maske(void) { return (caps_lock ? 4 : 0) | (num_lock ? 2 : 0); }
int keyboard_led_neu(void) { int r = led_geaendert; led_geaendert = 0; return r; }
int keyboard_numlock(void) { return num_lock; }
int keyboard_capslock(void) { return caps_lock; }

/* PS/2-LEDs senden (Befehl 0xED + Maske); nur aus der Hauptschleife, nicht aus der Unterbrechung. */
static int ps2_led_ausstehend = 0;
void keyboard_led_ps2_markieren(void) { ps2_led_ausstehend = 1; }
void keyboard_led_ps2_tick(void) {
    if (!ps2_led_ausstehend) return;
    ps2_led_ausstehend = 0;
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags));
    int t = 1000;
    while ((inb(0x64) & 0x01) && --t > 0) inb(0x60);
    t = 100000; while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x60, 0xED);
    t = 300000; while (!(inb(0x64) & 0x01) && --t > 0);
    uint8_t ack = (inb(0x64) & 0x01) ? inb(0x60) : 0;
    if (ack == 0xFA) {
        t = 100000; while ((inb(0x64) & 0x02) && --t > 0);
        outb(0x60, (uint8_t)keyboard_led_maske());
        t = 300000; while (!(inb(0x64) & 0x01) && --t > 0);
        if (inb(0x64) & 0x01) inb(0x60);
    }
    if (flags & 0x200) __asm__ volatile("sti");
}

int keyboard_letzte_mods(void) { return kb_letzte_mods; }
