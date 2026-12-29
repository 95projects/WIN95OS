/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "spieleingabe.h"
#include "mouse.h"
#include "touchpad.h"
#include "keyboard.h"
#include "pic.h"
#include "io.h"
#include "monitore.h"
#include "framebuffer.h"

/*
 * PS/2 Maus — 8042 Controller
 *
 * Port 0x60: Daten lesen/schreiben
 * Port 0x64: Status/Command
 *
 * Status Register Bits:
 *   Bit 0: Output Buffer Full (Daten zum Lesen bereit)
 *   Bit 1: Input Buffer Full (Controller beschäftigt — WARTEN!)
 *   Bit 5: Mouse Output Buffer Full
 */

#define PS2_DATA    0x60
#define PS2_STATUS  0x64
#define PS2_CMD     0x64

static struct mouse_state state;

/* Siehe mouse_init() — echtes ACK (0xFA) auf BEIDE Init-Befehle,
 * nicht nur "der Controller hat geantwortet". Startet bei 0 (nicht
 * bestaetigt), bis mouse_init() einmal gelaufen ist. */
static int mouse_ps2_geraet_bestaetigt = 0;

int mouse_ps2_bestaetigt(void) {
    return mouse_ps2_geraet_bestaetigt;
}
static uint8_t  mouse_cycle = 0;    /* Welches Byte im 3-Byte-Paket */
static uint8_t  mouse_bytes[4];     /* Paket-Buffer */
static uint8_t  mouse_paket_laenge = 3;
static uint8_t  mouse_geraete_id = 0;     /* 0 = 3 Tasten, 3 = Rad, 4 = Rad + Seitentasten */   /* 4 bei IntelliMouse (Mausrad), siehe mouse_init() */
static volatile int wheel_acc = 0;        /* Rasten seit letztem mouse_wheel_take() */

void mouse_wheel_inject(int rasten) {
    wheel_acc += rasten;
}

int mouse_wheel_take(void) {
    int w = wheel_acc;
    wheel_acc = 0;
    return w;
}

/* Einstellungen (Phase 6, Schritt 15) */
static int geschwindigkeit_prozent = 100;   /* 100 = normal */
static int haende_tauschen = 0;             /* 1 = Linkshaender */

void mouse_geschwindigkeit_setzen(int prozent) {
    if (prozent < 10)  prozent = 10;
    if (prozent > 400) prozent = 400;
    geschwindigkeit_prozent = prozent;
}

int mouse_geschwindigkeit_lesen(void) {
    return geschwindigkeit_prozent;
}

void mouse_haende_tauschen_setzen(int aktiv) {
    haende_tauschen = aktiv ? 1 : 0;
}

int mouse_haende_tauschen_lesen(void) {
    return haende_tauschen;
}

/* Gemeinsame Zustands-Aktualisierung fuer BEIDE Eingabewege — die
 * echte PS/2-Maus (mouse_irq_handler) UND eingespeiste Bewegungen
 * (mouse_inject, z.B. serielle Maus). Frueher schrieb
 * mouse_irq_handler direkt in "state", an mouse_inject() vorbei —
 * Geschwindigkeit/Haendigkeit haetten dort sonst nur die serielle
 * Maus erreicht, nie die tatsaechlich benutzte PS/2-Maus. */
/* UI-Skalierung (framebuffer.c): Mausbewegungen kommen in physischen Bildschirmpunkten, die Zeigerposition ist logisch.
 * Bei 200 % ergeben 2 Mauspunkte einen logischen Punkt -- der Zeiger legt pro Mausweg dieselbe sichtbare Strecke zurueck wie
 * bei 100 %. Der Rest wird mitgefuehrt, damit langsame Bewegungen nicht verloren gehen. */
static int32_t skal_rest_x = 0, skal_rest_y = 0;
static int dx_ist_logisch = 0;   /* mouse_position_inject(): Position schon logisch */
static int32_t skal_delta(int32_t d, int32_t* rest) {
    int32_t p = (int32_t)fb_skalierung_lesen();
    if (p == 100) return d;
    int32_t summe = d * 100 + *rest;
    int32_t ergebnis = summe / p;
    *rest = summe - ergebnis * p;
    return ergebnis;
}

/* Touchscreen: ein Finger liegt gerade auf (von hid_report_parser.c gesetzt). Die Bildschirmtastatur nutzt das fuer die
 * Tastenwiederholung beim Halten -- ein Tippen kommt als Mausklick erst beim Loslassen an. */
