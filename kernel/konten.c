/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "konten.h"
#include "config.h"
#include "vfs.h"
#include "string.h"
#include "timer.h"
#include "rtc.h"
#include "cpuid.h"

/* ═══════════════════════════════════════════
 * FNV-1a-64
 * ═══════════════════════════════════════════ */

#define FNV_OFFSET_BASIS 0xcbf29ce484222325ULL
#define FNV_PRIME        0x100000001b3ULL

static uint64_t fnv1a(const uint8_t* data, int len, uint64_t start) {
    uint64_t hash = start;
    for (int i = 0; i < len; i++) {
        hash ^= data[i];
        hash *= FNV_PRIME;
    }
    return hash;
}

uint64_t konten_hash_berechnen(uint64_t salt, const char* kennwort) {
    /* Salt zuerst durch den Hash schicken, dann das Kennwort —
     * beides zusammen bestimmt das Ergebnis. Zwei Konten mit
     * demselben Kennwort bekommen dank unterschiedlichem Salt
     * unterschiedliche Hashes. */
    uint64_t h = fnv1a((const uint8_t*)&salt, sizeof(salt), FNV_OFFSET_BASIS);
    if (kennwort) {
        h = fnv1a((const uint8_t*)kennwort, (int)strlen(kennwort), h);
    }
    return h;
}

/* ═══════════════════════════════════════════
 * Zufallszahl fuer Salt
 * ═══════════════════════════════════════════ */

uint64_t konten_zufallszahl(void) {
    uint64_t wert;

    if (cpuid_hat_rdrand() && cpuid_rdrand64(&wert)) {
        return wert;
    }

    /* Fallback ohne RDRAND: RTC-Uhrzeit und Timer-Ticks durch
     * FNV-1a mischen. Kein kryptografischer Zufall — fuer einen
     * Salt, dessen einziger Zweck ist, gleiche Kennwoerter nicht
     * gleich aussehen zu lassen, reicht das (siehe Header).
     *
     * BUG (gefunden beim ersten kontentest-Lauf): RTC-Sekunde und
     * Timer-Tick koennen sich zwischen zwei Aufrufen, die
     * Millisekunden auseinanderliegen (z.B. zwei Konten kurz
     * hintereinander angelegt), gar nicht aendern — dann kam
     * zweimal derselbe "Zufallswert" raus, und zwei gleiche
     * Kennwoerter bekamen denselben Hash statt verschiedener. Der
     * Zaehler unten dreht bei JEDEM Aufruf garantiert weiter, ganz
     * unabhaengig davon ob sich RTC/Tick zwischenzeitlich aendern —
     * genau das gleiche Bug-Muster wie schon beim Framebuffer- und
     * PS/2-Fix: eine Funktion, die "zufaellig" verspricht, aber in
     * einem Randfall (dichte Aufrufe) stillschweigend weniger
     * liefert. */
    static uint64_t zaehler = 0;
    zaehler++;

    struct rtc_time t;
    rtc_read(&t);

    uint64_t roh = timer_get_ticks();
    roh = (roh << 8) ^ t.seconds;
    roh = (roh << 8) ^ t.minutes;
    roh = (roh << 8) ^ t.hours;
    roh = (roh << 8) ^ t.day;
    roh ^= zaehler * FNV_PRIME;

    return fnv1a((const uint8_t*)&roh, sizeof(roh), FNV_OFFSET_BASIS);
}

/* ── PBKDF2-HMAC-SHA256 (RFC 8018) mit der vorhandenen SHA-256-Einzelfunktion ── */
extern int mbedtls_sha256(const unsigned char* input, size_t ilen, unsigned char* output, int is224);

