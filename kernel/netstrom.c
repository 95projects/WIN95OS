/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "netstrom.h"
#include "netdev.h"
#include "tcp.h"
#include "tls.h"
#include "dns.h"
#include "ip.h"
#include "http.h"
#include "h2.h"
#include "h3.h"
#include "inflate.h"
#include "brotli.h"
#include "task.h"
#include "smp_lock.h"
#include "timer.h"
#include "heap.h"
#include "string.h"
#include "serial.h"
#include "konten.h"
#include "psa/crypto.h"

#define NS_MAX 8
#define NS_URL 700
#define NS_KOPF_MAX 16384
#define NS_Q_MAX (6u << 20)        /* hoechstens so viele ungelesene Bytes je Verbindung, dann wird nicht weiter gelesen */
#define NS_WS_MSG_MAX (16u << 20)  /* groesste WebSocket-Nachricht */

struct ns_msg { struct ns_msg* next; int typ; uint32_t len; uint8_t* d; };

struct ns {
    int belegt, id, art, task;
    volatile int zustand, status, close_code, abbruch, task_laeuft, ereignis, angenommen;
    char url[NS_URL], methode[8], protokolle[200], herkunft[120], protokoll[100], fehler[200];
    char* zusatz; uint8_t* body; int body_len; int cookies;
    char kopf[NS_KOPF_MAX]; int kopf_len;
    struct ns_msg *qh, *qt; uint32_t q_bytes; int q_n;
    struct ns_msg *oh, *ot;             /* WebSocket: zu sendende Rahmen */
    volatile int schliessen_ang; int cl_code; char cl_grund[124];
    int ws_close_gesendet;
};
static struct ns g_ns[NS_MAX];
static int g_ns_naechste = 1;

static struct ns* ns_von_id(int id) { if (id <= 0) return 0; for (int i = 0; i < NS_MAX; i++) if (g_ns[i].belegt && g_ns[i].id == id) return &g_ns[i]; return 0; }

/* ───── kleine Hilfen ───── */
static char kl(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int vor_ci(const char* a, const char* pre) { while (*pre) { if (kl(*a) != kl(*pre)) return 0; a++; pre++; } return 1; }
static int hat_kopf(const char* z, const char* name) {   /* Kopfzeile "name:" am Zeilenanfang vorhanden? */
    if (!z) return 0;
    for (const char* p = z; *p; ) { if (vor_ci(p, name) && p[strlen(name)] == ':') return 1; while (*p && *p != '\n') p++; if (*p) p++; }
    return 0;
}
static void kopieren(char* d, int max, const char* s) { int n = 0; while (s && *s && n < max - 1) d[n++] = *s++; d[n] = 0; }
static int anhaengen(char* d, int pos, int max, const char* s) { while (s && *s && pos < max - 1) d[pos++] = *s++; d[pos] = 0; return pos; }
static int zahl_an(char* d, int pos, int max, unsigned v) { char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n && pos < max - 1) d[pos++] = t[--n]; d[pos] = 0; return pos; }
static void base64(const uint8_t* in, int n, char* out) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int o = 0;
    for (int i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = T[(v >> 18) & 63]; out[o++] = T[(v >> 12) & 63]; out[o++] = i + 1 < n ? T[(v >> 6) & 63] : '='; out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = 0;
}
static uint32_t zufall32(void) { return (uint32_t)(konten_zufallszahl() >> 7); }

static void msg_anhaengen(struct ns* s, struct ns_msg** kopf, struct ns_msg** ende, struct ns_msg* m) {
    m->next = 0; if (*ende) (*ende)->next = m; else *kopf = m; *ende = m;
}
static void ns_push(struct ns* s, int typ, const uint8_t* d, uint32_t len) {
    struct ns_msg* m = (struct ns_msg*)kmalloc(sizeof *m); if (!m) return;
    m->d = (uint8_t*)kmalloc(len ? len : 1); if (!m->d) { kfree(m); return; }
    if (len) memcpy(m->d, d, len);
    m->typ = typ; m->len = len;
    msg_anhaengen(s, &s->qh, &s->qt, m); s->q_bytes += len; s->q_n++; s->ereignis = 1;
}
static void liste_frei(struct ns_msg** kopf, struct ns_msg** ende) {
    struct ns_msg* m = *kopf; while (m) { struct ns_msg* n = m->next; if (m->d) kfree(m->d); kfree(m); m = n; } *kopf = *ende = 0;
}
static void zustand_setzen(struct ns* s, int z) { s->zustand = z; s->ereignis = 1; }
static void fehler_setzen(struct ns* s, const char* t) { if (!s->fehler[0]) kopieren(s->fehler, sizeof s->fehler, t); zustand_setzen(s, 3); }

