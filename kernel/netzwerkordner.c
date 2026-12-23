/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "netzwerkordner.h"
#include "tcp.h"
#include "vfs.h"
#include "string.h"
#include "serial.h"
#include "timer.h"
#include "tls.h"
#include "task.h"
#include "smp_lock.h"
#include "netdev.h"

/* Anfrage- UND Antwortpuffer, siehe netzwerkordner.h — bewusst in
 * derselben Groessenordnung wie http.c s HTTP_ANTWORT_PUFFER, nur
 * groesser, weil hier auch ganze (kleine) Dateien reinpassen muessen
 * (Lesen/Schreiben), nicht nur Webseiten-Antworten. Dieselbe
 * dokumentierte Grenze wie ueberall im Projekt: groesser wird
 * abgeschnitten statt abzustuerzen, siehe unten. */
#define NETZ_PUFFER_GROESSE 65536
#define NETZ_TIMEOUT_TICKS 500   /* 5s Gesamtbudget je Anfrage, wie HTTP_TIMEOUT_TICKS in http.c */
#define NETZ_MAX_AKTION 16
#define NETZ_MAX_METHODE 8

static uint8_t g_anfrage_puffer[NETZ_PUFFER_GROESSE];
static uint8_t g_antwort_puffer[NETZ_PUFFER_GROESSE];

/* ─── Kleine Textbau-Helfer — bewusst hier dupliziert statt mit
 * http.c geteilt, siehe dortiger Kommentar bei
 * tcp_segment_pruefsumme() zum selben Prinzip: Client- und
 * Server-Seite bleiben unabhaengig lesbar. ─── */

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

static int zahl64_anhaengen(char* dest, int pos, uint64_t wert, uint32_t max) {
    char rev[24]; int ri = 0;
    if (wert == 0) rev[ri++] = '0';
    while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
    while (ri > 0 && (uint32_t)pos < max - 1) dest[pos++] = rev[--ri];
    dest[pos] = 0;
    return pos;
}

/* Nov 2026: Abfrage-Teil "?ab=<zahl>&n=<zahl>&neu=1" (Win95OS-Clients ab Stufe 3). Aeltere Clients schicken keinen,
 * dann gilt das alte Verhalten (ganze Datei / ganze Liste). */
static int g_q_ab_da, g_q_n_da, g_q_neu;
static uint64_t g_q_ab, g_q_n;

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

/* ─── Server-Zustand ─── */

static int g_horcht = 0;

/* Verschluesselung (HTTPS, Nov 2026): dieselben Anfragen, nur ueber TLS mit der eigenen Identitaet dieser Installation
 * (tls.c, C:\WIN95OS\TLS). Die Gegenseite prueft den Fingerabdruck (Netzlaufwerke) bzw. der Browser zeigt ihn an. */
static int g_tls = 0;
static int g_v = -1;   /* aktuelle Verbindung (tcp_handle oder tls_handle) */

static int v_lesen(void* b, uint16_t n) { return g_tls ? tls_lesen(g_v, b, n) : tcp_lesen(g_v, b, n); }
/* Alles senden, in Stuecken (tcp_senden/tls_senden nehmen hoechstens 65535 Byte). 0 = ok. */
static int v_senden(const void* d, uint32_t n) {
    const uint8_t* p = (const uint8_t*)d;
    while (n > 0) {
        uint16_t t = n > 16384 ? 16384 : (uint16_t)n;
        int r = g_tls ? tls_senden(g_v, p, t, 300) : tcp_senden(g_v, p, t, 300);
        if (r != (int)t) return -1;
        p += t; n -= t;
    }
    return 0;
}
static void v_schliessen(void) { if (g_tls) tls_schliessen(g_v, 100); else tcp_schliessen(g_v, 100); g_v = -1; }

/* /lesen: die Datei wird in Stuecken gesendet statt erst ganz in den Antwortpuffer gelesen (keine 64-KB-Grenze mehr) */
static int g_strom_fd = -1;
static uint64_t g_strom_len;   /* zu sendende Byte aus g_strom_fd (64 Bit: Dateien ueber 4 GB) */

/* Freigabe-Wurzel (Systemsteuerung > Dateifreigabe): ist sie gesetzt, sieht der Client nur diesen Ordner als seine Laufwerks-
 * wurzel. Der Laufwerksbuchstabe, den der Client schickt, wird ignoriert (er ist ja SEIN Buchstabe), und Pfade mit ".." werden
 * abgelehnt. Ohne Wurzel (Shell-Befehl "netzfreigabe start") bleibt es beim alten Verhalten: Pfade gelten wie sie sind. */
static char g_wurzel[VFS_MAX_PATH];
static int g_nur_lesen;
static uint32_t g_anfragen;

void netzwerkordner_wurzel_setzen(const char* wurzel, int nur_lesen) {
    int i = 0;
    if (wurzel) while (wurzel[i] && i < (int)sizeof(g_wurzel) - 1) { g_wurzel[i] = wurzel[i]; i++; }
    while (i > 3 && g_wurzel[i - 1] == '\\') i--;      /* "C:\Ordner\" -> "C:\Ordner"; die Laufwerkswurzel "C:\" bleibt */
    g_wurzel[i] = 0;
    g_nur_lesen = nur_lesen ? 1 : 0;
    g_anfragen = 0;
}
uint32_t netzwerkordner_anfragen(void) { return g_anfragen; }
int netzwerkordner_laeuft(void) { return g_horcht; }