static void hmac_sha256(const uint8_t* key, int klen, const uint8_t* msg, int mlen, uint8_t out[32]) {
    uint8_t k0[64], buf[64 + 64], innen[32];
    for (int i = 0; i < 64; i++) k0[i] = 0;
    if (klen > 64) mbedtls_sha256(key, (size_t)klen, k0, 0);
    else for (int i = 0; i < klen; i++) k0[i] = key[i];
    for (int i = 0; i < 64; i++) buf[i] = k0[i] ^ 0x36;
    for (int i = 0; i < mlen; i++) buf[64 + i] = msg[i];
    mbedtls_sha256(buf, (size_t)(64 + mlen), innen, 0);
    for (int i = 0; i < 64; i++) buf[i] = k0[i] ^ 0x5c;
    for (int i = 0; i < 32; i++) buf[64 + i] = innen[i];
    mbedtls_sha256(buf, 96, out, 0);
}

/* Ein Block (32 Byte) von PBKDF2: T1 = U1 ^ U2 ^ ... ^ Un. Salt-Nachricht <= 16+4 Byte. */
static void pbkdf2_block(const uint8_t* pw, int pwlen, const uint8_t* salt, int slen, int runden, uint8_t out[32]) {
    uint8_t msg[20], u[32];
    for (int i = 0; i < slen; i++) msg[i] = salt[i];
    msg[slen] = 0; msg[slen + 1] = 0; msg[slen + 2] = 0; msg[slen + 3] = 1;
    hmac_sha256(pw, pwlen, msg, slen + 4, u);
    for (int i = 0; i < 32; i++) out[i] = u[i];
    for (int r = 1; r < runden; r++) {
        hmac_sha256(pw, pwlen, u, 32, u);
        for (int i = 0; i < 32; i++) out[i] ^= u[i];
    }
}

/* Bekannte Antworten: RFC 7914 (P="passwd", S="salt", c=1) und RFC 7677/6070-Stil
 * (P="password", S="salt", c=4096 -> c5e478d5...). Jeweils die ersten 32 Byte. */
int konten_pbkdf2_selbsttest(void) {
    static const uint8_t erw1[32] = {
        0x55,0xac,0x04,0x6e,0x56,0xe3,0x08,0x9f,0xec,0x16,0x91,0xc2,0x25,0x44,0xb6,0x05,
        0xf9,0x41,0x85,0x21,0x6d,0xde,0x04,0x65,0xe6,0x8b,0x9d,0x57,0xc2,0x0d,0xac,0xbc };
    static const uint8_t erw2[32] = {
        0xc5,0xe4,0x78,0xd5,0x92,0x88,0xc8,0x41,0xaa,0x53,0x0d,0xb6,0x84,0x5c,0x4c,0x8d,
        0x96,0x28,0x93,0xa0,0x01,0xce,0x4e,0x11,0xa4,0x96,0x38,0x73,0xaa,0x98,0x13,0x4a };
    uint8_t o[32];
    pbkdf2_block((const uint8_t*)"passwd", 6, (const uint8_t*)"salt", 4, 1, o);
    for (int i = 0; i < 32; i++) if (o[i] != erw1[i]) return 0;
    pbkdf2_block((const uint8_t*)"password", 8, (const uint8_t*)"salt", 4, 4096, o);
    for (int i = 0; i < 32; i++) if (o[i] != erw2[i]) return 0;
    return 1;
}

static void hash2_berechnen(uint64_t salt, uint64_t salt2, const char* kennwort, uint8_t out[32]) {
    uint8_t s[16];
    for (int i = 0; i < 8; i++) { s[i] = (uint8_t)(salt >> (8 * i)); s[8 + i] = (uint8_t)(salt2 >> (8 * i)); }
    pbkdf2_block((const uint8_t*)(kennwort ? kennwort : ""), kennwort ? (int)strlen(kennwort) : 0,
                 s, 16, KONTEN_PBKDF2_RUNDEN, out);
}

int konten_kennwort_pruefen(const struct konto* k, const char* kennwort) {
    if (!k->hat_kennwort) return 1;   /* kein Kennwort gesetzt */
    if (k->version >= 2) {
        uint8_t h[32];
        hash2_berechnen(k->salt, k->salt2, kennwort, h);
        uint8_t diff = 0;                         /* ohne vorzeitigen Abbruch vergleichen */
        for (int i = 0; i < 32; i++) diff |= (uint8_t)(h[i] ^ k->hash2[i]);
        return diff == 0;
    }
    uint64_t h = konten_hash_berechnen(k->salt, kennwort);
    return h == k->hash;
}

