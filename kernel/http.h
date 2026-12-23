/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HTTP_H
#define HTTP_H

#include <stdint.h>
#include "netdev.h"

/*
 * HTTP/HTTPS-Client (Phase 8b fuer HTTP, Phase 11 fuer HTTPS-Anbindung).
 *
 * https://-URLs werden jetzt genauso behandelt wie http://-URLs —
 * einzig der Transport wechselt von tcp_*() auf tls_*() (siehe
 * tls.h), inklusive echter Zertifikatspruefung gegen unsere
 * eingebettete Vertrauensbasis (kernel/mozilla_root_zertifikate.c,
 * eine bewusste Teilmenge von 6 der meistgenutzten Wurzeln, nicht
 * alle ~140 Mozilla-Zertifikate — siehe kernel/thirdparty/mbedtls/
 * VENDOR.md). Eine HTTPS-Verbindung zu einem Server, dessen
 * Zertifikatskette nicht zu einer unserer Wurzeln passt, schlaegt
 * deshalb bewusst fehl, statt unsicher durchzulassen.
 *
 * Arbeitsweise: streamt den Body (auch chunked) in den Puffer des
 * Aufrufers, bis die Antwortlaenge erreicht ist, die Gegenseite die
 * Verbindung schliesst (FIN) oder ein Timeout eintritt (5 s ohne Daten,
 * 30 s gesamt). GET-Anfragen behalten die Verbindung (Keep-Alive, bis zu
 * 8 gemerkte Verbindungen, 4 s Leerlauf), wenn die Antwort sicher zu Ende
 * gelesen wurde; alle anderen Anfragen senden "Connection: close".
 *
 * Es laeuft immer nur EINE Anfrage gleichzeitig (gemeinsamer interner
 * Kopfpuffer, siehe http.c): http_get()/http_post() serialisieren
 * sich selbst — eine zweite Anfrage aus einer anderen Task (z.B. der
 * Browser-Bild-Task und ein Seitenaufruf) wartet kooperativ, bis die
 * erste fertig oder abgebrochen ist (netdev_bg_abbrechen(), siehe
 * netdev.h).
 */

/* Wird bei jeder Anfrage als "User-Agent:"-Kopfzeile mitgeschickt
 * (siehe http.c) und im Netzwerk-Applet der Systemsteuerung
 * angezeigt (programme.c, netcfg_paint()) — eine einzige, gemeinsame
 * Konstante, damit Anzeige und tatsaechlich gesendeter Wert nie
 * auseinanderlaufen koennen. Bewusst NICHT im Applet aenderbar (nur
 * angezeigt) — sonst koennte sich Win95OS faelschlich als ein
 * anderer Browser ausgeben, was dem Grundsatz "ehrlich, kein
 * Vortaeuschen" widerspraeche. */
#include "version.h"
#define HTTP_USER_AGENT "Win95OS-Browser/3.0 (Win95OS " WIN95OS_VERSION "; x86_64)"
/* Kompatible Kennung: Viele Seiten (Cloudflare u.a.) antworten auf unbekannte Kennungen mit 403. Bei Status 403 wird ein GET einmal mit
 * dieser Kennung wiederholt; die eigene Kennung steht am Ende. */
#define HTTP_USER_AGENT_KOMPAT "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36 Win95OS-Browser/3.0 (Win95OS " WIN95OS_VERSION ")"
int http_ua_wiederholungen(void);
void http_pool_leeren(void);                                  /* alle gemerkten Verbindungen schliessen */
int http_pool_statistik(int* treffer, int* neu, int* stale);   /* Wiederverwendet / neu aufgebaut / veraltet verworfen (Diagnose) */   /* Anzahl der Wiederholungen nach Status 403 (Diagnose) */

/* Letzte Anfragen als Text (eine je Zeile) fuer die Anzeige hinter "Details >>" */
int http_log_text(char* out, int max);

struct http_antwort {
    int      status_code;   /* z.B. 200, 404 — 0 bei Verbindungs-/Parse-Fehler */
    uint32_t body_len;      /* tatsaechlich in den Aufrufer-Puffer geschriebene Bytes */
    int      body_abgeschnitten;   /* 1 = Antwort war groesser als der uebergebene Puffer */
    int      download;             /* 1 = der Download-Pruefer hat die Antwort als Datei erkannt (Koerper nicht gelesen), 2 = vom Strom-Aufrufer abgelehnt */
};

/* Lädt eine "http://host[:port]/pfad"- oder "https://host[:port]/pfad"-
 * URL per GET. Loest den
 * Hostnamen bei Bedarf per DNS auf (dns_aufloesen()), folgt bis zu 5
 * Weiterleitungen (301/302/303/307/308 mit Location-Header). Der
 * Antwortkoerper landet in koerper_puffer (bis koerper_puffer_groesse
 * Byte, Rest wird verworfen — siehe body_abgeschnitten).
 * Rueckgabe: 1 = Anfrage wurde durchgefuehrt (antwort_out->status_code
 * gueltig, auch bei 4xx/5xx), 0 = Netzwerk-/URL-Fehler (kein
 * status_code verfuegbar). */
/* Bestaetigter Fingerabdruck fuer https://host:port (eigenes Zertifikat, z. B. verschluesselte Win95OS-Dateifreigabe) */
void http_pin_setzen(const char* host, uint16_t port, const uint8_t fp[32]);
void http_pin_entfernen(const char* host, uint16_t port);
int  http_pin_vorhanden(const char* host, uint16_t port);

int http_get(struct netdev* dev, const char* url,
             uint8_t* koerper_puffer, uint32_t koerper_puffer_groesse,
             struct http_antwort* antwort_out);

