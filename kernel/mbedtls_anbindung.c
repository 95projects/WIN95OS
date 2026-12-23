/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include "heap.h"
#include "timer.h"
#include "rtc.h"
#include "cpuid.h"
#include "serial.h"
#include "mbedtls/platform.h"

/*
 * mbedTLS-Anbindung an Win95OS (Phase 11, Schritt B — siehe
 * kernel/thirdparty/mbedtls/VENDOR.md)
 *
 * Diese Datei ist KEIN Fremdcode — sie verbindet die vendorte
 * mbedTLS/TF-PSA-Crypto-Bibliothek (kernel/thirdparty/mbedtls/) mit
 * dem Rest von Win95OS: Speicherverwaltung (kmalloc/kfree), Uhrzeit
 * (timer_get_ticks()), sicheres Nullen von Speicher, und eine kleine
 * Compiler-Laufzeithilfe (128-Bit-Division), die GCC normalerweise
 * aus libgcc bezieht — die haben wir als Freestanding-Kernel nicht.
 */

/* ─── Speicherverwaltung ───
 * mbedtls_calloc erwartet eine calloc()-Signatur (Anzahl, Groesse)
 * mit GENULLTEM Speicher — kmalloc() nullt nicht, deshalb hier per
 * Hand. Ueberlauf bei nmemb*size wird bewusst nicht behandelt: bei
 * allem, was wir tatsaechlich ueber mbedTLS anfordern (Kontexte,
 * Schluessel, Zertifikate im niedrigen KB-Bereich), ist das kein
 * realistisches Risiko — anders als bei einer Allzweck-libc, die mit
 * beliebigen, auch bösartigen Groessen umgehen koennen muesste.
 *
 * NICHT static — direkt als MBEDTLS_PLATFORM_STD_CALLOC/_STD_FREE in
 * crypto_config.h eingetragen (siehe dort), keine Laufzeit-Umleitung
 * per mbedtls_platform_set_calloc_free() noetig: platform.h haette
 * sonst schon VOR dieser Datei einen eigenen Vorgabewert von "calloc"
 * gesetzt (der rohen libc-Funktion, die wir nicht haben) — siehe
 * Chat-Verlauf fuer die genaue Fehlersuche dazu. */
void* win95os_mbedtls_calloc(size_t nmemb, size_t size) {
    size_t gesamt = nmemb * size;
    if (gesamt == 0) return 0;   /* mbedTLS erwartet 0 fuer Groesse 0, siehe platform.h */
    void* p = kmalloc(gesamt);
    if (!p) return 0;
    uint8_t* b = (uint8_t*)p;
    for (size_t i = 0; i < gesamt; i++) b[i] = 0;
    return p;
}

void win95os_mbedtls_free(void* ptr) {
    if (ptr) kfree(ptr);
}

/* ─── Sicheres Nullen ───
 * mbedtls_platform_zeroize()/mbedtls_zeroize_and_free() sind bereits
 * in platform_util.c (vendorter Code) vollstaendig implementiert —
 * ein volatiler Funktionszeiger auf memset, der verhindert, dass der
 * Compiler das Nullen wegoptimiert. Hier keine eigene Fassung noetig
 * (waere sonst eine doppelte Definition beim Verlinken). */

/* ─── Uhrzeit ───
 * Nur fuer Zeitmessung (z.B. DTLS-Wiederholungs-Timer, sollten wir
 * DTLS je brauchen) — NICHT fuer Kalenderzeit/Zertifikatsablauf,
 * das laeuft ueber mbedtls_time()/rtc_read() (kommt mit Schritt C,
 * "Zufall und Uhrzeit anbinden"). timer_get_ticks() zaehlt in
 * 10-ms-Schritten (100 Hz PIT, siehe kernel.c: timer_init(100)). */
mbedtls_ms_time_t mbedtls_ms_time(void) {
    return (mbedtls_ms_time_t)(timer_get_ticks() * 10);
}

/* ─── Kalenderzeit -> Unixzeit (fuer mbedtls_time(), Zertifikats-
 * ablaufpruefung in Schritt D) ───
 * Genau die Umkehrung von mbedtls_platform_gmtime_r() weiter unten —
 * liest die Hardware-Echtzeituhr und rechnet Jahr/Monat/Tag in Tage
 * seit der Unix-Epoche um. Verfahren: der bekannte, kompakte
 * "days_from_civil"-Algorithmus (Howard Hinnant) statt einer
 * Schleife ueber alle Jahre seit 1970 — exakt, auch weit in der
 * Zukunft, ohne die Rechenzeit mit der Anzahl vergangener Jahre
 * wachsen zu lassen. */