/* "Z:\a\b" -> "<wurzel>\a\b"; 0, wenn der Pfad ausbrechen wuerde */
static int wurzel_abbilden(const char* pfad, char* aus) {
    const char* rest = pfad;
    if (rest[0] && rest[1] == ':') rest += 2;
    for (const char* p = rest; *p; p++) {
        if (*p == ':') return 0;
        if (*p == '.' && p[1] == '.' && (p == rest || p[-1] == '\\') && (p[2] == 0 || p[2] == '\\')) return 0;
    }
    int n = 0;
    for (const char* w = g_wurzel; *w && n < VFS_MAX_PATH - 1; w++) aus[n++] = *w;
    if (n > 0 && aus[n - 1] == '\\' && *rest == '\\') n--;   /* keine doppelten Trennstriche an der Laufwerkswurzel */
    for (; *rest && n < VFS_MAX_PATH - 1; rest++) aus[n++] = *rest;
    if (n > 3 && aus[n - 1] == '\\') n--;   /* "C:\\Freigabe\\" (Wurzel der Freigabe) -> ohne abschliessenden Strich */
    aus[n] = 0;
    return 1;
}
void netzwerkordner_server_starten(struct netdev* dev, uint16_t port) {
    g_tls = 0;
    tcp_listen(dev, port);
    g_horcht = 1;
}

/* Hintergrund-Task (Systemsteuerung > Dateifreigabe): bedient eine Anfrage nach der anderen, gibt beim Warten auf das Netz
 * die Kernel-Sperre ab (netdev_koop_anmelden) - eine grosse Datei haelt so die Oberflaeche nicht an. */
static volatile int g_dienst_stop = 0, g_dienst_laeuft = 0;
static struct netdev* g_dienst_dev;
static uint16_t g_dienst_port;

static void dienst_task(void) {
    kernel_lock();
    int tid = task_current_id();
    netdev_koop_anmelden(tid);
    if (g_tls) tls_horchen(g_dienst_dev, g_dienst_port); else tcp_listen(g_dienst_dev, g_dienst_port);
    g_horcht = 1;
    while (!g_dienst_stop) {
        if (!netzwerkordner_server_bedienen(20)) netdev_bg_schritt();
    }
    tcp_horchen_beenden();
    g_horcht = 0;
    netdev_koop_abmelden(tid);
    g_dienst_laeuft = 0;
    kernel_unlock();
    task_exit();
}

int netzwerkordner_dienst_starten(struct netdev* dev, uint16_t port, int tls) {
    if (g_dienst_laeuft) return g_dienst_stop ? -1 : 0;   /* alte Task beendet sich gerade noch */
    if (tls) {
        uint8_t fp[32];
        if (tls_server_fingerabdruck(fp) != 0) return -2;   /* keine eigene Identitaet: nicht stillschweigend unverschluesselt */
    }
    g_tls = tls ? 1 : 0;
    g_dienst_dev = dev; g_dienst_port = port; g_dienst_stop = 0; g_dienst_laeuft = 1;
    if (task_create_kernel("dateifreigabe", dienst_task) < 0) { g_dienst_laeuft = 0; return -1; }
    g_horcht = 1;
    return 0;
}
int netzwerkordner_dienst_aktiv(void) { return g_dienst_laeuft; }
int netzwerkordner_verschluesselt(void) { return g_tls; }

void netzwerkordner_server_stoppen(void) {
    if (g_dienst_laeuft) { g_dienst_stop = 1; g_horcht = 0; return; }   /* die Task beendet das Lauschen selbst */
    tcp_horchen_beenden();
    g_horcht = 0;
}

/* ─── Anfrage-Parsing ─── */

/* Durchsucht die Kopfzeilen zwischen dem Ende der Anfragezeile und
 * body_start nach "Content-Length:". 0, falls keiner vorhanden ist
 * (z.B. GET ohne Koerper) — genau wie bei http.c s Antwort-Parsing. */
static uint32_t content_length_ermitteln(const uint8_t* puf, uint32_t body_start) {
    uint32_t i = 0;
    while (i + 1 < body_start && !(puf[i] == '\r' && puf[i + 1] == '\n')) i++;
    if (i + 1 >= body_start) return 0;
    i += 2;   /* Anfragezeile ueberspringen, Kopfzeilen beginnen hier */

    uint32_t content_length = 0;
    while (i < body_start) {
        uint32_t zeile_start = i;
        uint32_t k = i;
        while (k + 1 < body_start && !(puf[k] == '\r' && puf[k + 1] == '\n')) k++;
        if (k == zeile_start) break;   /* Leerzeile erreicht */

        uint32_t doppelpunkt = zeile_start;
        while (doppelpunkt < k && puf[doppelpunkt] != ':') doppelpunkt++;
        if (doppelpunkt < k) {
            uint32_t name_len = doppelpunkt - zeile_start;
            uint32_t wert_start = doppelpunkt + 1;
            while (wert_start < k && puf[wert_start] == ' ') wert_start++;
            if (header_name_gleich(puf + zeile_start, name_len, "content-length")) {
                content_length = 0;
                for (uint32_t x = wert_start; x < k; x++) {
                    if (puf[x] < '0' || puf[x] > '9') break;
                    content_length = content_length * 10 + (uint32_t)(puf[x] - '0');
                }
            }
        }
        i = k + 2;
    }
    return content_length;
}

