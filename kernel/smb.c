/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "smb.h"
#include "ntlm.h"
#include "tcp.h"
#include "ip.h"
#include "timer.h"
#include "serial.h"
#include "heap.h"
#include "string.h"
#include "rtc.h"
#include "bt_crypto.h"

/* Siehe smb.h fuer Umfang und bewusste Grenzen. Alles blockierend im Polling-Stil wie http.c: eine Anfrage nach der anderen. */

#define SMB_TIMEOUT_TICKS   500      /* 5 s je Antwort (100 Hz) */
#define SMB_IO_MAX          32768    /* groesste Lese-/Schreibportion; 2.0.2 kennt keine Mehrfach-Credits, 64 KB waeren die Grenze */
#define SMB_MAX_DATEIEN     8
#define SMB_MAX_VERZ        4
#define SMB_MAX_EINTRAEGE   131072   /* je Ordner (Nov 2026: vorher 2048, wie die Explorer-Grenze); nur gegen Speichermangel */

#define CMD_NEGOTIATE 0
#define CMD_SESSION_SETUP 1
#define CMD_LOGOFF 2
#define CMD_TREE_CONNECT 3
#define CMD_TREE_DISCONNECT 4
#define CMD_CREATE 5
#define CMD_CLOSE 6
#define CMD_READ 8
#define CMD_WRITE 9
#define CMD_QUERY_DIRECTORY 14
#define CMD_SET_INFO 17

#define ST_OK 0u
#define ST_PENDING 0x00000103u
#define ST_MORE_PROCESSING 0xC0000016u
#define ST_END_OF_FILE 0xC0000011u
#define ST_NO_MORE_FILES 0x80000006u
#define ST_DIR_NOT_EMPTY 0xC0000101u

struct smb_sitzung {
    int      belegt;
    int      bereit;            /* TCP + Sitzung + Freigabe stehen */
    int      im_aufbau;
    struct netdev* dev;
    uint8_t  ip[4];
    uint16_t tcp_port;
    char     host[64], freigabe[64], benutzer[64], domain[64];
    uint8_t  nt_hash[16];
    int      anonym;
    tcp_handle h;
    uint64_t sitzungs_id;
    uint32_t baum_id;
    uint64_t nachr_id;
    int      signieren;
    uint8_t  schluessel[16];
    uint32_t io_max;
    uint32_t timeout;
    char     fehler[120];
};

struct smb_datei { int belegt; int fd; int sl; uint8_t fid[16]; };
struct smb_verz  { int belegt; int dh; uint32_t n, cursor; struct vfs_dirent* e; };

static struct smb_sitzung g_s[SMB_MAX_SITZUNGEN];
static struct smb_datei   g_d[SMB_MAX_DATEIEN];
static struct smb_verz    g_v[SMB_MAX_VERZ];
static uint8_t g_tx[4 + 64 + 128 + SMB_IO_MAX + 64];
static uint8_t g_rx[4 + 64 + 64 + SMB_IO_MAX + 4096];
static uint8_t g_blob[2048], g_nt[1024];

/* ── kleine Helfer ── */
static inline void p16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void p32(uint8_t* p, uint32_t v) { p16(p, v); p16(p + 2, v >> 16); }
static inline void p64(uint8_t* p, uint64_t v) { p32(p, (uint32_t)v); p32(p + 4, (uint32_t)(v >> 32)); }
static inline uint32_t g16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static inline uint32_t g32(const uint8_t* p) { return g16(p) | g16(p + 2) << 16; }
static inline uint64_t g64(const uint8_t* p) { return (uint64_t)g32(p) | (uint64_t)g32(p + 4) << 32; }

static void txt_kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void txt_an(char* d, const char* s, int max) { int n = (int)strlen(d); txt_kopie(d + n, s, max - n); }
static void hex8(char* d, uint32_t v) { static const char h[] = "0123456789ABCDEF"; for (int i = 0; i < 8; i++) d[i] = h[(v >> (28 - 4 * i)) & 15]; d[8] = 0; }

static void fehler_setzen(struct smb_sitzung* s, const char* t) { txt_kopie(s->fehler, t, sizeof s->fehler); }

static void status_text(struct smb_sitzung* s, uint32_t st) {
    const char* t = 0;
    switch (st) {
    case 0xC000006Du: case 0xC000006Au: t = "Anmeldung abgelehnt: Benutzername oder Kennwort stimmen nicht."; break;
    case 0xC0000072u: t = "Das Konto ist auf dem Server deaktiviert."; break;
    case 0xC0000234u: t = "Das Konto ist auf dem Server gesperrt."; break;
    case 0xC0000071u: t = "Das Kennwort ist auf dem Server abgelaufen."; break;
    case 0xC000006Eu: case 0xC000006Fu: case 0xC0000070u: t = "Das Konto darf sich zu dieser Zeit oder von diesem Rechner aus nicht anmelden."; break;
    case 0xC0000022u: t = "Zugriff verweigert."; break;
    case 0xC00000CCu: t = "Freigabe nicht gefunden."; break;
    case 0xC00000BEu: t = "Server hat diesen Netzwerkpfad nicht."; break;
    case 0xC0000034u: case 0xC000003Au: t = "Datei oder Ordner nicht gefunden."; break;
    default: break;
    }
    if (t) { fehler_setzen(s, t); return; }
    char z[64]; z[0] = 0; txt_an(z, "Der Server meldet den Fehler ", sizeof z); txt_an(z, "0x", sizeof z);
    char h[9]; hex8(h, st); txt_an(z, h, sizeof z); txt_an(z, ".", sizeof z);
    fehler_setzen(s, z);
}

