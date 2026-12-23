/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "dl.h"
#include "http.h"
#include "netdev.h"
#include "task.h"
#include "smp_lock.h"
#include "heap.h"
#include "string.h"
#include "timer.h"
#include "serial.h"
#include "vfs.h"
#include "browserdaten.h"

#define DL_PUF (256u * 1024u)
#define DL_URL 1024
#define DL_VERSUCHE 8

static struct {
    char url[DL_URL];
    char pfad[VFS_MAX_PATH];
    uint64_t erwartet;                 /* Gesamtlaenge, 0 = unbekannt */
    uint64_t fertig;                   /* empfangene Nutzbytes (Puffer + Platte) */
    volatile int aktiv;
    volatile int abbruch;
    volatile int fatal;                /* nicht wiederholbarer Fehler */
    int fd, teil, geteilt, teile_max;
    uint64_t teil_fuell;
    uint8_t* puf; uint32_t pn;
    uint64_t t_start, t_rate; uint64_t b_rate; uint32_t rate;     /* Geschwindigkeit: gleitend, Byte/s */
    int versuch, wiederaufnahmen;
    char name[100];
    char meldung[260];                 /* Ergebnis des letzten Downloads */
    char fehler[200];                  /* Grund des Abbruchs */
    char details[400];
    unsigned version;
    int oeffnen;                       /* nach Erfolg im passenden Programm oeffnen (PDF im Browser) */
} D;
static int g_pdf_antwort;               /* der letzte Pruefer-Aufruf galt einer PDF-Antwort ohne 'attachment' */
static volatile int g_oeffnen_bereit; static char g_oeffnen_pfad[260], g_oeffnen_name[100];

static char g_text[300];