static int touch_unten = 0;
void mouse_touch_unten_setzen(int unten) { touch_unten = unten ? 1 : 0; }
int  mouse_touch_unten(void) { return touch_unten; }
void mouse_position_lesen(int32_t* x, int32_t* y) { if (x) *x = state.x; if (y) *y = state.y; }

void mouse_skalierung_geaendert(uint32_t alt_w, uint32_t alt_h) {
    if (alt_w && alt_h) {
        state.x = (int32_t)((uint64_t)state.x * fb_get_width() / alt_w);
        state.y = (int32_t)((uint64_t)state.y * fb_get_height() / alt_h);
    }
    skal_rest_x = skal_rest_y = 0;
    if (state.x >= (int32_t)fb_get_width())  state.x = (int32_t)fb_get_width() - 1;
    if (state.y >= (int32_t)fb_get_height()) state.y = (int32_t)fb_get_height() - 1;
    state.updated = 1;
}

static void mouse_state_aktualisieren(int32_t dx, int32_t dy, uint8_t buttons) {
    uint8_t echte_buttons = buttons & 0x1F;

    if (haende_tauschen) {
        uint8_t links  = echte_buttons & MOUSE_LEFT;
        uint8_t rechts = echte_buttons & MOUSE_RIGHT;
        echte_buttons = (uint8_t)((echte_buttons & ~(MOUSE_LEFT | MOUSE_RIGHT))
                        | (links  ? MOUSE_RIGHT : 0)
                        | (rechts ? MOUSE_LEFT  : 0));
    }

    dx = (dx * geschwindigkeit_prozent) / 100;
    dy = (dy * geschwindigkeit_prozent) / 100;
    if (!dx_ist_logisch) { dx = skal_delta(dx, &skal_rest_x); dy = skal_delta(dy, &skal_rest_y); }

    state.prev_buttons = state.buttons;
    state.buttons = echte_buttons;

    state.dx = dx;
    state.dy = dy;
    if (!dx_ist_logisch && spiel_maus_gefangen()) spiel_maus_bewegung(dx, dy);   /* Spiel: Zeiger bleibt stehen */
    else { state.x += dx; state.y += dy; }

    if (fb_mehrere_bildschirme()) {
        /* erweiterter Desktop: der Zeiger bleibt auf den Flaechen der Bildschirme (Luecken bei verschieden grossen Bildschirmen
         * werden zum naechstgelegenen Bildschirm hin ueberbrueckt) */
        monitor_punkt_klammern(&state.x, &state.y);
    } else {
        if (state.x < 0) state.x = 0;
        if (state.y < 0) state.y = 0;
        if (state.x >= (int32_t)fb_get_width())  state.x = fb_get_width() - 1;
        if (state.y >= (int32_t)fb_get_height()) state.y = fb_get_height() - 1;
    }

    state.updated = 1;
}

/* Warten bis der Input-Buffer frei ist (Controller bereit) */
static void mouse_wait_write(void) {
    int timeout = 100000;
    while ((inb(PS2_STATUS) & 0x02) && timeout > 0) timeout--;
}

/* Warten bis der Output-Buffer Daten hat */
static void mouse_wait_read(void) {
    int timeout = 100000;
    while (!(inb(PS2_STATUS) & 0x01) && timeout > 0) timeout--;
}

/* Byte an die Maus senden (über den Controller) */
/*
 * Ein Byte an das Maus-Geraet schicken.
 *
 * 0xD4 sagt dem Controller "das naechste Byte geht an den
 * Maus-Port". Laeuft das Warten davor in einen Zeitablauf und
 * 0xD4 wird nicht angenommen, landet das Datenbyte bei der
 * TASTATUR — und 0xF6 heisst dort "Set Default", was das Scannen
 * abschaltet. Deshalb wird bei Zeitablauf gar nichts gesendet.
 *
 * Rueckgabe: 1 = gesendet, 0 = Controller nicht bereit.
 */
int mouse_write(uint8_t data) {
    int timeout = 100000;
    while ((inb(PS2_STATUS) & 0x02) && --timeout > 0);
    if (timeout <= 0) return 0;

    outb(PS2_CMD, 0xD4);

    timeout = 100000;
    while ((inb(PS2_STATUS) & 0x02) && --timeout > 0);
    if (timeout <= 0) return 0;

    outb(PS2_DATA, data);
    return 1;
}

/* Antwort von der Maus lesen */
uint8_t mouse_read(void) {
    mouse_wait_read();
    return inb(PS2_DATA);
}

