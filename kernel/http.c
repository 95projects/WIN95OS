/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "http.h"
#include "oauth_fang.h"
#include "inflate.h"
#include "brotli.h"
#include "httpcache.h"
#include "heap.h"
#include "task.h"
#include "smp_lock.h"
#include "tcp.h"
#include "tls.h"
#include "h2.h"
#include "h3.h"
#include "dns.h"
#include "ip.h"
#include "string.h"
#include "serial.h"
#include "timer.h"
#include "rtc.h"

#define HTTP_ANTWORT_PUFFER 32768   /* interner Rohpuffer fuer Status+Header+Body, siehe http.h (nicht nebenlaeufig sicher) */
#define HTTP_MAX_HOST 128
#define HTTP_MAX_PFAD 3072          /* echte Seiten haben lange Adressen (Suche, Produktseiten, Weiterleitungen) */
#define HTTP_MAX_URL (HTTP_MAX_PFAD + HTTP_MAX_HOST + 16)
#define HTTP_MAX_LOCATION HTTP_MAX_URL
#define HTTP_TIMEOUT_TICKS 500   /* 5s OHNE neue Daten -> Abbruch (frueher: 5s fuer die ganze Antwort) */
#define HTTP_MAX_REDIRECTS 20   /* wie ein echter Browser (Google-Anmeldung leitet vielfach weiter) */
#define CL_KEIN 0xFFFFFFFFFFFFFFFFull   /* kein Content-Length-Kopf */
#define HTTP_GESAMT_TICKS 3000   /* 30 s absolute Obergrenze (Inaktivitaets-Timeout: HTTP_TIMEOUT_TICKS) */



#define HTTP_ANFRAGE_GROESSE (HTTP_MAX_PFAD + HTTP_MAX_HOST + 700 + 1536 + 2200 + 8400)   /* + Cookie-Kopfzeile (bis 8 KB) */
/* ─── Kontext je Anfrage ───
 * Alles, was eine laufende Anfrage an Zwischenspeicher und Ergebnis braucht, liegt in einem Kontext. Der Standardkontext g_ctx0
 * gehoert allen gewoehnlichen Aufrufern (Seitentask, wget ...): sie laufen wie bisher nacheinander. Eine Hilfs-Task meldet mit
 * http_ctx_anmelden() einen eigenen Kontext an; ihre Anfragen laufen dann unabhaengig von den anderen (Verbindungen kommen aus
 * dem gemeinsamen Pool). Die Task wird ueber task_current_id() zugeordnet, die Quelltexte unten benutzen die Namen
 * g_http_fehler usw. als Kurzschreibweise fuer den Kontext "CX" der laufenden Funktion. */
struct http_ctx {
    int task; volatile int belegt; volatile int* abbruch;
    int fehler; int ua_jetzt; const char* methode_neu; int kopf_roh_len;
    char letzte_url[HTTP_MAX_URL]; char zusatz[1536]; char ua_eigen[200]; char kopf_roh[16384];
    char pfad[HTTP_MAX_PFAD]; char anfrage[HTTP_ANFRAGE_GROESSE]; char location[HTTP_MAX_LOCATION]; char sc[4400];
    char neue_url[HTTP_MAX_URL]; char p2[HTTP_MAX_PFAD];
    uint8_t antwort_puffer[HTTP_ANTWORT_PUFFER]; uint8_t koerper_chunk[16384];
    int (*pruefer)(int status, const char* kopf_roh); int pruefer_task;   /* Download-Pruefer der Seiten-Task (siehe http_pruefer_setzen) */
    int cache_modus;                                                   /* naechster http_get: 0 normal, 1 neu pruefen (Neu laden), 2 am Zwischenspeicher vorbei */
    struct http_strom* strom;                                          /* Koerper an den Aufrufer weiterreichen statt puffern */
};
#define HTTP_CTX_MAX 16
static struct http_ctx g_ctx0 = { .task = -1, .fehler = HTTP_OK };
static struct http_ctx* g_ctx_tab[HTTP_CTX_MAX];
static struct http_ctx* ctx_cur(void) {
    int id = task_current_id();
    for (int i = 0; i < HTTP_CTX_MAX; i++) { struct http_ctx* c = g_ctx_tab[i]; if (c && c->task == id) return c; }
    return &g_ctx0;
}
#define g_antwort_puffer (CX->antwort_puffer)
#define koerper_chunk    (CX->koerper_chunk)
#define g_http_fehler    (CX->fehler)
#define g_letzte_url     (CX->letzte_url)
#define g_zusatz         (CX->zusatz)
#define g_ua_eigen       (CX->ua_eigen)
#define g_methode_neu    (CX->methode_neu)
#define g_kopf_roh       (CX->kopf_roh)
#define g_kopf_roh_len   (CX->kopf_roh_len)
#define g_ua_jetzt       (CX->ua_jetzt)
#define g_http_belegt    (CX->belegt)
#define DEFCX struct http_ctx* const CX = ctx_cur()

int http_ctx_anmelden(volatile int* abbruch_flag) {
    struct http_ctx* c = (struct http_ctx*)kmalloc(sizeof *c);
    if (!c) return -1;
    memset(c, 0, sizeof *c);
    c->task = task_current_id(); c->abbruch = abbruch_flag; c->fehler = HTTP_OK;
    for (int i = 0; i < HTTP_CTX_MAX; i++) if (!g_ctx_tab[i]) { g_ctx_tab[i] = c; return 0; }
    kfree(c); return -1;
}
int http_abbruch_aktuell(void) { struct http_ctx* c = ctx_cur(); return c->abbruch && *c->abbruch; }
void http_ctx_abmelden(void) {
    int id = task_current_id();
    for (int i = 0; i < HTTP_CTX_MAX; i++) { struct http_ctx* c = g_ctx_tab[i]; if (c && c->task == id) { g_ctx_tab[i] = 0; kfree(c); return; } }
}
int http_abbruch_aktuell(void);
static int ctx_abbruch(struct http_ctx* CX) { return netdev_bg_abbruch() || (CX->abbruch && *CX->abbruch); }

/* Ziel fuer den Koerper: der Puffer des Aufrufers. Ueberschuss wird gezaehlt/verworfen. */
struct http_sink { uint8_t* ziel; uint32_t cap; uint32_t len; int abgeschnitten; struct http_strom* st; uint64_t summe; int st_abbr; };
static void http_sink_schreiben(struct http_sink* s, const uint8_t* d, uint32_t n) {
    if (s->st) {                                  /* Strom: an den Aufrufer, nichts puffern */
        if (!s->st_abbr && n && s->st->daten(s->st->u, d, n)) s->st_abbr = 1;
        s->summe += n; return;
    }
    uint32_t platz = s->cap - s->len, k = n;
    if (k > platz) { k = platz; s->abgeschnitten = 1; }
    if (k) memcpy(s->ziel + s->len, d, k);
    s->len += k;
}

/* Chunked-Dekoder als Zustandsautomat: laeuft Byte fuer Byte ueber beliebig zerstueckelte Eingaben. */
struct http_chunk_zustand { int phase; uint32_t groesse; uint32_t rest; int ext; int fertig; uint32_t zl; };   /* phase 3: Nachspann (Trailer) bis zur Leerzeile -- erst danach ist die Verbindung wiederverwendbar */
static void http_chunk_fuettern(struct http_chunk_zustand* z, struct http_sink* s, const uint8_t* d, uint32_t n) {
    uint32_t i = 0;
    while (i < n && !z->fertig) {
        if (z->phase == 1) {                       /* Chunk-Daten */
            uint32_t k = n - i; if (k > z->rest) k = z->rest;
            http_sink_schreiben(s, d + i, k);
            i += k; z->rest -= k;
            if (z->rest == 0) z->phase = 2;
            continue;
        }
        uint8_t c = d[i++];
        if (z->phase == 0) {                       /* Groessenzeile */
            if (c == '\n') {
                if (z->groesse == 0) { z->phase = 3; z->zl = 0; }
                else { z->phase = 1; z->rest = z->groesse; }
                z->groesse = 0; z->ext = 0;
            } else if (!z->ext) {
                uint32_t v;
                if (c >= '0' && c <= '9') v = (uint32_t)(c - '0');
                else if (c >= 'a' && c <= 'f') v = (uint32_t)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') v = (uint32_t)(c - 'A' + 10);
                else { if (c == ';') z->ext = 1; continue; }
                z->groesse = z->groesse * 16 + v;
            }
        } else if (z->phase == 3) {                /* Nachspann: Zeilen bis zur Leerzeile */
            if (c == '\n') { if (z->zl == 0) z->fertig = 1; z->zl = 0; }
            else if (c != '\r') z->zl++;
        } else {                                   /* phase 2: CRLF nach den Chunk-Daten */
            if (c == '\n') z->phase = 0;
        }
    }
}

static int beginnt_mit(const char* s, const char* prefix) {
    while (*prefix) {
        if (*s != *prefix) return 0;
        s++; prefix++;
    }
    return 1;
}

static int anhaengen(char* dest, int pos, const char* src, uint32_t max) {
    while (*src && (uint32_t)pos < max - 1) dest[pos++] = *src++;
    dest[pos] = 0;
    return pos;
}

static int zahl_anhaengen(char* dest, int pos, uint32_t wert, uint32_t max) {
    char rev[12]; int ri = 0;
    if (wert == 0) rev[ri++] = '0';
    while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
    while (ri > 0 && (uint32_t)pos < max - 1) dest[pos++] = rev[--ri];
    dest[pos] = 0;
    return pos;
}

/* Gibt 1 = geparst (ist_https_out gesetzt), 0 = ungueltig. */
/* Wartezeit fuer einen IPv6-Versuch: gibt es einen IPv4-Rueckfall, nur 3 s (sonst 3 s wie bisher, aber ohne Rueckfall) */
static uint64_t fam6_zeit(int hat4) { (void)hat4; return 300; }

