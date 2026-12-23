/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "serial.h"
#include "io.h"
#include "console.h"
#include "timer.h"

/*
 * UART 16550 Treiber
 *
 * Register (Offset zur Basisadresse):
 *   0  RBR/THR  Empfangen / Senden      (DLAB=0)
 *   0  DLL      Teiler, niederwertig    (DLAB=1)
 *   1  IER      Interrupt-Freigabe      (DLAB=0)
 *   1  DLM      Teiler, hoeherwertig    (DLAB=1)
 *   2  IIR/FCR  Interrupt-Kennung / FIFO-Steuerung
 *   3  LCR      Leitungssteuerung (Datenbits, DLAB)
 *   4  MCR      Modemsteuerung (DTR, RTS, OUT1, OUT2)
 *   5  LSR      Leitungsstatus (Sendepuffer frei, Byte da)
 *   6  MSR      Modemstatus
 */

#define REG_DATA        0
#define REG_IER         1
#define REG_FCR         2
#define REG_LCR         3
#define REG_MCR         4
#define REG_LSR         5

#define LSR_DATA_READY  0x01   /* Byte empfangen */
#define LSR_THR_EMPTY   0x20   /* Sendepuffer frei */

#define LCR_DLAB        0x80   /* Teiler-Register sichtbar machen */

#define MCR_DTR         0x01
#define MCR_RTS         0x02
#define MCR_OUT1        0x04
#define MCR_OUT2        0x08   /* muss an sein, sonst kein IRQ! */
#define MCR_LOOPBACK    0x10

/* Basistakt des UART: 115200 * Teiler = Baudrate */
#define UART_CLOCK      115200

int serial_init(uint16_t port, uint32_t baud, uint8_t data_bits,
                uint8_t stop_bits, uint8_t parity) {
    if (baud == 0) baud = 115200;

    uint16_t divisor = (uint16_t)(UART_CLOCK / baud);
    if (divisor == 0) divisor = 1;

    /* Interrupts erst mal aus */
    outb(port + REG_IER, 0x00);

    /* Teiler setzen (DLAB an) */
    outb(port + REG_LCR, LCR_DLAB);
    outb(port + REG_DATA, divisor & 0xFF);
    outb(port + REG_IER, (divisor >> 8) & 0xFF);

    /* Leitungsformat setzen (DLAB wieder aus) */
    uint8_t lcr = 0;
    if (data_bits >= 5 && data_bits <= 8) lcr |= (data_bits - 5);
    else                                  lcr |= 0x03;   /* 8 Bit */
    if (stop_bits == 2) lcr |= 0x04;
    if (parity == 1)    lcr |= 0x08;          /* ungerade */
    else if (parity == 2) lcr |= 0x18;        /* gerade */
    outb(port + REG_LCR, lcr);

    /* FIFO an, Schwelle 14 Bytes, Puffer leeren */
    outb(port + REG_FCR, 0xC7);

    /* DTR, RTS und OUT2 an. OUT2 ist wichtig: ohne dieses Bit
     * kommt auf vielen Chipsaetzen kein Interrupt durch. */
    outb(port + REG_MCR, MCR_DTR | MCR_RTS | MCR_OUT2);

    /* ── Selbsttest per Loopback ──
     * Ist ueberhaupt ein UART da? Wir schicken ein Byte im
     * Loopback-Modus im Kreis und schauen, ob es zurueckkommt. */
    outb(port + REG_MCR, MCR_LOOPBACK | MCR_OUT1 | MCR_OUT2
                       | MCR_DTR | MCR_RTS);
    outb(port + REG_DATA, 0xAE);

    int timeout = 100000;
    while (!(inb(port + REG_LSR) & LSR_DATA_READY) && --timeout > 0);

    int ok = 0;
    if (inb(port + REG_LSR) & LSR_DATA_READY) {
        ok = (inb(port + REG_DATA) == 0xAE);
    }

    /* Zurueck in den Normalbetrieb */
    outb(port + REG_MCR, MCR_DTR | MCR_RTS | MCR_OUT2);

    return ok;
}

/* Mitschnitt aller COM1-Ausgaben in einen Speicherpuffer (Startprotokoll,
 * Erweiterter Start). hook wird alle 40 Zeilen gerufen, damit der Kernel
 * den Puffer in eine Datei sichern kann, solange er noch laeuft (bei einem
 * Haenger sonst alles verloren). */
static char* tee_buf = 0;
static uint32_t tee_cap = 0, tee_len = 0;
static void (*tee_hook)(void) = 0;
static int tee_zeilen = 0;