void mouse_init(void) {
    /* Zustand initialisieren */
    state.x = fb_get_width() / 2;    /* Mitte des Bildschirms */
    state.y = fb_get_height() / 2;
    state.dx = 0;
    state.dy = 0;
    state.buttons = 0;
    state.prev_buttons = 0;
    state.updated = 0;
    mouse_cycle = 0;

    /* 8042 Controller konfigurieren */

    /* Auxiliary Device (Maus) aktivieren */
    mouse_wait_write();
    outb(PS2_CMD, 0xA8);      /* Enable Auxiliary Device */

    /* Controller Configuration Byte lesen */
    mouse_wait_write();
    outb(PS2_CMD, 0x20);      /* Read Command Byte */
    uint8_t config = mouse_read();

    /* BEIDE IRQs aktivieren und Clocks freigeben */
    config |= 0x01;           /* Enable IRQ1 (Keyboard) — NICHT löschen! */
    config |= 0x02;           /* Enable IRQ12 (Mouse) */
    config &= ~0x10;          /* Enable Keyboard Clock */
    config &= ~0x20;          /* Enable Auxiliary Clock */
    config |= 0x40;           /* Enable Translation */

    mouse_wait_write();
    outb(PS2_CMD, 0x60);      /* Write Command Byte */
    mouse_wait_write();
    outb(PS2_DATA, config);
    keyboard_controller_uebersetzt();   /* Translation ist jetzt an */

    /* Maus: Defaults setzen */
    mouse_write(0xF6);        /* Set Defaults */
    uint8_t ack1 = mouse_read();              /* ACK (0xFA) */

    /* Synaptics-Touchpad-Erkennung — MUSS vor "Enable Data
     * Reporting" unten versucht werden (siehe touchpad.h): die
     * Identify-/Moduswechsel-Sequenz braucht ein noch nicht
     * streamendes Geraet, sonst kaemen unerwartete Bewegungsbytes
     * zwischen die Anfrage-/Antwort-Bytes. Auf einer gewoehnlichen
     * PS/2-Maus (kein Touchpad) schlaegt die Erkennung einfach fehl
     * und alles laeuft weiter wie bisher. */
    touchpad_erkennen_und_einrichten();

    /* Mausrad (Microsoft-IntelliMouse-Erweiterung): die "magische"
     * Abtastraten-Folge 200, 100, 80 schaltet eine Maus mit Rad auf
     * Geraete-ID 3 um, dann kommen 4-Byte-Pakete (4. Byte = Rad).
     * Mit Rad antwortet sie auf "Get Device ID" mit 3, ohne Rad weiter
     * mit 0 -> bleibt beim 3-Byte-Format, nichts aendert sich. Nur wenn
     * das Geraet vorher schon ACK gab (sonst keine Maus da -> sinnlose
     * Wartezeiten) und kein Touchpad erkannt wurde (eigenes Protokoll). */
    mouse_paket_laenge = 3;
    if (ack1 == 0xFA && !touchpad_aktiv()) {
        static const uint8_t raten[3] = { 200, 100, 80 };
        int ok = 1;
        for (int i = 0; i < 3 && ok; i++) {
            ok = mouse_write(0xF3) && mouse_read() == 0xFA;
            if (ok) ok = mouse_write(raten[i]) && mouse_read() == 0xFA;
        }
        if (ok && mouse_write(0xF2) && mouse_read() == 0xFA) {
            uint8_t id = mouse_read();
            if (id == 3 || id == 4) { mouse_paket_laenge = 4; mouse_geraete_id = id; }
        }
        /* Seitentasten (Microsoft IntelliMouse Explorer): zweite magische Folge
         * 200, 200, 80 -> Geraete-ID 4. Ohne Seitentasten bleibt es bei ID 3. */
        if (mouse_geraete_id == 3) {
            static const uint8_t raten2[3] = { 200, 200, 80 };
            int ok2 = 1;
            for (int i = 0; i < 3 && ok2; i++) {
                ok2 = mouse_write(0xF3) && mouse_read() == 0xFA;
                if (ok2) ok2 = mouse_write(raten2[i]) && mouse_read() == 0xFA;
            }
            if (ok2 && mouse_write(0xF2) && mouse_read() == 0xFA) {
                uint8_t id2 = mouse_read();
                if (id2 == 4) mouse_geraete_id = 4;
            }
        }
    }

    /* Maus: Daten-Reporting aktivieren */
    mouse_write(0xF4);        /* Enable Data Reporting */
    uint8_t ack2 = mouse_read();              /* ACK */

    /* Hat die Maus WIRKLICH mit 0xFA (ACK) geantwortet, auf BEIDE
     * Befehle? Das ist das einzige echte Anzeichen in dieser
     * Funktion, dass hier tatsaechlich ein Geraet antwortet, statt
     * nur der Controller zu existieren (der antwortet immer, auch
     * ganz ohne angeschlossene Maus) — siehe mouse_ps2_bestaetigt()
     * in mouse.h, genutzt von kernel.c fuer die xHCI-BIOS-Handoff-
     * Abwaegung (Ruecksprache mit dem Nutzer: BIOS-PS/2-Emulation vs.
     * eigener USB-Stack, siehe dortigen Kommentar). */
    mouse_ps2_geraet_bestaetigt = (ack1 == 0xFA && ack2 == 0xFA);

    /* Eventuell übrige Daten aus dem Buffer lesen.
     *
     * WICHTIG: diese Schleife hatte als einzige in der Datei keinen
     * Timeout. Auf Boards ohne physischen PS/2-Anschluss (z. B.
     * ASRock B850 Pro-A) kann das Statusregister dauerhaft "Daten
     * bereit" melden, ohne dass je welche kommen — der Kernel blieb
     * hier fuer immer haengen, noch bevor "PS/2 Mouse" ausgegeben
     * wurde. Mit Timeout: nach spaetestens 100000 Versuchen geht es
     * weiter, auch wenn nie eine echte Maus antwortet. */
    int drain_timeout = 100000;
    while ((inb(PS2_STATUS) & 0x01) && drain_timeout-- > 0) {
        inb(PS2_DATA);
    }

    /* IRQ12 freischalten */
    pic_unmask(12);
}