static int url_zerlegen(const char* url, char* host_out, uint32_t host_max,
                        uint16_t* port_out, char* pfad_out, uint32_t pfad_max,
                        int* ist_https_out) {
    uint32_t schema_laenge;
    if (beginnt_mit(url, "https://")) {
        *ist_https_out = 1;
        schema_laenge = 8;
        *port_out = 443;
    } else if (beginnt_mit(url, "http://")) {
        *ist_https_out = 0;
        schema_laenge = 7;
        *port_out = 80;
    } else {
        return 0;
    }

    const char* p = url + schema_laenge;
    uint32_t i = 0;
    if (*p == '[') {   /* IPv6-Literal: [fec0::2]:8080 -- ohne Klammern speichern */
        p++;
        while (*p && *p != ']' && i < host_max - 1) host_out[i++] = *p++;
        if (*p != ']') return 0;
        p++;
    } else
    while (*p && *p != ':' && *p != '/' && i < host_max - 1) host_out[i++] = *p++;
    host_out[i] = 0;
    if (i == 0) return 0;

    if (*p == ':') {
        p++;
        uint32_t port_wert = 0;
        while (*p >= '0' && *p <= '9') { port_wert = port_wert * 10 + (uint32_t)(*p - '0'); p++; }
        if (port_wert == 0 || port_wert > 65535) return 0;
        *port_out = (uint16_t)port_wert;
    }

    if (*p == '/') {
        uint32_t j = 0;
        while (*p && j < pfad_max - 1) pfad_out[j++] = *p++;
        pfad_out[j] = 0;
    } else {
        pfad_out[0] = '/';
        pfad_out[1] = 0;
    }
    return 1;
}

static int header_name_gleich(const uint8_t* s, uint32_t len, const char* vergleich) {
    uint32_t vlen = (uint32_t)strlen(vergleich);
    if (len != vlen) return 0;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = s[i];
        if (c >= 'A' && c <= 'Z') c = (uint8_t)(c - 'A' + 'a');
        if (c != (uint8_t)vergleich[i]) return 0;
    }
    return 1;
}

static int wert_enthaelt_chunked(const uint8_t* s, uint32_t len) {
    const char* ziel = "chunked";
    uint32_t zlen = 7;
    if (len < zlen) return 0;
    for (uint32_t start = 0; start + zlen <= len; start++) {
        int ok = 1;
        for (uint32_t k = 0; k < zlen; k++) {
            uint8_t c = s[start + k];
            if (c >= 'A' && c <= 'Z') c = (uint8_t)(c - 'A' + 'a');
            if (c != (uint8_t)ziel[k]) { ok = 0; break; }
        }
        if (ok) return 1;
    }
    return 0;
}


/* ─── Fehlergrund und endgueltige Adresse der letzten Anfrage ─── */

#define NETZ_DIAG_ZEILEN 10
#define NETZ_DIAG_B 100
static char g_diag[NETZ_DIAG_ZEILEN][NETZ_DIAG_B];
static int g_diag_n = 0;
static char g_diag_text[NETZ_DIAG_ZEILEN * NETZ_DIAG_B + 1];
static int diag_an(char* d, int p, const char* s) { while (s && *s && p < NETZ_DIAG_B - 1) d[p++] = *s++; d[p] = 0; return p; }
static int diag_zahl(char* d, int p, long v) {
    char t[24]; int n = 0; int neg = v < 0; unsigned long u = neg ? (unsigned long)(-v) : (unsigned long)v;
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u && n < 22);
    if (neg) p = diag_an(d, p, "-");
    while (n > 0 && p < NETZ_DIAG_B - 1) d[p++] = t[--n];
    d[p] = 0; return p;
}
void netz_diag(const char* a, const char* b, long x, long y) {
    if (g_diag_n == NETZ_DIAG_ZEILEN) { for (int i = 1; i < NETZ_DIAG_ZEILEN; i++) memcpy(g_diag[i - 1], g_diag[i], NETZ_DIAG_B); g_diag_n--; }
    char* d = g_diag[g_diag_n++]; int p = 0; d[0] = 0;
    p = diag_an(d, p, a);
    if (b && b[0]) { p = diag_an(d, p, " "); p = diag_an(d, p, b); }
    if (x != -1) { p = diag_an(d, p, " "); p = diag_zahl(d, p, x); }
    if (y != -1) { p = diag_an(d, p, " "); p = diag_zahl(d, p, y); }
}
const char* netz_diag_text(void) {
    int p = 0;
    for (int i = 0; i < g_diag_n; i++) { for (int k = 0; g_diag[i][k]; k++) g_diag_text[p++] = g_diag[i][k]; g_diag_text[p++] = '\n'; }
    g_diag_text[p] = 0; return g_diag_text;
}
int http_letzter_fehler(void) { DEFCX; return g_http_fehler; }
const char* http_letzte_url(void) { DEFCX; return g_letzte_url; }

static int text_an(char* d, int p, int max, const char* t) { while (*t && p < max - 1) d[p++] = *t++; d[p] = 0; return p; }
static int zahl_an(char* d, int p, int max, uint32_t v) {
    char r[12]; int n = 0;
    if (!v) r[n++] = '0';
    while (v) { r[n++] = (char)('0' + v % 10); v /= 10; }
    while (n && p < max - 1) d[p++] = r[--n];
    d[p] = 0; return p;
}

/* Verstaendliche Aussage zum letzten Fehlschlag (nur Tatsachen, keine Empfehlung). */
int http_fehler_text(char* out, int max) {
    DEFCX;
    int p = 0; out[0] = 0;
    switch (g_http_fehler) {
    case HTTP_FEHLER_URL:        return text_an(out, p, max, "Die Adresse ist ungueltig.");
    case HTTP_FEHLER_DNS:        return text_an(out, p, max, "Der Name der Seite konnte nicht aufgeloest werden (DNS).");
    case HTTP_FEHLER_VERBINDUNG: return text_an(out, p, max, "Die Verbindung zum Server kam nicht zustande.");
    case HTTP_FEHLER_ABGEBROCHEN:return text_an(out, p, max, "Der Ladevorgang wurde abgebrochen.");
    case HTTP_FEHLER_KEINE_ANTWORT: return text_an(out, p, max, "Der Server hat nicht oder unvollstaendig geantwortet.");
    case HTTP_FEHLER_TLS: {
        const struct tls_fehler* f = tls_letzter_fehler();
        if (f->art == TLS_FEHLER_ZERTIFIKAT) {
            uint32_t z = f->zert_flags;
            if (z & TLS_ZERT_NAME) return text_an(out, p, max, "Das Zertifikat des Servers gehoert zu einem anderen Namen als dem der Adresse.");
            if (z & (TLS_ZERT_ABGELAUFEN | TLS_ZERT_NOCH_NICHT)) {
                struct rtc_time t; rtc_read(&t);
                p = text_an(out, p, max, (z & TLS_ZERT_ABGELAUFEN) ? "Das Zertifikat des Servers ist abgelaufen" : "Das Zertifikat des Servers ist noch nicht gueltig");
                p = text_an(out, p, max, " (Datum dieses Computers: ");
                p = zahl_an(out, p, max, t.day); p = text_an(out, p, max, ".");
                p = zahl_an(out, p, max, t.month); p = text_an(out, p, max, ".");
                p = zahl_an(out, p, max, t.year); p = text_an(out, p, max, ").");
                return p;
            }
            if (z & TLS_ZERT_NICHT_VERTRAUT) return text_an(out, p, max, "Das Zertifikat des Servers stammt von einer Stelle, die in der Liste dieses Computers fehlt.");
            return text_an(out, p, max, "Das Zertifikat des Servers wurde nicht angenommen.");
        }
        if (f->art == TLS_FEHLER_KEINE_ANTWORT) return text_an(out, p, max, "Der Server hat den Aufbau der verschluesselten Verbindung nicht beantwortet.");
        if (f->art == TLS_FEHLER_TCP) return text_an(out, p, max, "Die Verbindung zum Server kam nicht zustande.");
        if (f->art == TLS_FEHLER_KEIN_PLATZ) return text_an(out, p, max, "Alle verschluesselten Verbindungen sind belegt.");
        return text_an(out, p, max, "Der Server und dieser Computer haben sich nicht auf eine verschluesselte Verbindung einigen koennen.");
    }
    default: return 0;
    }
}

/* Pfadteil (ohne Abfrage) von "./" und "../" bereinigen. */
static void pfad_bereinigen(char* s) {
    char* q = s; while (*q && *q != '?') q++;
    char rest[HTTP_MAX_PFAD]; int rn = 0;
    while (q[rn] && rn < (int)sizeof(rest) - 1) { rest[rn] = q[rn]; rn++; }
    rest[rn] = 0; *q = 0;
    int len = (int)strlen(s), w = 0;
    char* o = s;
    for (int i = 0; i < len; ) {
        if (s[i] == '/' && s[i + 1] == '.' && (s[i + 2] == '/' || s[i + 2] == 0)) { i += 2; if (!s[i]) o[w++] = '/'; continue; }
        if (s[i] == '/' && s[i + 1] == '.' && s[i + 2] == '.' && (s[i + 3] == '/' || s[i + 3] == 0)) {
            while (w > 0 && o[w - 1] != '/') w--;
            if (w > 0) w--;
            i += 3; if (!s[i]) o[w++] = '/';
            continue;
        }
        o[w++] = s[i++];
    }
    if (w == 0) o[w++] = '/';
    o[w] = 0;
    int p = w;
    for (int i = 0; rest[i] && p < HTTP_MAX_PFAD - 1; i++) o[p++] = rest[i];
    o[p] = 0;
}