static int hexziffer(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Anfragezeile "METHODE /aktion/LW:/rest HTTP/1.1" zerlegen. Siehe
 * netzwerkordner.h fuer das URL-Schema und die dokumentierten
 * Einschraenkungen (kein URL-Decoding, keine Query-Strings). 0 =
 * ungueltig (400), 1 = geparst. */
static int anfrage_kopf_parsen(const char* puf, char* methode_out, char* aktion_out, char* pfad_out) {
    int i = 0, m = 0;
    while (puf[i] && puf[i] != ' ' && m < NETZ_MAX_METHODE - 1) methode_out[m++] = puf[i++];
    methode_out[m] = 0;
    if (puf[i] != ' ') return 0;
    i++;

    if (puf[i] != '/') return 0;
    i++;
    if (puf[i] == ' ') {   /* "GET / HTTP/1.1" (Browser): Wurzel der Freigabe als Seite */
        memcpy(aktion_out, "ansehen", 8);
        pfad_out[0] = 'C'; pfad_out[1] = ':'; pfad_out[2] = '\\'; pfad_out[3] = 0;
        return 1;
    }
    int a = 0;
    while (puf[i] && puf[i] != '/' && puf[i] != ' ' && a < NETZ_MAX_AKTION - 1) aktion_out[a++] = puf[i++];
    aktion_out[a] = 0;
    if (puf[i] != '/') return 0;   /* Aktion muss von einem Pfad gefolgt sein */
    i++;

    char rest[VFS_MAX_PATH];
    int r = 0;
    while (puf[i] && puf[i] != ' ' && puf[i] != '?' && r < (int)sizeof(rest) - 1) {
        /* %XX (Browser kodieren z. B. Leerzeichen als %20); Win95OS-Clients schicken Namen roh */
        char c = puf[i];
        if (c == '%' && hexziffer(puf[i + 1]) >= 0 && hexziffer(puf[i + 2]) >= 0) {
            c = (char)(hexziffer(puf[i + 1]) * 16 + hexziffer(puf[i + 2]));
            i += 3;
            if (c == 0) return 0;
        } else i++;
        rest[r++] = c;
    }
    g_q_ab_da = g_q_n_da = g_q_neu = 0; g_q_ab = g_q_n = 0;
    if (puf[i] == '?') {   /* Abfrage-Teil: ab=, n=, neu= (alles andere wird uebergangen) */
        i++;
        while (puf[i] && puf[i] != ' ') {
            char k[8]; int kl = 0;
            while (puf[i] && puf[i] != '=' && puf[i] != '&' && puf[i] != ' ') { if (kl < 7) k[kl++] = puf[i]; i++; }
            k[kl] = 0;
            uint64_t w = 0; int da = 0;
            if (puf[i] == '=') { i++; while (puf[i] >= '0' && puf[i] <= '9') { w = w * 10 + (uint64_t)(puf[i] - '0'); i++; da = 1; } }
            while (puf[i] && puf[i] != '&' && puf[i] != ' ') i++;
            if (puf[i] == '&') i++;
            if (!strcmp(k, "ab") && da) { g_q_ab = w; g_q_ab_da = 1; }
            else if (!strcmp(k, "n") && da) { g_q_n = w; g_q_n_da = 1; }
            else if (!strcmp(k, "neu") && da) g_q_neu = w ? 1 : 0;
        }
    }
    while (puf[i] && puf[i] != ' ') i++;
    rest[r] = 0;
    if (puf[i] != ' ') return 0;   /* muss von " HTTP/1.x" gefolgt sein */

    if (r < 2 || rest[1] != ':') return 0;   /* Laufwerksbuchstabe ":" erwartet */

    int p = 0;
    for (int x = 0; x < r && p < VFS_MAX_PATH - 1; x++) {
        pfad_out[p++] = (rest[x] == '/') ? '\\' : rest[x];
    }
    pfad_out[p] = 0;
    if (p == 2) { pfad_out[p++] = '\\'; pfad_out[p] = 0; }              /* "C:" -> "C:\" (Wurzel) */
    else if (p > 3 && pfad_out[p - 1] == '\\') { pfad_out[p - 1] = 0; } /* ueberzaehliges Trailing "\" weg, Wurzel bleibt unangetastet */

    return 1;
}

/* ─── Aktionen — jede fuellt g_antwort_puffer (fuer "lesen"/"liste")
 * oder einen kurzen Statustext, setzt status_out/content_type_out/
 * antwort_len_out. ─── */

static const char* status_text(int code) {
    switch (code) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 409: return "Conflict";
        default:  return "Internal Server Error";
    }
}

static uint32_t text_antwort(const char* text) {
    uint32_t len = (uint32_t)strlen(text);
    if (len > NETZ_PUFFER_GROESSE) len = NETZ_PUFFER_GROESSE;
    memcpy(g_antwort_puffer, text, len);
    return len;
}