/* Fertiges Paket (mouse_bytes[0..2]) auswerten. z = Rad in Rasten, positiv = nach unten
 * (PS/2: +1 = zum Nutzer hin gedreht). */
static void mouse_paket_auswerten(int z, uint8_t extra) {
    uint8_t roh_buttons = (mouse_bytes[0] & 0x07) | extra;  /* Bits 0-2: L, R, M */

    /* X-Bewegung (mit Vorzeichen) */
    int32_t dx = (int32_t)mouse_bytes[1];
    if (mouse_bytes[0] & 0x10) dx |= 0xFFFFFF00;  /* Sign-Extend: X ist negativ */

    /* Y-Bewegung (mit Vorzeichen, invertiert: PS/2 Y ist umgekehrt) */
    int32_t dy = (int32_t)mouse_bytes[2];
    if (mouse_bytes[0] & 0x20) dy |= 0xFFFFFF00;  /* Sign-Extend: Y ist negativ */
    dy = -dy;  /* PS/2: Y nach oben = positiv, Bildschirm: Y nach unten = positiv */

    /* Overflow pruefen */
    if (mouse_bytes[0] & 0x40) dy = 0;  /* Y Overflow */
    if (mouse_bytes[0] & 0x80) dx = 0;  /* X Overflow */

    /* Geschwindigkeit/Haendigkeit/Position — gemeinsam mit
     * mouse_inject() (siehe mouse_state_aktualisieren). */
    mouse_state_aktualisieren(dx, dy, roh_buttons);
    if (z) mouse_wheel_inject(z);
}