/* Weiterleitungsziel (Location) gegen die aktuelle Adresse aufloesen (RFC 3986, vereinfacht):
 * absolut, "//host/pfad", "/pfad", "?abfrage", "pfad/relativ". Ein "#..." am Ende faellt weg. */
static void ziel_url_bauen(char* out, int max, int https, const char* host, uint16_t port,
                           const char* pfad, const char* loc) {
    int p = 0;
    const char* schema = https ? "https:" : "http:";
    char ursprung[HTTP_MAX_HOST + 16]; int u = 0;
    u = text_an(ursprung, u, sizeof ursprung, https ? "https://" : "http://");
    u = text_an(ursprung, u, sizeof ursprung, host);
    if (port != (https ? 443 : 80)) { u = text_an(ursprung, u, sizeof ursprung, ":"); u = zahl_an(ursprung, u, sizeof ursprung, port); }
    if (beginnt_mit(loc, "http://") || beginnt_mit(loc, "https://")) {
        p = text_an(out, p, max, loc);
    } else if (loc[0] == '/' && loc[1] == '/') {
        p = text_an(out, p, max, schema); p = text_an(out, p, max, loc);
    } else if (loc[0] == '/') {
        p = text_an(out, p, max, ursprung); p = text_an(out, p, max, loc);
    } else if (loc[0] == '?') {
        p = text_an(out, p, max, ursprung);
        for (int i = 0; pfad[i] && pfad[i] != '?' && p < max - 1; i++) out[p++] = pfad[i];
        out[p] = 0; p = text_an(out, p, max, loc);
    } else {
        p = text_an(out, p, max, ursprung);
        int ende = 0, letzter = 0;
        while (pfad[ende] && pfad[ende] != '?') { if (pfad[ende] == '/') letzter = ende; ende++; }
        for (int i = 0; i <= letzter && p < max - 1; i++) out[p++] = pfad[i];
        out[p] = 0; p = text_an(out, p, max, loc);
    }
    /* Fragment abschneiden */
    for (int i = 0; out[i]; i++) if (out[i] == '#') { out[i] = 0; break; }
    /* Pfad bereinigen (nur wenn ein Pfad hinter dem Ursprung steht) */
    const char* a = out; int sl = beginnt_mit(out, "https://") ? 8 : 7;
    a += sl; while (*a && *a != '/') a++;
    if (*a == '/') pfad_bereinigen((char*)a);
}

/* Bestaetigte Fingerabdruecke (Netzlaufwerke auf eine verschluesselte Win95OS-Freigabe, Nov 2026): fuer diese host:port gilt
 * statt der Kettenpruefung (eigenes Zertifikat, keine Zertifizierungsstelle) der Vergleich mit dem bestaetigten
 * SHA-256-Fingerabdruck (tls_verbinden_pin). Abweichung = Verbindung scheitert. */
#define HTTP_PINS 8
static struct { int belegt; char host[HTTP_MAX_HOST]; uint16_t port; uint8_t fp[32]; } g_pins[HTTP_PINS];
void http_pin_setzen(const char* host, uint16_t port, const uint8_t fp[32]) {
    int frei = -1;
    for (int i = 0; i < HTTP_PINS; i++) {
        if (g_pins[i].belegt && g_pins[i].port == port && strcmp(g_pins[i].host, host) == 0) { frei = i; break; }
        if (frei < 0 && !g_pins[i].belegt) frei = i;
    }
    if (frei < 0) frei = 0;
    int n = 0; while (host[n] && n < HTTP_MAX_HOST - 1) { g_pins[frei].host[n] = host[n]; n++; }
    g_pins[frei].host[n] = 0;
    g_pins[frei].port = port; memcpy(g_pins[frei].fp, fp, 32); g_pins[frei].belegt = 1;
}
void http_pin_entfernen(const char* host, uint16_t port) {
    for (int i = 0; i < HTTP_PINS; i++)
        if (g_pins[i].belegt && g_pins[i].port == port && strcmp(g_pins[i].host, host) == 0) g_pins[i].belegt = 0;
}
static const uint8_t* http_pin_suchen(const char* host, uint16_t port) {
    for (int i = 0; i < HTTP_PINS; i++)
        if (g_pins[i].belegt && g_pins[i].port == port && strcmp(g_pins[i].host, host) == 0) return g_pins[i].fp;
    return 0;
}
int http_pin_vorhanden(const char* host, uint16_t port) { return http_pin_suchen(host, port) != 0; }

const char* (*http_kopf_hook)(const char* host, const char* pfad, int https) = 0;
void (*http_setcookie_hook)(const char* host, const char* pfad, int https, const char* wert) = 0;
void http_ua_setzen(const char* ua) { DEFCX; int i = 0; if (ua) while (ua[i] && i < (int)sizeof g_ua_eigen - 1) { g_ua_eigen[i] = ua[i]; i++; } g_ua_eigen[i] = 0; }
void http_methode_setzen(const char* m) { DEFCX; g_methode_neu = 0; if (!m) return; if (!strcmp(m,"PUT")) g_methode_neu = "PUT"; else if (!strcmp(m,"PATCH")) g_methode_neu = "PATCH"; else if (!strcmp(m,"DELETE")) g_methode_neu = "DELETE"; }
void http_zusatz_setzen(const char* z) { DEFCX; int i = 0; if (z) while (z[i] && i < (int)sizeof g_zusatz - 1) { g_zusatz[i] = z[i]; i++; } g_zusatz[i] = 0; }
/* Antwort eines Service Workers statt einer Netzantwort: Adresse und Kopfzeilen fuer die Aufrufer setzen (http_letzte_url / http_antwort_kopf) */
void http_synth_setzen(const char* url, const char* kopf) {
    DEFCX;
    g_http_fehler = HTTP_OK;
    int q = 0; while (url && url[q] && q < HTTP_MAX_URL - 1) { g_letzte_url[q] = url[q]; q++; } g_letzte_url[q] = 0;
    /* "Name: Wert\n" -> "Name: Wert\r\n" */
    int o = 0; for (int i = 0; kopf && kopf[i] && o < (int)sizeof g_kopf_roh - 3; i++) { if (kopf[i] == '\r') continue; if (kopf[i] == '\n') g_kopf_roh[o++] = '\r'; g_kopf_roh[o++] = kopf[i]; }
    g_kopf_roh[o] = 0; g_kopf_roh_len = o;
}
void http_synth_fehler(void) { DEFCX; g_http_fehler = HTTP_FEHLER_VERBINDUNG; g_letzte_url[0] = 0; g_kopf_roh[0] = 0; g_kopf_roh_len = 0; }
int http_antwort_kopf(char* out, int max) { DEFCX; int n = g_kopf_roh_len < max - 1 ? g_kopf_roh_len : max - 1; if (n < 0) n = 0; memcpy(out, g_kopf_roh, (size_t)n); out[n] = 0; return n; }

/* ─── Verbindungs-Wiederverwendung (Keep-Alive) ───
 * Bis zu HTTP_POOL_N offene Verbindungen (nur GET, nur wenn die Antwort sicher zu Ende gelesen ist). Eine Folgeanfrage an
 * denselben Server (Schema, Name, Port) spart TCP- und TLS-Aufbau -- bei HTTPS der groesste Teil der Wartezeit je Datei.
 * Eine Verbindung, die laenger als HTTP_POOL_LEERLAUF_TICKS unbenutzt war, vom Server geschlossen wurde oder Reste liefert,
 * wird verworfen; schlaegt eine wiederverwendete Verbindung beim Senden/Antworten fehl, folgt ein Neuversuch mit frischer. */
#define HTTP_POOL_N 16
#define HTTP_POOL_LEERLAUF_TICKS 400   /* 4 s (Apache schliesst Leerlauf-Verbindungen standardmaessig nach 5 s) */
struct http_pool_eintrag { int belegt; int https; uint16_t port; char host[HTTP_MAX_HOST]; int h; uint64_t zuletzt; struct netdev* dev; };
static struct http_pool_eintrag g_pool[HTTP_POOL_N];
static int g_pool_treffer = 0, g_pool_neu = 0, g_pool_stale = 0;
int http_pool_statistik(int* treffer, int* neu, int* stale) { if (treffer) *treffer = g_pool_treffer; if (neu) *neu = g_pool_neu; if (stale) *stale = g_pool_stale; return 0; }

static void pool_schliessen_eintrag(struct http_pool_eintrag* e) {
    if (!e->belegt) return;
    int h = e->h, https = e->https;
    e->belegt = 0;   /* zuerst freigeben: das Schliessen wartet und gibt anderen Tasks Gelegenheit, den Eintrag zu nehmen */
    if (https) tls_schliessen(h, 100); else tcp_schliessen(h, 100);
}
/* Abgelaufene Eintraege schliessen (gibt TLS-/TCP-Plaetze frei). */
static void pool_aufraeumen(void) {
    h2_aufraeumen();
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < HTTP_POOL_N; i++)
        if (g_pool[i].belegt && jetzt - g_pool[i].zuletzt >= HTTP_POOL_LEERLAUF_TICKS) pool_schliessen_eintrag(&g_pool[i]);
}
void http_pool_leeren(void) { for (int i = 0; i < HTTP_POOL_N; i++) pool_schliessen_eintrag(&g_pool[i]); h2_alle_schliessen(); }

/* Uebertragungsart einer Anfrage: 0 = TCP (HTTP/1.1), 1 = TLS (HTTP/1.1), 2 = HTTP/2-Strom auf gemeinsamer TLS-Verbindung (h = Stromnummer) */
static int tr_lesen(int modus, int h, void* b, uint16_t n) { return modus == 2 ? h2_lesen(h, b, n) : modus == 1 ? tls_lesen(h, b, n) : tcp_lesen(h, b, n); }
static void tr_schliessen(int modus, int h) { if (modus == 2) h2_strom_fertig(h); else if (modus == 1) tls_schliessen(h, 100); else tcp_schliessen(h, 100); }