/* Inhaltstyp nach Endung, damit ein Browser Bilder/Texte/PDF direkt zeigt; sonst Download. */
static const char* inhaltstyp(const char* pfad) {
    const char* p = pfad; const char* punkt = 0;
    for (; *p; p++) { if (*p == '.') punkt = p; if (*p == '\\') punkt = 0; }
    if (!punkt) return "application/octet-stream";
    char e[8]; int n = 0;
    for (p = punkt + 1; *p && n < 7; p++) e[n++] = (*p >= 'A' && *p <= 'Z') ? (char)(*p + 32) : *p;
    e[n] = 0;
    if (!strcmp(e, "txt") || !strcmp(e, "ini") || !strcmp(e, "log") || !strcmp(e, "bat") || !strcmp(e, "c") || !strcmp(e, "h")) return "text/plain; charset=iso-8859-1";
    if (!strcmp(e, "htm") || !strcmp(e, "html")) return "text/html";
    if (!strcmp(e, "png")) return "image/png";
    if (!strcmp(e, "jpg") || !strcmp(e, "jpeg")) return "image/jpeg";
    if (!strcmp(e, "gif")) return "image/gif";
    if (!strcmp(e, "bmp")) return "image/bmp";
    if (!strcmp(e, "pdf")) return "application/pdf";
    if (!strcmp(e, "wav")) return "audio/wav";
    if (!strcmp(e, "mp3")) return "audio/mpeg";
    if (!strcmp(e, "mp4")) return "video/mp4";
    return "application/octet-stream";
}

/* HTML-Seite fuer Browser: Ordnerinhalt mit Links (Ordner -> /ansehen/..., Dateien -> /lesen/...). sicht = der Pfad, wie
 * der Client ihn sieht (vor der Abbildung auf die Freigabe-Wurzel), pfad = der echte Pfad. Nur lesen. */
static int html_text(int p, const char* t) {
    for (; *t && (uint32_t)p < NETZ_PUFFER_GROESSE - 8; t++) {
        const char* r = 0;
        if (*t == '&') r = "&amp;"; else if (*t == '<') r = "&lt;"; else if (*t == '>') r = "&gt;"; else if (*t == '"') r = "&quot;";
        if (r) p = anhaengen((char*)g_antwort_puffer, p, r, NETZ_PUFFER_GROESSE);
        else g_antwort_puffer[p++] = (uint8_t)*t;
    }
    g_antwort_puffer[p] = 0;
    return p;
}
static int url_text(int p, const char* t) {   /* Pfad als URL: "\" -> "/", alles ausser A-Z a-z 0-9 - _ . ~ / : als %XX */
    static const char hx[] = "0123456789ABCDEF";
    for (; *t && (uint32_t)p < NETZ_PUFFER_GROESSE - 8; t++) {
        unsigned char c = (unsigned char)(*t == '\\' ? '/' : *t);
        int frei = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~' || c == '/' || c == ':';
        if (frei) g_antwort_puffer[p++] = c;
        else { g_antwort_puffer[p++] = '%'; g_antwort_puffer[p++] = (uint8_t)hx[c >> 4]; g_antwort_puffer[p++] = (uint8_t)hx[c & 15]; }
    }
    g_antwort_puffer[p] = 0;
    return p;
}
static void aktion_ansehen(const char* methode, const char* sicht, const char* pfad,
                           int* status_out, const char** content_type_out, uint32_t* antwort_len_out) {
    if (strcmp(methode, "GET") != 0) { *status_out = 405; *antwort_len_out = text_antwort("Nur GET."); return; }
    int dh = vfs_opendir(pfad);
    if (dh < 0) { *status_out = 404; *antwort_len_out = text_antwort("Ordner nicht gefunden."); return; }
    char* b = (char*)g_antwort_puffer;
    int p = 0;
    p = anhaengen(b, p, "<!doctype html><html><head><meta charset=\"iso-8859-1\"><title>Win95OS-Freigabe</title>"
                        "<style>body{font-family:sans-serif;background:#c0c0c0;margin:16px}a{color:#000080}"
                        "td{padding:2px 12px 2px 0}</style></head><body><h3>", NETZ_PUFFER_GROESSE);
    p = html_text(p, sicht);
    p = anhaengen(b, p, "</h3><table>", NETZ_PUFFER_GROESSE);
    /* Ein Ordner hoeher (nicht ueber die Wurzel hinaus) */
    int sl = (int)strlen(sicht);
    if (sl > 3) {
        int k = sl; while (k > 3 && sicht[k - 1] != '\\') k--;
        char oben[VFS_MAX_PATH]; int m = k > 3 ? k - 1 : 3; if (m >= VFS_MAX_PATH) m = VFS_MAX_PATH - 1;
        memcpy(oben, sicht, (size_t)m); oben[m] = 0;
        p = anhaengen(b, p, "<tr><td><a href=\"/ansehen/", NETZ_PUFFER_GROESSE);
        p = url_text(p, oben);
        p = anhaengen(b, p, "\">..</a></td><td></td></tr>", NETZ_PUFFER_GROESSE);
    }
    struct vfs_dirent e;
    while (vfs_readdir(dh, &e) == 0 && (uint32_t)p < NETZ_PUFFER_GROESSE - 1024) {
        if (!strcmp(e.name, ".") || !strcmp(e.name, "..")) continue;
        int ordner = (e.attributes & VFS_ATTR_DIRECTORY) != 0;
        char ziel[VFS_MAX_PATH]; int z = 0;
        for (const char* q = sicht; *q && z < VFS_MAX_PATH - 2; q++) ziel[z++] = *q;
        if (z > 0 && ziel[z - 1] != '\\') ziel[z++] = '\\';
        for (const char* q = e.name; *q && z < VFS_MAX_PATH - 1; q++) ziel[z++] = *q;
        ziel[z] = 0;
        p = anhaengen(b, p, ordner ? "<tr><td><a href=\"/ansehen/" : "<tr><td><a href=\"/lesen/", NETZ_PUFFER_GROESSE);
        p = url_text(p, ziel);
        p = anhaengen(b, p, "\">", NETZ_PUFFER_GROESSE);
        p = html_text(p, e.name);
        if (ordner) p = anhaengen(b, p, "\\", NETZ_PUFFER_GROESSE);
        p = anhaengen(b, p, "</a></td><td>", NETZ_PUFFER_GROESSE);
        if (!ordner) { p = zahl64_anhaengen(b, p, e.groesse ? e.groesse : e.size, NETZ_PUFFER_GROESSE); p = anhaengen(b, p, " Byte", NETZ_PUFFER_GROESSE); }
        p = anhaengen(b, p, "</td></tr>", NETZ_PUFFER_GROESSE);
    }
    vfs_closedir(dh);
    p = anhaengen(b, p, "</table><p><small>Win95OS-Dateifreigabe (nur lesen im Browser)</small></p></body></html>", NETZ_PUFFER_GROESSE);
    *status_out = 200;
    *content_type_out = "text/html; charset=iso-8859-1";
    *antwort_len_out = (uint32_t)p;
}