/* ── Zeit ── */
static int64_t tage_ab_zivil(int64_t y, unsigned m, unsigned d) {   /* Howard Hinnant */
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
static void zivil_aus_tagen(int64_t z, int* y, int* m, int* d) {
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yy = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yy + (*m <= 2));
}
static uint64_t filetime_jetzt(void) {
    struct rtc_time t; rtc_read(&t);
    int64_t tage = tage_ab_zivil(t.year, t.month, t.day);
    int64_t unix_s = tage * 86400 + t.hours * 3600 + t.minutes * 60 + t.seconds;
    return (uint64_t)(unix_s + 11644473600LL) * 10000000ULL;
}
static void filetime_zu_fat(uint64_t ft, uint16_t* datum, uint16_t* zeit) {
    *datum = 0; *zeit = 0;
    if (ft < 11644473600ULL * 10000000ULL) return;
    int64_t u = (int64_t)(ft / 10000000ULL) - 11644473600LL;
    int64_t tage = u / 86400; int sek = (int)(u % 86400);
    int y, m, d; zivil_aus_tagen(tage, &y, &m, &d);
    if (y < 1980 || y > 2107) return;
    *datum = (uint16_t)(((y - 1980) << 9) | (m << 5) | d);
    *zeit = (uint16_t)(((sek / 3600) << 11) | (((sek / 60) % 60) << 5) | ((sek % 60) / 2));
}

/* ── Text: UTF-16LE -> UTF-8 ── */
static void utf16_zu_utf8(const uint8_t* le, uint32_t bytes, char* aus, int max) {
    int n = 0;
    for (uint32_t i = 0; i + 1 < bytes; i += 2) {
        uint32_t cp = g16(le + i);
        if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < bytes) { uint32_t lo = g16(le + i + 2); if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); i += 2; } }
        if (cp < 0x80) { if (n + 1 >= max) break; aus[n++] = (char)cp; }
        else if (cp < 0x800) { if (n + 2 >= max) break; aus[n++] = (char)(0xC0 | (cp >> 6)); aus[n++] = (char)(0x80 | (cp & 63)); }
        else if (cp < 0x10000) { if (n + 3 >= max) break; aus[n++] = (char)(0xE0 | (cp >> 12)); aus[n++] = (char)(0x80 | ((cp >> 6) & 63)); aus[n++] = (char)(0x80 | (cp & 63)); }
        else { if (n + 4 >= max) break; aus[n++] = (char)(0xF0 | (cp >> 18)); aus[n++] = (char)(0x80 | ((cp >> 12) & 63)); aus[n++] = (char)(0x80 | ((cp >> 6) & 63)); aus[n++] = (char)(0x80 | (cp & 63)); }
    }
    aus[n] = 0;
}

/* UTF-8 -> UTF-16LE in einen Puffer; Rueckgabe: Bytes */
static uint32_t zu_utf16le(const char* s, uint8_t* aus, uint32_t max_bytes) {
    uint16_t u[300]; size_t n = utf8_zu_utf16(s, u, 300);
    if (n * 2 > max_bytes) n = max_bytes / 2;
    for (size_t i = 0; i < n; i++) p16(aus + 2 * i, u[i]);
    return (uint32_t)(n * 2);
}

/* ── Transport: ein Rahmen (NetBIOS-Kopf + SMB2-Nachricht) ── */
static int tcp_fertig_lesen(struct smb_sitzung* s, uint8_t* ziel, uint32_t n, uint64_t frist) {
    uint32_t got = 0;
    while (got < n) {
        netdev_poll_alle();
        int r = tcp_lesen(s->h, ziel + got, (uint16_t)(n - got));
        if (r > 0) { got += (uint32_t)r; continue; }
        if (r < 0) return -1;                         /* Verbindung zu */
        if (timer_get_ticks() > frist) return -1;     /* Zeit um */
    }
    return 0;
}

/* Eine Anfrage schicken und die passende Antwort holen. *rb zeigt hinter den 64-Byte-Kopf der Antwort, *rl ist die Laenge dort. */
static int rpc_roh(struct smb_sitzung* s, uint16_t cmd, int signiert, const uint8_t* body, uint32_t blen,
                   uint32_t* status, const uint8_t** rb, uint32_t* rl) {
    uint32_t gesamt = 64 + blen;
    if (gesamt > sizeof g_tx - 4) return -1;
    uint8_t* m = g_tx + 4;
    memset(m, 0, 64);
    m[0] = 0xFE; m[1] = 'S'; m[2] = 'M'; m[3] = 'B';
    p16(m + 4, 64); p16(m + 12, cmd); p16(m + 14, 4);          /* 4 Credits anfordern */
    p32(m + 16, signiert ? 0x8u : 0u);
    uint64_t mid = s->nachr_id++;
    p64(m + 24, mid); p32(m + 32, 0xFEFFu); p32(m + 36, s->baum_id); p64(m + 40, s->sitzungs_id);
    if (blen) memcpy(m + 64, body, blen);
    if (signiert) {
        uint8_t mac[32]; hmac_sha256(s->schluessel, 16, m, gesamt, mac); memcpy(m + 48, mac, 16);
    }
    g_tx[0] = 0; g_tx[1] = (uint8_t)(gesamt >> 16); g_tx[2] = (uint8_t)(gesamt >> 8); g_tx[3] = (uint8_t)gesamt;
    if (!tcp_ist_offen(s->h)) return -1;
    if (tcp_senden(s->h, g_tx, (uint16_t)(4 + gesamt), s->timeout) != (int)(4 + gesamt)) return -1;

    uint64_t frist = timer_get_ticks() + s->timeout;
    for (;;) {
        uint8_t kopf[4];
        if (tcp_fertig_lesen(s, kopf, 4, frist) != 0) return -1;
        uint32_t n = ((uint32_t)kopf[1] << 16) | ((uint32_t)kopf[2] << 8) | kopf[3];
        if (kopf[0] != 0 || n < 64 || n > sizeof g_rx - 4) return -1;
        if (tcp_fertig_lesen(s, g_rx + 4, n, frist) != 0) return -1;
        const uint8_t* r = g_rx + 4;
        if (r[0] != 0xFE || r[1] != 'S' || r[2] != 'M' || r[3] != 'B') return -1;
        uint32_t st = g32(r + 8); uint32_t rcmd = g16(r + 12);
        if (rcmd == 0x12) continue;                              /* Oplock-Meldung: wir bitten nie um Oplocks, ignorieren */
        if (st == ST_PENDING) { frist = timer_get_ticks() + 1500; continue; }   /* der Server arbeitet noch, endgueltige Antwort folgt */
        if (g64(r + 24) != mid && cmd != CMD_NEGOTIATE) continue;
        *status = st; *rb = r + 64; *rl = n - 64;
        return 0;
    }
}