/* ───── Verbindung (TCP oder TLS) ───── */
struct verb { int https, h, h2v, h2s; };   /* h2v: HTTP/2-Verbindung, h2s: Strom (-1 = keiner) */
static int v_lesen(struct verb* v, uint8_t* b, int n) { if (n > 60000) n = 60000; if (v->h2v >= 0) { if (v->h2s < 0) return -1; return h2_lesen(v->h2s, b, (uint16_t)n); } return v->https ? tls_lesen(v->h, b, (uint16_t)n) : tcp_lesen(v->h, b, (uint16_t)n); }
static int v_schreiben(struct verb* v, const uint8_t* d, uint32_t len) {
    uint32_t g = 0;
    while (g < len) {
        uint32_t k = len - g > 1400 ? 1400 : len - g;
        int n = v->https ? tls_senden(v->h, d + g, (uint16_t)k, 500) : tcp_senden(v->h, d + g, (uint16_t)k, 500);
        if (n <= 0) return -1;
        g += (uint32_t)n;
    }
    return (int)g;
}
static void v_schliessen(struct verb* v) { if (v->h2v >= 0) { if (v->h2s >= 0) h2_strom_fertig(v->h2s); v->h2s = -1; return; } if (v->https) tls_schliessen(v->h, 100); else tcp_schliessen(v->h, 100); }

/* ───── WebSocket-Rahmen ───── */
static struct ns_msg* ws_rahmen(int opcode, const uint8_t* d, uint32_t len) {
    struct ns_msg* m = (struct ns_msg*)kmalloc(sizeof *m); if (!m) return 0;
    uint32_t kopf = 2 + (len >= 126 ? (len > 65535 ? 8 : 2) : 0) + 4;
    m->d = (uint8_t*)kmalloc(kopf + len); if (!m->d) { kfree(m); return 0; }
    uint32_t o = 0; m->d[o++] = (uint8_t)(0x80 | opcode);
    if (len < 126) m->d[o++] = (uint8_t)(0x80 | len);
    else if (len <= 65535) { m->d[o++] = 0x80 | 126; m->d[o++] = (uint8_t)(len >> 8); m->d[o++] = (uint8_t)len; }
    else { m->d[o++] = 0x80 | 127; m->d[o++] = 0; m->d[o++] = 0; m->d[o++] = 0; m->d[o++] = 0; m->d[o++] = (uint8_t)(len >> 24); m->d[o++] = (uint8_t)(len >> 16); m->d[o++] = (uint8_t)(len >> 8); m->d[o++] = (uint8_t)len; }
    uint32_t mk = zufall32(); uint8_t k[4] = { (uint8_t)mk, (uint8_t)(mk >> 8), (uint8_t)(mk >> 16), (uint8_t)(mk >> 24) };
    memcpy(m->d + o, k, 4); o += 4;
    for (uint32_t i = 0; i < len; i++) m->d[o + i] = d[i] ^ k[i & 3];
    m->len = o + len; m->typ = opcode; m->next = 0;
    return m;
}
static void ws_senden_rahmen(struct ns* s, int opcode, const uint8_t* d, uint32_t len) {
    struct ns_msg* m = ws_rahmen(opcode, d, len); if (m) msg_anhaengen(s, &s->oh, &s->ot, m);
}

/* ───── URL ───── */
static int host_an(char* an, int pos, int amax, const char* host) {   /* IPv6-Literal in Klammern */
    int v6 = 0; for (const char* q = host; *q; q++) if (*q == ':') v6 = 1;
    if (v6) pos = anhaengen(an, pos, amax, "[");
    pos = anhaengen(an, pos, amax, host);
    if (v6) pos = anhaengen(an, pos, amax, "]");
    return pos;
}
static int url_teilen(const char* url, int* https, char* host, int hmax, int* port, char* pfad, int pmax, int ws) {
    const char* p = url; int ssl;
    if (vor_ci(p, "https://")) { ssl = 1; p += 8; } else if (vor_ci(p, "http://")) { ssl = 0; p += 7; }
    else if (vor_ci(p, "wss://")) { ssl = 1; p += 6; } else if (vor_ci(p, "ws://")) { ssl = 0; p += 5; } else return 0;
    (void)ws;
    int n = 0;
    if (*p == '[') { p++; while (*p && *p != ']' && n < hmax - 1) host[n++] = *p++; if (*p != ']') return 0; p++; }   /* IPv6-Literal ohne Klammern speichern */
    else while (*p && *p != ':' && *p != '/' && *p != '?' && *p != '#' && n < hmax - 1) host[n++] = *p++;
    host[n] = 0; if (!n) return 0;
    int pt = ssl ? 443 : 80;
    if (*p == ':') { p++; pt = 0; while (*p >= '0' && *p <= '9') { pt = pt * 10 + (*p - '0'); p++; } if (pt <= 0 || pt > 65535) return 0; }
    int k = 0; if (*p != '/') pfad[k++] = '/';
    while (*p && *p != '#' && k < pmax - 1) pfad[k++] = *p++;
    pfad[k] = 0; *https = ssl; *port = pt; return 1;
}