static void aktion_liste(const char* methode, const char* pfad,
                         int* status_out, const char** content_type_out, uint32_t* antwort_len_out) {
    if (strcmp(methode, "GET") != 0) { *status_out = 405; *antwort_len_out = text_antwort("Nur GET."); return; }

    int dh = vfs_opendir(pfad);
    if (dh < 0) { *status_out = 404; *antwort_len_out = text_antwort("Ordner nicht gefunden."); return; }

    /* Zeile: name \t groesse (64 Bit) \t attribute (hex) \t datum \t zeit (FAT-Format, seit Nov 2026; aeltere Clients lesen
     * nach den Attributen nicht weiter). Mit "?ab=N" (neue Clients): Eintraege ab Nummer N, so viele wie in eine Antwort
     * passen, dann eine Schlusszeile "*WEITER*\t<naechste Nummer>" bzw. "*ENDE*". Ohne "?ab" wie frueher alles auf einmal
     * (bei sehr grossen Ordnern abgeschnitten). */
    uint32_t len = 0, nr = 0;
    uint32_t grenze = g_q_ab_da ? 15000 : NETZ_PUFFER_GROESSE;   /* neue Clients lesen hoechstens 16 KB je Antwort */
    int weiter = 0;
    struct vfs_dirent e;
    while (vfs_readdir(dh, &e) == 0) {
        if (g_q_ab_da && nr++ < g_q_ab) continue;
        char z[VFS_MAX_NAME + 80]; int p = 0;
        p = anhaengen(z, p, e.name, sizeof z);
        p = anhaengen(z, p, "\t", sizeof z);
        p = zahl64_anhaengen(z, p, e.groesse ? e.groesse : e.size, sizeof z);
        p = anhaengen(z, p, "\t", sizeof z);
        char hex[3];
        hex[0] = "0123456789ABCDEF"[(e.attributes >> 4) & 0xF];
        hex[1] = "0123456789ABCDEF"[e.attributes & 0xF];
        hex[2] = 0;
        p = anhaengen(z, p, hex, sizeof z);
        p = anhaengen(z, p, "\t", sizeof z);
        p = zahl_anhaengen(z, p, e.date, sizeof z);
        p = anhaengen(z, p, "\t", sizeof z);
        p = zahl_anhaengen(z, p, e.time, sizeof z);
        p = anhaengen(z, p, "\n", sizeof z);
        if (len + (uint32_t)p + 32 > grenze) { weiter = 1; break; }
        memcpy(g_antwort_puffer + len, z, (size_t)p);
        len += (uint32_t)p;
    }
    vfs_closedir(dh);
    if (g_q_ab_da) {
        char z[40]; int p = 0;
        if (weiter) { p = anhaengen(z, p, "*WEITER*\t", sizeof z); p = zahl_anhaengen(z, p, nr - 1, sizeof z); }
        else p = anhaengen(z, p, "*ENDE*", sizeof z);
        p = anhaengen(z, p, "\n", sizeof z);
        memcpy(g_antwort_puffer + len, z, (size_t)p); len += (uint32_t)p;
    }

    *status_out = 200;
    *content_type_out = "text/plain";
    *antwort_len_out = len;
}

static void aktion_lesen(const char* methode, const char* pfad,
                         int* status_out, const char** content_type_out, uint32_t* antwort_len_out) {
    if (strcmp(methode, "GET") != 0) { *status_out = 405; *antwort_len_out = text_antwort("Nur GET."); return; }

    struct vfs_dirent e;
    if (vfs_stat(pfad, &e) != 0 || (e.attributes & VFS_ATTR_DIRECTORY)) { *status_out = 404; *antwort_len_out = text_antwort("Datei nicht gefunden."); return; }
    int fd = vfs_open(pfad);
    if (fd < 0) { *status_out = 404; *antwort_len_out = text_antwort("Datei nicht gefunden."); return; }

    /* Gesendet wird beim Antworten in Stuecken (antwort_senden), nicht hier - so gibt es keine Groessengrenze. */
    uint64_t gr = e.groesse ? e.groesse : e.size;
    g_strom_fd = fd;
    g_strom_len = gr;
    if (g_q_ab_da || g_q_n_da) {   /* Nov 2026: nur ein Bereich (neue Clients, auch Dateien ueber 4 GB) */
        uint64_t ab = g_q_ab > gr ? gr : g_q_ab;
        uint64_t n = g_q_n_da ? g_q_n : gr - ab;
        if (n > gr - ab) n = gr - ab;
        if (vfs_seek(fd, (int64_t)ab, 0) < 0) n = 0;
        g_strom_len = n;
    }
    *status_out = 200;
    *content_type_out = inhaltstyp(pfad);
    *antwort_len_out = 0;   /* Laenge steht in g_strom_len (64 Bit) */
}