/* Download-Pruefer: wird fuer die AUFRUFENDE Task nach dem Antwortkopf (2xx, nach Weiterleitungen) gerufen; liefert er 1, liest http_get() den
 * Koerper nicht, schliesst die Verbindung und meldet antwort->download = 1. kopf_roh: Kopfzeilen nach der Statuszeile, durch CRLF getrennt. 0 loescht. */
void http_pruefer_setzen(int (*fn)(int status, const char* kopf_roh));
/* HTTP-Zwischenspeicher (httpcache.c) fuer den NAECHSTEN http_get() dieser Task: 0 normal, 1 frische Eintraege trotzdem beim
 * Server bestaetigen lassen (Neu laden), 2 am Zwischenspeicher vorbei (weder lesen noch speichern). */
void http_cache_modus_setzen(int modus);

/* Strom-Abruf (Dateien): der Koerper geht in Stuecken an daten() statt in einen Puffer; Laenge ohne Obergrenze (64 Bit), keine Gesamtzeitgrenze
 * (nur 5 s ohne Daten). kopf() sieht Status, Content-Length (0xFFFF...F = unbekannt/chunked) und Kopfzeilen und kann mit != 0 ablehnen
 * (antwort->download = 2). daten() != 0 bricht ab. Nach dem Aufruf: st->gesamt = gelieferte Nutzbytes; antwort->body_abgeschnitten = 1, wenn die
 * Antwort nicht vollstaendig ankam. Fortsetzen: Kopfzeile "Range: bytes=N-" ueber http_zusatz_setzen() (dann unkomprimiert). */
struct http_strom {
    int (*kopf)(void* u, int status, uint64_t laenge, const char* kopf_roh);
    int (*daten)(void* u, const uint8_t* d, uint32_t n);
    void* u;
    uint64_t gesamt;
};
int http_get_strom(struct netdev* dev, const char* url, struct http_strom* st, struct http_antwort* antwort_out);

/* POST mit rohem Anfragekoerper (z.B. "application/x-www-form-urlencoded"
 * oder "application/json" als content_type). Weiterleitungen wie im Browser:
 * 301/302/303 laden die neue Adresse per GET (ohne Koerper), 307/308 wiederholen
 * den POST mit demselben Koerper. */
int http_post(struct netdev* dev, const char* url, const char* content_type,
              const void* anfrage_body, uint32_t anfrage_body_len,
              uint8_t* koerper_puffer, uint32_t koerper_puffer_groesse,
              struct http_antwort* antwort_out);

/* Grund des letzten Fehlschlags von http_get()/http_post() (Rueckgabe 0) */
enum { HTTP_OK = 0, HTTP_FEHLER_URL, HTTP_FEHLER_DNS, HTTP_FEHLER_VERBINDUNG, HTTP_FEHLER_TLS,
       HTTP_FEHLER_KEINE_ANTWORT, HTTP_FEHLER_ABGEBROCHEN };
int http_letzter_fehler(void);
/* Satz zum letzten Fehlschlag (nur Tatsachen). Rueckgabe: Laenge, 0 = kein Fehler. */
int http_fehler_text(char* out, int max);
/* Adresse der zuletzt gestellten Anfrage - nach Weiterleitungen die endgueltige. Gilt bis zur
 * naechsten Anfrage (es laeuft immer nur eine). */
const char* http_letzte_url(void);

/* Haken fuer Cookies und Zusatz-Kopfzeilen (siehe cookies.c, browser.c):
 *  - http_kopf_hook: liefert vor jeder Anfrage (auch nach Weiterleitungen) Kopfzeilen, jede mit "\r\n" am Ende (z.B. "Cookie: a=b\r\n"), oder 0.
 *  - http_setcookie_hook: wird fuer jede "Set-Cookie"-Kopfzeile jeder Antwort (auch Weiterleitungen) gerufen.
 *  - http_zusatz_setzen: Kopfzeilen fuer die NAECHSTE Anfrage (danach geloescht), z.B. von fetch() (Content-Type wird getrennt uebergeben).
 *  - http_antwort_kopf: Rohe Kopfzeilen der letzten (endgueltigen) Antwort, Rueckgabe = Laenge. */
extern const char* (*http_kopf_hook)(const char* host, const char* pfad, int https);
extern void (*http_setcookie_hook)(const char* host, const char* pfad, int https, const char* wert);
void http_zusatz_setzen(const char* zeilen);
void http_ua_setzen(const char* ua);       /* eigene Kennung fuer die naechste Anfrage (danach geloescht) */
void http_methode_setzen(const char* m);   /* "PUT"/"PATCH"/"DELETE" fuer den naechsten http_post() */
int  http_antwort_kopf(char* out, int max);
void http_synth_setzen(const char* url, const char* kopf);   /* Antwort eines Service Workers: Adresse + Kopf ("Name: Wert\n") */
void http_synth_fehler(void);

/* Netzdiagnose fuer den Browser ("Details >>"): die letzten Ereignisse (DNS-Fehlschlag mit Grund, abgebrochene Downloads, Speicher).
 * netz_diag(a, b, x, y) haengt eine Zeile "a b x y" an (b darf 0 sein, x/y = -1: weglassen). */
void netz_diag(const char* a, const char* b, long x, long y);
const char* netz_diag_text(void);

/* Eigener Kontext fuer die aufrufende Task (Hilfs-Task fuer Parallelladen): ihre Anfragen laufen unabhaengig von den uebrigen.
 * abbruch_flag (darf 0 sein): sobald *abbruch_flag != 0 ist, brechen die Wartezeiten dieser Task ab. 0 = ok. */
int  http_ctx_anmelden(volatile int* abbruch_flag);
void http_ctx_abmelden(void);

#endif /* HTTP_H */