/* Content-Encoding der Antwort: 0 gzip, 1 deflate, 2 br, -1 keine/unbekannt (identity) */
static int ns_enc(const char* kopf) {
    const char* p = kopf;
    while (*p) {
        const char* e = p; while (*e && *e != '\n') e++;
        if (e - p > 17 && vor_ci(p, "content-encoding:")) {
            const char* v = p + 17; while (v < e && (*v == ' ' || *v == '\t')) v++;
            if (vor_ci(v, "gzip") || vor_ci(v, "x-gzip")) return 0;
            if (vor_ci(v, "deflate")) return 1;
            if (vor_ci(v, "br")) return 2;
            return -1;
        }
        p = *e ? e + 1 : e;
    }
    return -1;
}
#define NS_ENC_MAX (64u << 20)
static int ns_sammeln(uint8_t** b, uint32_t* n, uint32_t* cap, const uint8_t* d, uint32_t len) {
    if (*n + len > NS_ENC_MAX) return 0;
    if (*n + len > *cap) { uint32_t nc = *cap ? *cap : 65536; while (nc < *n + len) nc *= 2; uint8_t* nb = (uint8_t*)kmalloc(nc); if (!nb) return 0; if (*b) { memcpy(nb, *b, *n); kfree(*b); } *b = nb; *cap = nc; }
    memcpy(*b + *n, d, len); *n += len; return 1;
}

/* ───── Task ───── */
static void ns_task(void);
static void kopf_auswerten(struct ns* s, int* clen, int* chunked, int ws, char* accept_erwartet) {
    *clen = -1; *chunked = 0;
    const char* p = s->kopf;
    while (*p) {
        const char* e = p; while (*e && *e != '\n') e++;
        const char* dp = p; while (dp < e && *dp != ':') dp++;
        if (dp < e) {
            const char* v = dp + 1; while (v < e && (*v == ' ' || *v == '\t')) v++;
            const char* ve = e; while (ve > v && (ve[-1] == '\r' || ve[-1] == ' ')) ve--;
            int nl = (int)(dp - p); static char vt[4400]; int vl = (int)(ve - v); if (vl > 4399) vl = 4399; memcpy(vt, v, (size_t)vl); vt[vl] = 0;
            if (nl == 14 && vor_ci(p, "content-length")) { int c = 0; for (const char* q = vt; *q >= '0' && *q <= '9'; q++) c = c * 10 + (*q - '0'); *clen = c; }
            else if (nl == 17 && vor_ci(p, "transfer-encoding")) { for (int i = 0; vt[i]; i++) if (vor_ci(vt + i, "chunked")) *chunked = 1; }
            else if (nl == 10 && vor_ci(p, "set-cookie") && http_setcookie_hook) {
                char h2[130], pf[300]; int https = 0, port = 0; if (url_teilen(s->url, &https, h2, sizeof h2, &port, pf, sizeof pf, ws)) http_setcookie_hook(h2, pf, https, vt);
            } else if (ws && nl == 22 && vor_ci(p, "sec-websocket-protocol")) kopieren(s->protokoll, sizeof s->protokoll, vt);
            else if (ws && nl == 20 && vor_ci(p, "sec-websocket-accept")) { if (accept_erwartet && strcmp(vt, accept_erwartet) != 0) accept_erwartet[0] = 1, accept_erwartet[1] = 0; else if (accept_erwartet) accept_erwartet[0] = 2; }
        }
        p = *e ? e + 1 : e;
    }
}