/* ── SPNEGO/NTLM ── */
static uint32_t der(uint8_t* aus, uint8_t tag, const uint8_t* in, uint32_t n) {
    uint32_t p = 0; aus[p++] = tag;
    if (n < 128) aus[p++] = (uint8_t)n;
    else if (n < 256) { aus[p++] = 0x81; aus[p++] = (uint8_t)n; }
    else { aus[p++] = 0x82; aus[p++] = (uint8_t)(n >> 8); aus[p++] = (uint8_t)n; }
    memmove(aus + p, in, n);
    return p + n;
}

static const uint8_t OID_NTLM[12] = { 0x06, 0x0A, 0x2B, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x02, 0x0A };
static const uint8_t OID_SPNEGO[8] = { 0x06, 0x06, 0x2B, 0x06, 0x01, 0x05, 0x05, 0x02 };

#define NTLM_FLAGS (0x00000001u | 0x00000004u | 0x00000010u | 0x00000200u | 0x00008000u | 0x00080000u | 0x00800000u | 0x02000000u | 0x20000000u | 0x80000000u)

static uint32_t ntlm_negotiate(uint8_t* m) {
    memset(m, 0, 40);
    memcpy(m, "NTLMSSP\0", 8); p32(m + 8, 1); p32(m + 12, NTLM_FLAGS);
    p16(m + 16, 0); p16(m + 18, 0); p32(m + 20, 40);     /* Domaene leer */
    p16(m + 24, 0); p16(m + 26, 0); p32(m + 28, 40);     /* Arbeitsstation leer */
    m[32] = 6; m[33] = 1; p16(m + 34, 7601); m[39] = 15;   /* Versionsfeld wie ein Windows 7 */
    return 40;
}

static uint32_t spnego_init(uint8_t* aus, const uint8_t* ntlm, uint32_t nl) {
    uint8_t a[300], b[300], c[300], d[300];
    uint32_t la = der(a, 0x30, OID_NTLM, 12);                 /* SEQUENCE { OID } */
    uint32_t lb = der(b, 0xA0, a, la);                        /* [0] mechTypes */
    uint32_t lt = der(c, 0x04, ntlm, nl);                     /* OCTET STRING */
    uint8_t e[400]; memcpy(e, b, lb);
    uint8_t f[400]; uint32_t lf = der(f, 0xA2, c, lt);        /* [2] mechToken */
    memcpy(e + lb, f, lf);
    uint32_t ld = der(d, 0x30, e, lb + lf);                   /* NegTokenInit */
    uint8_t g[400]; uint32_t lg = der(g, 0xA0, d, ld);        /* [0] */
    uint8_t h[420]; memcpy(h, OID_SPNEGO, 8); memcpy(h + 8, g, lg);
    return der(aus, 0x60, h, 8 + lg);
}

static uint32_t spnego_antwort(uint8_t* aus, const uint8_t* ntlm, uint32_t nl) {
    static uint8_t a[1500], b[1500];
    uint32_t la = der(a, 0x04, ntlm, nl);                     /* OCTET STRING */
    uint32_t lb = der(b, 0xA2, a, la);                        /* [2] responseToken */
    uint32_t lc = der(a, 0x30, b, lb);                        /* SEQUENCE */
    return der(aus, 0xA1, a, lc);                             /* [1] NegTokenResp */
}

/* "NTLMSSP\0" + Typ 2 im Blob suchen */
static const uint8_t* ntlm_finden(const uint8_t* b, uint32_t n, uint32_t typ) {
    for (uint32_t i = 0; i + 12 <= n; i++)
        if (memcmp(b + i, "NTLMSSP\0", 8) == 0 && g32(b + i + 8) == typ) return b + i;
    return 0;
}

static void feld(uint8_t* m, int pos, uint32_t len, uint32_t off) { p16(m + pos, len); p16(m + pos + 2, len); p32(m + pos + 4, off); }

/* ── Sitzung auf- und abbauen ── */
static void sitzung_zu(struct smb_sitzung* s) {
    if (s->h >= 0) { tcp_schliessen(s->h, 50); }
    s->h = -1; s->bereit = 0;
}