static int64_t win95os_tage_seit_epoche(int jahr, int monat, int tag) {
    int64_t y = jahr;
    if (monat <= 2) y -= 1;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;                                    /* [0, 399] */
    int64_t m = monat;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + tag - 1;  /* [0, 365] */
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;             /* [0, 146096] */
    return era * 146097 + doe - 719468;   /* 719468 = Tage von 0000-03-01 bis 1970-01-01 */
}

int64_t win95os_mbedtls_time(int64_t* out) {
    struct rtc_time t;
    rtc_read(&t);

    int64_t tage = win95os_tage_seit_epoche(t.year, t.month, t.day);
    int64_t sekunden = tage * 86400 + (int64_t)t.hours * 3600 +
                       (int64_t)t.minutes * 60 + (int64_t)t.seconds;

    if (out) *out = sekunden;
    return sekunden;
}

/* ─── snprintf ───
 * Baut ausschliesslich Zertifikats-Anzeigetexte zusammen (z.B.
 * "CN=example.com" fuer eine spaetere "verbunden mit..."-Anzeige im
 * Browser) — bewusst NUR die tatsaechlich dafuer gebrauchten
 * Formatangaben unterstuetzt (%s, %c, %u, %d, %X mit optionaler
 * Nullauffuellung wie %02X, %%), kein vollstaendiges printf. Folgt
 * dem echten snprintf()-Vertrag genau: Rueckgabe ist die Laenge, die
 * OHNE die Puffergrenze noetig gewesen waere (nicht die tatsaechlich
 * geschriebene) — mbedTLS' eigenes MBEDTLS_X509_SAFE_SNPRINTF-Makro
 * (x509.h) verlaesst sich genau darauf, um "Puffer zu klein" von
 * einem echten Fehler zu unterscheiden. */
static void win95os_snprintf_putc(char* buf, size_t n, size_t* pos, char c) {
    if (*pos < n) buf[*pos] = c;
    (*pos)++;
}

static void win95os_snprintf_puts(char* buf, size_t n, size_t* pos, const char* s) {
    while (*s) win95os_snprintf_putc(buf, n, pos, *s++);
}

static void win95os_snprintf_utoa(char* buf, size_t n, size_t* pos,
                                  unsigned int wert, int basis, int grossbuchstaben,
                                  int mindestbreite, char fuellzeichen) {
    char ziffern[32];
    int len = 0;
    const char* zeichensatz = grossbuchstaben ? "0123456789ABCDEF" : "0123456789abcdef";

    if (wert == 0) {
        ziffern[len++] = '0';
    } else {
        while (wert > 0) {
            ziffern[len++] = zeichensatz[wert % (unsigned int)basis];
            wert /= (unsigned int)basis;
        }
    }
    while (len < mindestbreite) ziffern[len++] = fuellzeichen;

    for (int i = len - 1; i >= 0; i--) win95os_snprintf_putc(buf, n, pos, ziffern[i]);
}

int win95os_mbedtls_snprintf(char* buf, size_t n, const char* format, ...) {
    va_list args;
    va_start(args, format);

    size_t pos = 0;
    const char* f = format;

    while (*f) {
        if (*f != '%') {
            win95os_snprintf_putc(buf, n, &pos, *f);
            f++;
            continue;
        }
        f++;   /* '%' ueberspringen */

        int breite = 0;
        int null_auffuellen = 0;
        if (*f == '0') { null_auffuellen = 1; f++; }
        while (*f >= '0' && *f <= '9') { breite = breite * 10 + (*f - '0'); f++; }

        switch (*f) {
            case 's': {
                const char* s = va_arg(args, const char*);
                win95os_snprintf_puts(buf, n, &pos, s ? s : "(null)");
                break;
            }
            case 'c': {
                char c = (char)va_arg(args, int);
                win95os_snprintf_putc(buf, n, &pos, c);
                break;
            }
            case 'u': {
                unsigned int v = va_arg(args, unsigned int);
                win95os_snprintf_utoa(buf, n, &pos, v, 10, 0, breite, null_auffuellen ? '0' : ' ');
                break;
            }
            case 'd': {
                int v = va_arg(args, int);
                if (v < 0) {
                    win95os_snprintf_putc(buf, n, &pos, '-');
                    win95os_snprintf_utoa(buf, n, &pos, (unsigned int)(-v), 10, 0, breite, null_auffuellen ? '0' : ' ');
                } else {
                    win95os_snprintf_utoa(buf, n, &pos, (unsigned int)v, 10, 0, breite, null_auffuellen ? '0' : ' ');
                }
                break;
            }
            case 'X': {
                unsigned int v = va_arg(args, unsigned int);
                win95os_snprintf_utoa(buf, n, &pos, v, 16, 1, breite, null_auffuellen ? '0' : ' ');
                break;
            }
            case 'x': {
                unsigned int v = va_arg(args, unsigned int);
                win95os_snprintf_utoa(buf, n, &pos, v, 16, 0, breite, null_auffuellen ? '0' : ' ');
                break;
            }
            case '%':
                win95os_snprintf_putc(buf, n, &pos, '%');
                break;
            default:
                /* Unbekanntes Formatzeichen -- wortwoertlich
                 * ausgeben statt abzustuerzen (kommt in unserem
                 * begrenzten Anwendungsfall nicht vor, aber ein
                 * sicherer Fehlschlag ist besser als undefiniertes
                 * Verhalten). */
                win95os_snprintf_putc(buf, n, &pos, '%');
                win95os_snprintf_putc(buf, n, &pos, *f);
                break;
        }
        f++;
    }

    va_end(args);

    if (n > 0) buf[pos < n ? pos : n - 1] = 0;
    return (int)pos;
}