/* Nov 2026: Groesse einer Datei als Dezimalzahl ("groesse"); daran erkennen neue Clients auch einen neuen Server */
static void aktion_groesse(const char* methode, const char* pfad,
                           int* status_out, const char** content_type_out, uint32_t* antwort_len_out) {
    (void)content_type_out;
    if (strcmp(methode, "GET") != 0) { *status_out = 405; *antwort_len_out = text_antwort("Nur GET."); return; }
    struct vfs_dirent e;
    if (vfs_stat(pfad, &e) != 0 || (e.attributes & VFS_ATTR_DIRECTORY)) { *status_out = 404; *antwort_len_out = text_antwort("Datei nicht gefunden."); return; }
    char z[24]; zahl64_anhaengen(z, 0, e.groesse ? e.groesse : e.size, sizeof z);
    *status_out = 200;
    *antwort_len_out = text_antwort(z);
}

/* Nov 2026: Stueck an Position schreiben ("schreibenab?ab=N", mit "&neu=1" wird die Datei vorher leer angelegt) -
 * so lassen sich beliebig grosse Dateien in Stuecken uebertragen. Dahinter Liegendes bleibt. */
static void aktion_schreibenab(const char* methode, const char* pfad,
                               const uint8_t* body, uint32_t body_len,
                               int* status_out, const char** content_type_out, uint32_t* antwort_len_out) {
    (void)content_type_out;
    if (strcmp(methode, "POST") != 0) { *status_out = 405; *antwort_len_out = text_antwort("Nur POST."); return; }
    if (!g_q_ab_da) { *status_out = 400; *antwort_len_out = text_antwort("ab= fehlt."); return; }
    struct vfs_dirent e;
    int da = vfs_stat(pfad, &e) == 0;
    if (da && (e.attributes & VFS_ATTR_DIRECTORY)) { *status_out = 400; *antwort_len_out = text_antwort("Ist ein Ordner."); return; }
    if (g_q_neu && da) { vfs_delete(pfad); da = 0; }
    if (!da && vfs_create(pfad) != 0) { *status_out = 500; *antwort_len_out = text_antwort("Anlegen fehlgeschlagen."); return; }
    int fd = vfs_open(pfad);
    if (fd < 0) { *status_out = 500; *antwort_len_out = text_antwort("Oeffnen fehlgeschlagen."); return; }
    int geschrieben = 0;
    if (body_len > 0) {
        if (vfs_seek(fd, (int64_t)g_q_ab, 0) < 0) geschrieben = -1;
        else geschrieben = vfs_write(fd, body, body_len);
    }
    vfs_close(fd);
    if (geschrieben < 0 || (uint32_t)geschrieben != body_len) {
        *status_out = 500; *antwort_len_out = text_antwort("Schreiben unvollstaendig (Platte voll oder Datei zu gross fuer das Dateisystem?).");
        return;
    }
    *status_out = 200;
    *antwort_len_out = text_antwort("OK");
}

static void aktion_schreiben(const char* methode, const char* pfad,
                             const uint8_t* body, uint32_t body_len,
                             int* status_out, const char** content_type_out, uint32_t* antwort_len_out) {
    (void)content_type_out;
    if (strcmp(methode, "POST") != 0) { *status_out = 405; *antwort_len_out = text_antwort("Nur POST."); return; }

    struct vfs_dirent e;
    if (vfs_stat(pfad, &e) == 0) {
        if (e.attributes & VFS_ATTR_DIRECTORY) { *status_out = 400; *antwort_len_out = text_antwort("Ist ein Ordner."); return; }
        /* Bestehende Datei erst loeschen statt ueberschreiben — die
         * VFS-API kennt kein truncate(), vfs_write() vergroessert
         * f->size nur, verkleinert es nie (siehe vfs.c). Ohne das
         * bliebe bei kuerzerem neuen Inhalt der alte Rest stehen. */
        vfs_delete(pfad);
    }
    if (vfs_create(pfad) != 0) { *status_out = 500; *antwort_len_out = text_antwort("Anlegen fehlgeschlagen."); return; }

    int fd = vfs_open(pfad);
    if (fd < 0) { *status_out = 500; *antwort_len_out = text_antwort("Oeffnen fehlgeschlagen."); return; }

    int geschrieben = 0;
    if (body_len > 0) geschrieben = vfs_write(fd, body, body_len);
    vfs_close(fd);

    if (geschrieben < 0 || (uint32_t)geschrieben != body_len) {
        *status_out = 500; *antwort_len_out = text_antwort("Schreiben unvollstaendig.");
        return;
    }
    *status_out = 200;
    *antwort_len_out = text_antwort("OK");
}