/* Passende, noch brauchbare Verbindung entnehmen (-1 = keine). */
static int pool_nehmen(struct netdev* dev, int https, const char* host, uint16_t port) {
    for (int i = 0; i < HTTP_POOL_N; i++) {
        struct http_pool_eintrag* e = &g_pool[i];
        if (!e->belegt || e->dev != dev || e->https != https || e->port != port || strcmp(e->host, host) != 0) continue;
        int h = e->h; e->belegt = 0;
        netdev_poll_alle();
        uint8_t t[8];
        int offen = https ? tls_ist_offen(h) : tcp_ist_offen(h);
        int n = -1;
        if (offen) {
            if (https) { tls_nb_setzen(h, 1); n = tls_lesen(h, t, 1); tls_nb_setzen(h, 0); }   /* nicht blockierend: sonst wartet tls_lesen() bis zu 10 s auf Daten */
            else n = tcp_lesen(h, t, 1);
        }
        if (!offen || n != 0 || timer_get_ticks() - e->zuletzt >= HTTP_POOL_LEERLAUF_TICKS) {   /* zu, Reste da oder zu lange im Leerlauf */
            if (https) tls_schliessen(h, 100); else tcp_schliessen(h, 100);
            g_pool_stale++;
            continue;
        }
        g_pool_treffer++;
        return h;
    }
    return -1;
}

static void pool_ablegen(struct netdev* dev, int https, const char* host, uint16_t port, int h) {
    int frei = -1; uint64_t aeltest = ~0ull; int aeltester = 0;
    for (int i = 0; i < HTTP_POOL_N; i++) {
        if (!g_pool[i].belegt) { if (frei < 0) frei = i; }
        else if (g_pool[i].zuletzt < aeltest) { aeltest = g_pool[i].zuletzt; aeltester = i; }
    }
    if (frei < 0) { pool_schliessen_eintrag(&g_pool[aeltester]); frei = aeltester; }
    struct http_pool_eintrag* e = &g_pool[frei];
    e->belegt = 1; e->https = https; e->port = port; e->h = h; e->dev = dev; e->zuletzt = timer_get_ticks();
    int k = 0; while (host[k] && k < HTTP_MAX_HOST - 1) { e->host[k] = host[k]; k++; } e->host[k] = 0;
}

extern int sprache_englisch(void) __attribute__((weak));
static int g_ua_wiederholt = 0;
int http_ua_wiederholungen(void) { return g_ua_wiederholt; }

/* Anfrage-Aufzeichnung (nur Anzeige hinter "Details >>"): Methode, Adresse, Statuscode, gesendete Bytes der letzten Anfragen */
#define HLOG_N 18
#define HLOG_L 236
static struct { char z[HLOG_L]; uint32_t tcp_fehler; } g_hlog[HLOG_N];
static int g_hlog_n;
static int hlog_start(const char* m, const char* url, uint32_t blen) {
    int i = g_hlog_n++ % HLOG_N; char* o = g_hlog[i].z; int p = 0;
    g_hlog[i].tcp_fehler = tcp_fehlschlaege();
    for (const char* a = m ? m : "GET"; *a && p < 8; a++) o[p++] = *a;
    o[p++] = ' ';
    for (int k = 0; url && url[k] && p < HLOG_L - 40; k++) o[p++] = url[k];
    if (blen) { o[p++] = ' '; o[p++] = '['; uint32_t v = blen; char t[12]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 11); while (n) o[p++] = t[--n]; o[p++] = ' '; o[p++] = 'B'; o[p++] = ']'; }
    o[p] = 0; return i;
}
static void hlog_ende(int i, int status, int ok) {
    char* o = g_hlog[i].z; int p = 0; while (o[p]) p++;
    const char* e = " -> "; for (int k = 0; e[k]; k++) if (p < HLOG_L - 14) o[p++] = e[k];
    if (status > 0) { int v = status; char t[8]; int n = 0; while (v && n < 7) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n && p < HLOG_L - 2) o[p++] = t[--n]; }
    else {
        const char* f = ok < 0 ? "Fehler" : "keine Antwort"; for (int k = 0; f[k] && p < HLOG_L - 2; k++) o[p++] = f[k];
        if (tcp_fehlschlaege() != g_hlog[i].tcp_fehler) {   /* waehrend dieser Anfrage scheiterte ein Verbindungsaufbau: warum? */
            const char* g = tcp_letzter_grund_text();
            if (p < HLOG_L - 4) { o[p++] = ' '; o[p++] = '('; }
            for (int k = 0; g[k] && p < HLOG_L - 3; k++) o[p++] = g[k];
            if (p < HLOG_L - 2) o[p++] = ')';
        }
    }
    o[p] = 0;
}
int http_log_text(char* out, int max) {
    int p = 0, total = g_hlog_n < HLOG_N ? g_hlog_n : HLOG_N;
    for (int k = 0; k < total; k++) {
        int i = (g_hlog_n - total + k) % HLOG_N; const char* z = g_hlog[i].z;
        for (int j = 0; z[j] && p < max - 2; j++) out[p++] = z[j];
        if (p < max - 1) out[p++] = '\n';
    }
    out[p] = 0; return p;
}
static int http_anfrage_einmal_x(struct netdev* dev, const char* methode, const char* url,
                        const char* content_type, const void* body, uint32_t body_len,
                        uint8_t* koerper_puffer, uint32_t koerper_puffer_groesse,
                        struct http_antwort* antwort_out, int redirects_uebrig);