void mouse_irq_handler(void) {
    uint8_t status = inb(PS2_STATUS);

    /* Kein Byte da? Nichts zu tun. */
    if (!(status & 0x01)) return;

    /* Bit 5 = Byte stammt vom AUX-Port (Maus). Ist es NICHT gesetzt,
     * liegt ein TASTATUR-Byte im Buffer. Das darf der Maus-Handler
     * nicht verschlucken — sonst gehen Tastendruecke verloren. */
    if (!(status & 0x20)) {
        keyboard_irq_handler();   /* Byte an die Tastatur weiterreichen */
        return;
    }

    uint8_t data = inb(PS2_DATA);

    /* Touchpad erkannt? Dann 6-Byte-Absolutpakete statt der
     * gewoehnlichen 3-Byte-Bewegungspakete — komplett eigene
     * Auswertung, siehe touchpad.c. */
    if (touchpad_aktiv()) {
        touchpad_byte_verarbeiten(data);
        return;
    }

    switch (mouse_cycle) {
        case 0:
            /* Byte 0: Flags + Buttons */
            mouse_bytes[0] = data;

            /* Validierung: Bit 3 muss immer 1 sein */
            if (!(data & 0x08)) {
                /* Synchronisation verloren — zurücksetzen */
                mouse_cycle = 0;
                return;
            }
            mouse_cycle = 1;
            break;

        case 1:
            /* Byte 1: X-Delta */
            mouse_bytes[1] = data;
            mouse_cycle = 2;
            break;

        case 2:
            /* Byte 2: Y-Delta */
            mouse_bytes[2] = data;
            if (mouse_paket_laenge == 4) { mouse_cycle = 3; break; }   /* noch das Rad-Byte */
            mouse_cycle = 0;
            mouse_paket_auswerten(0, 0);
            break;

        case 3:
            /* Byte 3 (nur IntelliMouse): Rad. ID 3 = vorzeichenbehaftetes Byte,
             * ID 4 (5 Tasten) = untere 4 Bit mit Vorzeichen — beides deckt
             * ein vorzeichenerweitertes Nibble ab, wenn die oberen Bits
             * (bei ID 3 praktisch immer reine Vorzeichenbits) ignoriert
             * werden; ID 3 liefert bei normaler Nutzung nur -1..+1. */
            mouse_bytes[3] = data;
            mouse_cycle = 0;
            {
                int z; uint8_t extra = 0;
                if (mouse_geraete_id == 4) {
                    z = data & 0x0F; if (z & 0x08) z -= 16;   /* 4-Bit-Rad mit Vorzeichen */
                    if (data & 0x10) extra |= MOUSE_BACK;
                    if (data & 0x20) extra |= MOUSE_FORWARD;
                } else {
                    z = (int8_t)data;
                    if (z > 7 || z < -8) z = (z < 0) ? -1 : 1;   /* Ausreisser: eine Raste */
                }
                mouse_paket_auswerten(z, extra);
            }
            break;
    }
}

void mouse_inject(int32_t dx, int32_t dy, uint8_t buttons) {
    /* Einspeisung fuer andere Maus-Treiber (z.B. seriell). Nutzt
     * dieselbe Zustands-Aktualisierung wie die PS/2-Maus
     * (mouse_state_aktualisieren) — Geschwindigkeit und Haendigkeit
     * gelten damit automatisch fuer beide Eingabewege gleich. */
    mouse_state_aktualisieren(dx, dy, buttons);
}

void mouse_position_inject(int32_t x, int32_t y, uint8_t buttons) {
    int alt_g = geschwindigkeit_prozent;
    geschwindigkeit_prozent = 100;
    uint8_t b = buttons;
    if (haende_tauschen) {   /* mouse_state_aktualisieren() tauscht links/rechts -- hier vorab zurueck tauschen */
        uint8_t l = b & MOUSE_LEFT, r = b & MOUSE_RIGHT;
        b = (uint8_t)((b & ~(MOUSE_LEFT | MOUSE_RIGHT)) | (l ? MOUSE_RIGHT : 0) | (r ? MOUSE_LEFT : 0));
    }
    /* Spiel hat die Maus gefangen: bei Tablett/Touch/VNC zaehlt der Unterschied zur letzten Lage, der Zeiger bleibt */
    static int32_t abs_x, abs_y; static int abs_da;
    int32_t ax = x, ay = y;
    if (spiel_maus_gefangen()) { if (abs_da) spiel_maus_bewegung(x - abs_x, y - abs_y); x = state.x; y = state.y; }
    abs_x = ax; abs_y = ay; abs_da = 1;
    dx_ist_logisch = 1;
    mouse_state_aktualisieren(x - state.x, y - state.y, b);
    dx_ist_logisch = 0;
    geschwindigkeit_prozent = alt_g;
}

/* Zeiger ohne Klick versetzen (Spiel faengt die Maus) */
void mouse_zeiger_setzen(int32_t x, int32_t y) { state.x = x; state.y = y; state.updated = 1; }

struct mouse_state mouse_get_state(void) {
    struct mouse_state s = state;
    state.updated = 0;
    state.dx = 0;
    state.dy = 0;
    return s;
}

int mouse_button_pressed(uint8_t button) {
    return (state.buttons & button) && !(state.prev_buttons & button);
}

int mouse_button_released(uint8_t button) {
    return !(state.buttons & button) && (state.prev_buttons & button);
}

int mouse_button_held(uint8_t button) {
    return (state.buttons & button) != 0;
}