static void aktion_loeschen(const char* methode, const char* pfad,
                            int* status_out, const char** content_type_out, uint32_t* antwort_len_out) {
    (void)content_type_out;
    if (strcmp(methode, "POST") != 0) { *status_out = 405; *antwort_len_out = text_antwort("Nur POST."); return; }

    int r = vfs_delete(pfad);
    if (r == 0) { *status_out = 200; *antwort_len_out = text_antwort("OK"); }
    else if (r == -2) { *status_out = 409; *antwort_len_out = text_antwort("Ordner nicht leer."); }
    else { *status_out = 404; *antwort_len_out = text_antwort("Nicht gefunden."); }
}

static void aktion_umbenennen(const char* methode, const char* pfad,
                              const uint8_t* body, uint32_t body_len,
                              int* status_out, const char** content_type_out, uint32_t* antwort_len_out) {
    (void)content_type_out;
    if (strcmp(methode, "POST") != 0) { *status_out = 405; *antwort_len_out = text_antwort("Nur POST."); return; }
    if (body_len == 0) { *status_out = 400; *antwort_len_out = text_antwort("Neuer Name fehlt (Body)."); return; }

    char neuer_name[VFS_MAX_NAME];
    uint32_t nl = body_len;
    if (nl > sizeof(neuer_name) - 1) nl = sizeof(neuer_name) - 1;
    memcpy(neuer_name, body, nl);
    neuer_name[nl] = 0;

    int r = vfs_rename(pfad, neuer_name);
    if (r == 0) { *status_out = 200; *antwort_len_out = text_antwort("OK"); }
    else { *status_out = 404; *antwort_len_out = text_antwort("Nicht gefunden."); }
}

static void aktion_mkdir(const char* methode, const char* pfad,
                         int* status_out, const char** content_type_out, uint32_t* antwort_len_out) {
    (void)content_type_out;
    if (strcmp(methode, "POST") != 0) { *status_out = 405; *antwort_len_out = text_antwort("Nur POST."); return; }

    int r = vfs_mkdir(pfad);
    if (r == 0) { *status_out = 200; *antwort_len_out = text_antwort("OK"); }
    else { *status_out = 500; *antwort_len_out = text_antwort("Anlegen fehlgeschlagen."); }
}

static void anfrage_bearbeiten(const char* methode, const char* aktion, const char* pfad,
                               const uint8_t* body, uint32_t body_len,
                               int* status_out, const char** content_type_out, uint32_t* antwort_len_out) {
    *content_type_out = "text/plain";   /* Vorgabe, "lesen" setzt es selbst um */

    const char* sicht = pfad;
    char abgebildet[VFS_MAX_PATH];
    if (g_wurzel[0]) {
        if (!wurzel_abbilden(pfad, abgebildet)) { *status_out = 403; *antwort_len_out = text_antwort("Pfad nicht erlaubt."); return; }
        if (g_nur_lesen && strcmp(aktion, "liste") != 0 && strcmp(aktion, "lesen") != 0 && strcmp(aktion, "ansehen") != 0 &&
            strcmp(aktion, "groesse") != 0) {
            *status_out = 403; *antwort_len_out = text_antwort("Diese Freigabe ist nur zum Lesen."); return;
        }
        pfad = abgebildet;
    }

    if (strcmp(aktion, "liste") == 0) aktion_liste(methode, pfad, status_out, content_type_out, antwort_len_out);
    else if (strcmp(aktion, "ansehen") == 0) aktion_ansehen(methode, sicht, pfad, status_out, content_type_out, antwort_len_out);
    else if (strcmp(aktion, "lesen") == 0) aktion_lesen(methode, pfad, status_out, content_type_out, antwort_len_out);
    else if (strcmp(aktion, "schreiben") == 0) aktion_schreiben(methode, pfad, body, body_len, status_out, content_type_out, antwort_len_out);
    else if (strcmp(aktion, "loeschen") == 0) aktion_loeschen(methode, pfad, status_out, content_type_out, antwort_len_out);
    else if (strcmp(aktion, "umbenennen") == 0) aktion_umbenennen(methode, pfad, body, body_len, status_out, content_type_out, antwort_len_out);
    else if (strcmp(aktion, "mkdir") == 0) aktion_mkdir(methode, pfad, status_out, content_type_out, antwort_len_out);
    else if (strcmp(aktion, "groesse") == 0) aktion_groesse(methode, pfad, status_out, content_type_out, antwort_len_out);
    else if (strcmp(aktion, "schreibenab") == 0) aktion_schreibenab(methode, pfad, body, body_len, status_out, content_type_out, antwort_len_out);
    else { *status_out = 404; *antwort_len_out = text_antwort("Unbekannte Aktion."); }
}