void serial_tee_start(char* buf, uint32_t cap, void (*hook)(void)) {
    tee_len = 0; tee_zeilen = 0; tee_hook = hook; tee_cap = cap; tee_buf = buf;
    if (buf && cap) buf[0] = 0;
}
const char* serial_tee_inhalt(uint32_t* laenge) {
    if (laenge) *laenge = tee_len;
    return tee_buf;
}
static void tee_put(char c) {
    if (!tee_buf || c == '\r') return;
    if (tee_len + 1 < tee_cap) { tee_buf[tee_len++] = c; tee_buf[tee_len] = 0; }
    if (c == '\n' && ++tee_zeilen >= 40) {
        tee_zeilen = 0;
        if (tee_hook) tee_hook();
    }
}

/* Kein UART (typisch: moderne PCs ohne COM-Port): jedes Zeichen wartete bisher bis zu 100000 Port-Lesezugriffe
 * (~0,1 s) auf ein "Sender leer", das nie kommt. Jede Debug-Zeile (Netzwerk, USB ...) fror so die GUI fuer Sekunden ein.
 * Einmal Timeout = Port gilt als tot, danach kein Warten mehr (die Ausgabe selbst ist dann wirkungslos, aber schnell). */
static int com_tot[2] = { 0, 0 };   /* nur COM1 (Index 0) wird je als tot markiert */

/* Mengenbegrenzung fuer den echten COM-Anschluss: ein Zeichen braucht bei 115200 Baud ~87 us auf der Leitung. Seit dem Ringpuffer
 * (serial_putc) wartet niemand mehr darauf; die Grenze (2000 Zeichen je Sekunde) haelt nur die Datenmenge klein. Der Rest wird nur
 * im Startprotokoll (tee) festgehalten. Ausgenommen: Diagnosemodus, virtuelle Maschinen
 * (Entwicklung), und die Zeit vor dem Zeitgeber. */
extern int xhci_diagnose_modus;
static int serial_menge_ok(void) {
    static int hyp = -1;
    if (hyp < 0) { uint32_t a = 1, b, c, d; __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d)); hyp = (c >> 31) & 1; }
    if (hyp || xhci_diagnose_modus) return 1;
    uint64_t t = timer_get_ticks();
    if (!t) return 1;
    static uint64_t fenster; static int n;
    if (t - fenster >= 100) { fenster = t; n = 0; }
    return ++n <= 2000;   /* der Ringpuffer (serial_putc) wartet nie; die Grenze haelt nur die Datenmenge in Grenzen */
}

/* COM1 ohne Warten (Nov 2026): Zeichen kommen in einen Ringpuffer; geschrieben wird nur, wenn der Sendepuffer des UART gerade frei ist
 * (16-Byte-FIFO: "leer" -> bis zu 16 Zeichen nachschieben). Nachgeschoben wird bei jeder Ausgabe und aus der Hauptschleife
 * (serial_nachschieben). So bremst die Ausgabe nie -- auch nicht in Schueben unter der Kernel-Sperre. Laeuft der Puffer voll
 * (mehr Ausgabe, als 115200 Baud wegschaffen), werden neue Zeichen verworfen und gezaehlt; das Startprotokoll (tee) bekommt
 * trotzdem alles. Vor dem Zeitgeber (frueher Start) wird wie bisher gewartet, damit Startmeldungen sicher ankommen. */