static int http_anfrage_einmal(struct netdev* dev, const char* methode, const char* url,
                        const char* content_type, const void* body, uint32_t body_len,
                        uint8_t* koerper_puffer, uint32_t koerper_puffer_groesse,
                        struct http_antwort* antwort_out, int redirects_uebrig) {
    int li = hlog_start(methode, url, body_len);
    int r = http_anfrage_einmal_x(dev, methode, url, content_type, body, body_len, koerper_puffer, koerper_puffer_groesse, antwort_out, redirects_uebrig);
    hlog_ende(li, antwort_out ? antwort_out->status_code : 0, r);
    return r;
}
static int http_anfrage_einmal_x(struct netdev* dev, const char* methode, const char* url,
                        const char* content_type, const void* body, uint32_t body_len,
                        uint8_t* koerper_puffer, uint32_t koerper_puffer_groesse,
                        struct http_antwort* antwort_out, int redirects_uebrig) {
    DEFCX;
    memset(antwort_out, 0, sizeof(*antwort_out));
    if (!dev || !url) return 0;
    {   /* endgueltige Adresse mitfuehren (nach Weiterleitungen) */
        int q = 0; while (url[q] && q < HTTP_MAX_URL - 1) { g_letzte_url[q] = url[q]; q++; }
        g_letzte_url[q] = 0;
    }

    char host[HTTP_MAX_HOST];
    char* const pfad = CX->pfad;
    uint16_t port;
    int ist_https;
    int url_ergebnis = url_zerlegen(url, host, sizeof(host), &port, pfad, HTTP_MAX_PFAD, &ist_https);
    if (url_ergebnis != 1) {
        serial_debug_print("[http] Ungueltige URL.\n");
        g_http_fehler = HTTP_FEHLER_URL;
        return 0;
    }

    for (char* q = pfad; *q; q++) if (*q == '#') { *q = 0; break; }   /* Sprungmarke gehoert nicht in die Anfrage */

    int wiederverwendet = 0;       /* 1 = Verbindung stammt aus dem Pool (kann veraltet sein -> einmal frisch wiederholen) */
    int frisch_erzwingen = 0;
    int darf_pool = (methode[0] == 'G') && !(body && body_len > 0);
    uint8_t ziel_ip[4], ziel6[16];
    int fam = 4, hat4 = 1;
    int h = -1;
    int h2v = -1, modus = 0;
neu_verbinden:
    wiederverwendet = 0; h2v = -1;
    if (ist_https && !frisch_erzwingen && !http_pin_suchen(host, port)) { h2v = h2_verbindung_finden(dev, host, port); if (h2v >= 0) { wiederverwendet = 1; g_pool_treffer++; } }
    if (h2v < 0 && darf_pool && !frisch_erzwingen) {
        h = pool_nehmen(dev, ist_https, host, port);
        if (h >= 0) wiederverwendet = 1;
    }
    if (h < 0 && h2v < 0) {
        netzwerk_wegpunkt_setzen("http: dns_aufloesen");
        fam = dns_ziel_aufloesen(dev, host, ziel_ip, ziel6, &hat4);
        if (!fam) {
            serial_debug_print("[http] Host konnte nicht per DNS aufgeloest werden.\n");
            g_http_fehler = HTTP_FEHLER_DNS;
            return 0;
        }
    }

    /* Alt-Svc bekannt: zuerst HTTP/3 (QUIC) versuchen; bei Fehlschlag wie bisher ueber TCP (der Eintrag wird 5 Minuten gesperrt) */
    if (h < 0 && h2v < 0 && ist_https && (fam == 4 || hat4) && !http_pin_suchen(host, port) && h3_alt_bekannt(host, port, 0)) {
        netzwerk_wegpunkt_setzen("http: quic_verbinden");
        int q3 = h3_verbindung_neu(dev, ziel_ip, host, port);
        if (q3 >= 0) { h2v = 100 + q3; g_pool_neu++; }
    }

    /* tcp_handle und tls_handle sind beide nur ein Index (int) — ein
     * gemeinsames "h" reicht, solange wir konsequent bei den
     * passenden tcp_*()/tls_*()-Funktionen bleiben, je nach Schema. */
    if (h >= 0 || h2v >= 0) {
        /* wiederverwendete Verbindung: kein Aufbau noetig */
    } else if (ist_https) {
        g_pool_neu++;
        netzwerk_wegpunkt_setzen("http: tls_verbinden");
        const uint8_t* pin = http_pin_suchen(host, port);
        if (pin) {
            uint8_t fp[32];
            if (fam == 6) { if (hat4) fam = 4; else { g_http_fehler = HTTP_FEHLER_TLS; return 0; } }   /* Zertifikat-Pin nur ueber IPv4 */
            h = tls_verbinden_pin(dev, ziel_ip, port, 300, pin, fp);
            if (h >= 0) tls_nb_setzen(h, 0);   /* wie tls_verbinden(): blockierendes Lesen erwartet */
        } else
        h = fam == 6 ? tls_verbinden_web6(dev, ziel6, port, host, fam6_zeit(hat4)) : tls_verbinden_web(dev, ziel_ip, port, host, 300);
        if (h < 0 && fam == 6 && hat4 && !pin && !ctx_abbruch(CX)) { fam = 4; h = tls_verbinden_web(dev, ziel_ip, port, host, 300); }   /* IPv6 ohne Erfolg: IPv4 */
        if (h < 0 && !pin && !ctx_abbruch(CX)) {   /* Aushandeln gescheitert oder unbeantwortet (kein Zertifikatsfehler): einmal mit frischer Verbindung wiederholen */
            const struct tls_fehler* tf = tls_letzter_fehler();
            if (tf->art == TLS_FEHLER_HANDSHAKE || tf->art == TLS_FEHLER_KEINE_ANTWORT) {
                netz_diag("TLS: zweiter Versuch fuer", host, -1, -1);
                h = fam == 6 ? tls_verbinden_web6(dev, ziel6, port, host, 300) : tls_verbinden_web(dev, ziel_ip, port, host, 300);
            }
        }
        if (h >= 0 && !pin && tls_alpn_h2(h)) {   /* Server hat HTTP/2 gewaehlt */
            h2v = h2_verbindung_neu(dev, h, host, port);
            h = -1;
            if (h2v < 0) { serial_debug_print("[http] HTTP/2: Verbindung konnte nicht eingerichtet werden.\n"); g_http_fehler = HTTP_FEHLER_TLS; return 0; }
        }
        if (h < 0 && h2v < 0) {
            serial_debug_print("[http] TLS-Verbindung fehlgeschlagen (siehe [tls]-Meldungen oben).\n");
            g_http_fehler = HTTP_FEHLER_TLS;
            return 0;
        }
    } else {
        g_pool_neu++;
        netzwerk_wegpunkt_setzen("http: tcp_verbinden");
        h = fam == 6 ? tcp_verbinden6(dev, ziel6, port, fam6_zeit(hat4)) : tcp_verbinden(dev, ziel_ip, port, 300);
        if (h < 0 && fam == 6 && hat4) { fam = 4; h = tcp_verbinden(dev, ziel_ip, port, 300); }   /* IPv6 ohne Erfolg: IPv4 */
        if (h < 0) {
            serial_debug_print("[http] TCP-Verbindung fehlgeschlagen.\n");
            g_http_fehler = HTTP_FEHLER_VERBINDUNG;
            return 0;
        }
    }

    modus = h2v >= 0 ? 2 : ist_https ? 1 : 0;
    /* Anfrage zusammenbauen — immer "Connection: close", siehe http.h
     * (kein Keep-Alive/Streaming, spart erhebliche Komplexitaet). */
    char* const anfrage = CX->anfrage;
    int pos = 0;
    pos = anhaengen(anfrage, pos, methode, HTTP_ANFRAGE_GROESSE);
    pos = anhaengen(anfrage, pos, " ", HTTP_ANFRAGE_GROESSE);
    pos = anhaengen(anfrage, pos, pfad, HTTP_ANFRAGE_GROESSE);
    pos = anhaengen(anfrage, pos, " HTTP/1.1\r\nHost: ", HTTP_ANFRAGE_GROESSE);
    { int v6l = 0; for (const char* q = host; *q; q++) if (*q == ':') v6l = 1;   /* IPv6-Literal braucht Klammern in der Host-Zeile */
      if (v6l) pos = anhaengen(anfrage, pos, "[", HTTP_ANFRAGE_GROESSE);
      pos = anhaengen(anfrage, pos, host, HTTP_ANFRAGE_GROESSE);
      if (v6l) pos = anhaengen(anfrage, pos, "]", HTTP_ANFRAGE_GROESSE); }
    if (port != (ist_https ? 443 : 80)) {     /* Host-Zeile mit Port, wenn er vom Standard abweicht (RFC 9110) */
        pos = anhaengen(anfrage, pos, ":", HTTP_ANFRAGE_GROESSE);
        pos = zahl_anhaengen(anfrage, pos, port, HTTP_ANFRAGE_GROESSE);
    }
    if (g_ua_eigen[0]) { pos = anhaengen(anfrage, pos, "\r\nUser-Agent: ", HTTP_ANFRAGE_GROESSE); pos = anhaengen(anfrage, pos, g_ua_eigen, HTTP_ANFRAGE_GROESSE); }
    else pos = anhaengen(anfrage, pos, g_ua_jetzt ? "\r\nUser-Agent: " HTTP_USER_AGENT_KOMPAT : "\r\nUser-Agent: " HTTP_USER_AGENT, HTTP_ANFRAGE_GROESSE);
    pos = anhaengen(anfrage, pos, g_ua_jetzt ? "\r\nAccept: text/html,application/xhtml+xml,application/xml;q=0.9,image/*;q=0.8,*/*;q=0.5"
                                             : "\r\nAccept: text/html,application/xhtml+xml,image/*;q=0.8,*/*;q=0.5", HTTP_ANFRAGE_GROESSE);
    pos = anhaengen(anfrage, pos, (sprache_englisch && sprache_englisch()) ? "\r\nAccept-Language: en-US,en;q=0.9" : "\r\nAccept-Language: de-DE,de;q=0.9,en;q=0.7", HTTP_ANFRAGE_GROESSE);
    if (g_ua_jetzt) pos = anhaengen(anfrage, pos, "\r\nUpgrade-Insecure-Requests: 1", HTTP_ANFRAGE_GROESSE);
    /* Komprimierung nur fuer ganze Antworten: bei Range-Anfragen (Videoabschnitte) bleibt es unkomprimiert, damit Byteposition und Laenge stimmen. */
    int komprimiert_ok = !(strstr(g_zusatz, "Range:") || strstr(g_zusatz, "range:"));
    /* Brotli wie Chromium nur ueber HTTPS anbieten (manche Zwischenstationen verstuemmeln "br" bei unverschluesseltem HTTP) */
    pos = anhaengen(anfrage, pos, !komprimiert_ok ? "\r\nAccept-Encoding: identity" : ist_https ? "\r\nAccept-Encoding: gzip, deflate, br" : "\r\nAccept-Encoding: gzip, deflate", HTTP_ANFRAGE_GROESSE);
    pos = anhaengen(anfrage, pos, darf_pool ? "\r\nConnection: keep-alive\r\n" : "\r\nConnection: close\r\n", HTTP_ANFRAGE_GROESSE);
    if (g_zusatz[0]) pos = anhaengen(anfrage, pos, g_zusatz, HTTP_ANFRAGE_GROESSE);
    if (http_kopf_hook) { const char* z = http_kopf_hook(host, pfad, ist_https); if (z && z[0]) pos = anhaengen(anfrage, pos, z, HTTP_ANFRAGE_GROESSE); }
    if (methode[0] != 'G' && !(body && body_len > 0)) pos = anhaengen(anfrage, pos, "Content-Length: 0\r\n", HTTP_ANFRAGE_GROESSE);
    if (content_type && body && body_len > 0) {
        pos = anhaengen(anfrage, pos, "Content-Type: ", HTTP_ANFRAGE_GROESSE);
        pos = anhaengen(anfrage, pos, content_type, HTTP_ANFRAGE_GROESSE);
        pos = anhaengen(anfrage, pos, "\r\nContent-Length: ", HTTP_ANFRAGE_GROESSE);
        pos = zahl_anhaengen(anfrage, pos, body_len, HTTP_ANFRAGE_GROESSE);
        pos = anhaengen(anfrage, pos, "\r\n", HTTP_ANFRAGE_GROESSE);
    }
    pos = anhaengen(anfrage, pos, "\r\n", HTTP_ANFRAGE_GROESSE);

    netzwerk_wegpunkt_setzen("http: senden (anfrage)");
    int sende_ok;
    if (modus == 2) { h = h2_strom_anfrage(h2v, anfrage, pos, (content_type && body) ? body : 0, (content_type && body) ? body_len : 0); sende_ok = h >= 0 ? 1 : 0; }
    else sende_ok = ist_https ? tls_senden(h, anfrage, (uint16_t)pos, 300) : tcp_senden(h, anfrage, (uint16_t)pos, 300);
    if (modus == 2 && sende_ok <= 0) {
        if (!wiederverwendet) { serial_debug_print("[http] HTTP/2: Anfrage konnte nicht gesendet werden.\n"); g_http_fehler = HTTP_FEHLER_VERBINDUNG; return 0; }
        g_pool_stale++; h = -1; frisch_erzwingen = 1; goto neu_verbinden;
    }
    if (wiederverwendet && sende_ok <= 0) {
        tr_schliessen(modus, h);
        g_pool_stale++; h = -1; frisch_erzwingen = 1; goto neu_verbinden;
    }
    if (modus != 2 && content_type && body && body_len > 0) {
        /* Nov 2026: in Stuecken senden (tcp_senden/tls_senden nehmen hoechstens 65535 Byte je Aufruf) -- vorher wurde
         * jeder groessere Koerper (Hochladen, Druckauftraege) nach 64 KB abgeschnitten */
        uint32_t gesendet = 0;
        while (gesendet < body_len) {
            uint32_t st = body_len - gesendet; if (st > 32768) st = 32768;
            int n = ist_https ? tls_senden(h, (const uint8_t*)body + gesendet, (uint16_t)st, 300)
                              : tcp_senden(h, (const uint8_t*)body + gesendet, (uint16_t)st, 300);
            if (n <= 0) { serial_debug_print("[http] Senden des Anfragekoerpers abgebrochen.\n"); break; }
            gesendet += (uint32_t)n;
            if (ctx_abbruch(CX)) break;
        }
    }

    /* ─── Phase 1: nur den KOPF einsammeln (bis zur Leerzeile) ───
     * Der Koerper wird NICHT mehr in den kleinen Rohpuffer gepackt, sondern
     * unten direkt in den Puffer des Aufrufers gestreamt -- vorher wurde
     * jede Antwort (Kopf + Koerper) bei 16 KB abgeschnitten, d.h. fast jede
     * echte Webseite und jedes Bild scheiterte. */
    uint32_t antwort_len = 0;
    uint32_t kopf_ende = 0;   /* Offset direkt NACH der Leerzeile, 0 = noch nicht komplett */
    uint64_t start_gesamt = timer_get_ticks();
    uint64_t letzte_daten = start_gesamt;
    uint8_t chunk[1024];
    netzwerk_wegpunkt_setzen("http: antwort lesen (kopf)");
    while (!kopf_ende) {
        uint64_t jetzt = timer_get_ticks();
        if (jetzt - letzte_daten >= HTTP_TIMEOUT_TICKS) break;
        if (ctx_abbruch(CX)) break;
        netdev_poll_alle();
        timer_lebenszeichen();   /* wir warten legitim, kein echter Haenger -- siehe Notbremse in timer.h */
        int n = tr_lesen(modus, h, chunk, sizeof(chunk));
        if (n > 0) {
            letzte_daten = jetzt;
            uint32_t platz = HTTP_ANTWORT_PUFFER - antwort_len;
            uint32_t kopieren = (uint32_t)n > platz ? platz : (uint32_t)n;
            uint32_t alt = antwort_len;
            memcpy(g_antwort_puffer + antwort_len, chunk, kopieren);
            antwort_len += kopieren;
            uint32_t ab = alt >= 3 ? alt - 3 : 0;
            for (uint32_t q = ab; q + 3 < antwort_len; q++) {
                if (g_antwort_puffer[q] == '\r' && g_antwort_puffer[q + 1] == '\n' &&
                    g_antwort_puffer[q + 2] == '\r' && g_antwort_puffer[q + 3] == '\n') { kopf_ende = q + 4; break; }
            }
            if (!kopf_ende && antwort_len >= HTTP_ANTWORT_PUFFER) break;   /* Kopf groesser als der Puffer -- unbrauchbar */
        } else if (n == -2 || n == -1) {
            break;
        }
    }
    uint32_t roh_len = antwort_len;   /* Kopf + evtl. schon mitgekommener Anfang des Koerpers */

    if (!kopf_ende && wiederverwendet && roh_len == 0 && !ctx_abbruch(CX)) {
        /* Server hat die wiederverwendete Verbindung inzwischen geschlossen: einmal mit frischer Verbindung wiederholen */
        tr_schliessen(modus, h);
        g_pool_stale++; h = -1; frisch_erzwingen = 1; goto neu_verbinden;
    }
    if (!kopf_ende) {
        tr_schliessen(modus, h);
        serial_debug_print("[http] Keine oder zu kurze Antwort erhalten.\n");
        g_http_fehler = ctx_abbruch(CX) ? HTTP_FEHLER_ABGEBROCHEN : HTTP_FEHLER_KEINE_ANTWORT;
        return 0;
    }
    antwort_len = kopf_ende;   /* ab hier parst der Kopf-Code nur noch den Kopf */
    netzwerk_wegpunkt_setzen("http: antwort verarbeiten");

    /* Statuszeile: "HTTP/1.x SSS Grund\r\n" */
    uint32_t i = 0;
    while (i + 1 < antwort_len && !(g_antwort_puffer[i] == '\r' && g_antwort_puffer[i + 1] == '\n')) i++;
    if (i + 1 >= antwort_len) { tr_schliessen(modus, h); serial_debug_print("[http] Antwort ohne gueltige Statuszeile.\n"); return 0; }
    uint32_t status_zeile_ende = i;

    uint32_t j = 0;
    while (j < status_zeile_ende && g_antwort_puffer[j] != ' ') j++;
    j++;
    int status_code = 0;
    int ziffern = 0;
    while (j < status_zeile_ende && g_antwort_puffer[j] >= '0' && g_antwort_puffer[j] <= '9' && ziffern < 3) {
        status_code = status_code * 10 + (g_antwort_puffer[j] - '0');
        j++; ziffern++;
    }

    i = status_zeile_ende + 2;

    uint64_t content_length = CL_KEIN;   /* Sentinel: "kein Content-Length-Header vorhanden" */
    int chunked = 0;
    int server_schliesst = 0;   /* "Connection: close" oder kein HTTP/1.1 -> Verbindung nach der Antwort nicht behalten */
    if (!(status_zeile_ende >= 8 && g_antwort_puffer[5] == '1' && g_antwort_puffer[6] == '.' && g_antwort_puffer[7] == '1')) server_schliesst = 1;
    int kodierung = -1;   /* Content-Encoding: -1 keine/unbekannt, 0 gzip, 1 deflate (zlib), 2 br (Brotli) */
    char* const location = CX->location;
    location[0] = 0;

    while (i < antwort_len) {
        uint32_t zeile_start = i;
        uint32_t k = i;
        while (k + 1 < antwort_len && !(g_antwort_puffer[k] == '\r' && g_antwort_puffer[k + 1] == '\n')) k++;
        if (k + 1 >= antwort_len) break;   /* unvollstaendige letzte Kopfzeile — abbrechen, kein Absturz */

        if (k == zeile_start) { i = k + 2; break; }   /* Leerzeile = Ende der Kopfzeilen */

        uint32_t doppelpunkt = zeile_start;
        while (doppelpunkt < k && g_antwort_puffer[doppelpunkt] != ':') doppelpunkt++;
        if (doppelpunkt < k) {
            uint32_t name_len = doppelpunkt - zeile_start;
            uint32_t wert_start = doppelpunkt + 1;
            while (wert_start < k && g_antwort_puffer[wert_start] == ' ') wert_start++;
            uint32_t wert_len = k - wert_start;

            if (header_name_gleich(g_antwort_puffer + zeile_start, name_len, "content-length")) {
                content_length = 0;
                for (uint32_t x = wert_start; x < k; x++) {
                    if (g_antwort_puffer[x] < '0' || g_antwort_puffer[x] > '9') break;
                    content_length = content_length * 10 + (uint64_t)(g_antwort_puffer[x] - '0');
                }
            } else if (header_name_gleich(g_antwort_puffer + zeile_start, name_len, "connection")) {
                for (uint32_t x = 0; x + 5 <= wert_len; x++) {
                    const uint8_t* w = g_antwort_puffer + wert_start + x;
                    if ((w[0] | 32) == 'c' && (w[1] | 32) == 'l' && (w[2] | 32) == 'o' && (w[3] | 32) == 's' && (w[4] | 32) == 'e') { server_schliesst = 1; break; }
                }
            } else if (header_name_gleich(g_antwort_puffer + zeile_start, name_len, "transfer-encoding")) {
                if (wert_enthaelt_chunked(g_antwort_puffer + wert_start, wert_len)) chunked = 1;
            } else if (header_name_gleich(g_antwort_puffer + zeile_start, name_len, "content-encoding")) {
                const uint8_t* w = g_antwort_puffer + wert_start;
                if (wert_len >= 4 && (w[0] | 32) == 'g' && (w[1] | 32) == 'z' && (w[2] | 32) == 'i' && (w[3] | 32) == 'p') kodierung = 0;
                else if (wert_len >= 6 && (w[0] | 32) == 'x' && w[1] == '-' && (w[2] | 32) == 'g') kodierung = 0;
                else if (wert_len >= 7 && (w[0] | 32) == 'd' && (w[1] | 32) == 'e' && (w[2] | 32) == 'f') kodierung = 1;
                else if (wert_len >= 2 && (w[0] | 32) == 'b' && (w[1] | 32) == 'r' && (wert_len == 2 || w[2] == ' ' || w[2] == ',' || w[2] == ';')) kodierung = 2;
            } else if (header_name_gleich(g_antwort_puffer + zeile_start, name_len, "set-cookie")) {
                char* const sc = CX->sc; uint32_t n2 = wert_len; if (n2 > 4400u - 1) n2 = 4400u - 1;
                memcpy(sc, g_antwort_puffer + wert_start, n2); sc[n2] = 0;
                if (http_setcookie_hook) http_setcookie_hook(host, pfad, ist_https, sc);
            } else if (ist_https && header_name_gleich(g_antwort_puffer + zeile_start, name_len, "alt-svc")) {
                h3_alt_lernen(host, port, (const char*)(g_antwort_puffer + wert_start), (int)wert_len);   /* HTTP/3 ab der naechsten Verbindung versuchen */
            } else if (header_name_gleich(g_antwort_puffer + zeile_start, name_len, "location")) {
                uint32_t n2 = wert_len;
                if (n2 > HTTP_MAX_LOCATION - 1) n2 = HTTP_MAX_LOCATION - 1;
                memcpy(location, g_antwort_puffer + wert_start, n2);
                location[n2] = 0;
            }
        }
        i = k + 2;
    }
    uint32_t body_start = i;
    { uint32_t kl = body_start > status_zeile_ende + 2 ? body_start - (status_zeile_ende + 2) : 0; if (kl > sizeof g_kopf_roh - 1) kl = sizeof g_kopf_roh - 1;
      memcpy(g_kopf_roh, g_antwort_puffer + status_zeile_ende + 2, kl); g_kopf_roh[kl] = 0; g_kopf_roh_len = (int)kl; }

    /* Weiterleitung (auch nach POST: siehe unten) */
    if ((status_code == 301 || status_code == 302 || status_code == 303 ||
         status_code == 307 || status_code == 308) && location[0] && redirects_uebrig > 0) {
        char* const neue_url = CX->neue_url;
        ziel_url_bauen(neue_url, HTTP_MAX_URL, ist_https, host, port, pfad, location);
        if (!oauth_fang_pruefen(neue_url)) {      /* abgefangene Anmelde-Weiterleitung wird nicht geladen */
        tr_schliessen(modus, h);
        {   /* zusaetzliche Kopfzeilen (z.B. Authorization) nicht an einen anderen Server weitergeben */
            char h2[HTTP_MAX_HOST]; char* const p2 = CX->p2; uint16_t po2; int s2;
            if (url_zerlegen(neue_url, h2, sizeof h2, &po2, p2, HTTP_MAX_PFAD, &s2) != 1 || strcmp(h2, host) != 0 || po2 != port) g_zusatz[0] = 0;
        }
        /* Wie bei jedem Browser: 301/302/303 nach einem POST laden die neue Adresse per GET (ohne Koerper); 307/308 wiederholen die Anfrage unveraendert. */
        int behalte = (status_code == 307 || status_code == 308) && methode[0] != 'G' && methode[0] != 'H';
        return http_anfrage_einmal(dev, behalte ? methode : "GET", neue_url, behalte ? content_type : 0, behalte ? body : 0, behalte ? body_len : 0,
                            koerper_puffer, koerper_puffer_groesse, antwort_out, redirects_uebrig - 1);
        }
    }

    antwort_out->status_code = status_code;
    if (status_code == 204 || status_code == 304 || (status_code >= 100 && status_code < 200)) { content_length = 0; chunked = 0; }   /* nie ein Koerper, auch ohne Laengenangabe */
    if (CX->pruefer && !CX->strom && CX->pruefer_task == task_current_id() && status_code >= 200 && status_code < 300 && CX->pruefer(status_code, g_kopf_roh)) {
        antwort_out->download = 1;                /* Datei statt Seite: Koerper nicht lesen, Verbindung schliessen; der Aufrufer startet den Download */
        tr_schliessen(modus, h);
        return 1;
    }
    if (CX->strom && CX->strom->kopf && CX->strom->kopf(CX->strom->u, status_code, chunked ? CL_KEIN : content_length, g_kopf_roh)) {
        antwort_out->download = 2;                /* vom Aufrufer abgelehnt */
        tr_schliessen(modus, h);
        return 1;
    }
    int ueberschuss = 0;   /* mehr Bytes als die Antwort lang ist -> Verbindung nicht wiederverwendbar */

    /* ─── Phase 2: Koerper direkt in den Puffer des Aufrufers streamen ─── */
    struct http_sink sink = { koerper_puffer, koerper_puffer_groesse, 0, 0, CX->strom, 0, 0 };
    uint8_t* komp_puffer = 0;   /* komprimierter Koerper (gzip/deflate), wird nach dem Empfang in koerper_puffer entpackt */
    if (CX->strom) kodierung = -1;               /* Strom: Antwort unveraendert weiterreichen */
    if (kodierung >= 0 && koerper_puffer_groesse >= 1024) {
        komp_puffer = (uint8_t*)kmalloc(koerper_puffer_groesse);
        if (komp_puffer) { sink.ziel = komp_puffer; }
        else { serial_debug_print("[http] Kein Speicher fuer den komprimierten Koerper.\n"); kodierung = -1; sink.abgeschnitten = 1; sink.cap = 0; }
    } else kodierung = -1;
    struct http_chunk_zustand cz; memset(&cz, 0, sizeof(cz));
    uint64_t body_gesamt = 0;       /* Nutzbytes, die der Server (ohne Chunk-Rahmen) bisher geliefert hat */
    int vollstaendig = 0;
    netzwerk_wegpunkt_setzen("http: antwort lesen (koerper)");

    /* schon im Rohpuffer liegende Koerperbytes zuerst verarbeiten */
    if (roh_len > body_start) {
        const uint8_t* d = g_antwort_puffer + body_start;
        uint32_t n = roh_len - body_start;
        if (chunked) http_chunk_fuettern(&cz, &sink, d, n);
        else {
            if (content_length != CL_KEIN && n > content_length) { n = (uint32_t)content_length; ueberschuss = 1; }
            http_sink_schreiben(&sink, d, n);
            body_gesamt += n;
        }
    }
    letzte_daten = timer_get_ticks();
    int ende_grund = 0; int ende_n = 0;   /* 1 fertig, 2 5 s ohne Daten, 3 Gesamtzeit, 4 Abbruch, 5 Verbindung zu */
    while (1) {
        if (chunked ? cz.fertig : (content_length != CL_KEIN && body_gesamt >= content_length)) { vollstaendig = 1; break; }
        if (sink.st_abbr) { ende_grund = 4; break; }
        uint64_t jetzt = timer_get_ticks();
        if (jetzt - letzte_daten >= HTTP_TIMEOUT_TICKS) { ende_grund = 2; break; }                 /* 5 s ohne neue Daten */
        if (!CX->strom && jetzt - start_gesamt >= HTTP_GESAMT_TICKS + (koerper_puffer_groesse >= (4u << 20) ? koerper_puffer_groesse / 256u : 0u)) { ende_grund = 3; break; }   /* absolute Obergrenze (grosse Puffer: laenger, 16 MB = +655 s; solange Daten fliessen, bricht nur die Gesamtzeit ab) */
        if (ctx_abbruch(CX)) { ende_grund = 4; break; }
        netdev_poll_alle();
        timer_lebenszeichen();
        int n = tr_lesen(modus, h, koerper_chunk, sizeof(koerper_chunk));
        /* Alles Vorhandene am Stueck lesen, ohne zwischendurch an andere Tasks abzugeben (jede Runde gibt sonst eine Zeitscheibe ab;
         * mit 1-KB-Haeppchen gab das nur ~36 KB/s). */
        while (n > 0) {
            letzte_daten = timer_get_ticks();
            uint32_t un = (uint32_t)n;
            if (chunked) http_chunk_fuettern(&cz, &sink, koerper_chunk, un);
            else {
                if (content_length != CL_KEIN && body_gesamt + un > content_length) { un = (uint32_t)(content_length - body_gesamt); ueberschuss = 1; }
                http_sink_schreiben(&sink, koerper_chunk, un);
                body_gesamt += un;
            }
            if (chunked ? cz.fertig : (content_length != CL_KEIN && body_gesamt >= content_length)) break;
            if (sink.st_abbr) break;
            n = tr_lesen(modus, h, koerper_chunk, sizeof(koerper_chunk));
        }
        if (n > 0) { /* fertig, naechste Runde stellt vollstaendig fest */ } else if (n == -2 || n == -1) {
            /* Verbindung zu: ohne Content-Length/Chunked ist das das normale Ende. */
            vollstaendig = chunked ? (cz.fertig || cz.phase == 3) : (content_length == CL_KEIN || body_gesamt >= content_length);
            ende_grund = 5; ende_n = n;
            break;
        }
    }

    int behalten = modus != 2 && darf_pool && vollstaendig && !ueberschuss && !server_schliesst && ende_grund == 0 &&
                   (chunked || content_length != CL_KEIN) && (ist_https ? tls_ist_offen(h) : tcp_ist_offen(h));
    if (behalten) pool_ablegen(dev, ist_https, host, port, h);
    else tr_schliessen(modus, h);

    if (!vollstaendig) netz_diag("HTTP unvollst. (2=still 3=Zeit 4=Abbruch 5=zu) Grund,Bytes:", 0, ende_grund, (long)sink.len);
    if (!vollstaendig) {   /* Entwicklung: warum endete der Abruf vor dem Ende? (nur serielle Schnittstelle) */
        char z[200]; int zn = 0; const char* m = "[http] Antwort unvollstaendig: Grund=";
        while (*m) z[zn++] = *m++;
        z[zn++] = (char)('0' + ende_grund);
        const char* m2 = " (2=5s ohne Daten, 3=Gesamtzeit, 4=Abbruch, 5=Verbindung zu), Bytes=";
        while (*m2) z[zn++] = *m2++;
        zn = zahl_anhaengen(z, zn, sink.len, sizeof z);
        const char* m3 = ", chunked="; while (*m3) z[zn++] = *m3++;
        z[zn++] = chunked ? '1' : '0';
        const char* m4 = ", content_length="; while (*m4) z[zn++] = *m4++;
        zn = zahl_anhaengen(z, zn, (uint32_t)content_length, sizeof z);
        const char* m5 = ", Ticks="; while (*m5) z[zn++] = *m5++;
        zn = zahl_anhaengen(z, zn, (uint32_t)(timer_get_ticks() - start_gesamt), sizeof z);
        const char* m6 = ", n="; while (*m6) z[zn++] = *m6++;
        zn = zahl_anhaengen(z, zn, (uint32_t)(ende_n < 0 ? -ende_n : ende_n), sizeof z);
        if (ende_n < 0) z[zn++] = '-';
        z[zn++] = '\n'; z[zn] = 0; serial_debug_print(z);
    }
    if (komp_puffer) {
        uint32_t entpackt = 0;
        int r = kodierung == 2 ? brotli_entpacken(komp_puffer, sink.len, koerper_puffer, koerper_puffer_groesse, &entpackt)
                               : inflate_entpacken(komp_puffer, sink.len, koerper_puffer, koerper_puffer_groesse, &entpackt, kodierung == 0 ? 2 : 1);
        if (r != 0) sink.abgeschnitten = 1;   /* Ausgabe voll oder Datenfehler: das bisher Entpackte bleibt, die Antwort gilt als unvollstaendig */
        sink.len = entpackt;
        kfree(komp_puffer);
    }
    antwort_out->body_len = CX->strom ? (uint32_t)sink.summe : sink.len;
    if (CX->strom) CX->strom->gesamt = sink.summe;
    antwort_out->body_abgeschnitten = (sink.abgeschnitten || !vollstaendig) ? 1 : 0;

    return 1;
}