static void kopieren(char* d, int max, const char* s) { int i = 0; while (s && s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int anh(char* d, int p, int max, const char* s) { while (s && *s && p < max - 1) d[p++] = *s++; d[p] = 0; return p; }
static int anh_zahl(char* d, int p, int max, uint64_t v) { char t[24]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 22); while (n && p < max - 1) d[p++] = t[--n]; d[p] = 0; return p; }

void dl_groesse_text(uint64_t b, char* out, int max) {
    const char* e; uint64_t g, z;                       /* g: ganzer Teil, z: Zehntel/Hundertstel */
    if (b >= (1ull << 30)) { e = " GB"; g = b >> 30; z = ((b & ((1ull << 30) - 1)) * 100) >> 30; }
    else if (b >= (1ull << 20)) { e = " MB"; g = b >> 20; z = ((b & ((1ull << 20) - 1)) * 100) >> 20; }
    else if (b >= 1024) { e = " KB"; g = b >> 10; z = ((b & 1023) * 100) >> 10; }
    else { e = " Byte"; g = b; z = 0; }
    int p = anh_zahl(out, 0, max, g);
    if (b >= 1024) { p = anh(out, p, max, ","); if (z < 10) p = anh(out, p, max, "0"); p = anh_zahl(out, p, max, z); }
    anh(out, p, max, e);
}

/* ─── Kopfzeilen lesen ─── */
static int gl(char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
/* Wert der Kopfzeile name (klein, mit ':') in kopf_roh; Rueckgabe: Zeiger auf den Wert (nach Leerzeichen) oder 0; len = Laenge bis Zeilenende */
static const char* kopf_wert(const char* kopf, const char* name, int* len) {
    const char* p = kopf;
    while (p && *p) {
        const char* z = p; int ok = 1; const char* n = name;
        while (*n) { if (gl(*z) != *n) { ok = 0; break; } z++; n++; }
        if (ok) {
            while (*z == ' ' || *z == '\t') z++;
            int l = 0; while (z[l] && z[l] != '\r' && z[l] != '\n') l++;
            *len = l; return z;
        }
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    return 0;
}
static int enthaelt(const char* s, int l, const char* t) {
    int tl = (int)strlen(t);
    for (int i = 0; i + tl <= l; i++) { int ok = 1; for (int k = 0; k < tl; k++) if (gl(s[i + k]) != t[k]) { ok = 0; break; } if (ok) return 1; }
    return 0;
}
static int beginnt(const char* s, int l, const char* t) { int tl = (int)strlen(t); if (l < tl) return 0; for (int k = 0; k < tl; k++) if (gl(s[k]) != t[k]) return 0; return 1; }

int dl_ist_datei(int status, const char* kopf) {
    g_pdf_antwort = 0;
    if (status < 200 || status >= 300 || status == 204 || status == 206) return 0;
    int l = 0;
    const char* cd = kopf_wert(kopf, "content-disposition:", &l);
    if (cd && enthaelt(cd, l, "attachment")) return 1;
    const char* ct = kopf_wert(kopf, "content-type:", &l);
    if (!ct || l == 0) return 0;
    int n = 0; while (n < l && ct[n] != ';' && ct[n] != ' ') n++;          /* nur Typ/Untertyp */
    static const char* seite[] = { "text/", "image/", "audio/", "video/", "application/xhtml", "application/xml", "application/json", "application/ld+json",
        "application/javascript", "application/x-javascript", "application/ecmascript", "application/wasm", "application/pdf", "application/rss+xml",
        "application/atom+xml", "application/manifest+json", "application/x-www-form-urlencoded", "application/vnd.apple.mpegurl", "application/dash+xml", "message/", 0 };
    if (beginnt(ct, n, "application/pdf")) { g_pdf_antwort = 1; return 1; }   /* PDF: laden und in PDF.ELF oeffnen (kein Speichern-Dialog) */
    for (int i = 0; seite[i]; i++) if (beginnt(ct, n, seite[i])) return 0;
    return 1;
}

uint64_t dl_laenge_aus_kopf(const char* kopf) {
    int l = 0; const char* v = kopf_wert(kopf, "content-length:", &l);
    uint64_t r = 0; if (!v) return 0;
    for (int i = 0; i < l && v[i] >= '0' && v[i] <= '9'; i++) r = r * 10 + (uint64_t)(v[i] - '0');
    return r;
}

static int hexw(char c) { if (c >= '0' && c <= '9') return c - '0'; c = (char)gl(c); if (c >= 'a' && c <= 'f') return c - 'a' + 10; return -1; }

/* Dateinamen bereinigen: UTF-8 -> Latin-1 (Schrift), verbotene Zeichen -> '_' */
static void name_bereinigen(char* s) {
    int o = 0;
    for (int i = 0; s[i] && o < 99; ) {
        unsigned char c = (unsigned char)s[i];
        unsigned cp;
        if (c < 0x80) { cp = c; i++; }
        else if ((c & 0xE0) == 0xC0 && s[i + 1]) { cp = ((c & 0x1Fu) << 6) | ((unsigned char)s[i + 1] & 0x3Fu); i += 2; }
        else if ((c & 0xF0) == 0xE0 && s[i + 1] && s[i + 2]) { cp = 0x100; i += 3; }
        else if ((c & 0xF8) == 0xF0 && s[i + 1] && s[i + 2] && s[i + 3]) { cp = 0x100; i += 4; }
        else { cp = c; i++; }
        if (cp >= 0x100 || cp < 32 || cp == '\\' || cp == '/' || cp == ':' || cp == '*' || cp == '?' || cp == '"' || cp == '<' || cp == '>' || cp == '|') cp = '_';
        s[o++] = (char)cp;
    }
    s[o] = 0;
    int a = 0; while (s[a] == ' ' || s[a] == '.') a++;
    if (a) { int k = 0; while (s[a + k]) { s[k] = s[a + k]; k++; } s[k] = 0; o = k; }
    while (o > 0 && (s[o - 1] == ' ' || s[o - 1] == '.')) s[--o] = 0;
}

void dl_name_ermitteln(const char* kopf, const char* url, char* out, int max) {
    char t[260]; t[0] = 0; int l = 0;
    const char* cd = kopf ? kopf_wert(kopf, "content-disposition:", &l) : 0;
    if (cd) {
        /* filename*=UTF-8''%xx.. hat Vorrang, sonst filename="..." / filename=... */
        for (int i = 0; i + 10 <= l; i++) {
            if (beginnt(cd + i, l - i, "filename*=")) {
                int p = i + 10; while (p < l && cd[p] != '\'') p++; p++; while (p < l && cd[p] != '\'') p++; p++;      /* Zeichensatz'Sprache' ueberspringen */
                int o = 0;
                while (p < l && cd[p] != ';' && o < 250) {
                    if (cd[p] == '%' && p + 2 < l + 0 && hexw(cd[p + 1]) >= 0 && hexw(cd[p + 2]) >= 0) { t[o++] = (char)(hexw(cd[p + 1]) * 16 + hexw(cd[p + 2])); p += 3; }
                    else t[o++] = cd[p++];
                }
                t[o] = 0; break;
            }
        }
        if (!t[0]) for (int i = 0; i + 9 <= l; i++) {
            if (beginnt(cd + i, l - i, "filename=") && (i == 0 || cd[i - 1] != '*')) {
                int p = i + 9, o = 0; int q = (p < l && cd[p] == '"'); if (q) p++;
                while (p < l && o < 250 && ((q && cd[p] != '"') || (!q && cd[p] != ';' && cd[p] != ' '))) t[o++] = cd[p++];
                t[o] = 0; break;
            }
        }
    }
    if (!t[0] && url) {                                                    /* letzter Pfadteil der Adresse */
        const char* e = url; while (*e && *e != '?' && *e != '#') e++;
        const char* s = e; while (s > url && s[-1] != '/') s--;
        if (s > url && s[-1] == '/' && !(s >= url + 2 && s[-2] == '/' && s[-3] == ':') ) {
            int o = 0;
            for (const char* p = s; p < e && o < 250; ) {
                if (*p == '%' && hexw(p[1]) >= 0 && hexw(p[2]) >= 0) { t[o++] = (char)(hexw(p[1]) * 16 + hexw(p[2])); p += 3; }
                else t[o++] = *p++;
            }
            t[o] = 0;
        }
    }
    name_bereinigen(t);
    if (!t[0]) kopieren(t, sizeof t, "download");
    kopieren(out, max, t);
}

/* ─── Platte ─── */
static void teil_pfad(int nr, char* out) {
    int p = anh(out, 0, VFS_MAX_PATH, D.pfad);
    char e[6] = { '.', (char)('0' + (nr / 100) % 10), (char)('0' + (nr / 10) % 10), (char)('0' + nr % 10), 0 };
    anh(out, p, VFS_MAX_PATH, e);
}

static void fehler_setzen(const char* t) { if (!D.fehler[0]) kopieren(D.fehler, sizeof D.fehler, t); D.fatal = 1; }

static int teil_oeffnen(void) {
    char p[VFS_MAX_PATH];
    if (D.geteilt) teil_pfad(D.teil, p); else kopieren(p, sizeof p, D.pfad);
    if (vfs_exists(p)) vfs_delete(p);
    if (vfs_create(p) != 0) { fehler_setzen("Die Datei konnte nicht angelegt werden."); return 0; }
    D.fd = vfs_open(p);
    if (D.fd < 0) { fehler_setzen("Die Datei konnte nicht geoeffnet werden."); return 0; }
    D.teil_fuell = 0;
    if (!D.geteilt) D.teil = 1;
    if (D.teil > D.teile_max) D.teile_max = D.teil;
    return 1;
}

/* Teilgroesse fuer das Ziel: nur FAT32 braucht Teile (max. 4 GB - 1 pro Datei, wir schneiden bei 2 GB); exFAT und
 * Netzlaufwerke nehmen die Datei am Stueck (vfs_max_dateigroesse()). */
static uint64_t teil_bytes(void) { return vfs_max_dateigroesse(D.pfad) == ~0ull ? ~0ull : DL_TEIL_BYTES; }

static void teil_schliessen(void) { if (D.fd >= 0) { vfs_close(D.fd); D.fd = -1; } }

/* Dateiname ohne Ordner */
static const char* nur_name(const char* p) { const char* n = p; for (; *p; p++) if (*p == '\\' || *p == '/') n = p + 1; return n; }

static int leeren(void) {
    uint32_t o = 0;
    while (o < D.pn) {
        if (D.fd < 0 && !teil_oeffnen()) return 0;
        uint64_t platz = teil_bytes() - D.teil_fuell;
        if (platz == 0) {                                                  /* Teil voll und es kommt mehr: naechster Teil */
            teil_schliessen();
            if (!D.geteilt) {                                              /* Laenge war unbekannt: erste Datei wird NAME.001 */
                char n1[VFS_MAX_PATH]; teil_pfad(1, n1);
                if (vfs_exists(n1)) vfs_delete(n1);
                if (vfs_rename(D.pfad, nur_name(n1)) != 0) { fehler_setzen("Die Datei konnte nicht in Teile umbenannt werden."); return 0; }
                D.geteilt = 1; D.teil = 1;
            }
            D.teil++;
            if (!teil_oeffnen()) return 0;
            continue;
        }
        uint32_t k = D.pn - o; if ((uint64_t)k > platz) k = (uint32_t)platz;
        if (vfs_write(D.fd, D.puf + o, k) != (int)k) { fehler_setzen("Schreiben fehlgeschlagen (Datentraeger voll oder nicht beschreibbar)."); return 0; }
        D.teil_fuell += k; o += k;
    }
    D.pn = 0;
    return 1;
}

/* ─── Netz ─── */
static int dl_daten(void* u, const uint8_t* d, uint32_t n) {
    (void)u;
    if (D.abbruch || D.fatal) return 1;
    while (n) {
        uint32_t k = DL_PUF - D.pn; if (k > n) k = n;
        memcpy(D.puf + D.pn, d, k);
        D.pn += k; d += k; n -= k; D.fertig += k;
        if (D.pn == DL_PUF && !leeren()) return 1;
    }
    return 0;
}

static uint64_t zahl_nach(const char* s, int l, int* pos) { uint64_t r = 0; int i = *pos; while (i < l && s[i] >= '0' && s[i] <= '9') r = r * 10 + (uint64_t)(s[i++] - '0'); *pos = i; return r; }

static int dl_kopf(void* u, int status, uint64_t laenge, const char* kopf) {
    (void)u;
    if (D.abbruch) return 1;
    if (D.fertig == 0) {
        if (status < 200 || status >= 300) {
            char t[120]; int p = anh(t, 0, sizeof t, "Der Server antwortet mit Status "); p = anh_zahl(t, p, sizeof t, (uint64_t)status); anh(t, p, sizeof t, " statt mit der Datei.");
            fehler_setzen(t); return 1;
        }
        if (laenge != 0xFFFFFFFFFFFFFFFFull) D.erwartet = laenge;
        if (D.erwartet > teil_bytes()) D.geteilt = 1;
        if (D.geteilt && D.teil < 1) D.teil = 1;
        if (D.erwartet) {                                                  /* Platz pruefen */
            uint64_t ges = 0, frei = 0;
            if (D.pfad[1] == ':' && vfs_laufwerk_platz(D.pfad[0], &ges, &frei) == 0 && frei < D.erwartet) {
                char a[32], b[32], t[200]; dl_groesse_text(D.erwartet, a, sizeof a); dl_groesse_text(frei, b, sizeof b);
                int p = anh(t, 0, sizeof t, "Nicht genug freier Platz auf "); t[p++] = D.pfad[0]; t[p] = 0;
                p = anh(t, p, sizeof t, ": Die Datei ist "); p = anh(t, p, sizeof t, a); p = anh(t, p, sizeof t, " gross, frei sind "); p = anh(t, p, sizeof t, b); anh(t, p, sizeof t, ".");
                fehler_setzen(t); return 1;
            }
        }
        return 0;
    }
    /* Fortsetzung: Server muss 206 mit passendem Anfang liefern */
    if (status != 206) { fehler_setzen("Die Verbindung brach ab, und der Server unterstuetzt kein Fortsetzen."); return 1; }
    int l = 0; const char* cr = kopf_wert(kopf, "content-range:", &l);
    int ok = 0;
    if (cr && beginnt(cr, l, "bytes ")) { int p = 6; uint64_t von = zahl_nach(cr, l, &p); ok = (von == D.fertig); }
    if (!ok) { fehler_setzen("Der Server lieferte beim Fortsetzen einen anderen Abschnitt."); return 1; }
    return 0;
}

void dl_groesse_text(uint64_t b, char* out, int max);

static void tempo_aktualisieren(void) {
    uint64_t t = timer_get_ticks();
    if (t - D.t_rate >= 100) {                                             /* je Sekunde (100 Ticks) */
        uint64_t dt = t - D.t_rate; if (!D.t_rate) { D.t_rate = t; D.b_rate = D.fertig; return; }
        D.rate = (uint32_t)((D.fertig - D.b_rate) * 100 / dt);
        D.t_rate = t; D.b_rate = D.fertig; D.version++;
    }
}

static void warten_kurz(void) {
    timer_lebenszeichen();
    int lt = kernel_lock_ganz_freigeben();
    task_yield();
    __asm__ volatile("pause");
    kernel_lock_wieder_holen(lt);
}

static void teile_loeschen(void) {
    teil_schliessen();
    if (D.geteilt) { for (int i = 1; i <= D.teile_max; i++) { char p[VFS_MAX_PATH]; teil_pfad(i, p); if (vfs_exists(p)) vfs_delete(p); } }
    else if (D.teile_max) { if (vfs_exists(D.pfad)) vfs_delete(D.pfad); }
}

static void dl_task(void) {
    kernel_lock();
    int tid = task_current_id();
    netdev_koop_anmelden(tid);
    struct netdev* dev = netdev_default();
    int ctx_ok = (http_ctx_anmelden(&D.abbruch) == 0);
    D.puf = (uint8_t*)kmalloc(DL_PUF);
    if (!dev) fehler_setzen("Keine Netzwerkverbindung (keine Netzwerkkarte bereit).");
    else if (!ctx_ok || !D.puf) fehler_setzen("Zu wenig Arbeitsspeicher fuer den Download.");
    int fertig = 0, ohne_fortschritt = 0;
    while (!D.fatal && !D.abbruch && !fertig) {
        uint64_t vorher = D.fertig;
        struct http_strom st; memset(&st, 0, sizeof st);
        st.kopf = dl_kopf; st.daten = dl_daten;
        struct http_antwort ant; memset(&ant, 0, sizeof ant);
        if (D.fertig > 0) {
            char z[64]; int p = anh(z, 0, sizeof z, "Range: bytes="); p = anh_zahl(z, p, sizeof z, D.fertig); p = anh(z, p, sizeof z, "-\r\n"); (void)p;
            http_zusatz_setzen(z);
        }
        D.versuch++;
        serial_debug_print("[download] Versuch, bisher "); { char z[24]; anh_zahl(z, 0, sizeof z, D.fertig); serial_debug_print(z); } serial_debug_print(" Byte\n");
        int ok = http_get_strom(dev, D.url, &st, &ant);
        if (D.abbruch || D.fatal) break;
        if (ok && ant.download == 0 && !ant.body_abgeschnitten && ant.status_code >= 200 && ant.status_code < 300) {
            if (D.erwartet && D.fertig < D.erwartet) { /* weniger als angekuendigt: wie ein Abbruch behandeln */ }
            else { fertig = 1; break; }
        }
        if (ok && ant.status_code >= 300 && !(ant.status_code == 206)) { char t[120]; int p = anh(t, 0, sizeof t, "Der Server antwortet mit Status "); p = anh_zahl(t, p, sizeof t, (uint64_t)ant.status_code); anh(t, p, sizeof t, "."); fehler_setzen(t); break; }
        /* Verbindung abgerissen: nach kurzer Pause fortsetzen, solange Fortschritt da ist */
        if (D.fertig == vorher) ohne_fortschritt++; else ohne_fortschritt = 0;
        if (ohne_fortschritt >= DL_VERSUCHE) { char t[200]; http_fehler_text(t, sizeof t); fehler_setzen(t[0] ? t : "Die Verbindung wurde unterbrochen."); break; }
        D.wiederaufnahmen++;
        { uint64_t t0 = timer_get_ticks(); while (timer_get_ticks() - t0 < 200 && !D.abbruch) warten_kurz(); }
    }
    if (fertig && !D.fatal) {
        if (D.pn && !leeren()) fertig = 0;
        teil_schliessen();
    }
    char a[32]; dl_groesse_text(D.fertig, a, sizeof a);
    if (fertig && !D.fatal) {
        char m[260]; int p = 0;
        if (D.geteilt) {
            char p1[VFS_MAX_PATH], p2[VFS_MAX_PATH]; teil_pfad(1, p1); teil_pfad(D.teile_max, p2);
            p = anh(m, p, sizeof m, "Gespeichert ("); p = anh(m, p, sizeof m, a); p = anh(m, p, sizeof m, ") in "); p = anh_zahl(m, p, sizeof m, (uint64_t)D.teile_max);
            { char tg[32]; dl_groesse_text(DL_TEIL_BYTES, tg, sizeof tg); p = anh(m, p, sizeof m, " Teilen zu je "); p = anh(m, p, sizeof m, tg); p = anh(m, p, sizeof m, ": "); } p = anh(m, p, sizeof m, p1); p = anh(m, p, sizeof m, " bis "); anh(m, p, sizeof m, nur_name(p2));
        } else {
            p = anh(m, p, sizeof m, "Gespeichert ("); p = anh(m, p, sizeof m, a); p = anh(m, p, sizeof m, "): "); anh(m, p, sizeof m, D.pfad);
        }
        kopieren(D.meldung, sizeof D.meldung, m);
        if (D.oeffnen && !D.geteilt) { kopieren(g_oeffnen_pfad, sizeof g_oeffnen_pfad, D.pfad); kopieren(g_oeffnen_name, sizeof g_oeffnen_name, D.name); g_oeffnen_bereit = 1; }
    } else {
        teile_loeschen();
        char m[260]; int p = anh(m, 0, sizeof m, D.abbruch && !D.fatal ? "Download abgebrochen: " : "Download fehlgeschlagen: ");
        p = anh(m, p, sizeof m, D.name); p = anh(m, p, sizeof m, ".");
        if (D.fehler[0] && !(D.abbruch && !D.fatal)) { p = anh(m, p, sizeof m, " "); p = anh(m, p, sizeof m, D.fehler); }
        p = anh(m, p, sizeof m, " Die unvollstaendige Datei wurde entfernt."); (void)p;
        kopieren(D.meldung, sizeof D.meldung, m);
    }
    {   /* Details: nur auf Wunsch sichtbar */
        char t[400]; int p = anh(t, 0, sizeof t, "Download: Versuche "); p = anh_zahl(t, p, sizeof t, (uint64_t)D.versuch);
        p = anh(t, p, sizeof t, ", Wiederaufnahmen "); p = anh_zahl(t, p, sizeof t, (uint64_t)D.wiederaufnahmen);
        p = anh(t, p, sizeof t, ", Teile "); p = anh_zahl(t, p, sizeof t, (uint64_t)D.teile_max);
        p = anh(t, p, sizeof t, ", Bytes "); p = anh_zahl(t, p, sizeof t, D.fertig); anh(t, p, sizeof t, "\n");
        kopieren(D.details, sizeof D.details, t);
    }
    bd_download_eintragen(fertig && !D.fatal, D.fertig, D.name, D.pfad, D.url);
    serial_debug_print("[download] "); serial_debug_print(D.meldung); serial_debug_print(" | "); serial_debug_print(D.details);
    if (D.puf) { kfree(D.puf); D.puf = 0; }
    if (ctx_ok) http_ctx_abmelden();
    netdev_koop_abmelden(tid);
    D.aktiv = 0; D.version++;
    kernel_unlock();
    task_exit();
}

int dl_starten(const char* url, const char* pfad, uint64_t erwartet) {
    if (D.aktiv) return -1;
    D.fd = -1; D.teil = 0; D.geteilt = 0; D.teile_max = 0; D.teil_fuell = 0; D.pn = 0; D.fertig = 0; D.abbruch = 0; D.fatal = 0;
    D.versuch = 0; D.wiederaufnahmen = 0; D.rate = 0; D.t_rate = 0; D.b_rate = 0; D.fehler[0] = 0; D.meldung[0] = 0; D.details[0] = 0;
    D.erwartet = erwartet; D.oeffnen = 0;
    kopieren(D.url, sizeof D.url, url); kopieren(D.pfad, sizeof D.pfad, pfad);
    kopieren(D.name, sizeof D.name, nur_name(pfad));
    D.t_start = timer_get_ticks();
    D.aktiv = 1; D.version++;
    if (task_create_kernel("download", dl_task) < 0) { D.aktiv = 0; return -2; }
    return 0;
}

int dl_ist_pdf(void) { return g_pdf_antwort; }
int dl_starten_oeffnen(const char* url, const char* pfad, uint64_t erwartet) {
    if (D.aktiv) return -1;
    int r = dl_starten(url, pfad, erwartet); if (r == 0) D.oeffnen = 1; return r;
}
int dl_oeffnen_bereit(char* pfad, int pmax, char* name, int nmax) {
    if (!g_oeffnen_bereit) return 0;
    kopieren(pfad, pmax, g_oeffnen_pfad); kopieren(name, nmax, g_oeffnen_name); g_oeffnen_bereit = 0; return 1;
}
int dl_aktiv(void) { return D.aktiv; }
void dl_abbrechen(void) { if (D.aktiv) { D.abbruch = 1; D.version++; } }
unsigned dl_version(void) { if (D.aktiv) tempo_aktualisieren(); return D.version; }
void dl_meldung_loeschen(void) { if (!D.aktiv && D.meldung[0]) { D.meldung[0] = 0; D.version++; } }
const char* dl_details(void) { return D.details; }

const char* dl_text(void) {
    if (!D.aktiv) return D.meldung;
    char a[32], b[32], r[32];
    int p = anh(g_text, 0, sizeof g_text, D.abbruch ? "Download wird abgebrochen: " : "Download: ");
    p = anh(g_text, p, sizeof g_text, D.name); p = anh(g_text, p, sizeof g_text, "  ");
    dl_groesse_text(D.fertig, a, sizeof a); p = anh(g_text, p, sizeof g_text, a);
    if (D.erwartet) {
        dl_groesse_text(D.erwartet, b, sizeof b); p = anh(g_text, p, sizeof g_text, " von "); p = anh(g_text, p, sizeof g_text, b);
        p = anh(g_text, p, sizeof g_text, " ("); p = anh_zahl(g_text, p, sizeof g_text, (D.fertig >> 10) * 100 / ((D.erwartet >> 10) ? (D.erwartet >> 10) : 1)); p = anh(g_text, p, sizeof g_text, " %)");
    }
    if (D.rate) { dl_groesse_text(D.rate, r, sizeof r); p = anh(g_text, p, sizeof g_text, "  "); p = anh(g_text, p, sizeof g_text, r); p = anh(g_text, p, sizeof g_text, "/s"); }
    if (D.geteilt || D.erwartet > teil_bytes()) { p = anh(g_text, p, sizeof g_text, "  Teil "); p = anh_zahl(g_text, p, sizeof g_text, (uint64_t)(D.teil ? D.teil : 1)); }
    (void)p;
    return g_text;
}