static void antwort_senden(int status_code, const char* content_type, uint32_t body_len) {
    char kopf[240];
    uint64_t laenge = g_strom_fd >= 0 ? g_strom_len : body_len;
    int p = 0;
    p = anhaengen(kopf, p, "HTTP/1.1 ", sizeof(kopf));
    p = zahl_anhaengen(kopf, p, (uint32_t)status_code, sizeof(kopf));
    p = anhaengen(kopf, p, " ", sizeof(kopf));
    p = anhaengen(kopf, p, status_text(status_code), sizeof(kopf));
    p = anhaengen(kopf, p, "\r\nContent-Type: ", sizeof(kopf));
    p = anhaengen(kopf, p, content_type, sizeof(kopf));
    p = anhaengen(kopf, p, "\r\nContent-Length: ", sizeof(kopf));
    p = zahl64_anhaengen(kopf, p, laenge, sizeof(kopf));
    p = anhaengen(kopf, p, "\r\nConnection: close\r\n\r\n", sizeof(kopf));

    if (v_senden(kopf, (uint32_t)p) != 0) { if (g_strom_fd >= 0) { vfs_close(g_strom_fd); g_strom_fd = -1; } return; }
    if (g_strom_fd >= 0) {
        /* Datei in Stuecken: lesen, senden, bis body_len erreicht ist (bricht die Verbindung ab, endet es hier) */
        uint64_t rest = laenge;
        while (rest > 0) {
            uint32_t t = rest > NETZ_PUFFER_GROESSE ? NETZ_PUFFER_GROESSE : (uint32_t)rest;
            int n = vfs_read(g_strom_fd, g_antwort_puffer, t);
            if (n <= 0) break;
            if (v_senden(g_antwort_puffer, (uint32_t)n) != 0) break;
            rest -= (uint32_t)n;
        }
        vfs_close(g_strom_fd);
        g_strom_fd = -1;
        return;
    }
    if (body_len > 0) v_senden(g_antwort_puffer, body_len);
}

int netzwerkordner_server_bedienen(uint64_t timeout_ticks) {
    if (!g_horcht) return 0;

    if (g_tls) {
        g_v = tls_annehmen(timeout_ticks);
        if (g_v < 0) return 0;
        tls_nb_setzen(g_v, 1);   /* Lesen nicht blockierend, wie tcp_lesen() */
    } else {
        g_v = tcp_annehmen(timeout_ticks);
        if (g_v < 0) return 0;
    }
    g_strom_fd = -1;

    uint32_t anfrage_len = 0;
    int headers_komplett = 0;
    uint32_t body_start = 0;
    uint32_t content_length = 0;

    uint64_t start = timer_get_ticks();
    netzwerk_wegpunkt_setzen("netzwerkordner: anfrage lesen");
    while (timer_get_ticks() - start < NETZ_TIMEOUT_TICKS) {
        netdev_poll_alle();
        timer_lebenszeichen();   /* wir warten legitim, kein echter Haenger -- siehe Notbremse in timer.h */

        uint8_t chunk[512];
        int n = v_lesen(chunk, sizeof(chunk));
        if (n > 0) {
            uint32_t platz = NETZ_PUFFER_GROESSE - anfrage_len;
            uint32_t kopieren = (uint32_t)n;
            if (kopieren > platz) kopieren = platz;   /* Anfrage zu gross fuer unseren Puffer — Rest geht verloren, siehe netzwerkordner.h */
            memcpy(g_anfrage_puffer + anfrage_len, chunk, kopieren);
            anfrage_len += kopieren;
        }

        if (!headers_komplett) {
            for (uint32_t i = 0; i + 3 < anfrage_len; i++) {
                if (g_anfrage_puffer[i] == '\r' && g_anfrage_puffer[i + 1] == '\n' &&
                    g_anfrage_puffer[i + 2] == '\r' && g_anfrage_puffer[i + 3] == '\n') {
                    headers_komplett = 1;
                    body_start = i + 4;
                    content_length = content_length_ermitteln(g_anfrage_puffer, body_start);
                    break;
                }
            }
        }

        if (headers_komplett && anfrage_len >= body_start + content_length) break;   /* alles da */
        if (n == -1 || n == -2) break;   /* Verbindung zu Ende (Fehler oder FIN) — mit dem arbeiten, was schon da ist */
    }

    int status_code;
    const char* content_type;
    uint32_t antwort_len;

    if (!headers_komplett) {
        status_code = 400;
        content_type = "text/plain";
        antwort_len = text_antwort("Unvollstaendige Anfrage.");
    } else if (anfrage_len < body_start + content_length) {
        status_code = 400;
        content_type = "text/plain";
        antwort_len = text_antwort("Anfragekoerper unvollstaendig.");
    } else {
        char methode[NETZ_MAX_METHODE];
        char aktion[NETZ_MAX_AKTION];
        char pfad[VFS_MAX_PATH];
        if (!anfrage_kopf_parsen((const char*)g_anfrage_puffer, methode, aktion, pfad)) {
            status_code = 400;
            content_type = "text/plain";
            antwort_len = text_antwort("Ungueltige Anfragezeile.");
        } else {
            anfrage_bearbeiten(methode, aktion, pfad, g_anfrage_puffer + body_start, content_length,
                               &status_code, &content_type, &antwort_len);

            char logzeile[300];
            int lp = 0;
            lp = anhaengen(logzeile, lp, "[netzwerkordner] ", sizeof(logzeile));
            lp = anhaengen(logzeile, lp, methode, sizeof(logzeile));
            lp = anhaengen(logzeile, lp, " ", sizeof(logzeile));
            lp = anhaengen(logzeile, lp, aktion, sizeof(logzeile));
            lp = anhaengen(logzeile, lp, " ", sizeof(logzeile));
            lp = anhaengen(logzeile, lp, pfad, sizeof(logzeile));
            lp = anhaengen(logzeile, lp, " -> ", sizeof(logzeile));
            lp = zahl_anhaengen(logzeile, lp, (uint32_t)status_code, sizeof(logzeile));
            lp = anhaengen(logzeile, lp, "\n", sizeof(logzeile));
            serial_debug_print(logzeile);
        }
    }

    g_anfragen++;
    netzwerk_wegpunkt_setzen("netzwerkordner: antwort senden");
    antwort_senden(status_code, content_type, antwort_len);
    v_schliessen();

    return 1;
}