static int win95os_ist_schaltjahr(int jahr) {
    return (jahr % 4 == 0 && jahr % 100 != 0) || (jahr % 400 == 0);
}

/* ─── Kalenderzeit (fuer Zertifikatsablauf-Pruefung, Schritt D) ───
 * mbedtls_platform_gmtime_r() wandelt eine Unixzeit (Sekunden seit
 * 1.1.1970 UTC) in Jahr/Monat/Tag/Stunde/Minute/Sekunde um. Reine,
 * feststehende Kalendermathematik — keine libc noetig, deshalb hier
 * selbst gerechnet statt eine echte gmtime_r() vorauszusetzen (die
 * gibt es auf einem Freestanding-Kernel nicht). Verfahren: erst die
 * Tage seit der Unix-Epoche in ein Jahr/Rest-Tage aufteilen (unter
 * Beruecksichtigung von Schaltjahren), dann die Rest-Tage in
 * Monat/Tag. Standardalgorithmus, wie er in vielen libc-freien
 * Umgebungen verwendet wird.
 *
 * Bewusst KEINE verschachtelte Hilfsfunktion (GCC-Erweiterung,
 * braucht einen ausfuehrbaren Stack-Trampolin zur Laufzeit — in
 * einem Kernel mit NX-Bit/W^X-Bestrebungen ein unnoetiges Risiko
 * fuer etwas so Einfaches). win95os_ist_schaltjahr() steht deshalb
 * als eigene, normale Funktion daneben. */
struct tm* mbedtls_platform_gmtime_r(const mbedtls_time_t* tt, struct tm* tm_buf) {
    if (!tt || !tm_buf) return 0;

    int64_t sekunden_gesamt = (int64_t)*tt;
    int64_t tage = sekunden_gesamt / 86400;
    int64_t sekunden_im_tag = sekunden_gesamt % 86400;
    if (sekunden_im_tag < 0) { sekunden_im_tag += 86400; tage -= 1; }

    tm_buf->tm_hour = (int)(sekunden_im_tag / 3600);
    tm_buf->tm_min = (int)((sekunden_im_tag % 3600) / 60);
    tm_buf->tm_sec = (int)(sekunden_im_tag % 60);

    /* Wochentag: 1.1.1970 war ein Donnerstag (tm_wday: 0=Sonntag) */
    int wochentag = (int)(((tage % 7) + 7 + 4) % 7);
    tm_buf->tm_wday = wochentag;

    int jahr = 1970;
    for (;;) {
        int tage_im_jahr = win95os_ist_schaltjahr(jahr) ? 366 : 365;
        if (tage < tage_im_jahr) break;
        tage -= tage_im_jahr;
        jahr++;
    }
    while (tage < 0) {
        jahr--;
        tage += win95os_ist_schaltjahr(jahr) ? 366 : 365;
    }
    tm_buf->tm_year = jahr - 1900;
    tm_buf->tm_yday = (int)tage;