/* Nur EINE HTTP-Anfrage gleichzeitig (gemeinsamer statischer Kopfpuffer, eine TLS-Konfiguration):
 * kommt waehrend der Browser-Hintergrundtask laedt eine zweite (Seitenaufruf, wget ...), wartet sie
 * hier kooperativ, bis die erste fertig oder abgebrochen ist. */
static void http_belegen(struct http_ctx* CX) {
    uint64_t start = timer_get_ticks();
    while (g_http_belegt && timer_get_ticks() - start < 4000) {
        timer_lebenszeichen();
        int lt = kernel_lock_ganz_freigeben();
        task_yield();
        __asm__ volatile("pause");
        kernel_lock_wieder_holen(lt);
    }
    g_http_belegt = 1;
    pool_aufraeumen();
}

static int http_anfrage(struct netdev* dev, const char* methode, const char* url,
                        const char* content_type, const void* body, uint32_t body_len,
                        uint8_t* koerper_puffer, uint32_t koerper_puffer_groesse,
                        struct http_antwort* antwort_out, int redirects_uebrig) {
    DEFCX;
    g_ua_jetzt = 0;
    int ok = http_anfrage_einmal(dev, methode, url, content_type, body, body_len, koerper_puffer, koerper_puffer_groesse, antwort_out, redirects_uebrig);
    if (ok && antwort_out->status_code == 403 && methode[0] == 'G' && !(body && body_len)) {
        /* Viele Server sperren unbekannte Browserkennungen mit 403: einmal mit der kompatiblen Kennung wiederholen. */
        g_ua_jetzt = 1; g_ua_wiederholt++;
        ok = http_anfrage_einmal(dev, methode, url, content_type, body, body_len, koerper_puffer, koerper_puffer_groesse, antwort_out, redirects_uebrig);
        g_ua_jetzt = 0;
    }
    return ok;
}