static int sitzung_aufbauen(struct smb_sitzung* s) {
    s->im_aufbau = 1; s->bereit = 0; s->signieren = 0; s->sitzungs_id = 0; s->baum_id = 0; s->nachr_id = 0;
    s->timeout = SMB_TIMEOUT_TICKS;
    uint32_t st; const uint8_t* rb; uint32_t rl;

    s->h = tcp_verbinden(s->dev, s->ip, s->tcp_port, 500);
    if (s->h < 0) { fehler_setzen(s, "Keine Verbindung zum Server (antwortet nicht, oder die Dateifreigabe ist dort ausgeschaltet)."); goto aus; }

    /* 1. NEGOTIATE */
    {
        uint8_t b[40]; memset(b, 0, sizeof b);
        p16(b, 36); p16(b + 2, 2); p16(b + 4, 1);                   /* 2 Dialekte, Signatur "aktiviert" */
        bt_zufall(b + 12, 16);                                       /* ClientGuid */
        p16(b + 36, 0x0202); p16(b + 38, 0x0210);
        if (rpc_roh(s, CMD_NEGOTIATE, 0, b, sizeof b, &st, &rb, &rl) != 0) { fehler_setzen(s, "Keine Antwort auf die Protokollwahl."); goto aus; }
        if (st != ST_OK || rl < 64) { fehler_setzen(s, "Der Server lehnt SMB 2.0.2/2.1 ab (nur neuere oder aeltere Protokolle)."); goto aus; }
        uint32_t dial = g16(rb + 4), mode = g16(rb + 2);
        if (dial != 0x0202 && dial != 0x0210) { fehler_setzen(s, "Der Server spricht kein SMB 2.0.2/2.1."); goto aus; }
        s->signieren = (mode & 2) ? 1 : 0;   /* nur wenn der Server Signaturen VERLANGT; "angeboten" reicht uns nicht als Grund, siehe smb.h */
        uint32_t mr = g32(rb + 32), mw = g32(rb + 36);
        s->io_max = SMB_IO_MAX; if (mr && mr < s->io_max) s->io_max = mr; if (mw && mw < s->io_max) s->io_max = mw;
    }

    /* 2. SESSION_SETUP, Runde 1: NTLM NEGOTIATE in SPNEGO */
    uint8_t chal[8]; uint32_t ti_len = 0; uint64_t zeit = 0; uint32_t sflags = 0;
    {
        static uint8_t b[24 + 400];
        uint8_t ntl[40]; uint32_t nl = ntlm_negotiate(ntl);
        uint32_t bl = spnego_init(b + 24, ntl, nl);
        memset(b, 0, 24); p16(b, 25); b[3] = 1; p16(b + 12, 88); p16(b + 14, bl);
        if (rpc_roh(s, CMD_SESSION_SETUP, 0, b, 24 + bl, &st, &rb, &rl) != 0) { fehler_setzen(s, "Keine Antwort bei der Anmeldung."); goto aus; }
        if (st != ST_MORE_PROCESSING) { status_text(s, st); goto aus; }
        s->sitzungs_id = g64(rb - 64 + 40);
        uint32_t off = g16(rb + 4), len = g16(rb + 6);
        if (off < 64 || off - 64 + len > rl) { fehler_setzen(s, "Ungueltige Anmelde-Antwort des Servers."); goto aus; }
        const uint8_t* c = ntlm_finden(rb + off - 64, len, 2);
        if (!c) { fehler_setzen(s, "Der Server bietet NTLM nicht an (Kerberos allein wird nicht unterstuetzt)."); goto aus; }
        uint32_t cl = (uint32_t)((rb + off - 64 + len) - c);
        if (cl < 48) { fehler_setzen(s, "Ungueltige NTLM-Antwort des Servers."); goto aus; }
        sflags = g32(c + 20);
        memcpy(chal, c + 24, 8);
        ti_len = g16(c + 40); uint32_t to = g32(c + 44);
        if (to + ti_len > cl || ti_len > 800) { fehler_setzen(s, "Ungueltige NTLM-Zieldaten des Servers."); goto aus; }
        memcpy(g_blob, c + to, ti_len);
        for (uint32_t i = 0; i + 4 <= ti_len; ) {   /* AV-Paare: Zeitstempel (Typ 7) uebernehmen */
            uint32_t id = g16(g_blob + i), l = g16(g_blob + i + 2);
            if (id == 0) break;
            if (id == 7 && l == 8 && i + 4 + 8 <= ti_len) zeit = g64(g_blob + i + 4);
            i += 4 + l;
        }
    }
    if (!zeit) zeit = filetime_jetzt();

    /* 3. SESSION_SETUP, Runde 2: NTLM AUTHENTICATE */
    {
        uint8_t cc[8]; bt_zufall(cc, 8);
        uint8_t lm[24], key[16]; uint32_t ntl = 0;
        const uint8_t* ntp = g_nt;
        uint32_t lml = 24;
        uint32_t fl = (NTLM_FLAGS & sflags) | 0x00000001u;
        if (s->anonym) { memset(lm, 0, 24); lml = 1; ntl = 0; memset(key, 0, 16); fl |= 0x00000800u; }
        else ntlm_v2_antwort(s->benutzer, s->domain, s->nt_hash, chal, g_blob, ti_len, zeit, cc, g_nt, &ntl, lm, key);

        uint8_t dom[200], usr[200], ws[40];
        uint32_t dl = s->anonym ? 0 : zu_utf16le(s->domain, dom, sizeof dom);
        uint32_t ul = s->anonym ? 0 : zu_utf16le(s->benutzer, usr, sizeof usr);
        uint32_t wl = zu_utf16le("WIN95OS", ws, sizeof ws);
        static uint8_t a[1700];
        uint32_t p = 72;
        memset(a, 0, p); memcpy(a, "NTLMSSP\0", 8); p32(a + 8, 3);
        uint32_t o_lm = p; memcpy(a + p, lm, lml); p += lml;
        uint32_t o_nt = p; if (ntl) memcpy(a + p, ntp, ntl); p += ntl;
        uint32_t o_d = p; memcpy(a + p, dom, dl); p += dl;
        uint32_t o_u = p; memcpy(a + p, usr, ul); p += ul;
        uint32_t o_w = p; memcpy(a + p, ws, wl); p += wl;
        feld(a, 12, lml, o_lm); feld(a, 20, ntl, o_nt); feld(a, 28, dl, o_d); feld(a, 36, ul, o_u); feld(a, 44, wl, o_w);
        feld(a, 52, 0, p);
        p32(a + 60, fl);
        a[64] = 6; a[65] = 1; p16(a + 66, 7601); a[71] = 15;

        static uint8_t b[24 + 1800];
        uint32_t bl = spnego_antwort(b + 24, a, p);
        memset(b, 0, 24); p16(b, 25); b[3] = 1; p16(b + 12, 88); p16(b + 14, bl);
        if (rpc_roh(s, CMD_SESSION_SETUP, 0, b, 24 + bl, &st, &rb, &rl) != 0) { fehler_setzen(s, "Keine Antwort bei der Anmeldung."); goto aus; }
        if (st != ST_OK) { status_text(s, st); goto aus; }
        uint32_t sf = g16(rb + 2);
        if (sf & 3) s->signieren = 0;                    /* Gast/anonym: kein Schluessel, also nicht signieren */
        else memcpy(s->schluessel, key, 16);
        if (s->anonym) s->signieren = 0;
    }

    /* 4. TREE_CONNECT \\host\freigabe */
    {
        uint8_t b[8 + 300];
        char unc[160]; unc[0] = 0; txt_an(unc, "\\\\", sizeof unc); txt_an(unc, s->host, sizeof unc); txt_an(unc, "\\", sizeof unc); txt_an(unc, s->freigabe, sizeof unc);
        uint32_t ul = zu_utf16le(unc, b + 8, 300);
        memset(b, 0, 8); p16(b, 9); p16(b + 4, 72); p16(b + 6, ul);
        if (rpc_roh(s, CMD_TREE_CONNECT, s->signieren, b, 8 + ul, &st, &rb, &rl) != 0) { fehler_setzen(s, "Keine Antwort beim Verbinden mit der Freigabe."); goto aus; }
        if (st != ST_OK) { status_text(s, st); goto aus; }
        if (rb[2] != 1) { fehler_setzen(s, "Das ist keine Dateifreigabe (Drucker oder Rohr)."); goto aus; }
        s->baum_id = g32(rb - 64 + 36);
    }
    s->bereit = 1; s->im_aufbau = 0;
    return 0;
aus:
    s->im_aufbau = 0;
    sitzung_zu(s);
    return -1;
}