#define SRING 65536
static char s_ring[SRING];
static volatile uint32_t s_kopf, s_fuss;       /* schreiben bei kopf, lesen bei fuss */
static volatile int s_sperre;
static uint32_t s_verworfen;
uint32_t serial_verworfen(void) { return s_verworfen; }
static inline uint64_t s_cli(void) { uint64_t f; __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void s_sti(uint64_t f) { if (f & (1ULL << 9)) __asm__ volatile("sti" ::: "memory"); }
static void s_schieben_gesperrt(void) {
    int frei = 0;
    while (s_fuss != s_kopf) {
        if (!frei) { if (!(inb(COM1 + REG_LSR) & LSR_THR_EMPTY)) break; frei = 16; }
        outb(COM1 + REG_DATA, (uint8_t)s_ring[s_fuss % SRING]);
        s_fuss++; frei--;
    }
}
/* Anhalten des Systems: alles noch Gepufferte ausgeben (mit Warten, hoechstens ~1 s). */
void serial_leeren_warten(void) {
    if (com_tot[0]) return;
    for (long t = 0; s_fuss != s_kopf && t < 30000000L; t++) {
        if (inb(COM1 + REG_LSR) & LSR_THR_EMPTY) { outb(COM1 + REG_DATA, (uint8_t)s_ring[s_fuss % SRING]); s_fuss++; }
    }
}

void serial_nachschieben(void) {
    if (s_fuss == s_kopf || com_tot[0]) return;
    uint64_t f = s_cli();
    if (!__sync_lock_test_and_set(&s_sperre, 1)) { s_schieben_gesperrt(); __sync_lock_release(&s_sperre); }
    s_sti(f);
}
static void s_ring_putc(char c) {
    uint64_t f = s_cli();
    while (__sync_lock_test_and_set(&s_sperre, 1)) __asm__ volatile("pause");
    if (s_kopf - s_fuss < SRING) { s_ring[s_kopf % SRING] = c; s_kopf++; } else s_verworfen++;
    s_schieben_gesperrt();
    __sync_lock_release(&s_sperre);
    s_sti(f);
}

void serial_putc(uint16_t port, char c) {
    if (port == COM1) tee_put(c);
    int idx = (port == COM1) ? 0 : 1;
    if (port == COM1 && !serial_menge_ok()) return;
    if (port == COM1 && timer_get_ticks() && !com_tot[0]) { s_ring_putc(c); return; }
    if (!com_tot[idx]) {
        int timeout = 100000;
        while (!(inb(port + REG_LSR) & LSR_THR_EMPTY) && --timeout > 0);
        if (timeout <= 0 && idx == 0) com_tot[0] = 1;
    }
    outb(port + REG_DATA, (uint8_t)c);
}

void serial_print(uint16_t port, const char* s) {
    if (!s) return;
    while (*s) {
        if (*s == '\n') serial_putc(port, '\r');   /* CR ergaenzen */
        serial_putc(port, *s++);
    }
}

void serial_put_hex(uint16_t port, uint64_t value, int digits) {
    const char* hex = "0123456789ABCDEF";
    if (digits < 1)  digits = 1;
    if (digits > 16) digits = 16;
    for (int i = digits - 1; i >= 0; i--) {
        serial_putc(port, hex[(value >> (i * 4)) & 0xF]);
    }
}

int serial_has_data(uint16_t port) {
    return (inb(port + REG_LSR) & LSR_DATA_READY) ? 1 : 0;
}

uint8_t serial_getc(uint16_t port) {
    while (!(inb(port + REG_LSR) & LSR_DATA_READY));
    return inb(port + REG_DATA);
}

int serial_getc_nonblock(uint16_t port) {
    if (!(inb(port + REG_LSR) & LSR_DATA_READY)) return -1;
    return (int)inb(port + REG_DATA);
}

void serial_set_dtr(uint16_t port, int on) {
    uint8_t mcr = inb(port + REG_MCR);
    if (on) mcr |=  MCR_DTR;
    else    mcr &= ~MCR_DTR;
    outb(port + REG_MCR, mcr);
}

void serial_set_rts(uint16_t port, int on) {
    uint8_t mcr = inb(port + REG_MCR);
    if (on) mcr |=  MCR_RTS;
    else    mcr &= ~MCR_RTS;
    outb(port + REG_MCR, mcr);
}

void serial_enable_rx_irq(uint16_t port, int enabled) {
    outb(port + REG_IER, enabled ? 0x01 : 0x00);
}

/* ── Debug-Konsole auf COM1 ─────────────────────────────────── */

int serial_debug_viel = 1;
int serial_com1_terminal = 0;   /* Dez 2026: 1 = das Terminal (terminal.c) hat COM1 offen - Diagnose-Ausgabe schweigt dort */
static int debug_ready = 0;

void serial_debug_init(void) {
    debug_ready = serial_init(COM1, 115200, 8, 1, 0);
    if (debug_ready) {
        serial_print(COM1, "\n=== Win95OS serielle Konsole (COM1) ===\n");
    }
}

/* ── Zeitmarken (nur Startprotokoll / Erweiterter Start) ──────
 * Vor jeder Debug-Zeile steht "[+A ms / B ms]": A = Zeit seit Beginn der
 * vorigen Zeile, B = davon fuer die AUSGABE selbst (seriell + Bildschirm).
 * So sieht man auf einem Foto sofort, ob eine Zeile langsam IST (A gross,
 * B klein = der Controller wartet auf etwas) oder langsam GEZEICHNET wird
 * (B gross = Ausgabeweg). */
static int zm_an = 0;
static uint64_t zm_cyc_ms = 0;          /* TSC-Takte pro Millisekunde (0 = noch nicht geeicht) */
static uint64_t zm_zeile_start = 0;     /* TSC bei Beginn der vorigen Zeile */
static uint64_t zm_ausgabe = 0;         /* TSC-Takte, die die vorige Zeile in der Ausgabe verbrachte */
static int zm_zeilenanfang = 1;
static int zm_in_marke = 0;

static inline uint64_t zm_tsc(void) {
    uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo;
}

void serial_debug_zeitmarken(int an) {
    zm_an = an;
    zm_cyc_ms = 0; zm_zeile_start = 0; zm_ausgabe = 0; zm_zeilenanfang = 1;
}

static void zm_eichen(void) {
    uint64_t t0 = zm_tsc();
    timer_busy_delay_ms(10);
    uint64_t d = zm_tsc() - t0;
    zm_cyc_ms = d / 10;
    if (zm_cyc_ms == 0) zm_cyc_ms = 1;
}

static void zm_zahl(char* d, int* l, uint64_t v) {
    char t[24]; int n = 0;
    if (v == 0) t[n++] = '0';
    while (v && n < 20) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) d[(*l)++] = t[--n];
}