void http_pruefer_setzen(int (*fn)(int status, const char* kopf_roh)) {
    DEFCX;
    CX->pruefer = fn; CX->pruefer_task = task_current_id();
}

/* Koerper an den Aufrufer weiterreichen (Dateien beliebiger Groesse, ohne Puffer, ohne Gesamtzeitgrenze). */
int http_get_strom(struct netdev* dev, const char* url, struct http_strom* st, struct http_antwort* antwort_out) {
    DEFCX;
    http_belegen(CX);
    g_http_fehler = HTTP_OK;
    st->gesamt = 0;
    CX->strom = st;
    int r = http_anfrage(dev, "GET", url, 0, 0, 0, 0, 0, antwort_out, HTTP_MAX_REDIRECTS);
    CX->strom = 0;
    g_http_belegt = 0; g_zusatz[0] = 0; g_ua_eigen[0] = 0;
    return r;
}

void http_cache_modus_setzen(int modus) { DEFCX; CX->cache_modus = modus; }

static int zusatz_hat(const char* z, const char* name) {   /* Kopfzeile "name:" in den Zusatzzeilen (ohne Gross/Klein) */
    int nl = (int)strlen(name);
    for (int i = 0; z[i]; i++) {
        if (i > 0 && z[i - 1] != '\n') continue;
        int ok = 1;
        for (int j = 0; j < nl; j++) { char c = z[i + j]; if (c >= 'A' && c <= 'Z') c += 32; if (c != name[j]) { ok = 0; break; } }
        if (ok && z[i + nl] == ':') return 1;
    }
    return 0;
}