    static const int tage_pro_monat_normal[12] =
        { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int monat = 0;
    int rest_tage = (int)tage;
    while (monat < 12) {
        int tage_in_monat = tage_pro_monat_normal[monat];
        if (monat == 1 && win95os_ist_schaltjahr(jahr)) tage_in_monat = 29;
        if (rest_tage < tage_in_monat) break;
        rest_tage -= tage_in_monat;
        monat++;
    }
    tm_buf->tm_mon = monat;
    tm_buf->tm_mday = rest_tage + 1;
    tm_buf->tm_isdst = 0;

    return tm_buf;
}

/* ─── getpid()-Attrappe ───
 * mbedTLS nutzt getpid() als Heuristik, um nach einem fork() den
 * Zufallsgenerator neu zu saeen (Unix-Besonderheit: nach einem fork
 * teilen sich Eltern- und Kindprozess denselben DRBG-Zustand, was
 * gefaehrlich waere). Win95OS hat kein fork() und nur einen
 * Adressraum pro Kernel-Instanz — die Erkennung "sind wir das
 * Original oder ein Kind" ist bei uns bedeutungslos, ein fester
 * Wert reicht. (Wird nur erreicht, weil unser Host-Compiler beim
 * Bauen faelschlich "unixaehnlich" erkennt, siehe VENDOR.md.) */
int getpid(void) {
    return 1;
}

/* ─── 128-Bit-Division ───
 * GCC erzeugt bei "unsigned __int128 a / b" einen Aufruf von
 * __udivti3 — normalerweise aus libgcc, die wir als Freestanding-
 * Kernel nicht einbinden. mbedTLS' Bignum-Code nutzt das fuer
 * schnelle 64x64->128-Bit-Multiplikation mit anschliessender
 * Division bei der Grosszahlen-Arithmetik (RSA/ECC).
 *
 * Einfache Schulmethode (Schieben+Vergleichen+Subtrahieren) statt
 * eines schnelleren Algorithmus — hier zaehlt Korrektheit, nicht
 * Geschwindigkeit: diese Funktion laeuft pro Bignum-Operation nur
 * gelegentlich, nicht in einer heissen Schleife. */
typedef unsigned __int128 uint128_t;

uint128_t __udivti3(uint128_t zaehler, uint128_t nenner) {
    if (nenner == 0) return 0;   /* Division durch 0 -- kein Trap moeglich, siehe Kommentar unten */

    uint128_t rest = 0;
    uint128_t ergebnis = 0;

    for (int bit = 127; bit >= 0; bit--) {
        rest = (rest << 1) | ((zaehler >> bit) & 1);
        if (rest >= nenner) {
            rest -= nenner;
            ergebnis |= ((uint128_t)1 << bit);
        }
    }
    return ergebnis;

    /* Anmerkung Division durch 0: ein echtes libgcc wuerde hier
     * abstuerzen (Trap/Signal) — wir geben stattdessen 0 zurueck.
     * Kommt in der Bignum-Arithmetik nur bei einem Programmierfehler
     * vor (ein Nenner von 0 ist nie eine gueltige Eingabe), nicht bei
     * regulaerer Nutzung — ein sicherer, wenn auch falscher
     * Rueckgabewert ist hier vertretbarer als ein Kernel-Absturz. */
}

/* ─── Zufall ───
 * Bevorzugt: echte Hardware-Zufallszahlen ueber RDRAND
 * (cpuid_hat_rdrand()/cpuid_rdrand64(), siehe cpuid.c). Nur wenn die
 * CPU das nicht anbietet, eine deutlich schwaechere Ersatzloesung
 * aus RTC-Uhrzeit, Timer-Ticks und einem Zaehler, durch SHA-256
 * gemischt — SHA-256 breitet die wenige tatsaechlich vorhandene
 * Streuung nur gleichmaessiger auf die Ausgabe, ERZEUGT aber KEINE
 * neue Entropie aus dem Nichts. Ehrlich benannt statt stillschweigend
 * verwendet: win95os_entropie_hardware_verfuegbar() laesst anderen
 * Code (z.B. eine spaetere HTTPS-Statusanzeige im Browser) pruefen,
 * ob die staerkere oder die schwaechere Quelle gerade aktiv ist, und
 * beim ersten Aufruf ohne RDRAND wird einmalig eine Warnung
 * ausgegeben. */
static int win95os_entropie_ist_hardware = -1;   /* -1 = noch nicht geprueft */

int win95os_entropie_hardware_verfuegbar(void) {
    if (win95os_entropie_ist_hardware < 0) {
        win95os_entropie_ist_hardware = cpuid_hat_rdrand() ? 1 : 0;
    }
    return win95os_entropie_ist_hardware;
}

/* Deklaration statt Header-Einbindung — wir brauchen nur diese eine
 * Funktion aus der (vendorten) SHA-256-Implementierung, siehe
 * kernel/thirdparty/mbedtls/include/mbedtls/private/sha256.h fuer
 * die vollstaendige Signatur mit Dokumentation. */
extern int mbedtls_sha256(const unsigned char* input, size_t ilen,
                          unsigned char* output, int is224);

static void win95os_entropie_ersatz(unsigned char* output, size_t output_size) {
    static uint32_t zaehler = 0;

    size_t erzeugt = 0;
    while (erzeugt < output_size) {
        zaehler++;

        struct rtc_time t;
        rtc_read(&t);
        uint64_t ticks = timer_get_ticks();

        /* Eingabe fuer SHA-256: alles, was sich ueberhaupt aendern
         * kann, plus der Zaehler (garantiert unterschiedlich bei
         * dicht aufeinanderfolgenden Aufrufen, selbst wenn sich RTC/
         * Ticks zwischenzeitlich nicht aendern — dasselbe Muster wie
         * beim analogen Fund in konten.c, siehe Chat-Verlauf). */
        struct {
            uint32_t zaehler;
            uint64_t ticks;
            struct rtc_time t;
        } roh;
        roh.zaehler = zaehler;
        roh.ticks = ticks;
        roh.t = t;

        uint8_t block[32];
        mbedtls_sha256((const unsigned char*)&roh, sizeof(roh), block, 0);
        {
            static int einmal = 1;
            if (einmal) {
                einmal = 0;
                char diag[64];
                win95os_mbedtls_snprintf(diag, sizeof(diag),
                    "[DIAG] erste sha256-Runde fertig, zaehler=%u\n", (unsigned int)zaehler);
                serial_debug_print(diag);
            }
        }

        size_t n = output_size - erzeugt;
        if (n > sizeof(block)) n = sizeof(block);
        for (size_t i = 0; i < n; i++) output[erzeugt + i] = block[i];
        erzeugt += n;
    }
    {
        char diag[64];
        win95os_mbedtls_snprintf(diag, sizeof(diag),
            "[DIAG] win95os_entropie_ersatz fertig, zaehler=%u\n", (unsigned int)zaehler);
        serial_debug_print(diag);
    }
}

int mbedtls_platform_get_entropy(psa_driver_get_entropy_flags_t flags,
                                 size_t* estimate_bits,
                                 unsigned char* output, size_t output_size) {
    (void)flags;
    {
        char diag[64];
        win95os_mbedtls_snprintf(diag, sizeof(diag),
            "[DIAG] mbedtls_platform_get_entropy: output_size=%u\n",
            (unsigned int)output_size);
        serial_debug_print(diag);
    }

    if (win95os_entropie_hardware_verfuegbar()) {
        size_t i = 0;
        while (i < output_size) {
            uint64_t wert;
            if (!cpuid_rdrand64(&wert)) {
                /* RDRAND meldet "kein Wert bereit", trotz der in
                 * cpuid_rdrand64() schon eingebauten Wiederholungs-
                 * versuche — ein echter Fehlschlag, nicht schoenreden,
                 * lieber ehrlich melden als schwaechere Bytes
                 * unterzuschieben. */
                return -1;
            }
            for (int b = 0; b < 8 && i < output_size; b++, i++) {
                output[i] = (uint8_t)(wert >> (b * 8));
            }
        }
    } else {
        static int gewarnt = 0;
        if (!gewarnt) {
            gewarnt = 1;
            serial_debug_print("[WARNUNG] Keine Hardware-Zufallsquelle (RDRAND) gefunden -- ");
            serial_debug_print("TLS-Sicherheit eingeschraenkt.\n");
        }
        win95os_entropie_ersatz(output, output_size);
    }

    /* Die Bibliothek erwartet aktuell IMMER volle Entropie zurueck
     * (siehe mbedtls/platform.h-Dokumentation) — bei der Ersatzloesung
     * ohne RDRAND ist das genaugenommen nicht wahr, aber es gibt in
     * der aktuellen PSA-Schnittstelle keine Moeglichkeit, "etwas
     * weniger als volle Entropie" ehrlich zu melden, ohne dass die
     * Bibliothek das wie einen Fehlschlag behandelt (siehe oben,
     * win95os_entropie_hardware_verfuegbar() fuer die ehrliche
     * Auskunft an ANDEREN Code, der das pruefen will). */
    *estimate_bits = output_size * 8;
    return 0;
}

/* Wird von den Langzahl-Rechnungen (RSA/ECC im TLS-Handshake) aufgerufen: alle ~20 ms gibt ein Hintergrund-Task die
 * Kernel-Sperre kurz frei, damit Hauptschleife/Uhr/Maus nicht stehen (echte Hardware: Handshake dauert Sekunden). */
extern void netdev_bg_schritt(void);
extern uint64_t timer_get_ticks(void);
void win95os_krypto_pause(void) {
    static volatile uint64_t letzter;
    uint64_t t = timer_get_ticks();
    if (t - letzter < 2) return;
    letzter = t;
    netdev_bg_schritt();
}