static void kennwort_eintragen(struct konto* k, const char* kennwort) {
    if (kennwort && kennwort[0]) {
        k->salt = konten_zufallszahl();
        k->salt2 = konten_zufallszahl();
        hash2_berechnen(k->salt, k->salt2, kennwort, k->hash2);
        k->hash = 0;
        k->version = 2;
        k->hat_kennwort = 1;
    } else {
        k->salt = 0; k->salt2 = 0; k->hash = 0;
        for (int i = 0; i < 32; i++) k->hash2[i] = 0;
        k->version = 2;
        k->hat_kennwort = 0;
    }
}

int konten_name_gueltig(const char* name) {
    if (!name || !name[0]) return 0;
    int n = 0;
    for (; name[n]; n++) {
        char c = name[n];
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|' || (unsigned char)c < 32) return 0;
    }
    if (n >= KONTEN_MAX_NAME) return 0;
    if (name[0] == ' ' || name[n - 1] == ' ' || name[n - 1] == '.') return 0;
    return 1;
}

/* ═══════════════════════════════════════════
 * Kontoart <-> Text
 * ═══════════════════════════════════════════ */

const char* konten_art_text(enum kontoart art) {
    switch (art) {
        case KONTOART_ADMINISTRATOR: return "Administrator";
        case KONTOART_GAST:          return "Gast";
        case KONTOART_BENUTZER:
        default:                     return "Benutzer";
    }
}

enum kontoart konten_art_von_text(const char* text) {
    if (text && strcmp(text, "Administrator") == 0) return KONTOART_ADMINISTRATOR;
    if (text && strcmp(text, "Gast") == 0)           return KONTOART_GAST;
    return KONTOART_BENUTZER;
}

/* ═══════════════════════════════════════════
 * Zahl <-> Text (unsigned, fuer Hash/Salt)
 *
 * config_wert_zahl()/config_setzen_zahl() aus config.h arbeiten
 * vorzeichenbehaftet (int64_t) — fuer Hash/Salt wollen wir aber
 * garantiert die vollen 64 Bit als Bitmuster zurueckbekommen, ohne
 * Sonderfaelle bei sehr grossen Werten nahe INT64_MIN. Deshalb hier
 * eine eigene, kleine unsigned-Dezimal-Umwandlung statt der
 * config.h-Hilfsfunktion.
 * ═══════════════════════════════════════════ */

static void hex_zu_text(const uint8_t* d, int n, char* buf) {
    static const char z[] = "0123456789abcdef";
    for (int i = 0; i < n; i++) { buf[2 * i] = z[d[i] >> 4]; buf[2 * i + 1] = z[d[i] & 15]; }
    buf[2 * n] = 0;
}