/* Marke vor einer neuen Zeile ausgeben (ihre eigene Ausgabezeit zaehlt zur neuen Zeile). */
static void zm_marke(void) {
    if (!zm_an || !zm_zeilenanfang || zm_in_marke) return;
    zm_in_marke = 1;
    if (!zm_cyc_ms) zm_eichen();
    uint64_t jetzt = zm_tsc();
    char m[64]; int l = 0;
    m[l++] = '['; m[l++] = '+';
    zm_zahl(m, &l, zm_zeile_start ? (jetzt - zm_zeile_start) / zm_cyc_ms : 0);
    m[l++] = ' '; m[l++] = 'm'; m[l++] = 's'; m[l++] = '/';
    zm_zahl(m, &l, zm_ausgabe / zm_cyc_ms);
    m[l++] = ' '; m[l++] = 'm'; m[l++] = 's'; m[l++] = ']'; m[l++] = ' '; m[l] = 0;
    zm_zeile_start = jetzt;
    zm_ausgabe = 0;
    zm_zeilenanfang = 0;
    serial_print(COM1, m);
    if (console_ist_bereit()) console_print(m);
    zm_in_marke = 0;
}

void serial_debug_putc(char c) {
    uint64_t t0 = zm_an ? zm_tsc() : 0;
    if (zm_an) zm_marke();
    /* Auch ohne erfolgreichen Selbsttest senden — in QEMU
     * funktioniert die Ausgabe oft trotzdem. */
    if (!serial_com1_terminal) serial_putc(COM1, c);

    /* Zusaetzlich auf den Bildschirm — auf echter Hardware ohne
     * COM-Port ist das die einzige Moeglichkeit, diese sehr
     * detaillierten Debug-Ausgaben ueberhaupt zu sehen. Nur nach
     * Anzeige-Init sicher (vorher ist fb_* noch nicht aufgesetzt). */
    if (console_ist_bereit()) {
        console_putchar(c);
    }
    if (zm_an) { if (c == '\n') zm_zeilenanfang = 1; zm_ausgabe += zm_tsc() - t0; }
}

void serial_debug_print(const char* s) {
    uint64_t t0 = zm_an ? zm_tsc() : 0;
    if (zm_an && s && *s) zm_marke();
    if (!serial_com1_terminal) serial_print(COM1, s);

    if (console_ist_bereit()) {
        console_print(s);
    }
    if (zm_an && s && *s) {
        const char* e = s; while (*e) e++;
        if (e[-1] == '\n') zm_zeilenanfang = 1;
        zm_ausgabe += zm_tsc() - t0;
    }
}

void serial_debug_put_hex(uint64_t value, int digits) {
    /* serial_put_hex(COM1, ...) haette hier genau dieselbe Buggruppe
     * ausgeloest, die den NVMe-Diagnose-Screenshot unbrauchbar machte:
     * "OPC=" usw. erschienen auf dem Bildschirm (via
     * serial_debug_print()), aber die Hex-ZIFFERN dahinter nie, weil
     * serial_put_hex() nur serial_putc() (reines COM1) aufruft, ohne
     * die Bildschirm-Spiegelung von serial_debug_putc(). Deshalb hier
     * dieselben Ziffern zusaetzlich ueber console_putchar() ausgeben,
     * statt serial_put_hex() selbst zu aendern (andere Aufrufer davon
     * sollen weiter reines COM1 bleiben). */
    const char hex[] = "0123456789ABCDEF";
    if (digits < 1)  digits = 1;
    if (digits > 16) digits = 16;
    for (int i = digits - 1; i >= 0; i--) {
        char c = hex[(value >> (i * 4)) & 0xF];
        serial_putc(COM1, c);
        if (console_ist_bereit()) {
            console_putchar(c);
        }
    }
}
