/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "cookies.h"
#include "http.h"
#include "vfs.h"
#include "string.h"
#include "rtc.h"
#include "heap.h"

#define CK_MAX 400
#define CK_WERT_MAX 4096     /* RFC 6265: mindestens 4096 Byte je Cookie (Name + Wert) */
struct ck { char host[128]; char pfad[160]; char name[128]; char* wert; long long ablauf; unsigned char belegt, secure, httponly, hostonly; };
static struct ck J[CK_MAX];
static int geladen = 0;
#define CK_DATEI "C:\\WIN95OS\\SYSTEM\\COOKIES.DAT"

static char kl(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int ci_gleich(const char* a, const char* b) { while (*a && *b) { if (kl(*a) != kl(*b)) return 0; a++; b++; } return *a == *b; }
static int ci_vor(const char* a, const char* pre) { while (*pre) { if (kl(*a) != kl(*pre)) return 0; a++; pre++; } return 1; }
static void kopie(char* d, int max, const char* s, int n) { int i = 0; while (i < n && i < max - 1 && s[i]) { d[i] = s[i]; i++; } d[i] = 0; }
static void wert_setzen(struct ck* c, const char* w) {
    size_t n = strlen(w); char* neu = (char*)kmalloc(n + 1);
    if (!neu) { if (c->wert) c->wert[0] = 0; return; }
    memcpy(neu, w, n + 1); if (c->wert) kfree(c->wert); c->wert = neu;
}
static void ck_leeren(struct ck* c) { if (c->wert) kfree(c->wert); memset(c, 0, sizeof *c); }
static const char* wert_von(const struct ck* c) { return c->wert ? c->wert : ""; }
static long long tage_seit_1970(int y, int m, int d) {
    y -= m <= 2; long long era = (y >= 0 ? y : y - 399) / 400; long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static long long jetzt(void) { struct rtc_time t; rtc_read(&t); return tage_seit_1970(t.year, t.month, t.day) * 86400LL + t.hours * 3600 + t.minutes * 60 + t.seconds; }

/* ───────── Datei ───────── */
static void speichern(void) {
    size_t gesamt = 64;
    for (int i = 0; i < CK_MAX; i++) { struct ck* c = &J[i]; if (c->belegt && c->ablauf) gesamt += strlen(c->host) + strlen(c->pfad) + strlen(c->name) + strlen(wert_von(c)) + 48; }
    char* buf = (char*)kmalloc(gesamt); if (!buf) return;
    size_t n = 0;
    #define ADD(s) do { const char* _s = (s); while (*_s && n < gesamt - 1) buf[n++] = *_s++; } while (0)
    for (int i = 0; i < CK_MAX; i++) {
        struct ck* c = &J[i]; if (!c->belegt || !c->ablauf) continue;
        ADD(c->host); ADD("\t"); ADD(c->pfad); ADD("\t"); ADD(c->name); ADD("\t"); ADD(wert_von(c)); ADD("\t");
        { char t[24]; int tl = 0; long long a = c->ablauf; char r[24]; int rl = 0; do { r[rl++] = (char)('0' + a % 10); a /= 10; } while (a); while (rl) t[tl++] = r[--rl]; t[tl] = 0; ADD(t); }
        ADD("\t"); { char f[4]; f[0] = c->secure ? 's' : '-'; f[1] = c->httponly ? 'h' : '-'; f[2] = c->hostonly ? 'o' : '-'; f[3] = 0; ADD(f); } ADD("\n");
    }
    #undef ADD
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM"); vfs_delete(CK_DATEI);
    if (n && vfs_create(CK_DATEI) == 0) { int fd = vfs_open(CK_DATEI); if (fd >= 0) { vfs_write(fd, buf, n); vfs_close(fd); } }
    kfree(buf);
}
static void laden(void) {
    if (geladen) return; geladen = 1;
    struct vfs_dirent info; if (vfs_stat(CK_DATEI, &info) != 0 || info.size == 0 || info.size > (4u << 20)) return;
    char* buf = (char*)kmalloc((size_t)info.size + 1); if (!buf) return;
    int fd = vfs_open(CK_DATEI); if (fd < 0) { kfree(buf); return; }
    int g = vfs_read(fd, buf, info.size); vfs_close(fd); if (g <= 0) { kfree(buf); return; } buf[g] = 0;
    long long nun = jetzt(); int zi = 0;
    for (char* p = buf; *p && zi < CK_MAX;) {
        char* e = p; while (*e && *e != '\n') e++;
        char* f[6]; int nf = 0; char* q = p; f[nf++] = q;
        for (; q < e && nf < 6; q++) if (*q == '\t') { *q = 0; f[nf++] = q + 1; }
        if (nf == 6) {
            if (*e) *e = 0;
            long long a = 0; for (const char* d = f[4]; *d >= '0' && *d <= '9'; d++) a = a * 10 + (*d - '0');
            if (a > nun) {
                struct ck* c = &J[zi++]; memset(c, 0, sizeof *c);
                kopie(c->host, sizeof c->host, f[0], 127); kopie(c->pfad, sizeof c->pfad, f[1], 159); kopie(c->name, sizeof c->name, f[2], 127); wert_setzen(c, f[3]);
                c->ablauf = a; c->belegt = 1; c->secure = f[5][0] == 's'; c->httponly = f[5][1] == 'h'; c->hostonly = f[5][2] == 'o';
            }
        }
        p = *e ? e + 1 : e;
    }
    kfree(buf);
}

/* ───────── Adressen ───────── */
static void url_teile(const char* url, char* host, int hmax, char* pfad, int pmax, int* https) {
    const char* s = strstr(url, "://"); host[0] = 0; pfad[0] = '/'; pfad[1] = 0; *https = 0;
    if (!s) return;
    *https = ci_vor(url, "https");
    s += 3; const char* e = s; while (*e && *e != '/' && *e != '?' && *e != '#' && *e != ':') e++;
    kopie(host, hmax, s, (int)(e - s)); for (char* h = host; *h; h++) *h = kl(*h);
    while (*e && *e != '/' && *e != '?' && *e != '#') e++;
    if (*e == '/') { const char* q = e; while (*q && *q != '?' && *q != '#') q++; kopie(pfad, pmax, e, (int)(q - e)); }
}
static int host_passt(const struct ck* c, const char* host) {
    if (ci_gleich(c->host, host)) return 1;
    if (c->hostonly) return 0;
    int hl = (int)strlen(host), cl = (int)strlen(c->host);
    return hl > cl && host[hl - cl - 1] == '.' && ci_gleich(host + hl - cl, c->host);
}
static int pfad_passt(const char* cp, const char* pfad) {
    int n = (int)strlen(cp); if (memcmp(pfad, cp, (size_t)n)) return 0;
    return cp[n - 1] == '/' || pfad[n] == 0 || pfad[n] == '/';
}

/* ───────── Setzen ───────── */
static int monat(const char* m) { static const char* const N[] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" }; for (int i = 0; i < 12; i++) if (ci_vor(m, N[i])) return i + 1; return 0; }
static long long datum_lesen(const char* s) {   /* "Wed, 21 Oct 2026 07:28:00 GMT" oder "21-Oct-26 ..." ; 0 = nicht lesbar */
    while (*s && !(*s >= '0' && *s <= '9')) s++;
    int d = 0; while (*s >= '0' && *s <= '9') d = d * 10 + (*s++ - '0');
    while (*s == ' ' || *s == '-') s++;
    int m = monat(s); if (!m) return 0; s += 3; while (*s == ' ' || *s == '-') s++;
    int y = 0, yl = 0; while (*s >= '0' && *s <= '9') { y = y * 10 + (*s++ - '0'); yl++; } if (yl == 2) y += y < 70 ? 2000 : 1900;
    while (*s == ' ') s++;
    int hh = 0, mi = 0, ss = 0; while (*s >= '0' && *s <= '9') hh = hh * 10 + (*s++ - '0'); if (*s == ':') s++;
    while (*s >= '0' && *s <= '9') mi = mi * 10 + (*s++ - '0'); if (*s == ':') s++;
    while (*s >= '0' && *s <= '9') ss = ss * 10 + (*s++ - '0');
    return tage_seit_1970(y, m, d) * 86400LL + hh * 3600 + mi * 60 + ss;
}
static void setzen(const char* host, const char* reqpfad, int https, const char* z, int von_skript) {
    laden();
    const char* eq = z; while (*eq && *eq != '=' && *eq != ';') eq++;
    if (*eq != '=') return;
    char name[128]; static char wert[CK_WERT_MAX + 8];
    const char* ns = z; while (*ns == ' ') ns++;
    int nl = (int)(eq - ns); while (nl > 0 && ns[nl - 1] == ' ') nl--;
    const char* ve = eq + 1; while (*ve && *ve != ';') ve++;
    const char* vs = eq + 1; while (*vs == ' ') vs++;
    int vl = (int)(ve - vs); while (vl > 0 && vs[vl - 1] == ' ') vl--;
    if (nl <= 0 || nl > 127 || vl + nl > CK_WERT_MAX) return;
    kopie(name, sizeof name, ns, nl); kopie(wert, sizeof wert, vs, vl);
    char dom[128]; dom[0] = 0; char pfad[160]; pfad[0] = 0; long long ablauf = 0; int hat_ablauf = 0, secure = 0, httponly = 0, loeschen = 0;
    const char* p = ve;
    while (*p == ';') {
        p++; while (*p == ' ') p++;
        const char* a = p; while (*p && *p != ';') p++;
        const char* gl = a; while (gl < p && *gl != '=') gl++;
        int an = (int)(gl - a); char w[260]; w[0] = 0; if (gl < p) { const char* wv = gl + 1; while (wv < p && *wv == ' ') wv++; kopie(w, sizeof w, wv, (int)(p - wv)); }
        if (an == 6 && ci_vor(a, "domain")) { const char* d = w; if (*d == '.') d++; kopie(dom, sizeof dom, d, 127); for (char* h = dom; *h; h++) *h = kl(*h); }
        else if (an == 4 && ci_vor(a, "path")) { if (w[0] == '/') kopie(pfad, sizeof pfad, w, 159); }
        else if (an == 7 && ci_vor(a, "max-age")) { long long v = 0; int neg = 0; const char* d = w; if (*d == '-') { neg = 1; d++; } while (*d >= '0' && *d <= '9') v = v * 10 + (*d++ - '0'); ablauf = neg ? -1 : jetzt() + v; hat_ablauf = 2; if (neg || v == 0) loeschen = 1; }
        else if (an == 7 && ci_vor(a, "expires")) { if (hat_ablauf != 2) { long long t = datum_lesen(w); if (t) { ablauf = t; hat_ablauf = 1; if (t <= jetzt()) loeschen = 1; } } }
        else if (an == 6 && ci_vor(a, "secure")) secure = 1;
        else if (an == 8 && ci_vor(a, "httponly")) httponly = 1;
    }
    if (secure && !https) return;
    int hostonly = 1; char chost[128];
    if (dom[0]) {
        if (!strchr(dom, '.')) return;
        int hl = (int)strlen(host), dl = (int)strlen(dom);
        if (!(ci_gleich(dom, host) || (hl > dl && host[hl - dl - 1] == '.' && ci_gleich(host + hl - dl, dom)))) return;
        kopie(chost, sizeof chost, dom, 127); hostonly = 0;
    } else kopie(chost, sizeof chost, host, 127);
    if (!pfad[0]) { kopie(pfad, sizeof pfad, reqpfad, 159); char* sl = pfad + strlen(pfad); while (sl > pfad && *sl != '/') sl--; if (sl == pfad) { pfad[0] = '/'; pfad[1] = 0; } else sl[1] = 0; }
    if (von_skript) httponly = 0;
    for (int i = 0; i < CK_MAX; i++) { struct ck* c = &J[i]; if (c->belegt && !strcmp(c->name, name) && !strcmp(c->host, chost) && !strcmp(c->pfad, pfad)) {
        if (von_skript && c->httponly) return;   /* Skript darf kein HttpOnly-Cookie ueberschreiben */
        if (loeschen) { ck_leeren(c); speichern(); return; }
        wert_setzen(c, wert); c->ablauf = hat_ablauf ? ablauf : 0; c->secure = (unsigned char)secure; c->httponly = (unsigned char)httponly; c->hostonly = (unsigned char)hostonly;
        speichern(); return; } }
    if (loeschen) return;
    int frei = -1; for (int i = 0; i < CK_MAX; i++) if (!J[i].belegt) { frei = i; break; }
    if (frei < 0) { frei = 0; for (int i = 1; i < CK_MAX; i++) if (J[i].ablauf < J[frei].ablauf) frei = i; }   /* voll: das mit dem naechsten Ablauf (Sitzungscookies zuerst) weichen */
    struct ck* c = &J[frei]; ck_leeren(c);
    kopie(c->host, sizeof c->host, chost, 127); kopie(c->pfad, sizeof c->pfad, pfad, 159); kopie(c->name, sizeof c->name, name, 127); wert_setzen(c, wert);
    c->ablauf = hat_ablauf ? ablauf : 0; c->secure = (unsigned char)secure; c->httponly = (unsigned char)httponly; c->hostonly = (unsigned char)hostonly; c->belegt = 1;
    speichern();
}

/* ───────── Lesen ───────── */
static int sammeln(const char* host, const char* pfad, int https, int mit_httponly, char* out, int max) {
    laden(); long long nun = jetzt(); int n = 0; out[0] = 0; int geaendert = 0;
    for (int i = 0; i < CK_MAX; i++) {
        struct ck* c = &J[i]; if (!c->belegt) continue;
        if (c->ablauf && c->ablauf <= nun) { ck_leeren(c); geaendert = 1; continue; }
        if (!host_passt(c, host) || !pfad_passt(c->pfad, pfad) || (c->secure && !https) || (c->httponly && !mit_httponly)) continue;
        int nl = (int)strlen(c->name), wl = (int)strlen(wert_von(c));
        if (n + nl + wl + 4 >= max) break;
        if (n) { out[n++] = ';'; out[n++] = ' '; }
        memcpy(out + n, c->name, (size_t)nl); n += nl; out[n++] = '='; memcpy(out + n, wert_von(c), (size_t)wl); n += wl; out[n] = 0;
    }
    if (geaendert) speichern();
    return n;
}
int cookies_senden_aus = 0;
static char g_kopf[8400];
static const char* kopf_hook(const char* host, const char* pfad, int https) {
    if (cookies_senden_aus) return 0;
    static char c[8200]; int n = sammeln(host, pfad, https, 1, c, sizeof c); if (!n) return 0;
    int l = 0; const char* p = "Cookie: "; while (*p) g_kopf[l++] = *p++;
    for (int i = 0; i < n && l < (int)sizeof g_kopf - 4; i++) g_kopf[l++] = c[i];
    g_kopf[l++] = '\r'; g_kopf[l++] = '\n'; g_kopf[l] = 0; return g_kopf;
}
static void setcookie_hook(const char* host, const char* pfad, int https, const char* wert) { if (cookies_senden_aus) return; setzen(host, pfad, https, wert, 0); }
void cookies_init(void) { http_kopf_hook = kopf_hook; http_setcookie_hook = setcookie_hook; }
int cookies_js_lesen(const char* url, char* out, int max) { char h[128], p[160]; int s; url_teile(url, h, sizeof h, p, sizeof p, &s); if (!h[0]) { out[0] = 0; return 0; } return sammeln(h, p, s, 0, out, max); }
void cookies_js_setzen(const char* url, const char* z) { char h[128], p[160]; int s; url_teile(url, h, sizeof h, p, sizeof p, &s); if (h[0]) setzen(h, p, s, z, 1); }
void cookies_alle_loeschen(void) { laden(); for (int i = 0; i < CK_MAX; i++) ck_leeren(&J[i]); speichern(); }
int cookies_anzahl(void) { laden(); int n = 0; for (int i = 0; i < CK_MAX; i++) n += J[i].belegt; return n; }