/* Anfrage mit stillem Wiederverbinden (Windows trennt untaetige Sitzungen nach 15 Minuten) */
static int rpc(struct smb_sitzung* s, uint16_t cmd, const uint8_t* body, uint32_t blen, uint32_t* status, const uint8_t** rb, uint32_t* rl) {
    if (!s->bereit && sitzung_aufbauen(s) != 0) return -1;
    if (rpc_roh(s, cmd, s->signieren, body, blen, status, rb, rl) == 0) return 0;
    sitzung_zu(s);
    if (sitzung_aufbauen(s) != 0) return -1;
    if (rpc_roh(s, cmd, s->signieren, body, blen, status, rb, rl) == 0) return 0;
    sitzung_zu(s);
    fehler_setzen(s, "Die Verbindung zum Server ist abgebrochen.");
    return -1;
}

/* ── Sitzungen verwalten ── */
static struct smb_sitzung* sitzung_fuer(uint16_t port) {
    if (!smb_ist_port(port)) return 0;
    struct smb_sitzung* s = &g_s[port - SMB_PORT_BASIS];
    return s->belegt ? s : 0;
}

int smb_verbinden(struct netdev* dev, const uint8_t ip[4], uint16_t tcp_port, const char* host, const char* freigabe,
                  const char* benutzer, const char* kennwort, uint16_t* pseudo_port, char* fehler, int fehler_max) {
    int k = -1;
    for (int i = 0; i < SMB_MAX_SITZUNGEN; i++) if (!g_s[i].belegt) { k = i; break; }
    if (k < 0) { txt_kopie(fehler, "Es sind schon alle SMB-Verbindungen belegt.", fehler_max); return -1; }
    struct smb_sitzung* s = &g_s[k];
    memset(s, 0, sizeof *s);
    s->belegt = 1; s->h = -1; s->dev = dev; s->tcp_port = tcp_port ? tcp_port : SMB_PORT_STANDARD;
    for (int i = 0; i < 4; i++) s->ip[i] = ip[i];
    txt_kopie(s->host, host, sizeof s->host);
    txt_kopie(s->freigabe, freigabe, sizeof s->freigabe);
    /* "DOMAENE\benutzer" oder "benutzer@domaene": die Domaene gehoert mit in die Anmeldung */
    const char* b = benutzer; int bs = -1, at = -1;
    for (int i = 0; b[i]; i++) { if (b[i] == '\\') bs = i; if (b[i] == '@') at = i; }
    if (bs >= 0) { char t[64]; int n = bs < 63 ? bs : 63; memcpy(t, b, (size_t)n); t[n] = 0; txt_kopie(s->domain, t, sizeof s->domain); txt_kopie(s->benutzer, b + bs + 1, sizeof s->benutzer); }
    else if (at >= 0) { char t[64]; int n = at < 63 ? at : 63; memcpy(t, b, (size_t)n); t[n] = 0; txt_kopie(s->benutzer, t, sizeof s->benutzer); txt_kopie(s->domain, b + at + 1, sizeof s->domain); }
    else txt_kopie(s->benutzer, b, sizeof s->benutzer);
    s->anonym = (s->benutzer[0] == 0);
    if (!s->anonym) ntlm_nt_hash(kennwort ? kennwort : "", s->nt_hash);
    if (sitzung_aufbauen(s) != 0) {
        txt_kopie(fehler, s->fehler, fehler_max);
        memset(s, 0, sizeof *s);
        return -1;
    }
    *pseudo_port = (uint16_t)(SMB_PORT_BASIS + k);
    return 0;
}