static void ns_lauf(struct ns* s) {
    int ws = (s->art == NS_WS);
    struct netdev* dev = netdev_default();
    if (!dev) { fehler_setzen(s, "Keine Netzwerkverbindung (keine Netzwerkkarte bereit)."); return; }
    char host[130], pfad[NS_URL]; int https, port;
    if (!url_teilen(s->url, &https, host, sizeof host, &port, pfad, sizeof pfad, ws)) { fehler_setzen(s, "Ungueltige Adresse."); return; }
    uint8_t ip[4], ip6[16]; int hat4 = 1;
    int fam = dns_ziel_aufloesen(dev, host, ip, ip6, &hat4);
    if (!fam) { fehler_setzen(s, "Name nicht aufgeloest (DNS)."); return; }
    if (s->abbruch) return;
    struct verb v; v.https = https; v.h2v = -1; v.h2s = -1;
    if (https) {
        v.h = -1;
        if (!ws) v.h2v = h2_verbindung_finden(dev, host, (uint16_t)port);   /* HTTP/2-Verbindung wiederverwenden */
        if (!ws && v.h2v < 0 && (fam == 4 || hat4) && h3_alt_bekannt(host, (uint16_t)port, 0)) { int q3 = h3_verbindung_neu(dev, ip, host, (uint16_t)port); if (q3 >= 0) v.h2v = 100 + q3; }   /* Alt-Svc: HTTP/3 */
        if (v.h2v < 0) {
            for (int versuch = 0; versuch < 2 && v.h < 0 && !s->abbruch; versuch++) {
                if (fam == 6) { v.h = tls_verbinden_web6(dev, ip6, (uint16_t)port, host, 1500); if (v.h < 0 && hat4) fam = 4; }
                if (fam == 4) v.h = ws ? tls_verbinden(dev, ip, (uint16_t)port, host, 1500) : tls_verbinden_web(dev, ip, (uint16_t)port, host, 1500);
            }
            if (v.h < 0) { fehler_setzen(s, "TLS-Verbindung fehlgeschlagen."); return; }
            if (!ws && tls_alpn_h2(v.h)) {
                v.h2v = h2_verbindung_neu(dev, v.h, host, (uint16_t)port); v.h = -1;
                if (v.h2v < 0) { fehler_setzen(s, "HTTP/2-Verbindung fehlgeschlagen."); return; }
            } else tls_nb_setzen(v.h, 1);
        }
    } else {
        v.h = -1;
        for (int versuch = 0; versuch < 3 && v.h < 0 && !s->abbruch; versuch++) {
            if (fam == 6) { v.h = tcp_verbinden6(dev, ip6, (uint16_t)port, 1500); if (v.h < 0 && hat4) fam = 4; }
            if (fam == 4) v.h = tcp_verbinden(dev, ip, (uint16_t)port, 1500);
        }   /* mehrere gleichzeitige Verbindungen: SYN geht manchmal verloren */
        if (v.h < 0) { fehler_setzen(s, "Verbindung zum Server kam nicht zustande."); return; }
    }
    /* Anfrage */
    static char anfrage_puf[1];   (void)anfrage_puf;
    int amax = 3000 + 9000 + (s->zusatz ? (int)strlen(s->zusatz) : 0); char* an = (char*)kmalloc((size_t)amax); if (!an) { fehler_setzen(s, "Zu wenig Arbeitsspeicher."); v_schliessen(&v); return; }
    int pos = 0; char key[32], erwartet[40]; erwartet[0] = 0;
    if (ws) {
        uint8_t k16[16]; for (int i = 0; i < 4; i++) { uint32_t r = zufall32(); k16[i * 4] = (uint8_t)r; k16[i * 4 + 1] = (uint8_t)(r >> 8); k16[i * 4 + 2] = (uint8_t)(r >> 16); k16[i * 4 + 3] = (uint8_t)(r >> 24); }
        base64(k16, 16, key);
        char kg[80]; int kn = anhaengen(kg, 0, sizeof kg, key); kn = anhaengen(kg, kn, sizeof kg, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
        uint8_t h20[20]; size_t hl = 0; if (psa_hash_compute(PSA_ALG_SHA_1, (const uint8_t*)kg, (size_t)kn, h20, sizeof h20, &hl) != PSA_SUCCESS) { fehler_setzen(s, "SHA-1 nicht verfuegbar."); kfree(an); v_schliessen(&v); return; }
        base64(h20, 20, erwartet);
        pos = anhaengen(an, pos, amax, "GET "); pos = anhaengen(an, pos, amax, pfad); pos = anhaengen(an, pos, amax, " HTTP/1.1\r\nHost: "); pos = host_an(an, pos, amax, host);
        if (port != (https ? 443 : 80)) { pos = anhaengen(an, pos, amax, ":"); pos = zahl_an(an, pos, amax, (unsigned)port); }
        pos = anhaengen(an, pos, amax, "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: "); pos = anhaengen(an, pos, amax, key);
        pos = anhaengen(an, pos, amax, "\r\nSec-WebSocket-Version: 13\r\n");
        if (s->herkunft[0]) { pos = anhaengen(an, pos, amax, "Origin: "); pos = anhaengen(an, pos, amax, s->herkunft); pos = anhaengen(an, pos, amax, "\r\n"); }
        if (s->protokolle[0]) { pos = anhaengen(an, pos, amax, "Sec-WebSocket-Protocol: "); pos = anhaengen(an, pos, amax, s->protokolle); pos = anhaengen(an, pos, amax, "\r\n"); }
        pos = anhaengen(an, pos, amax, "User-Agent: " HTTP_USER_AGENT "\r\nAccept-Language: de-DE,de;q=0.9,en;q=0.7\r\n");
    } else {
        pos = anhaengen(an, pos, amax, s->methode); pos = anhaengen(an, pos, amax, " "); pos = anhaengen(an, pos, amax, pfad); pos = anhaengen(an, pos, amax, " HTTP/1.1\r\nHost: "); pos = host_an(an, pos, amax, host);
        if (port != (https ? 443 : 80)) { pos = anhaengen(an, pos, amax, ":"); pos = zahl_an(an, pos, amax, (unsigned)port); }
        pos = anhaengen(an, pos, amax, "\r\nUser-Agent: " HTTP_USER_AGENT "\r\n");
        if (!hat_kopf(s->zusatz, "accept")) pos = anhaengen(an, pos, amax, "Accept: */*\r\n");
        pos = anhaengen(an, pos, amax, "Accept-Language: de-DE,de;q=0.9,en;q=0.7\r\nAccept-Encoding: identity\r\nConnection: close\r\n");
    }
    if (s->zusatz) pos = anhaengen(an, pos, amax, s->zusatz);
    if (s->cookies && http_kopf_hook) { const char* z = http_kopf_hook(host, pfad, https); if (z && z[0]) pos = anhaengen(an, pos, amax, z); }
    if (!ws && strcmp(s->methode, "GET") != 0 && strcmp(s->methode, "HEAD") != 0) { pos = anhaengen(an, pos, amax, "Content-Length: "); pos = zahl_an(an, pos, amax, (unsigned)s->body_len); pos = anhaengen(an, pos, amax, "\r\n"); }
    pos = anhaengen(an, pos, amax, "\r\n");
    int ok;
    if (v.h2v >= 0) {
        v.h2s = h2_strom_anfrage(v.h2v, an, pos, s->body, s->body && s->body_len > 0 ? (uint32_t)s->body_len : 0);
        ok = v.h2s >= 0; kfree(an);
    } else {
        ok = v_schreiben(&v, (const uint8_t*)an, (uint32_t)pos) > 0;
        kfree(an);
        if (ok && s->body && s->body_len > 0 && !ws) ok = v_schreiben(&v, s->body, (uint32_t)s->body_len) > 0;
    }
    if (!ok) { fehler_setzen(s, "Senden fehlgeschlagen."); v_schliessen(&v); return; }

    /* Antwortkopf */
    static uint8_t rb_klein[1];   (void)rb_klein;
    uint32_t rcap = 16384, rn = 0; uint8_t* rb = (uint8_t*)kmalloc(rcap);
    if (!rb) { fehler_setzen(s, "Zu wenig Arbeitsspeicher."); v_schliessen(&v); return; }
    int kopf_ende = -1; uint64_t t0 = timer_get_ticks();
    while (kopf_ende < 0) {
        if (s->abbruch) { kfree(rb); v_schliessen(&v); return; }
        netdev_poll_alle();
        int n = v_lesen(&v, rb + rn, (int)(rcap - rn));
        if (n > 0) {
            rn += (uint32_t)n; t0 = timer_get_ticks();
            for (uint32_t i = 3; i < rn; i++) if (rb[i - 3] == '\r' && rb[i - 2] == '\n' && rb[i - 1] == '\r' && rb[i] == '\n') { kopf_ende = (int)i + 1; break; }
            if (kopf_ende < 0 && rn >= NS_KOPF_MAX) { fehler_setzen(s, "Antwortkopf zu gross."); kfree(rb); v_schliessen(&v); return; }
            if (rn == rcap && kopf_ende < 0) { fehler_setzen(s, "Antwortkopf zu gross."); kfree(rb); v_schliessen(&v); return; }
        } else if (n < 0) { fehler_setzen(s, "Verbindung vor der Antwort geschlossen."); kfree(rb); v_schliessen(&v); return; }
        else if (timer_get_ticks() - t0 > 3000) { fehler_setzen(s, "Keine Antwort vom Server (Zeitueberschreitung)."); kfree(rb); v_schliessen(&v); return; }
        else netdev_bg_schritt();
    }
    /* Statuszeile */
    int st = 0; { uint32_t i = 0; while (i < rn && rb[i] != ' ') i++; i++; while (i < rn && rb[i] >= '0' && rb[i] <= '9') st = st * 10 + (rb[i++] - '0'); }
    uint32_t zl = 0; while (zl + 1 < (uint32_t)kopf_ende && !(rb[zl] == '\r' && rb[zl + 1] == '\n')) zl++;
    { uint32_t k = (uint32_t)kopf_ende - (zl + 2); if (k > NS_KOPF_MAX - 1) k = NS_KOPF_MAX - 1; memcpy(s->kopf, rb + zl + 2, k); s->kopf[k] = 0; s->kopf_len = (int)k; }
    s->status = st;
    int clen, chunked; kopf_auswerten(s, &clen, &chunked, ws, ws ? erwartet : 0);
    uint32_t rest0 = rn - (uint32_t)kopf_ende; uint8_t* rest = rb + kopf_ende;
    if (ws) {
        if (st != 101) { fehler_setzen(s, "Der Server hat den WebSocket-Aufbau abgelehnt."); kfree(rb); v_schliessen(&v); return; }
        if (erwartet[0] != 2) { fehler_setzen(s, "WebSocket-Antwort ungueltig (Sec-WebSocket-Accept)."); kfree(rb); v_schliessen(&v); return; }
    }
    zustand_setzen(s, 1);

    if (!ws) {
        /* ─── HTTP-Koerper fortlaufend ─── */
        int enc = ns_enc(s->kopf); uint8_t* eb = 0; uint32_t en = 0, ecap = 0; int eoom = 0;   /* kodierte Antwort: erst sammeln, am Ende entpacken */
#define BODY_PUSH(d, n) do { if (enc >= 0) { if (!ns_sammeln(&eb, &en, &ecap, (d), (n))) eoom = 1; } else ns_push(s, 2, (d), (n)); } while (0)
        int ch_zust = 0;        /* 0 Groesse lesen, 1 Daten, 2 CRLF nach Daten, 3 Trailer, 4 fertig */
        uint32_t ch_rest = 0; int ch_zeilen = 0; char zeile[24]; int zl2 = 0; uint32_t gesamt = 0; int fertig = 0, fehler = 0;
        uint8_t* buf = rest; uint32_t bn = rest0; int erste = 1;
        for (;;) {
            if (bn > 0) {
                if (!chunked) {
                    uint32_t n = bn; if (clen >= 0 && gesamt + n > (uint32_t)clen) n = (uint32_t)clen - gesamt;
                    if (n) { BODY_PUSH(buf, n); gesamt += n; }
                    if (clen >= 0 && gesamt >= (uint32_t)clen) fertig = 1;
                } else {
                    uint32_t i = 0;
                    while (i < bn && ch_zust != 4) {
                        if (ch_zust == 1) { uint32_t n = bn - i; if (n > ch_rest) n = ch_rest; BODY_PUSH(buf + i, n); i += n; ch_rest -= n; if (!ch_rest) ch_zust = 2, zl2 = 0; }
                        else {
                            char c = (char)buf[i++];
                            if (ch_zust == 0) {
                                if (c == '\n') { zeile[zl2] = 0; uint32_t sz = 0; for (int k = 0; zeile[k] && zeile[k] != ';'; k++) { char h = zeile[k]; int d = (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10 : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1; if (d < 0) { if (h == ' ' || h == '\r') continue; fehler = 1; break; } sz = sz * 16 + (uint32_t)d; }
                                    zl2 = 0; if (sz == 0) { ch_zust = 3; ch_zeilen = 0; } else { ch_rest = sz; ch_zust = 1; } }
                                else if (zl2 < (int)sizeof zeile - 1) zeile[zl2++] = c;
                            } else if (ch_zust == 2) { if (c == '\n') ch_zust = 0, zl2 = 0; }
                            else if (ch_zust == 3) { if (c == '\n') { if (zl2 == 0 || (zl2 == 1 && zeile[0] == '\r')) ch_zust = 4; zl2 = 0; } else if (zl2 < (int)sizeof zeile - 1) zeile[zl2++] = c; }
                        }
                        if (fehler) break;
                    }
                    if (ch_zust == 4) fertig = 1;
                }
                (void)ch_zeilen; bn = 0;
                if (erste) erste = 0;
            }
            if (fertig || fehler) break;
            if (s->abbruch) break;
            if (s->q_bytes > NS_Q_MAX) { netdev_bg_schritt(); continue; }   /* Skript liest nicht: TCP-Fenster fuellt sich, der Server wartet */
            netdev_poll_alle();
            static uint8_t lbuf[8192];   /* gemeinsamer Lesepuffer: nur unter der Kernel-Sperre, ohne Abgabe zwischen Lesen und Verarbeiten */
            int n = v_lesen(&v, lbuf, sizeof lbuf);
            if (n > 0) { buf = lbuf; bn = (uint32_t)n; /* Verarbeitung im naechsten Schleifendurchlauf: vor dem naechsten Abgabepunkt */ continue; }
            if (n == -2 || n == -1) { if (clen >= 0 && gesamt < (uint32_t)clen) { fehler_setzen(s, "Verbindung unterbrochen."); kfree(rb); v_schliessen(&v); return; } if (chunked && ch_zust != 4) { fehler_setzen(s, "Verbindung unterbrochen."); kfree(rb); v_schliessen(&v); return; } fertig = 1; break; }
            netdev_bg_schritt();
        }
        kfree(rb); v_schliessen(&v);
        if (eoom) { if (eb) kfree(eb); fehler_setzen(s, "Antwort zu gross oder zu wenig Arbeitsspeicher."); return; }
        if (eb) {
            if (!fehler && !s->abbruch && en > 0) {
                uint32_t cap = en * 8 + 65536, outn = 0; uint8_t* out = 0; int r = -1;
                for (;;) {
                    out = (uint8_t*)kmalloc(cap); if (!out) break;
                    outn = 0;
                    r = enc == 2 ? brotli_entpacken(eb, en, out, cap, &outn) : inflate_entpacken(eb, en, out, cap, &outn, enc == 0 ? 2 : 1);
                    if (r == 0 || cap >= NS_ENC_MAX) break;
                    kfree(out); out = 0; cap *= 2; if (cap > NS_ENC_MAX) cap = NS_ENC_MAX;
                }
                kfree(eb); eb = 0;
                if (!out) { fehler_setzen(s, "Zu wenig Arbeitsspeicher."); return; }
                if (r != 0) { kfree(out); fehler_setzen(s, "Antwort liess sich nicht entpacken (Content-Encoding)."); return; }
                ns_push(s, 2, out, outn); kfree(out);
            } else kfree(eb);
        }
        if (fehler) { fehler_setzen(s, "Fehlerhafte Antwort (Chunk)."); return; }
        if (!s->abbruch) zustand_setzen(s, 2);
        return;
    }

    /* ─── WebSocket ─── */
    uint8_t* fb = rb; uint32_t fn = 0, fcap = rcap;
    if (rest0) { memmove(fb, rest, rest0); fn = rest0; }
    uint8_t* frag = 0; uint32_t fragn = 0, fragcap = 0; int frag_typ = 0;
    uint64_t letzte_aktiv = timer_get_ticks();
    int gegenstelle_zu = 0;
    for (;;) {
        /* ausgehende Rahmen */
        while (s->oh) {
            struct ns_msg* m = s->oh; s->oh = m->next; if (!s->oh) s->ot = 0;
            int r = v_schreiben(&v, m->d, m->len); kfree(m->d); kfree(m);
            if (r < 0) { fehler_setzen(s, "Senden fehlgeschlagen."); goto ende; }
        }
        if (s->schliessen_ang && !s->ws_close_gesendet) {
            uint8_t cp[2 + 124]; uint32_t cl = 0; if (s->cl_code) { cp[0] = (uint8_t)(s->cl_code >> 8); cp[1] = (uint8_t)s->cl_code; cl = 2; for (int i = 0; s->cl_grund[i] && cl < sizeof cp; i++) cp[cl++] = (uint8_t)s->cl_grund[i]; }
            ws_senden_rahmen(s, 8, cp, cl); s->ws_close_gesendet = 1; letzte_aktiv = timer_get_ticks(); continue;
        }
        if (s->abbruch) break;
        if (s->ws_close_gesendet && timer_get_ticks() - letzte_aktiv > 300) break;   /* 3 s auf das Close der Gegenstelle gewartet */
        if (gegenstelle_zu) break;
        /* eingehende Rahmen verarbeiten */
        for (;;) {
            if (fn < 2) break;
            uint8_t b0 = fb[0], b1 = fb[1]; uint32_t hl = 2; uint64_t len = b1 & 0x7F;
            if (len == 126) { if (fn < 4) break; len = ((uint64_t)fb[2] << 8) | fb[3]; hl = 4; }
            else if (len == 127) { if (fn < 10) break; len = 0; for (int i = 0; i < 8; i++) len = (len << 8) | fb[2 + i]; hl = 10; }
            int masked = (b1 & 0x80) != 0; if (masked) hl += 4;
            if (len > NS_WS_MSG_MAX) { fehler_setzen(s, "WebSocket-Nachricht zu gross."); goto ende; }
            if (fn < hl + len) {
                if (hl + len > fcap) { uint32_t nc = (uint32_t)(hl + len); uint8_t* nb = (uint8_t*)kmalloc(nc); if (!nb) { fehler_setzen(s, "Zu wenig Arbeitsspeicher."); goto ende; } memcpy(nb, fb, fn); kfree(fb); fb = nb; fcap = nc; }
                break;
            }
            uint8_t* pl = fb + hl;
            if (masked) { uint8_t* mk = fb + hl - 4; for (uint64_t i = 0; i < len; i++) pl[i] ^= mk[i & 3]; }
            int fin = (b0 & 0x80) != 0, op = b0 & 0x0F;
            if (op >= 8) {   /* Steuerrahmen */
                if (op == 8) {
                    int code = len >= 2 ? (pl[0] << 8) | pl[1] : 1005; s->close_code = code;
                    if (!s->ws_close_gesendet) { ws_senden_rahmen(s, 8, pl, len >= 2 ? 2 : 0); s->ws_close_gesendet = 1; /* Echo senden, dann beenden */ while (s->oh) { struct ns_msg* m = s->oh; s->oh = m->next; if (!s->oh) s->ot = 0; v_schreiben(&v, m->d, m->len); kfree(m->d); kfree(m); } }
                    gegenstelle_zu = 1;
                } else if (op == 9) ws_senden_rahmen(s, 10, pl, (uint32_t)len);
            } else {
                if (op == 1 || op == 2) { fragn = 0; frag_typ = op; } else if (op != 0) { fehler_setzen(s, "WebSocket-Protokollfehler."); goto ende; }
                if (fragn + len > NS_WS_MSG_MAX) { fehler_setzen(s, "WebSocket-Nachricht zu gross."); goto ende; }
                if (fragn + len > fragcap) { uint32_t nc = fragcap ? fragcap : 4096; while (nc < fragn + len) nc *= 2; uint8_t* nb = (uint8_t*)kmalloc(nc); if (!nb) { fehler_setzen(s, "Zu wenig Arbeitsspeicher."); goto ende; } if (frag) { memcpy(nb, frag, fragn); kfree(frag); } frag = nb; fragcap = nc; }
                if (len) memcpy(frag + fragn, pl, len); fragn += (uint32_t)len;
                if (fin) { ns_push(s, frag_typ, frag, fragn); fragn = 0; }
            }
            uint32_t used = hl + (uint32_t)len; memmove(fb, fb + used, fn - used); fn -= used;
            if (gegenstelle_zu) break;
        }
        if (gegenstelle_zu) continue;
        if (s->q_bytes > NS_Q_MAX) { netdev_bg_schritt(); continue; }
        netdev_poll_alle();
        if (fn < fcap) {
            int n = v_lesen(&v, fb + fn, (int)(fcap - fn));
            if (n > 0) { fn += (uint32_t)n; letzte_aktiv = timer_get_ticks(); continue; }
            if (n == -2 || n == -1) { gegenstelle_zu = 1; if (!s->close_code) s->close_code = 1006; continue; }
        }
        netdev_bg_schritt();
    }
ende:
    if (frag) kfree(frag);
    kfree(fb); liste_frei(&s->oh, &s->ot);
    v_schliessen(&v);
    if (s->zustand != 3) { if (!s->close_code) s->close_code = s->schliessen_ang ? s->cl_code : 1006; zustand_setzen(s, 2); }
}

static void ns_task(void) {
    kernel_lock();
    struct ns* s = 0;
    for (int i = 0; i < NS_MAX; i++) if (g_ns[i].belegt && g_ns[i].task_laeuft && !g_ns[i].angenommen) { s = &g_ns[i]; s->angenommen = 1; break; }
    if (s) {
        int tid = task_current_id();
        netdev_koop_anmelden(tid);
        ns_lauf(s);
        netdev_koop_abmelden(tid);
        s->ereignis = 1; s->task_laeuft = 0;
    }
    kernel_unlock();
    task_exit();
}

/* ───── Schnittstelle ───── */
int ns_oeffnen(int art, const char* url, const char* methode, const char* zusatz, const void* body, int body_len, const char* protokolle, const char* herkunft, int mit_cookies) {
    struct ns* s = 0; for (int i = 0; i < NS_MAX; i++) if (!g_ns[i].belegt) { s = &g_ns[i]; break; }
    if (!s) return 0;
    memset(s, 0, sizeof *s);
    s->belegt = 1; s->id = g_ns_naechste++; if (g_ns_naechste > 0x3FFFFFFF) g_ns_naechste = 1;
    s->art = art; s->cookies = mit_cookies;
    kopieren(s->url, sizeof s->url, url); kopieren(s->methode, sizeof s->methode, methode && methode[0] ? methode : "GET"); kopieren(s->protokolle, sizeof s->protokolle, protokolle); kopieren(s->herkunft, sizeof s->herkunft, herkunft);
    if (zusatz && zusatz[0]) { size_t l = strlen(zusatz); s->zusatz = (char*)kmalloc(l + 1); if (s->zusatz) memcpy(s->zusatz, zusatz, l + 1); }
    if (body && body_len > 0) { s->body = (uint8_t*)kmalloc((size_t)body_len); if (s->body) { memcpy(s->body, body, (size_t)body_len); s->body_len = body_len; } }
    s->zustand = 0; s->task_laeuft = 1;
    int tid = task_create_kernel("netstrom", ns_task);
    if (tid < 0) { if (s->zusatz) kfree(s->zusatz); if (s->body) kfree(s->body); s->belegt = 0; return 0; }
    s->task = tid;
    return s->id;
}
int ns_info(int id, int* zustand, int* status, int* close_code, int* wartend) {
    struct ns* s = ns_von_id(id); if (!s) return 0;
    if (zustand) *zustand = s->zustand; if (status) *status = s->status; if (close_code) *close_code = s->close_code; if (wartend) *wartend = s->q_n;
    return 1;
}
const char* ns_kopf(int id) { struct ns* s = ns_von_id(id); return s ? s->kopf : ""; }
const char* ns_fehler(int id) { struct ns* s = ns_von_id(id); return s ? s->fehler : ""; }
const char* ns_protokoll(int id) { struct ns* s = ns_von_id(id); return s ? s->protokoll : ""; }
const char* ns_url(int id) { struct ns* s = ns_von_id(id); return s ? s->url : ""; }
int ns_holen(int id, int* typ, uint8_t** daten, uint32_t* len) {
    struct ns* s = ns_von_id(id); if (!s || !s->qh) return 0;
    struct ns_msg* m = s->qh; s->qh = m->next; if (!s->qh) s->qt = 0;
    s->q_bytes -= m->len; s->q_n--;
    *typ = m->typ; *daten = m->d; *len = m->len; kfree(m);
    return 1;
}
int ns_senden(int id, const void* daten, uint32_t len, int text) {
    struct ns* s = ns_von_id(id); if (!s || s->art != NS_WS || s->zustand != 1 || s->schliessen_ang) return 0;
    if (len > NS_WS_MSG_MAX) return 0;
    struct ns_msg* m = ws_rahmen(text ? 1 : 2, (const uint8_t*)daten, len); if (!m) return 0;
    msg_anhaengen(s, &s->oh, &s->ot, m); return 1;
}
void ns_schliessen(int id, int code, const char* grund) {
    struct ns* s = ns_von_id(id); if (!s) return;
    if (s->art == NS_WS && s->zustand == 1) { s->cl_code = code ? code : 1000; kopieren(s->cl_grund, sizeof s->cl_grund, grund); s->schliessen_ang = 1; }
    else s->abbruch = 1;
}
void ns_freigeben(int id) {
    struct ns* s = ns_von_id(id); if (!s) return;
    s->abbruch = 1;
    /* Task muss erst fertig sein, sonst benutzt sie den Platz weiter: wir geben die Sperre kurz ab */
    for (int i = 0; i < 400 && s->task_laeuft; i++) { int lt = kernel_lock_ganz_freigeben(); task_yield(); kernel_lock_wieder_holen(lt); }
    if (s->task_laeuft) return;   /* haengt noch (z.B. im Verbindungsaufbau): Platz bleibt belegt, wird spaeter erneut versucht */
    liste_frei(&s->qh, &s->qt); liste_frei(&s->oh, &s->ot);
    if (s->zusatz) kfree(s->zusatz); if (s->body) kfree(s->body);
    memset(s, 0, sizeof *s);
}
void ns_alle_beenden(void) { for (int i = 0; i < NS_MAX; i++) if (g_ns[i].belegt) { g_ns[i].abbruch = 1; } for (int i = 0; i < NS_MAX; i++) if (g_ns[i].belegt && !g_ns[i].task_laeuft) ns_freigeben(g_ns[i].id); }
int ns_ereignis_holen(void) {
    for (int i = 0; i < NS_MAX; i++) if (g_ns[i].belegt && g_ns[i].ereignis) { g_ns[i].ereignis = 0; return g_ns[i].id; }
    return 0;
}