/* Antwort aus dem Zwischenspeicher wie eine Netzantwort abliefern */
static int hc_ausliefern(struct http_ctx* CX, const struct hc_treffer* t, uint8_t* puffer, uint32_t cap, struct http_antwort* a, const char* url) {
    memset(a, 0, sizeof *a);
    int q = 0; while (t->end_url[q] && q < HTTP_MAX_URL - 1) { g_letzte_url[q] = t->end_url[q]; q++; } g_letzte_url[q] = 0;
    int kl = t->kopf_len < (int)sizeof g_kopf_roh - 1 ? t->kopf_len : (int)sizeof g_kopf_roh - 1;
    memcpy(g_kopf_roh, t->kopf, (size_t)kl); g_kopf_roh[kl] = 0; g_kopf_roh_len = kl;
    a->status_code = 200;
    int li = hlog_start("SPEICHER", url, 0)   /* Anzeige: aus dem Zwischenspeicher */;
    if (CX->pruefer && CX->pruefer_task == task_current_id() && CX->pruefer(200, g_kopf_roh)) { a->download = 1; hlog_ende(li, 200, 1); return 1; }
    uint32_t n = t->koerper_len < cap ? t->koerper_len : cap;
    if (n) memcpy(puffer, t->koerper, n);
    a->body_len = n; a->body_abgeschnitten = t->koerper_len > cap;
    hlog_ende(li, 200, 1);
    return 1;
}

int http_get(struct netdev* dev, const char* url,
             uint8_t* koerper_puffer, uint32_t koerper_puffer_groesse,
             struct http_antwort* antwort_out) {
    DEFCX;
    http_belegen(CX);
    g_http_fehler = HTTP_OK;
    /* HTTP-Zwischenspeicher (httpcache.c): nicht bei Teilbereichen, Anmeldedaten oder ausdruecklichem Abschalten */
    int modus = CX->cache_modus; CX->cache_modus = 0;
    int cachebar = modus != 2 && koerper_puffer && !zusatz_hat(g_zusatz, "range") && !zusatz_hat(g_zusatz, "authorization")
                   && !zusatz_hat(g_zusatz, "if-none-match") && !zusatz_hat(g_zusatz, "if-modified-since")
                   && !strstr(g_zusatz, "no-store") && !strstr(g_zusatz, "no-cache");
    struct hc_treffer t;
    int hc = cachebar ? hc_suchen(url, &t) : HC_FEHLT;
    if (hc == HC_FRISCH && modus == 1) hc = (t.etag || t.last_modified) ? HC_PRUEFEN : HC_FEHLT;
    if (hc == HC_FRISCH) {
        int r = hc_ausliefern(CX, &t, koerper_puffer, koerper_puffer_groesse, antwort_out, url);
        g_http_belegt = 0; g_zusatz[0] = 0; g_ua_eigen[0] = 0;
        return r;
    }
    if (hc == HC_PRUEFEN) {   /* bedingte Anfrage */
        int zl = (int)strlen(g_zusatz);
        if (t.etag && zl + (int)strlen(t.etag) + 20 < (int)sizeof g_zusatz) {
            zl = anhaengen(g_zusatz, zl, "If-None-Match: ", sizeof g_zusatz); zl = anhaengen(g_zusatz, zl, t.etag, sizeof g_zusatz); zl = anhaengen(g_zusatz, zl, "\r\n", sizeof g_zusatz);
        }
        if (t.last_modified && zl + (int)strlen(t.last_modified) + 24 < (int)sizeof g_zusatz) {
            zl = anhaengen(g_zusatz, zl, "If-Modified-Since: ", sizeof g_zusatz); zl = anhaengen(g_zusatz, zl, t.last_modified, sizeof g_zusatz); zl = anhaengen(g_zusatz, zl, "\r\n", sizeof g_zusatz);
        }
    }
    int r = http_anfrage(dev, "GET", url, 0, 0, 0, koerper_puffer, koerper_puffer_groesse, antwort_out, HTTP_MAX_REDIRECTS);
    if (r && hc == HC_PRUEFEN && antwort_out->status_code == 304) {
        hc_bestaetigt(url, g_kopf_roh, g_kopf_roh_len);
        if (hc_suchen(url, &t) != HC_FEHLT) r = hc_ausliefern(CX, &t, koerper_puffer, koerper_puffer_groesse, antwort_out, url);
    } else if (r && cachebar && antwort_out->status_code == 200 && !antwort_out->body_abgeschnitten && !antwort_out->download) {
        hc_speichern(url, g_letzte_url, g_kopf_roh, g_kopf_roh_len, koerper_puffer, antwort_out->body_len);
    } else if (r && cachebar && antwort_out->status_code >= 400) {
        hc_entfernen(url);
    }
    g_http_belegt = 0; g_zusatz[0] = 0; g_ua_eigen[0] = 0;
    return r;
}

int http_post(struct netdev* dev, const char* url, const char* content_type,
              const void* anfrage_body, uint32_t anfrage_body_len,
              uint8_t* koerper_puffer, uint32_t koerper_puffer_groesse,
              struct http_antwort* antwort_out) {
    DEFCX;
    http_belegen(CX);
    g_http_fehler = HTTP_OK;
    const char* meth = g_methode_neu ? g_methode_neu : "POST"; g_methode_neu = 0;
    int r = http_anfrage(dev, meth, url, content_type, anfrage_body, anfrage_body_len,
                         koerper_puffer, koerper_puffer_groesse, antwort_out, HTTP_MAX_REDIRECTS);
    g_http_belegt = 0; g_zusatz[0] = 0; g_ua_eigen[0] = 0;
    return r;
}