void smb_trennen(uint16_t pseudo_port) {
    struct smb_sitzung* s = sitzung_fuer(pseudo_port);
    if (!s) return;
    for (int i = 0; i < SMB_MAX_DATEIEN; i++) if (g_d[i].belegt && g_d[i].sl == (int)(pseudo_port - SMB_PORT_BASIS)) g_d[i].belegt = 0;
    if (s->bereit) {
        uint32_t st; const uint8_t* rb; uint32_t rl; uint8_t b[4]; memset(b, 0, 4); p16(b, 4);
        s->timeout = 100;
        rpc_roh(s, CMD_TREE_DISCONNECT, s->signieren, b, 4, &st, &rb, &rl);
        rpc_roh(s, CMD_LOGOFF, s->signieren, b, 4, &st, &rb, &rl);
    }
    sitzung_zu(s);
    memset(s, 0, sizeof *s);
}

int smb_beschreibung(uint16_t pseudo_port, char* aus, int max) {
    struct smb_sitzung* s = sitzung_fuer(pseudo_port);
    if (!s) return 0;
    aus[0] = 0; txt_an(aus, "\\\\", max); txt_an(aus, s->host, max); txt_an(aus, "\\", max); txt_an(aus, s->freigabe, max);
    return 1;
}

/* ── Pfade ── */
static void rel_pfad(const char* vfs, char* aus, int max) {
    const char* p = vfs;
    if (p[0] && p[1] == ':') p += 2;
    while (*p == '\\' || *p == '/') p++;
    int n = 0;
    for (; *p && n < max - 1; p++) aus[n++] = (*p == '/') ? '\\' : *p;
    while (n > 0 && aus[n - 1] == '\\') n--;
    aus[n] = 0;
}

/* ── CREATE / CLOSE ── */
struct smb_info { uint32_t attr; uint64_t eof; uint64_t schreibzeit; };

static int smb_create_roh(struct smb_sitzung* s, const char* rel, uint32_t zugriff, uint32_t attr, uint32_t dispo, uint32_t opts,
                          uint8_t fid[16], struct smb_info* inf, uint32_t* status) {
    *status = 0xFFFFFFFFu;   /* "kein Ergebnis", falls schon die Verbindung scheitert */
    static uint8_t b[56 + 600];
    memset(b, 0, 56);
    p16(b, 57); p32(b + 4, 2);                          /* Impersonation */
    p32(b + 24, zugriff); p32(b + 28, attr); p32(b + 32, 7); p32(b + 36, dispo); p32(b + 40, opts);
    uint32_t nl = zu_utf16le(rel, b + 56, 600);
    p16(b + 44, 120); p16(b + 46, nl);
    uint32_t bl = 56 + (nl ? nl : 1);
    if (!nl) b[56] = 0;
    const uint8_t* rb; uint32_t rl;
    if (rpc(s, CMD_CREATE, b, bl, status, &rb, &rl) != 0) return -1;
    if (*status != ST_OK) return -1;
    if (rl < 88) return -1;
    if (fid) memcpy(fid, rb + 64, 16);
    if (inf) { inf->schreibzeit = g64(rb + 24); inf->eof = g64(rb + 48); inf->attr = g32(rb + 56); }
    return 0;
}

static int smb_close_roh(struct smb_sitzung* s, const uint8_t fid[16], uint32_t* status) {
    uint8_t b[24]; memset(b, 0, 24); p16(b, 24); memcpy(b + 8, fid, 16);
    const uint8_t* rb; uint32_t rl;
    return rpc(s, CMD_CLOSE, b, 24, status, &rb, &rl);
}

/* Kurzform: oeffnen, sofort wieder schliessen */
static int kurz(struct smb_sitzung* s, const char* rel, uint32_t zugriff, uint32_t attr, uint32_t dispo, uint32_t opts, uint32_t* status, struct smb_info* inf) {
    uint8_t fid[16];
    if (smb_create_roh(s, rel, zugriff, attr, dispo, opts, fid, inf, status) != 0) return -1;
    uint32_t cst = 0; smb_close_roh(s, fid, &cst);
    if (cst == ST_DIR_NOT_EMPTY) *status = cst;
    return 0;
}

/* ── Dateien ── */
int smb_besitzt_fd(int fd) { for (int i = 0; i < SMB_MAX_DATEIEN; i++) if (g_d[i].belegt && g_d[i].fd == fd) return 1; return 0; }
static struct smb_datei* datei_fd(int fd) { for (int i = 0; i < SMB_MAX_DATEIEN; i++) if (g_d[i].belegt && g_d[i].fd == fd) return &g_d[i]; return 0; }

int smb_open(int fd, uint16_t port, const char* pfad, uint64_t* groesse_out) {
    struct smb_sitzung* s = sitzung_fuer(port); if (!s) return -1;
    int k = -1; for (int i = 0; i < SMB_MAX_DATEIEN; i++) if (!g_d[i].belegt) { k = i; break; }
    if (k < 0) return -1;
    char rel[VFS_MAX_PATH]; rel_pfad(pfad, rel, sizeof rel);
    uint32_t st; struct smb_info inf;
    if (smb_create_roh(s, rel, 0x1201BF, 0, 1, 0x40, g_d[k].fid, &inf, &st) != 0) {                 /* lesen+schreiben */
        if (st != 0xC0000022u && st != 0xC0000043u && st != 0xC00000A2u) return -1;                 /* Zugriff/Sharing/schreibgeschuetzt: nur lesen */
        if (smb_create_roh(s, rel, 0x120089, 0, 1, 0x40, g_d[k].fid, &inf, &st) != 0) return -1;
    }
    g_d[k].belegt = 1; g_d[k].fd = fd; g_d[k].sl = (int)(port - SMB_PORT_BASIS);
    if (groesse_out) *groesse_out = inf.eof;   /* 64 Bit (Nov 2026) */
    return 0;
}