static int hex_wert(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int text_zu_hex(const char* s, uint8_t* d, int n) {
    for (int i = 0; i < n; i++) {
        int a = hex_wert(s[2 * i]); if (a < 0) return 0;
        int b = hex_wert(s[2 * i + 1]); if (b < 0) return 0;
        d[i] = (uint8_t)(a * 16 + b);
    }
    return 1;
}

static void u64_zu_text(uint64_t wert, char* buf) {
    if (wert == 0) { buf[0] = '0'; buf[1] = 0; return; }
    char tmp[24];
    int n = 0;
    while (wert > 0) {
        tmp[n++] = '0' + (char)(wert % 10);
        wert /= 10;
    }
    int pos = 0;
    while (n > 0) buf[pos++] = tmp[--n];
    buf[pos] = 0;
}

static uint64_t text_zu_u64(const char* s) {
    uint64_t wert = 0;
    for (int i = 0; s[i] >= '0' && s[i] <= '9'; i++) {
        wert = wert * 10 + (uint64_t)(s[i] - '0');
    }
    return wert;
}

/* ═══════════════════════════════════════════
 * Konten suchen/hinzufuegen
 * ═══════════════════════════════════════════ */

struct konto* konten_finden(struct systemdaten* sys, const char* name) {
    for (int i = 0; i < sys->konten_anzahl; i++) {
        if (strcmp(sys->konten[i].name, name) == 0) {
            return &sys->konten[i];
        }
    }
    return 0;
}

void konten_kennwort_setzen(struct konto* k, const char* kennwort) {
    kennwort_eintragen(k, kennwort);
}

int konten_hinzufuegen(struct systemdaten* sys, const char* name,
                       enum kontoart art, const char* kennwort) {
    if (konten_finden(sys, name)) return -1;
    if (sys->konten_anzahl >= KONTEN_MAX) return -1;

    struct konto* k = &sys->konten[sys->konten_anzahl];

    int i = 0;
    while (name[i] && i < KONTEN_MAX_NAME - 1) { k->name[i] = name[i]; i++; }
    k->name[i] = 0;

    k->art = art;

    k->hinweis[0] = 0;
    kennwort_eintragen(k, kennwort);

    sys->konten_anzahl++;
    return 0;
}

/* ═══════════════════════════════════════════
 * SYSTEM.DAT laden/speichern
 *
 * Kontenliste wird ueber durchnummerierte Schluessel im flachen
 * SCHLUESSEL=WERT-Format abgelegt (config.h kennt selbst keine
 * Listen):
 *
 *   ANMELDUNG_ERFORDERLICH=1
 *   FARBDARSTELLUNG=AUTO
 *   ZEITZONE=UTC+1
 *   KONTEN_ANZAHL=2
 *   KONTO_0_NAME=Quadrat
 *   KONTO_0_ART=Administrator
 *   KONTO_0_HASH=1234567890
 *   KONTO_0_SALT=9876543210
 *   KONTO_0_KENNWORT=1
 *   KONTO_1_NAME=Gast
 *   ...
 * ═══════════════════════════════════════════ */

static void schluessel_bauen(char* buf, int index, const char* feld) {
    /* z.B. "KONTO_3_NAME" — von Hand statt sprintf(), das gibt es
     * in dieser Codebasis nicht (Freestanding-Kernel). */
    const char* p = "KONTO_";
    int pos = 0;
    while (*p) buf[pos++] = *p++;

    char zahl[8];
    int n = 0;
    int idx = index;
    if (idx == 0) { zahl[n++] = '0'; }
    else { char t[8]; int tn = 0; while (idx > 0) { t[tn++] = '0' + (idx % 10); idx /= 10; }
           while (tn > 0) zahl[n++] = t[--tn]; }
    for (int i = 0; i < n; i++) buf[pos++] = zahl[i];

    buf[pos++] = '_';
    while (*feld) buf[pos++] = *feld++;
    buf[pos] = 0;
}

int konten_laden(const char* pfad, struct systemdaten* sys) {
    /* Sinnvolle Vorgaben, falls die Datei nicht existiert (erster
     * Start) — der Aufrufer erkennt am Rueckgabewert -1, dass die
     * Ersteinrichtung laufen muss. */
    sys->anmeldung_erforderlich = 0;
    sys->farbdarstellung[0] = 'A'; sys->farbdarstellung[1] = 'U';
    sys->farbdarstellung[2] = 'T'; sys->farbdarstellung[3] = 'O';
    sys->farbdarstellung[4] = 0;
    sys->zeitzone[0] = 0;
    sys->konten_anzahl = 0;

    /* static statt Stack-lokal — dieselbe Vorsicht wie beim
     * Lesepuffer in config.c: struct config_datei ist mit
     * CONFIG_MAX_ZEILEN=96 gross genug (~21 KB), dass sie besser
     * nicht den Kernel-Stack belastet. */
    static struct config_datei cfg;
    if (config_laden(pfad, &cfg) != 0) {
        return -1;
    }

    sys->anmeldung_erforderlich = (int)config_wert_zahl(&cfg, "ANMELDUNG_ERFORDERLICH", 0);

    const char* fd = config_wert(&cfg, "FARBDARSTELLUNG");
    if (fd) {
        int i = 0;
        while (fd[i] && i < (int)sizeof(sys->farbdarstellung) - 1) {
            sys->farbdarstellung[i] = fd[i]; i++;
        }
        sys->farbdarstellung[i] = 0;
    }

    const char* tz = config_wert(&cfg, "ZEITZONE");
    if (tz) {
        int i = 0;
        while (tz[i] && i < (int)sizeof(sys->zeitzone) - 1) {
            sys->zeitzone[i] = tz[i]; i++;
        }
        sys->zeitzone[i] = 0;
    }

    int anzahl = (int)config_wert_zahl(&cfg, "KONTEN_ANZAHL", 0);
    if (anzahl > KONTEN_MAX) anzahl = KONTEN_MAX;

    for (int i = 0; i < anzahl; i++) {
        struct konto* k = &sys->konten[i];
        char schluessel[24];

        schluessel_bauen(schluessel, i, "NAME");
        const char* name = config_wert(&cfg, schluessel);
        if (!name) continue;   /* kaputter Eintrag — ueberspringen statt abstuerzen */
        int j = 0;
        while (name[j] && j < KONTEN_MAX_NAME - 1) { k->name[j] = name[j]; j++; }
        k->name[j] = 0;

        schluessel_bauen(schluessel, i, "ART");
        k->art = konten_art_von_text(config_wert(&cfg, schluessel));

        schluessel_bauen(schluessel, i, "HASH");
        const char* hash_txt = config_wert(&cfg, schluessel);
        k->hash = hash_txt ? text_zu_u64(hash_txt) : 0;

        schluessel_bauen(schluessel, i, "SALT");
        const char* salt_txt = config_wert(&cfg, schluessel);
        k->salt = salt_txt ? text_zu_u64(salt_txt) : 0;

        schluessel_bauen(schluessel, i, "KENNWORT");
        k->hat_kennwort = (int)config_wert_zahl(&cfg, schluessel, 0);

        /* Version 2 steht gebuendelt in EINEM Schluessel (CONFIG_MAX_ZEILEN ist knapp bemessen):
         * KONTO_i_PW=2:<salt>:<salt2>:<hash2 hex>. Fehlt er, gilt der alte FNV-Hash (HASH/SALT). */
        k->version = 1; k->salt2 = 0;
        for (int bb = 0; bb < 32; bb++) k->hash2[bb] = 0;
        schluessel_bauen(schluessel, i, "PW");
        const char* pw = config_wert(&cfg, schluessel);
        if (pw && pw[0] == '2' && pw[1] == ':') {
            const char* p = pw + 2;
            k->salt = text_zu_u64(p);
            while (*p && *p != ':') p++;
            if (*p == ':') p++;
            k->salt2 = text_zu_u64(p);
            while (*p && *p != ':') p++;
            if (*p == ':') p++;
            k->version = 2;
            /* Kaputter Eintrag: hash2 bleibt 0 -> Kennwort passt nie; als Administrator neu setzen. */
            if (!(strlen(p) >= 64 && text_zu_hex(p, k->hash2, 32))) {
                for (int bb = 0; bb < 32; bb++) k->hash2[bb] = 0;
            }
        }
        k->hinweis[0] = 0;
        schluessel_bauen(schluessel, i, "HINWEIS");
        const char* hw = config_wert(&cfg, schluessel);
        if (hw) { int q = 0; while (hw[q] && q < (int)sizeof(k->hinweis) - 1) { k->hinweis[q] = hw[q]; q++; } k->hinweis[q] = 0; }

        sys->konten_anzahl++;
    }

    return 0;
}

static int art_cache;

int konten_speichern(const char* pfad, const struct systemdaten* sys) {
    art_cache = -1;
    /* C:\WIN95OS sicherstellen — aber nur, wenn der Pfad tatsaechlich
     * dorthin zeigt. Ein Test mit einem anderen Pfad (z.B. direkt
     * im Wurzelverzeichnis fuer eine Testdatei) soll den Ordner
     * nicht als Nebenwirkung anlegen.
     *
     * vfs_mkdir() auf einen bereits vorhandenen Ordner schlaegt fehl
     * (fat32_mkdir legt den Eintrag neu an) — das ist hier in
     * Ordnung, wir werten den Rueckgabewert bewusst nicht aus:
     * existiert der Ordner schon, ist das kein Fehler, sondern der
     * Normalfall ab dem zweiten Speichern. */
    const char* praefix = "C:\\WIN95OS\\";
    int plen = 0;
    while (praefix[plen]) plen++;
    int passt = 1;
    for (int i = 0; i < plen; i++) {
        if (pfad[i] != praefix[i]) { passt = 0; break; }
    }
    if (passt && !vfs_exists("C:\\WIN95OS")) {
        vfs_mkdir("C:\\WIN95OS");
    }

    static struct config_datei cfg;
    cfg.anzahl = 0;

    config_setzen_zahl(&cfg, "ANMELDUNG_ERFORDERLICH", sys->anmeldung_erforderlich);
    config_setzen(&cfg, "FARBDARSTELLUNG", sys->farbdarstellung);
    config_setzen(&cfg, "ZEITZONE", sys->zeitzone);
    config_setzen_zahl(&cfg, "KONTEN_ANZAHL", sys->konten_anzahl);

    for (int i = 0; i < sys->konten_anzahl; i++) {
        const struct konto* k = &sys->konten[i];
        char schluessel[24];
        char zahlbuf[24];

        schluessel_bauen(schluessel, i, "NAME");
        config_setzen(&cfg, schluessel, k->name);

        schluessel_bauen(schluessel, i, "ART");
        config_setzen(&cfg, schluessel, konten_art_text(k->art));

        if (k->version >= 2) {
            char pw[128];
            int pp = 0;
            pw[pp++] = '2'; pw[pp++] = ':';
            u64_zu_text(k->salt, pw + pp); pp += (int)strlen(pw + pp);
            pw[pp++] = ':';
            u64_zu_text(k->salt2, pw + pp); pp += (int)strlen(pw + pp);
            pw[pp++] = ':';
            hex_zu_text(k->hash2, 32, pw + pp);
            schluessel_bauen(schluessel, i, "PW");
            config_setzen(&cfg, schluessel, pw);
        } else {
            schluessel_bauen(schluessel, i, "HASH");
            u64_zu_text(k->hash, zahlbuf);
            config_setzen(&cfg, schluessel, zahlbuf);
            schluessel_bauen(schluessel, i, "SALT");
            u64_zu_text(k->salt, zahlbuf);
            config_setzen(&cfg, schluessel, zahlbuf);
        }

        schluessel_bauen(schluessel, i, "KENNWORT");
        config_setzen_zahl(&cfg, schluessel, k->hat_kennwort);

        if (k->hinweis[0]) {
            schluessel_bauen(schluessel, i, "HINWEIS");
            config_setzen(&cfg, schluessel, k->hinweis);
        }
    }

    return config_speichern(pfad, &cfg);
}

/* ═══════════════════════════════════════════
 * Sitzung
 * ═══════════════════════════════════════════ */

static char aktueller_benutzer[KONTEN_MAX_NAME] = "";
static int art_cache = -1;   /* Kontoart des aktuellen Benutzers, -1 = neu laden */

void konten_anmelden(const char* name) {
    art_cache = -1;
    if (!name) { aktueller_benutzer[0] = 0; return; }
    int i = 0;
    while (name[i] && i < KONTEN_MAX_NAME - 1) {
        aktueller_benutzer[i] = name[i];
        i++;
    }
    aktueller_benutzer[i] = 0;
}

enum kontoart konten_aktuelle_art(void) {
    if (!aktueller_benutzer[0]) return KONTOART_ADMINISTRATOR;
    if (art_cache >= 0) return (enum kontoart)art_cache;
    static struct systemdaten sys;
    enum kontoart a = KONTOART_ADMINISTRATOR;
    if (konten_laden(SYSTEM_DAT_PFAD, &sys) == 0) {
        struct konto* k = konten_finden(&sys, aktueller_benutzer);
        if (k) a = k->art;
    }
    art_cache = (int)a;
    return a;
}

const char* konten_aktueller_benutzer(void) {
    return aktueller_benutzer;
}