int smb_read(int fd, uint64_t position, void* buf, uint32_t count) {
    struct smb_datei* d = datei_fd(fd); if (!d) return -1;
    struct smb_sitzung* s = &g_s[d->sl]; if (!s->belegt) return -1;
    uint32_t gesamt = 0;
    while (gesamt < count) {
        uint32_t n = count - gesamt; if (n > s->io_max) n = s->io_max;
        uint8_t b[49]; memset(b, 0, 49);
        p16(b, 49); b[2] = 0x50; p32(b + 4, n); p64(b + 8, (uint64_t)position + gesamt); memcpy(b + 16, d->fid, 16);
        uint32_t st; const uint8_t* rb; uint32_t rl;
        if (rpc(s, CMD_READ, b, 49, &st, &rb, &rl) != 0) return gesamt ? (int)gesamt : -1;
        if (st == ST_END_OF_FILE) break;
        if (st != ST_OK || rl < 16) return gesamt ? (int)gesamt : -1;
        uint32_t off = rb[2], len = g32(rb + 4);
        if (off < 64 || off - 64 + len > rl) return gesamt ? (int)gesamt : -1;
        memcpy((uint8_t*)buf + gesamt, rb + off - 64, len);
        gesamt += len;
        if (len < n) break;                               /* kurze Antwort = Dateiende */
    }
    return (int)gesamt;
}

int smb_write(int fd, uint64_t position, const void* buf, uint32_t count) {
    struct smb_datei* d = datei_fd(fd); if (!d) return -1;
    struct smb_sitzung* s = &g_s[d->sl]; if (!s->belegt) return -1;
    uint32_t gesamt = 0;
    while (gesamt < count) {
        uint32_t n = count - gesamt; if (n > s->io_max) n = s->io_max;
        static uint8_t b[48 + SMB_IO_MAX];
        memset(b, 0, 48);
        p16(b, 49); p16(b + 2, 112); p32(b + 4, n); p64(b + 8, (uint64_t)position + gesamt); memcpy(b + 16, d->fid, 16);
        memcpy(b + 48, (const uint8_t*)buf + gesamt, n);
        uint32_t st; const uint8_t* rb; uint32_t rl;
        if (rpc(s, CMD_WRITE, b, 48 + n, &st, &rb, &rl) != 0) return gesamt ? (int)gesamt : -1;
        if (st != ST_OK || rl < 8) return gesamt ? (int)gesamt : -1;
        uint32_t c = g32(rb + 4);
        if (c == 0) break;
        gesamt += c;
    }
    return (int)gesamt;
}

void smb_close(int fd) {
    struct smb_datei* d = datei_fd(fd); if (!d) return;
    struct smb_sitzung* s = &g_s[d->sl];
    if (s->belegt) { uint32_t st; smb_close_roh(s, d->fid, &st); }
    d->belegt = 0;
}

/* ── Ordner ── */
int smb_besitzt_dh(int dh) { for (int i = 0; i < SMB_MAX_VERZ; i++) if (g_v[i].belegt && g_v[i].dh == dh) return 1; return 0; }
static struct smb_verz* verz_dh(int dh) { for (int i = 0; i < SMB_MAX_VERZ; i++) if (g_v[i].belegt && g_v[i].dh == dh) return &g_v[i]; return 0; }

int smb_opendir(int dh, uint16_t port, const char* pfad) {
    struct smb_sitzung* s = sitzung_fuer(port); if (!s) return -1;
    int k = -1; for (int i = 0; i < SMB_MAX_VERZ; i++) if (!g_v[i].belegt) { k = i; break; }
    if (k < 0) return -1;
    char rel[VFS_MAX_PATH]; rel_pfad(pfad, rel, sizeof rel);
    uint8_t fid[16]; uint32_t st;
    if (smb_create_roh(s, rel, 0x00100081, 0, 1, 0x1, fid, 0, &st) != 0) return -1;

    uint32_t cap = 64, n = 0;
    struct vfs_dirent* arr = (struct vfs_dirent*)kmalloc(cap * sizeof *arr);
    if (!arr) { smb_close_roh(s, fid, &st); return -1; }
    int erstes = 1, ok = 1;
    for (;;) {
        uint8_t b[32 + 2]; memset(b, 0, sizeof b);
        p16(b, 33); b[2] = 1; b[3] = erstes ? 1 : 0; memcpy(b + 8, fid, 16);
        p16(b + 24, 96); p16(b + 26, 2); p32(b + 28, SMB_IO_MAX);
        b[32] = '*'; b[33] = 0;
        const uint8_t* rb; uint32_t rl;
        if (rpc(s, CMD_QUERY_DIRECTORY, b, 34, &st, &rb, &rl) != 0) { ok = 0; break; }
        if (st == ST_NO_MORE_FILES) break;
        if (st != ST_OK || rl < 8) { ok = 0; break; }
        erstes = 0;
        uint32_t off = g16(rb + 2), len = g32(rb + 4);
        if (off < 64 || off - 64 + len > rl) { ok = 0; break; }
        const uint8_t* e = rb + off - 64; uint32_t pos = 0;
        while (pos + 64 <= len) {
            const uint8_t* q = e + pos;
            uint32_t nxt = g32(q), nl = g32(q + 60);
            if (pos + 64 + nl > len) break;
            char name[VFS_MAX_NAME]; utf16_zu_utf8(q + 64, nl, name, sizeof name);
            if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0 && name[0]) {
                if (n >= SMB_MAX_EINTRAEGE) { serial_debug_print("[smb] Ordner hat mehr als 131072 Eintraege - der Rest wird nicht angezeigt.\n"); nxt = 0; break; }
                if (n == cap) {
                    uint32_t nc = cap * 2; struct vfs_dirent* na = (struct vfs_dirent*)kmalloc(nc * sizeof *na);
                    if (!na) { nxt = 0; break; }
                    memcpy(na, arr, n * sizeof *arr); kfree(arr); arr = na; cap = nc;
                }
                struct vfs_dirent* o = &arr[n++]; memset(o, 0, sizeof *o);
                txt_kopie(o->name, name, VFS_MAX_NAME);
                uint64_t eof = g64(q + 40); o->size = eof > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)eof; o->groesse = eof;
                uint32_t at = g32(q + 56); o->attributes = (uint8_t)(at & 0x37);
                filetime_zu_fat(g64(q + 24), &o->date, &o->time);
            }
            if (!nxt) break;
            pos += nxt;
        }
        if (n >= SMB_MAX_EINTRAEGE) break;
    }
    smb_close_roh(s, fid, &st);
    if (!ok) { kfree(arr); return -1; }
    g_v[k].belegt = 1; g_v[k].dh = dh; g_v[k].n = n; g_v[k].cursor = 0; g_v[k].e = arr;
    return 0;
}

int smb_readdir(int dh, struct vfs_dirent* out) {
    struct smb_verz* v = verz_dh(dh); if (!v) return -1;
    if (v->cursor >= v->n) return -1;
    *out = v->e[v->cursor++];
    return 0;
}

void smb_closedir(int dh) {
    struct smb_verz* v = verz_dh(dh); if (!v) return;
    if (v->e) kfree(v->e);
    memset(v, 0, sizeof *v);
}

/* ── Einzeloperationen ── */
int smb_create(uint16_t port, const char* pfad) {
    struct smb_sitzung* s = sitzung_fuer(port); if (!s) return -1;
    char rel[VFS_MAX_PATH]; rel_pfad(pfad, rel, sizeof rel);
    uint32_t st;
    return kurz(s, rel, 0x100182, 0x80, 5, 0x40, &st, 0) == 0 ? 0 : -1;   /* ueberschreiben/neu, wie POST /schreiben */
}

int smb_delete(uint16_t port, const char* pfad) {
    struct smb_sitzung* s = sitzung_fuer(port); if (!s) return -1;
    char rel[VFS_MAX_PATH]; rel_pfad(pfad, rel, sizeof rel);
    uint32_t st = 0;
    if (kurz(s, rel, 0x10000 | 0x80 | 0x100000, 0, 1, 0x1000, &st, 0) != 0) return (st == ST_DIR_NOT_EMPTY) ? -2 : -1;
    return (st == ST_DIR_NOT_EMPTY) ? -2 : 0;
}

int smb_rename(uint16_t port, const char* alt_pfad, const char* neuer_name) {
    struct smb_sitzung* s = sitzung_fuer(port); if (!s) return -1;
    char rel[VFS_MAX_PATH]; rel_pfad(alt_pfad, rel, sizeof rel);
    char neu[VFS_MAX_PATH]; neu[0] = 0;
    int ls = -1; for (int i = 0; rel[i]; i++) if (rel[i] == '\\') ls = i;
    if (ls >= 0) { memcpy(neu, rel, (size_t)ls + 1); neu[ls + 1] = 0; }
    txt_an(neu, neuer_name, sizeof neu);
    uint8_t fid[16]; uint32_t st;
    if (smb_create_roh(s, rel, 0x10000 | 0x80 | 0x100000, 0, 1, 0, fid, 0, &st) != 0) return -1;
    static uint8_t b[32 + 20 + 600];
    memset(b, 0, 52);
    uint32_t nl = zu_utf16le(neu, b + 52, 600);
    p16(b, 33); b[2] = 1; b[3] = 10; p32(b + 4, 20 + nl); p16(b + 8, 96); memcpy(b + 16, fid, 16);
    p32(b + 32 + 16, nl);                                 /* FILE_RENAME_INFORMATION: ReplaceIfExists=0, Wurzel=0, Namenslaenge, Name */
    const uint8_t* rb; uint32_t rl;
    int r = rpc(s, CMD_SET_INFO, b, 32 + 20 + nl, &st, &rb, &rl);
    uint32_t cst; smb_close_roh(s, fid, &cst);
    return (r == 0 && st == ST_OK) ? 0 : -1;
}

int smb_mkdir(uint16_t port, const char* pfad) {
    struct smb_sitzung* s = sitzung_fuer(port); if (!s) return -1;
    char rel[VFS_MAX_PATH]; rel_pfad(pfad, rel, sizeof rel);
    uint32_t st;
    return kurz(s, rel, 0x100080, 0x10, 2, 0x1, &st, 0) == 0 ? 0 : -1;
}

int smb_stat(uint16_t port, const char* pfad, struct vfs_dirent* out) {
    struct smb_sitzung* s = sitzung_fuer(port); if (!s) return -1;
    char rel[VFS_MAX_PATH]; rel_pfad(pfad, rel, sizeof rel);
    uint32_t st; struct smb_info inf;
    if (kurz(s, rel, 0x100080, 0, 1, 0, &st, &inf) != 0) return -1;
    if (out) {
        memset(out, 0, sizeof *out);
        const char* n = rel; for (const char* p = rel; *p; p++) if (*p == '\\') n = p + 1;
        txt_kopie(out->name, n, VFS_MAX_NAME);
        out->size = inf.eof > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)inf.eof; out->groesse = inf.eof;
        out->attributes = (uint8_t)(inf.attr & 0x37);
        filetime_zu_fat(inf.schreibzeit, &out->date, &out->time);
    }
    return 0;
}

int smb_exists(uint16_t port, const char* pfad) { return smb_stat(port, pfad, 0) == 0; }
